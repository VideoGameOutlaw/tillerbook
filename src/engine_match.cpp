// Engine matching: continuous aggression, self-trade prevention, icebergs, stop triggers
// and the call auction uncross.
#include <algorithm>
#include <cstdint>

#include "bugs.hpp"
#include "tillerbook/engine.hpp"

namespace tb {

namespace {
bool self_conflict(std::uint32_t aOwner, Stp aStp, std::uint32_t rOwner) {
    return aOwner != 0 && aOwner == rOwner && aStp != Stp::None;
}
} // namespace

bool Engine::fok_ok(const Book& b, const Node& o) const {
    const Side oppSide = o.side == Side::Buy ? Side::Sell : Side::Buy;
    const Ladder& l = b.side[static_cast<int>(oppSide)];
    std::uint64_t need = o.leaves;
    for (std::int64_t idx = l.best; idx >= 0;
         idx = next_level(l, oppSide, oppSide == Side::Buy ? idx - 1 : idx + 1)) {
        const Price px = level_price(b, idx);
        if (o.ord == OrdType::Limit && (o.side == Side::Buy ? o.price < px : o.price > px)) break;
        const Level& lv = l.levels[static_cast<std::size_t>(idx)];
        for (std::uint32_t r = lv.head; r != kNil; r = pool_[r].next)
            if (self_conflict(o.owner, o.stp, pool_[r].owner)) return false;
        if (lv.tot >= need) return true;
        need -= lv.tot;
    }
    return false;
}

void Engine::refresh(Book& b, std::uint32_t r, Output& out) {
#if TILLERBOOK_BUG == 2
    Node& ro = pool_[r];
    ro.visible = std::min(ro.display, ro.leaves);
    b.side[static_cast<int>(ro.side)].levels[static_cast<std::size_t>(ro.price - b.cfg.minPrice)].vis += ro.visible;
    out.feed.push_back(FeedMsg{FeedType::Add, ro.side, b.cfg.id, ro.id, ro.price, ro.visible, 0});
#else
    unlink(b, r);
    rest(b, r, out, true);
#endif
}

void Engine::fill_resting(Book& b, std::uint32_t r, std::uint32_t q, OrderId other, Price px, Output& out) {
    Node& ro = pool_[r];
    Level& lv = b.side[static_cast<int>(ro.side)].levels[static_cast<std::size_t>(ro.price - b.cfg.minPrice)];
    ro.leaves -= q;
    ro.visible -= q;
    lv.vis -= q;
    lv.tot -= q;
    emit(out, Ev::Fill, Reason::None, ro, px, q, ro.leaves, other);
    out.feed.push_back(FeedMsg{FeedType::Execute, ro.side, b.cfg.id, ro.id, px, q, 0});
    if (ro.visible == 0) {
        if (ro.leaves > 0) {
            refresh(b, r, out);
        } else {
            unlink(b, r);
            free_node(r);
        }
    }
}

// Matches an incoming order (already indexed, not on the book) against the opposite side.
void Engine::aggress(Book& b, std::uint32_t n, Output& out) {
    Node& o = pool_[n];
#if TILLERBOOK_BUG != 3
    if (o.tif == Tif::FOK && !fok_ok(b, o)) {
        emit(out, Ev::Cancelled, Reason::FokUnfilled, o, o.price, o.leaves, 0);
        free_node(n);
        return;
    }
#endif
    Ladder& l = b.side[o.side == Side::Buy ? 1 : 0];
    while (o.leaves > 0 && l.best >= 0) {
        const Price bp = level_price(b, l.best);
        if (o.ord == OrdType::Limit && (o.side == Side::Buy ? o.price < bp : o.price > bp)) break;
        Level& lv = l.levels[static_cast<std::size_t>(l.best)];
        const std::uint32_t r = lv.head;
        Node& ro = pool_[r];
#if TILLERBOOK_BUG == 5
        if (ro.leaves == 0) { // lazy cleanup of the empty order the bug left behind
            unlink(b, r);
            free_node(r);
            continue;
        }
#endif
        if (self_conflict(o.owner, o.stp, ro.owner)) {
            switch (o.stp) {
            case Stp::CancelNewest:
                emit(out, Ev::Cancelled, Reason::SelfTrade, o, o.price, o.leaves, 0);
                free_node(n);
                return;
            case Stp::CancelOldest:
                cancel_resting(b, r, Reason::SelfTrade, out);
                continue;
            case Stp::CancelBoth:
                cancel_resting(b, r, Reason::SelfTrade, out);
                emit(out, Ev::Cancelled, Reason::SelfTrade, o, o.price, o.leaves, 0);
                free_node(n);
                return;
            case Stp::Decrement:
            default: {
                const std::uint32_t d = std::min(o.leaves, ro.leaves);
                if (ro.leaves == d) {
#if TILLERBOOK_BUG == 5
                    // the order is reported cancelled but stays in the queue with zero quantity
                    emit(out, Ev::Cancelled, Reason::SelfTrade, ro, ro.price, d, 0);
                    out.feed.push_back(FeedMsg{FeedType::Delete, ro.side, b.cfg.id, ro.id, ro.price, ro.visible, 0});
                    lv.tot -= d;
                    lv.vis -= ro.visible;
                    ro.leaves = 0;
                    ro.visible = 0;
#else
                    cancel_resting(b, r, Reason::SelfTrade, out);
#endif
                } else {
                    ro.leaves -= d;
                    lv.tot -= d;
                    const std::uint32_t nv = std::min(ro.visible, ro.leaves);
                    if (nv < ro.visible) {
                        lv.vis -= ro.visible - nv;
                        out.feed.push_back(FeedMsg{FeedType::Cancel, ro.side, b.cfg.id, ro.id, ro.price, ro.visible - nv, 0});
                        ro.visible = nv;
                    }
                    emit(out, Ev::Reduced, Reason::SelfTrade, ro, ro.price, d, ro.leaves);
                }
                o.leaves -= d;
                if (o.leaves == 0) {
                    emit(out, Ev::Cancelled, Reason::SelfTrade, o, o.price, d, 0);
                    free_node(n);
                    return;
                }
                emit(out, Ev::Reduced, Reason::SelfTrade, o, o.price, d, o.leaves);
                continue;
            }
            }
        }
        const std::uint32_t q = std::min(o.leaves, ro.visible);
        o.leaves -= q;
        note_trade(b, ro.price);
        b.stopsDirty = true;
        emit(out, Ev::Fill, Reason::None, o, bp, q, o.leaves, ro.id);
        fill_resting(b, r, q, o.id, bp, out);
    }
    if (o.leaves == 0) {
        free_node(n);
    } else if (o.ord == OrdType::Limit && o.tif == Tif::Day) {
        rest(b, n, out, true);
    } else {
        emit(out, Ev::Cancelled, Reason::IocRemainder, o, o.price, o.leaves, 0);
        free_node(n);
    }
}

void Engine::note_trade(Book& b, Price px) {
    if (b.last == 0) {
        b.tradeLo = b.tradeHi = px;
    } else {
        b.tradeLo = std::min(b.tradeLo, px);
        b.tradeHi = std::max(b.tradeHi, px);
    }
    b.last = px;
}

// A stop is elected when a trade since the last evaluation printed at or through its trigger
// (buy: price >= stop, sell: price <= stop). Elected stops fire one at a time, earliest
// first; trades they make widen the range and may elect more. The range then collapses to
// the last price, so a stop entered later is checked against the last trade only.
bool Engine::any_stop_elected(const Book& b) const {
    const StopIndex& buy = b.stopIdx[0];
    const StopIndex& sell = b.stopIdx[1];
    return (buy.best >= 0 && b.tradeHi >= level_price(b, buy.best)) ||
           (sell.best >= 0 && b.tradeLo <= level_price(b, sell.best));
}

void Engine::run_stops(Book& b, Output& out) {
    if (b.phase == Phase::Continuous && b.stopsDirty) {
        b.stopsDirty = false;
        // The index answers "none can fire" in O(1); only an actual trigger walks the list.
        while (b.stopCount > 0 && b.last != 0 && any_stop_elected(b)) {
            std::uint32_t n = b.stopHead;
            for (; n != kNil; n = pool_[n].next) {
                const Node& s = pool_[n];
#if TILLERBOOK_BUG == 7
                if (s.side == Side::Buy ? b.last >= s.stop : b.last <= s.stop) break; // final price only
#else
                if (s.side == Side::Buy ? b.tradeHi >= s.stop : b.tradeLo <= s.stop) break;
#endif
            }
            if (n == kNil) break;
            stop_unlink(b, n);
            Node& s = pool_[n];
            emit(out, Ev::Triggered, Reason::None, s, s.price, s.leaves, s.leaves);
            s.ord = s.ord == OrdType::Stop ? OrdType::Market : OrdType::Limit;
            s.prev = s.next = kNil;
            aggress(b, n, out);
        }
    }
    b.tradeLo = b.tradeHi = b.last;
}

// Every tick between the best ask and the best bid is a candidate. Pick the highest
// executable volume, then the smallest |imbalance|, then the price nearest the reference,
// then the lower price.
AuctionResult Engine::equilibrium(const Book& b) const {
    const Ladder& bids = b.side[0];
    const Ladder& asks = b.side[1];
    if (bids.best < 0 || asks.best < 0 || bids.best < asks.best) return {};
    const std::int64_t lo = asks.best, hi = bids.best;
    std::uint64_t demand = 0;
    for (std::int64_t i = lo; i <= hi; ++i) demand += bids.levels[static_cast<std::size_t>(i)].tot;
    std::uint64_t supply = 0;
    const Price ref = b.last ? b.last : b.cfg.refPrice;
    AuctionResult best{};
    std::uint64_t bestAbs = 0, bestDist = 0;
    bool have = false;
    for (std::int64_t i = lo; i <= hi; ++i) {
        supply += asks.levels[static_cast<std::size_t>(i)].tot;
        if (i > lo) demand -= bids.levels[static_cast<std::size_t>(i - 1)].tot;
        const std::uint64_t vol = std::min(demand, supply);
        const std::uint64_t absImb = demand > supply ? demand - supply : supply - demand;
        const Price px = level_price(b, i);
        const std::uint64_t dist = static_cast<std::uint64_t>(px > ref ? px - ref : ref - px);
        bool better;
        if (!have || vol != static_cast<std::uint64_t>(best.volume)) {
            better = !have || vol > static_cast<std::uint64_t>(best.volume);
#if TILLERBOOK_BUG == 6
        } else {
            (void)bestAbs;
            better = dist < bestDist;
        }
#else
        } else if (absImb != bestAbs) {
            better = absImb < bestAbs;
        } else {
            better = dist < bestDist;
        }
#endif
        if (better) {
            have = true;
            best = AuctionResult{px, static_cast<Qty>(vol), static_cast<Qty>(demand) - static_cast<Qty>(supply)};
            bestAbs = absImb;
            bestDist = dist;
        }
    }
    return best;
}

void Engine::uncross(Book& b, Output& out) {
    const AuctionResult r = equilibrium(b);
    if (r.volume <= 0) return;
    out.events.push_back(Event{Ev::Uncross, Reason::None, Side::Buy, b.cfg.id, 0, 0, r.price, r.volume, 0});
    out.feed.push_back(FeedMsg{FeedType::Cross, Side::Buy, b.cfg.id, 0, r.price, r.volume, 0});
    Ladder& bids = b.side[0];
    Ladder& asks = b.side[1];
    while (bids.best >= 0 && asks.best >= 0 && bids.best >= asks.best) {
        const std::uint32_t bi = bids.levels[static_cast<std::size_t>(bids.best)].head;
        const std::uint32_t ai = asks.levels[static_cast<std::size_t>(asks.best)].head;
        const std::uint32_t q = std::min(pool_[bi].visible, pool_[ai].visible);
        const OrderId bid = pool_[bi].id, ask = pool_[ai].id;
        fill_resting(b, bi, q, ask, r.price, out);
        fill_resting(b, ai, q, bid, r.price, out);
    }
    b.last = b.tradeLo = b.tradeHi = r.price; // one auction print
    b.stopsDirty = true;
}

AuctionResult Engine::indicative(std::uint16_t instr) const {
    const Book* b = book_for(instr);
    return b ? equilibrium(*b) : AuctionResult{};
}

} // namespace tb
