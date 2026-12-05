// Engine: storage (pool, id index, ladders) and the message handlers for new, cancel,
// replace and phase changes. Matching lives in engine_match.cpp.
#include "tillerbook/engine.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

#include "bugs.hpp"

namespace tb {

namespace {
std::uint64_t mix(OrderId id) {
    std::uint64_t x = id;
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return x;
}
} // namespace

Engine::Engine(std::vector<InstrumentConfig> instruments, std::size_t maxOrders) : configs_(std::move(instruments)) {
    std::uint16_t maxId = 0;
    for (const auto& c : configs_) {
        if (c.minPrice < 1 || c.maxPrice < c.minPrice || c.maxPrice > 0x7fffffff || c.maxPrice - c.minPrice > (1 << 24))
            throw std::invalid_argument("instrument " + std::to_string(c.id) + " has an unusable price range");
        maxId = std::max(maxId, c.id);
    }
    if (maxOrders >= kNil) throw std::invalid_argument("maxOrders too large");
    bookIndex_.assign(static_cast<std::size_t>(maxId) + 1, -1);
    books_.reserve(configs_.size());
    for (const auto& c : configs_) {
        if (bookIndex_[c.id] != -1) throw std::invalid_argument("duplicate instrument id " + std::to_string(c.id));
        Book b;
        b.cfg = c;
        std::size_t n = static_cast<std::size_t>(c.maxPrice - c.minPrice + 1);
        for (auto& l : b.side) {
            l.levels.assign(n, Level{});
            l.bits.assign((n + 63) / 64, 0);
        }
        for (auto& si : b.stopIdx) {
            si.count.assign(n, 0);
            si.bits.assign((n + 63) / 64, 0);
        }
        bookIndex_[c.id] = static_cast<std::int32_t>(books_.size());
        books_.push_back(std::move(b));
    }
    pool_.resize(maxOrders);
    for (std::size_t i = 0; i < maxOrders; ++i)
        pool_[i].next = (i + 1 < maxOrders) ? static_cast<std::uint32_t>(i + 1) : kNil;
    freeHead_ = maxOrders ? 0 : kNil;
    std::size_t cap = 16;
    while (cap < maxOrders * 2) cap <<= 1;
    keys_.assign(cap, 0);
    vals_.assign(cap, kNil);
    mask_ = cap - 1;
}

// ---- id index ---------------------------------------------------------------------------

std::uint32_t Engine::find(OrderId id) const {
    if (id == 0) return kNil;
    for (std::uint64_t i = mix(id) & mask_;; i = (i + 1) & mask_) {
        if (keys_[i] == id) return vals_[i];
        if (keys_[i] == 0) return kNil;
    }
}

void Engine::index_insert(OrderId id, std::uint32_t n) {
    std::uint64_t i = mix(id) & mask_;
    while (keys_[i] != 0) i = (i + 1) & mask_;
    keys_[i] = id;
    vals_[i] = n;
}

void Engine::index_erase(OrderId id) {
    std::uint64_t i = mix(id) & mask_;
    while (keys_[i] != id) {
        if (keys_[i] == 0) return;
        i = (i + 1) & mask_;
    }
    // backward-shift: pull later entries of the same probe run into the hole
    std::uint64_t hole = i;
    for (std::uint64_t j = (i + 1) & mask_; keys_[j] != 0; j = (j + 1) & mask_) {
        std::uint64_t home = mix(keys_[j]) & mask_;
        bool movable = (hole <= j) ? (home <= hole || home > j) : (home <= hole && home > j);
        if (movable) {
            keys_[hole] = keys_[j];
            vals_[hole] = vals_[j];
            hole = j;
        }
    }
    keys_[hole] = 0;
    vals_[hole] = kNil;
}

std::uint32_t Engine::alloc_node() {
    std::uint32_t n = freeHead_;
    if (n != kNil) {
        freeHead_ = pool_[n].next;
        ++live_;
    }
    return n;
}

void Engine::free_node(std::uint32_t n) {
    index_erase(pool_[n].id);
    pool_[n].id = 0;
    pool_[n].next = freeHead_;
    freeHead_ = n;
    --live_;
}

Engine::Book* Engine::book_for(std::uint16_t instr) {
    if (instr >= bookIndex_.size() || bookIndex_[instr] < 0) return nullptr;
    return &books_[static_cast<std::size_t>(bookIndex_[instr])];
}
const Engine::Book* Engine::book_for(std::uint16_t instr) const {
    if (instr >= bookIndex_.size() || bookIndex_[instr] < 0) return nullptr;
    return &books_[static_cast<std::size_t>(bookIndex_[instr])];
}

void Engine::emit(Output& out, Ev k, Reason r, const Node& n, Price px, Qty q, Qty leaves, OrderId other) const {
    out.events.push_back(Event{k, r, n.side, books_[n.book].cfg.id, n.id, other, px, q, leaves});
}

// ---- ladder ---------------------------------------------------------------------------

// Nearest set bit at or beyond `from`, searching downward or upward; -1 if none.
std::int64_t Engine::scan_bits(const std::vector<std::uint64_t>& bits, std::int64_t n, bool down, std::int64_t from) {
    if (down) {
        if (from < 0) return -1;
        std::int64_t w = from >> 6;
        std::uint64_t word = bits[static_cast<std::size_t>(w)] & (~0ULL >> (63 - (from & 63)));
        while (true) {
            if (word) return (w << 6) + 63 - std::countl_zero(word);
            if (--w < 0) return -1;
            word = bits[static_cast<std::size_t>(w)];
        }
    }
    if (from >= n) return -1;
    std::int64_t w = from >> 6;
    std::uint64_t word = bits[static_cast<std::size_t>(w)] & (~0ULL << (from & 63));
    const std::int64_t words = static_cast<std::int64_t>(bits.size());
    while (true) {
        if (word) return (w << 6) + std::countr_zero(word);
        if (++w >= words) return -1;
        word = bits[static_cast<std::size_t>(w)];
    }
}

std::int64_t Engine::next_level(const Ladder& l, Side s, std::int64_t from) const {
    // Bids: best is the highest index, search downward. Asks: search upward.
    return scan_bits(l.bits, static_cast<std::int64_t>(l.levels.size()), s == Side::Buy, from);
}

void Engine::link_tail(Book& b, std::uint32_t n) {
    Node& o = pool_[n];
    Ladder& l = b.side[static_cast<int>(o.side)];
    std::int64_t idx = o.price - b.cfg.minPrice;
    Level& lv = l.levels[static_cast<std::size_t>(idx)];
    o.prev = lv.tail;
    o.next = kNil;
    if (lv.tail != kNil) pool_[lv.tail].next = n;
    else lv.head = n;
    lv.tail = n;
    lv.vis += o.visible;
    lv.tot += o.leaves;
    if (lv.count++ == 0) {
        l.bits[static_cast<std::size_t>(idx >> 6)] |= 1ULL << (idx & 63);
        if (l.best < 0 || (o.side == Side::Buy ? idx > l.best : idx < l.best)) l.best = idx;
    }
}

void Engine::unlink(Book& b, std::uint32_t n) {
    Node& o = pool_[n];
    Ladder& l = b.side[static_cast<int>(o.side)];
    std::int64_t idx = o.price - b.cfg.minPrice;
    Level& lv = l.levels[static_cast<std::size_t>(idx)];
    if (o.prev != kNil) pool_[o.prev].next = o.next;
    else lv.head = o.next;
    if (o.next != kNil) pool_[o.next].prev = o.prev;
    else lv.tail = o.prev;
    lv.vis -= o.visible;
    lv.tot -= o.leaves;
    if (--lv.count == 0) {
        l.bits[static_cast<std::size_t>(idx >> 6)] &= ~(1ULL << (idx & 63));
        if (l.best == idx) l.best = next_level(l, o.side, o.side == Side::Buy ? idx - 1 : idx + 1);
    }
}

bool Engine::crosses_opposite(const Book& b, Side s, Price px) const {
    const Ladder& opp = b.side[s == Side::Buy ? 1 : 0];
    if (opp.best < 0) return false;
    Price best = level_price(b, opp.best);
    return s == Side::Buy ? px >= best : px <= best;
}

// Puts an order with open quantity on the book at the tail of its level.
void Engine::rest(Book& b, std::uint32_t n, Output& out, bool announce) {
    Node& o = pool_[n];
    o.visible = o.display ? std::min(o.display, o.leaves) : o.leaves;
    o.stamp = ++stamp_;
    link_tail(b, n);
    if (announce) out.feed.push_back(FeedMsg{FeedType::Add, o.side, b.cfg.id, o.id, o.price, o.visible, 0});
}

void Engine::cancel_resting(Book& b, std::uint32_t n, Reason why, Output& out) {
    Node& o = pool_[n];
    emit(out, Ev::Cancelled, why, o, o.price, o.leaves, 0);
    out.feed.push_back(FeedMsg{FeedType::Delete, o.side, b.cfg.id, o.id, o.price, o.visible, 0});
    unlink(b, n);
    free_node(n);
}

void Engine::stop_link(Book& b, std::uint32_t n) {
    Node& o = pool_[n];
    o.parked = 1;
    o.next = kNil;
    o.prev = b.stopTail;
    if (b.stopTail != kNil) pool_[b.stopTail].next = n;
    else b.stopHead = n;
    b.stopTail = n;
    ++b.stopCount;
    StopIndex& si = b.stopIdx[static_cast<int>(o.side)];
    const std::int64_t idx = o.stop - b.cfg.minPrice;
    if (si.count[static_cast<std::size_t>(idx)]++ == 0) {
        si.bits[static_cast<std::size_t>(idx >> 6)] |= 1ULL << (idx & 63);
        if (si.best < 0 || (o.side == Side::Buy ? idx < si.best : idx > si.best)) si.best = idx;
    }
}

void Engine::stop_unlink(Book& b, std::uint32_t n) {
    Node& o = pool_[n];
    if (o.prev != kNil) pool_[o.prev].next = o.next;
    else b.stopHead = o.next;
    if (o.next != kNil) pool_[o.next].prev = o.prev;
    else b.stopTail = o.prev;
    o.parked = 0;
    --b.stopCount;
    StopIndex& si = b.stopIdx[static_cast<int>(o.side)];
    const std::int64_t idx = o.stop - b.cfg.minPrice;
    if (--si.count[static_cast<std::size_t>(idx)] == 0) {
        si.bits[static_cast<std::size_t>(idx >> 6)] &= ~(1ULL << (idx & 63));
        // buy stops: best is the lowest trigger, search upward; sell stops: the highest, downward
        if (si.best == idx)
            si.best = o.side == Side::Buy
                          ? scan_bits(si.bits, static_cast<std::int64_t>(si.count.size()), false, idx + 1)
                          : scan_bits(si.bits, static_cast<std::int64_t>(si.count.size()), true, idx - 1);
    }
}

// ---- handlers -------------------------------------------------------------------------

void Engine::process(const Msg& m, Output& out) {
    const std::size_t feedMark = out.feed.size();
    switch (m.type) {
    case MsgType::New: on_new(m, out); break;
    case MsgType::Cancel: on_cancel(m, out); break;
    case MsgType::Replace: on_replace(m, out); break;
    case MsgType::SetPhase: on_phase(m, out); break;
    }
    // Sequence numbers let a feed consumer detect gaps, duplicates and reordering.
    for (std::size_t i = feedMark; i < out.feed.size(); ++i) out.feed[i].seq = ++feedSeq_;
}

void Engine::on_new(const Msg& m, Output& out) {
    auto reject = [&](Reason r) {
        out.events.push_back(Event{Ev::Rejected, r, m.side, m.instr, m.id, 0, m.price, m.qty, 0});
    };
    Book* bp = book_for(m.instr);
    if (!bp) return reject(Reason::UnknownInstrument);
    Book& b = *bp;
    if (m.id == 0 || find(m.id) != kNil) return reject(Reason::DuplicateId);
    if (b.phase == Phase::Halted || b.phase == Phase::Closed) return reject(Reason::MarketClosed);
    if (m.qty <= 0 || m.qty > kMaxQty || m.display < 0) return reject(Reason::BadQty);
    const bool hasLimit = m.ord == OrdType::Limit || m.ord == OrdType::StopLimit;
    const bool hasStop = m.ord == OrdType::Stop || m.ord == OrdType::StopLimit;
    if (hasLimit && (m.price < b.cfg.minPrice || m.price > b.cfg.maxPrice)) return reject(Reason::BadPrice);
    if (hasStop && (m.stop < b.cfg.minPrice || m.stop > b.cfg.maxPrice)) return reject(Reason::BadPrice);
    Tif tif = m.tif;
    if ((m.ord == OrdType::Market || m.ord == OrdType::Stop) && tif == Tif::Day) tif = Tif::IOC;
    const bool post = (m.flags & kPostOnly) != 0;
    if (m.flags & ~kPostOnly) return reject(Reason::BadFlags);
    if (post && (m.ord != OrdType::Limit || tif != Tif::Day)) return reject(Reason::BadFlags);
    if (m.display > 0 && (m.ord != OrdType::Limit || tif != Tif::Day || m.display >= m.qty))
        return reject(Reason::BadFlags);
    if (b.phase == Phase::Auction && (m.ord == OrdType::Market || (m.ord == OrdType::Limit && tif != Tif::Day)))
        return reject(Reason::AuctionPhase);
#if TILLERBOOK_BUG != 4
    if (b.phase == Phase::Continuous && post && crosses_opposite(b, m.side, m.price)) return reject(Reason::WouldCross);
#endif
    std::uint32_t n = alloc_node();
    if (n == kNil) return reject(Reason::Capacity);
    Node& o = pool_[n];
    o.id = m.id;
    o.stamp = 0;
    o.leaves = static_cast<std::uint32_t>(m.qty);
    o.visible = 0;
    o.display = static_cast<std::uint32_t>(m.display);
    o.owner = m.owner;
    o.price = hasLimit ? static_cast<std::int32_t>(m.price) : 0;
    o.stop = hasStop ? static_cast<std::int32_t>(m.stop) : 0;
    o.prev = o.next = kNil;
    o.book = static_cast<std::uint16_t>(bookIndex_[m.instr]);
    o.side = m.side;
    o.ord = m.ord;
    o.tif = tif;
    o.stp = m.stp;
    o.flags = m.flags;
    o.parked = 0;
    index_insert(m.id, n);
    emit(out, Ev::Accepted, Reason::None, o, o.price, m.qty, m.qty);
    if (hasStop) {
        o.stamp = ++stamp_;
        stop_link(b, n);
        b.stopsDirty = true;
    } else if (b.phase == Phase::Auction) {
        rest(b, n, out, true);
    } else {
        aggress(b, n, out);
    }
    run_stops(b, out);
}

void Engine::on_cancel(const Msg& m, Output& out) {
    Book* bp = book_for(m.instr);
    std::uint32_t n = find(m.id);
    if (!bp || n == kNil || pool_[n].book != bookIndex_[m.instr]) {
        out.events.push_back(Event{Ev::CancelRejected, Reason::UnknownOrder, m.side, m.instr, m.id, 0, 0, 0, 0});
        return;
    }
    Node& o = pool_[n];
    if (o.parked) {
        emit(out, Ev::Cancelled, Reason::User, o, o.price, o.leaves, 0);
        stop_unlink(*bp, n);
        free_node(n);
        return;
    }
    cancel_resting(*bp, n, Reason::User, out);
}

void Engine::on_replace(const Msg& m, Output& out) {
    auto reject = [&](Reason r, Side s) {
        out.events.push_back(Event{Ev::ReplaceRejected, r, s, m.instr, m.id, 0, m.price, m.qty, 0});
    };
    Book* bp = book_for(m.instr);
    std::uint32_t n = find(m.id);
    if (!bp || n == kNil || pool_[n].book != bookIndex_[m.instr]) return reject(Reason::UnknownOrder, m.side);
    Book& b = *bp;
    Node& o = pool_[n];
    if (b.phase == Phase::Halted || b.phase == Phase::Closed) return reject(Reason::MarketClosed, o.side);
    if (o.parked) return reject(Reason::NotReplaceable, o.side);
    if (m.qty <= 0 || m.qty > kMaxQty) return reject(Reason::BadQty, o.side);
    if (m.price < b.cfg.minPrice || m.price > b.cfg.maxPrice) return reject(Reason::BadPrice, o.side);
    const Qty newQty = m.qty;
    const bool samePrice = m.price == o.price;
    if (b.phase == Phase::Continuous && (o.flags & kPostOnly) && !samePrice && crosses_opposite(b, o.side, m.price))
        return reject(Reason::WouldCross, o.side);
#if TILLERBOOK_BUG == 1
    const bool keep = samePrice;
#else
    const bool keep = samePrice && newQty <= o.leaves;
#endif
    if (keep) {
        Ladder& l = b.side[static_cast<int>(o.side)];
        Level& lv = l.levels[static_cast<std::size_t>(o.price - b.cfg.minPrice)];
        std::uint32_t nv = std::min<std::uint32_t>(o.visible, static_cast<std::uint32_t>(newQty));
#if TILLERBOOK_BUG == 1
        if (o.leaves < newQty && !o.display) nv = static_cast<std::uint32_t>(newQty);
#endif
        lv.tot = lv.tot - o.leaves + static_cast<std::uint64_t>(newQty);
        lv.vis = lv.vis - o.visible + nv;
        if (nv < o.visible) out.feed.push_back(FeedMsg{FeedType::Cancel, o.side, b.cfg.id, o.id, o.price, o.visible - nv, 0});
#if TILLERBOOK_BUG == 1
        else if (nv > o.visible) out.feed.push_back(FeedMsg{FeedType::Replace, o.side, b.cfg.id, o.id, o.price, nv, 0});
#endif
        o.leaves = static_cast<std::uint32_t>(newQty);
        o.visible = nv;
        emit(out, Ev::Replaced, Reason::None, o, o.price, newQty, newQty);
        return;
    }
    unlink(b, n);
    o.price = static_cast<std::int32_t>(m.price);
    o.leaves = static_cast<std::uint32_t>(newQty);
    o.visible = 0;
    emit(out, Ev::Replaced, Reason::None, o, o.price, newQty, newQty);
    if (b.phase == Phase::Auction) {
        rest(b, n, out, false);
        out.feed.push_back(FeedMsg{FeedType::Replace, o.side, b.cfg.id, o.id, o.price, pool_[n].visible, 0});
        return;
    }
    const OrderId id = o.id;
    const Side side = o.side;
    std::size_t feedMark = out.feed.size();
    aggress(b, n, out);
    // aggress() announced a resting remainder with Add; for a replaced order that is a Replace.
    bool replacedAnnounced = false;
    for (std::size_t i = feedMark; i < out.feed.size(); ++i) {
        if (out.feed[i].type == FeedType::Add && out.feed[i].id == id) {
            out.feed[i].type = FeedType::Replace;
            replacedAnnounced = true;
        }
    }
    if (!replacedAnnounced)
        out.feed.push_back(FeedMsg{FeedType::Delete, side, b.cfg.id, id, 0, 0, 0});
    run_stops(b, out);
}

void Engine::on_phase(const Msg& m, Output& out) {
    Book* bp = book_for(m.instr);
    if (!bp) {
        out.events.push_back(Event{Ev::Rejected, Reason::UnknownInstrument, Side::Buy, m.instr, 0, 0, 0, 0, 0});
        return;
    }
    Book& b = *bp;
    if (m.phase == b.phase || static_cast<std::uint8_t>(m.phase) > 3) {
        out.events.push_back(Event{Ev::Rejected, Reason::BadPhase, Side::Buy, m.instr, 0, 0, 0, 0, 0});
        return;
    }
    if (b.phase == Phase::Auction) uncross(b, out);
    b.phase = m.phase;
    out.events.push_back(Event{Ev::PhaseChanged, Reason::None, Side::Buy, m.instr, 0, 0, 0, static_cast<Qty>(m.phase), 0});
    out.feed.push_back(FeedMsg{FeedType::Phase, Side::Buy, m.instr, 0, 0, static_cast<Qty>(m.phase), 0});
    run_stops(b, out);
}

} // namespace tb
