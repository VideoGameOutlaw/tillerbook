// Reference matcher. Every query is a fresh linear scan; nothing is cached.
#include "tillerbook/reference.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace tb {

namespace {
bool conflict(const OrderView& a, const OrderView& r) {
    return a.owner != 0 && a.owner == r.owner && a.stp != Stp::None;
}
bool better(const OrderView& a, const OrderView& b, Side s) {
    if (a.price != b.price) return s == Side::Buy ? a.price > b.price : a.price < b.price;
    return a.stamp < b.stamp;
}
} // namespace

Reference::Reference(std::vector<InstrumentConfig> instruments) {
    for (auto& c : instruments) {
        RBook b;
        b.cfg = std::move(c);
        books_.push_back(std::move(b));
    }
}

Reference::RBook* Reference::book(std::uint16_t instr) {
    for (auto& b : books_)
        if (b.cfg.id == instr) return &b;
    return nullptr;
}
const Reference::RBook* Reference::book(std::uint16_t instr) const {
    for (const auto& b : books_)
        if (b.cfg.id == instr) return &b;
    return nullptr;
}

bool Reference::id_live(OrderId id) const {
    for (const auto& b : books_)
        for (const auto* v : {&b.bids, &b.asks, &b.stops})
            for (const auto& o : *v)
                if (o.id == id) return true;
    return false;
}

int Reference::best(const std::vector<OrderView>& v, Side s) {
    int bi = -1;
    for (int i = 0; i < static_cast<int>(v.size()); ++i)
        if (bi < 0 || better(v[static_cast<std::size_t>(i)], v[static_cast<std::size_t>(bi)], s)) bi = i;
    return bi;
}

Event Reference::ev(Ev k, Reason r, const RBook& b, const OrderView& o, Price px, Qty q, Qty leaves, OrderId other) {
    return Event{k, r, o.side, b.cfg.id, o.id, other, px, q, leaves};
}

BookView Reference::view(std::uint16_t instr) const {
    BookView v;
    const RBook* b = book(instr);
    if (!b) return v;
    v.phase = b->phase;
    v.last = b->last;
    v.bids = b->bids;
    v.asks = b->asks;
    v.stops = b->stops;
    std::sort(v.bids.begin(), v.bids.end(), [](const OrderView& x, const OrderView& y) { return better(x, y, Side::Buy); });
    std::sort(v.asks.begin(), v.asks.end(), [](const OrderView& x, const OrderView& y) { return better(x, y, Side::Sell); });
    std::sort(v.stops.begin(), v.stops.end(), [](const OrderView& x, const OrderView& y) { return x.stamp < y.stamp; });
    return v;
}

void Reference::process(const Msg& m, std::vector<Event>& out) {
    switch (m.type) {
    case MsgType::New: on_new(m, out); break;
    case MsgType::Cancel: on_cancel(m, out); break;
    case MsgType::Replace: on_replace(m, out); break;
    case MsgType::SetPhase: on_phase(m, out); break;
    }
}

void Reference::on_new(const Msg& m, std::vector<Event>& out) {
    auto reject = [&](Reason r) { out.push_back(Event{Ev::Rejected, r, m.side, m.instr, m.id, 0, m.price, m.qty, 0}); };
    RBook* bp = book(m.instr);
    if (!bp) return reject(Reason::UnknownInstrument);
    RBook& b = *bp;
    if (m.id == 0 || id_live(m.id)) return reject(Reason::DuplicateId);
    if (b.phase == Phase::Halted || b.phase == Phase::Closed) return reject(Reason::MarketClosed);
    if (m.qty <= 0 || m.qty > kMaxQty || m.display < 0) return reject(Reason::BadQty);
    const bool hasLimit = m.ord == OrdType::Limit || m.ord == OrdType::StopLimit;
    const bool hasStop = m.ord == OrdType::Stop || m.ord == OrdType::StopLimit;
    auto inRange = [&](Price p) { return p >= b.cfg.minPrice && p <= b.cfg.maxPrice; };
    if (hasLimit && !inRange(m.price)) return reject(Reason::BadPrice);
    if (hasStop && !inRange(m.stop)) return reject(Reason::BadPrice);
    Tif tif = m.tif;
    if ((m.ord == OrdType::Market || m.ord == OrdType::Stop) && tif == Tif::Day) tif = Tif::IOC;
    const bool post = (m.flags & kPostOnly) != 0;
    if (m.flags & ~kPostOnly) return reject(Reason::BadFlags);
    if (post && (m.ord != OrdType::Limit || tif != Tif::Day)) return reject(Reason::BadFlags);
    if (m.display > 0 && (m.ord != OrdType::Limit || tif != Tif::Day || m.display >= m.qty))
        return reject(Reason::BadFlags);
    if (b.phase == Phase::Auction && (m.ord == OrdType::Market || (m.ord == OrdType::Limit && tif != Tif::Day)))
        return reject(Reason::AuctionPhase);
    if (b.phase == Phase::Continuous && post) {
        const auto& opp = m.side == Side::Buy ? b.asks : b.bids;
        for (const auto& r : opp)
            if (m.side == Side::Buy ? m.price >= r.price : m.price <= r.price) return reject(Reason::WouldCross);
    }
    OrderView o{m.id, m.side, m.ord, tif, m.flags, m.stp, m.owner, hasLimit ? m.price : 0, hasStop ? m.stop : 0,
                m.qty, 0, m.display, 0};
    out.push_back(ev(Ev::Accepted, Reason::None, b, o, o.price, m.qty, m.qty));
    if (hasStop) {
        o.stamp = ++stamp_;
        b.stops.push_back(o);
    } else if (b.phase == Phase::Auction) {
        rest(b, o);
    } else {
        aggress(b, o, out);
    }
    run_stops(b, out);
}

void Reference::rest(RBook& b, OrderView o) {
    o.visible = o.display ? std::min(o.display, o.leaves) : o.leaves;
    o.stamp = ++stamp_;
    (o.side == Side::Buy ? b.bids : b.asks).push_back(o);
}

bool Reference::fok_ok(const RBook& b, const OrderView& o) const {
    const auto& opp = o.side == Side::Buy ? b.asks : b.bids;
    std::vector<Price> prices;
    for (const auto& r : opp)
        if (o.ord != OrdType::Limit || (o.side == Side::Buy ? o.price >= r.price : o.price <= r.price))
            prices.push_back(r.price);
    std::sort(prices.begin(), prices.end());
    prices.erase(std::unique(prices.begin(), prices.end()), prices.end());
    if (o.side == Side::Sell) std::reverse(prices.begin(), prices.end());
    Qty need = o.leaves;
    for (Price p : prices) {
        Qty total = 0;
        for (const auto& r : opp) {
            if (r.price != p) continue;
            if (conflict(o, r)) return false;
            total += r.leaves;
        }
        if (total >= need) return true;
        need -= total;
    }
    return false;
}

void Reference::fill_resting(RBook& b, std::vector<OrderView>& side, int i, Qty q, OrderId other, Price px,
                             std::vector<Event>& out) {
    OrderView& r = side[static_cast<std::size_t>(i)];
    r.leaves -= q;
    r.visible -= q;
    out.push_back(ev(Ev::Fill, Reason::None, b, r, px, q, r.leaves, other));
    if (r.visible == 0) {
        if (r.leaves > 0) {
            r.visible = std::min(r.display, r.leaves); // iceberg refresh loses time priority
            r.stamp = ++stamp_;
        } else {
            side.erase(side.begin() + i);
        }
    }
}

void Reference::aggress(RBook& b, OrderView o, std::vector<Event>& out) {
    if (o.tif == Tif::FOK && !fok_ok(b, o)) {
        out.push_back(ev(Ev::Cancelled, Reason::FokUnfilled, b, o, o.price, o.leaves, 0));
        return;
    }
    const Side oppSide = o.side == Side::Buy ? Side::Sell : Side::Buy;
    auto& opp = o.side == Side::Buy ? b.asks : b.bids;
    while (o.leaves > 0) {
        const int i = best(opp, oppSide);
        if (i < 0) break;
        OrderView& r = opp[static_cast<std::size_t>(i)];
        if (o.ord == OrdType::Limit && !(o.side == Side::Buy ? o.price >= r.price : o.price <= r.price)) break;
        if (conflict(o, r)) {
            if (o.stp == Stp::CancelNewest) {
                out.push_back(ev(Ev::Cancelled, Reason::SelfTrade, b, o, o.price, o.leaves, 0));
                return;
            }
            if (o.stp == Stp::CancelOldest || o.stp == Stp::CancelBoth) {
                out.push_back(ev(Ev::Cancelled, Reason::SelfTrade, b, r, r.price, r.leaves, 0));
                opp.erase(opp.begin() + i);
                if (o.stp == Stp::CancelBoth) {
                    out.push_back(ev(Ev::Cancelled, Reason::SelfTrade, b, o, o.price, o.leaves, 0));
                    return;
                }
                continue;
            }
            // decrement both by the smaller open quantity
            const Qty d = std::min(o.leaves, r.leaves);
            if (r.leaves == d) {
                out.push_back(ev(Ev::Cancelled, Reason::SelfTrade, b, r, r.price, d, 0));
                opp.erase(opp.begin() + i);
            } else {
                r.leaves -= d;
                r.visible = std::min(r.visible, r.leaves);
                out.push_back(ev(Ev::Reduced, Reason::SelfTrade, b, r, r.price, d, r.leaves));
            }
            o.leaves -= d;
            if (o.leaves == 0) {
                out.push_back(ev(Ev::Cancelled, Reason::SelfTrade, b, o, o.price, d, 0));
                return;
            }
            out.push_back(ev(Ev::Reduced, Reason::SelfTrade, b, o, o.price, d, o.leaves));
            continue;
        }
        const Qty q = std::min(o.leaves, r.visible);
        const Price px = r.price;
        const OrderId rid = r.id;
        o.leaves -= q;
        b.last = px;
        b.prints.push_back(px);
        out.push_back(ev(Ev::Fill, Reason::None, b, o, px, q, o.leaves, rid));
        fill_resting(b, opp, i, q, o.id, px, out);
    }
    if (o.leaves == 0) return;
    if (o.ord == OrdType::Limit && o.tif == Tif::Day) rest(b, o);
    else out.push_back(ev(Ev::Cancelled, Reason::IocRemainder, b, o, o.price, o.leaves, 0));
}

// A stop fires when any trade printed since the last evaluation reached its trigger, or,
// with no such trade, when the last trade price does. Earliest entry first.
void Reference::run_stops(RBook& b, std::vector<Event>& out) {
    if (b.last != 0 && b.prints.empty()) b.prints.push_back(b.last);
    while (b.phase == Phase::Continuous && b.last != 0) {
        int pick = -1;
        for (int i = 0; i < static_cast<int>(b.stops.size()); ++i) {
            const OrderView& s = b.stops[static_cast<std::size_t>(i)];
            bool hit = false;
            for (Price p : b.prints) hit = hit || (s.side == Side::Buy ? p >= s.stop : p <= s.stop);
            if (hit && (pick < 0 || s.stamp < b.stops[static_cast<std::size_t>(pick)].stamp)) pick = i;
        }
        if (pick < 0) break;
        OrderView s = b.stops[static_cast<std::size_t>(pick)];
        b.stops.erase(b.stops.begin() + pick);
        out.push_back(ev(Ev::Triggered, Reason::None, b, s, s.price, s.leaves, s.leaves));
        s.ord = s.ord == OrdType::Stop ? OrdType::Market : OrdType::Limit;
        aggress(b, s, out);
    }
    b.prints.clear();
}

void Reference::on_cancel(const Msg& m, std::vector<Event>& out) {
    RBook* b = book(m.instr);
    if (b) {
        for (auto* v : {&b->bids, &b->asks, &b->stops}) {
            for (std::size_t i = 0; i < v->size(); ++i) {
                if ((*v)[i].id != m.id) continue;
                const OrderView o = (*v)[i];
                out.push_back(ev(Ev::Cancelled, Reason::User, *b, o, o.price, o.leaves, 0));
                v->erase(v->begin() + static_cast<std::ptrdiff_t>(i));
                return;
            }
        }
    }
    out.push_back(Event{Ev::CancelRejected, Reason::UnknownOrder, m.side, m.instr, m.id, 0, 0, 0, 0});
}

void Reference::on_replace(const Msg& m, std::vector<Event>& out) {
    auto reject = [&](Reason r, Side s) { out.push_back(Event{Ev::ReplaceRejected, r, s, m.instr, m.id, 0, m.price, m.qty, 0}); };
    RBook* bp = book(m.instr);
    if (!bp) return reject(Reason::UnknownOrder, m.side);
    RBook& b = *bp;
    std::vector<OrderView>* where = nullptr;
    std::size_t at = 0;
    for (auto* v : {&b.bids, &b.asks, &b.stops})
        for (std::size_t i = 0; i < v->size(); ++i)
            if ((*v)[i].id == m.id) {
                where = v;
                at = i;
            }
    if (!where) return reject(Reason::UnknownOrder, m.side);
    OrderView& o = (*where)[at];
    if (b.phase == Phase::Halted || b.phase == Phase::Closed) return reject(Reason::MarketClosed, o.side);
    if (where == &b.stops) return reject(Reason::NotReplaceable, o.side);
    if (m.qty <= 0 || m.qty > kMaxQty) return reject(Reason::BadQty, o.side);
    if (m.price < b.cfg.minPrice || m.price > b.cfg.maxPrice) return reject(Reason::BadPrice, o.side);
    const bool samePrice = m.price == o.price;
    if (b.phase == Phase::Continuous && (o.flags & kPostOnly) && !samePrice) {
        const auto& opp = o.side == Side::Buy ? b.asks : b.bids;
        for (const auto& r : opp)
            if (o.side == Side::Buy ? m.price >= r.price : m.price <= r.price) return reject(Reason::WouldCross, o.side);
    }
    if (samePrice && m.qty <= o.leaves) { // size decrease keeps time priority
        o.leaves = m.qty;
        o.visible = std::min(o.visible, m.qty);
        out.push_back(ev(Ev::Replaced, Reason::None, b, o, o.price, m.qty, m.qty));
        return;
    }
    OrderView moved = o;
    where->erase(where->begin() + static_cast<std::ptrdiff_t>(at));
    moved.price = m.price;
    moved.leaves = m.qty;
    moved.visible = 0;
    out.push_back(ev(Ev::Replaced, Reason::None, b, moved, moved.price, m.qty, m.qty));
    if (b.phase == Phase::Auction) {
        rest(b, moved);
        return;
    }
    aggress(b, moved, out);
    run_stops(b, out);
}

AuctionResult Reference::equilibrium(const RBook& b) {
    if (b.bids.empty() || b.asks.empty()) return {};
    Price lo = b.bids[0].price, hi = lo;
    for (const auto* v : {&b.bids, &b.asks})
        for (const auto& o : *v) {
            lo = std::min(lo, o.price);
            hi = std::max(hi, o.price);
        }
    const Price ref = b.last ? b.last : b.cfg.refPrice;
    AuctionResult best{};
    Qty bestAbs = 0;
    Price bestDist = 0;
    for (Price p = lo; p <= hi; ++p) {
        Qty demand = 0, supply = 0;
        for (const auto& o : b.bids)
            if (o.price >= p) demand += o.leaves;
        for (const auto& o : b.asks)
            if (o.price <= p) supply += o.leaves;
        const Qty vol = std::min(demand, supply);
        const Qty absImb = demand > supply ? demand - supply : supply - demand;
        const Price dist = p > ref ? p - ref : ref - p;
        const bool take = vol > best.volume || (vol == best.volume && vol > 0 &&
                                                (absImb < bestAbs || (absImb == bestAbs && dist < bestDist)));
        if (take) {
            best = AuctionResult{p, vol, demand - supply};
            bestAbs = absImb;
            bestDist = dist;
        }
    }
    return best.volume > 0 ? best : AuctionResult{};
}

AuctionResult Reference::equilibrium(std::uint16_t instr) const {
    const RBook* b = book(instr);
    return b ? equilibrium(*b) : AuctionResult{};
}

void Reference::uncross(RBook& b, std::vector<Event>& out) {
    const AuctionResult r = equilibrium(b);
    if (r.volume <= 0) return;
    out.push_back(Event{Ev::Uncross, Reason::None, Side::Buy, b.cfg.id, 0, 0, r.price, r.volume, 0});
    while (true) {
        const int bi = best(b.bids, Side::Buy);
        const int ai = best(b.asks, Side::Sell);
        if (bi < 0 || ai < 0) break;
        if (b.bids[static_cast<std::size_t>(bi)].price < b.asks[static_cast<std::size_t>(ai)].price) break;
        const Qty q = std::min(b.bids[static_cast<std::size_t>(bi)].visible, b.asks[static_cast<std::size_t>(ai)].visible);
        const OrderId bid = b.bids[static_cast<std::size_t>(bi)].id, ask = b.asks[static_cast<std::size_t>(ai)].id;
        fill_resting(b, b.bids, bi, q, ask, r.price, out);
        fill_resting(b, b.asks, ai, q, bid, r.price, out);
    }
    b.last = r.price;
    b.prints.assign(1, r.price);
}

void Reference::on_phase(const Msg& m, std::vector<Event>& out) {
    RBook* bp = book(m.instr);
    if (!bp) {
        out.push_back(Event{Ev::Rejected, Reason::UnknownInstrument, Side::Buy, m.instr, 0, 0, 0, 0, 0});
        return;
    }
    if (m.phase == bp->phase || static_cast<std::uint8_t>(m.phase) > 3) {
        out.push_back(Event{Ev::Rejected, Reason::BadPhase, Side::Buy, m.instr, 0, 0, 0, 0, 0});
        return;
    }
    if (bp->phase == Phase::Auction) uncross(*bp, out);
    bp->phase = m.phase;
    out.push_back(Event{Ev::PhaseChanged, Reason::None, Side::Buy, m.instr, 0, 0, 0, static_cast<Qty>(m.phase), 0});
    run_stops(*bp, out);
}

} // namespace tb
