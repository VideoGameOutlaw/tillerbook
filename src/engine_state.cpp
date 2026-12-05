// Engine inspection: views for comparison, structural invariants, snapshot and restore.
#include <algorithm>
#include <cstdint>
#include <string>

#include "tillerbook/bytes.hpp"
#include "tillerbook/engine.hpp"

namespace tb {

BookView Engine::view(std::uint16_t instr) const {
    BookView v;
    const Book* b = book_for(instr);
    if (!b) return v;
    v.phase = b->phase;
    v.last = b->last;
    auto conv = [&](std::uint32_t n) {
        const Node& o = pool_[n];
        return OrderView{o.id, o.side, o.ord, o.tif, o.flags, o.stp, o.owner, o.price, o.stop,
                         o.leaves, o.visible, o.display, o.stamp};
    };
    for (int s = 0; s < 2; ++s) {
        const Ladder& l = b->side[s];
        auto& dst = s == 0 ? v.bids : v.asks;
        for (std::int64_t idx = l.best; idx >= 0; idx = next_level(l, static_cast<Side>(s), s == 0 ? idx - 1 : idx + 1))
            for (std::uint32_t n = l.levels[static_cast<std::size_t>(idx)].head; n != kNil; n = pool_[n].next)
                dst.push_back(conv(n));
    }
    for (std::uint32_t n = b->stopHead; n != kNil; n = pool_[n].next) v.stops.push_back(conv(n));
    return v;
}

VisBook Engine::visible(std::uint16_t instr) const {
    VisBook vb;
    BookView v = view(instr);
    for (const auto& o : v.bids) vb.bids.push_back(VisOrder{o.id, o.price, o.visible});
    for (const auto& o : v.asks) vb.asks.push_back(VisOrder{o.id, o.price, o.visible});
    return vb;
}

std::string Engine::check_invariants() const {
    std::size_t counted = 0;
    for (const Book& b : books_) {
        const std::string tag = b.cfg.symbol + ": ";
        for (int s = 0; s < 2; ++s) {
            const Ladder& l = b.side[s];
            std::int64_t best = -1;
            for (std::size_t idx = 0; idx < l.levels.size(); ++idx) {
                const Level& lv = l.levels[idx];
                const bool bit = (l.bits[idx >> 6] >> (idx & 63)) & 1;
                if (bit != (lv.count > 0)) return tag + "bitmap disagrees with level count";
                if (!lv.count) {
                    if (lv.head != kNil || lv.tail != kNil || lv.vis || lv.tot) return tag + "empty level not clear";
                    continue;
                }
                if (s == 0 || best < 0) best = static_cast<std::int64_t>(idx);
                std::uint64_t vis = 0, tot = 0, stamp = 0;
                std::uint32_t count = 0, prev = kNil;
                for (std::uint32_t n = lv.head; n != kNil; n = pool_[n].next) {
                    const Node& o = pool_[n];
                    if (o.prev != prev) return tag + "broken prev link";
                    if (o.leaves == 0 || o.visible == 0) return tag + "zero quantity order " + std::to_string(o.id);
                    if (o.visible > o.leaves) return tag + "visible above leaves";
                    if (o.display ? o.visible > o.display : o.visible != o.leaves) return tag + "bad visible quantity";
                    if (o.stamp <= stamp) return tag + "time priority not monotonic at " + std::to_string(o.id);
                    if (static_cast<int>(o.side) != s || o.price - b.cfg.minPrice != static_cast<std::int64_t>(idx))
                        return tag + "order on wrong level";
                    if (o.parked || find(o.id) != n) return tag + "index does not point at order";
                    if (o.ord != OrdType::Limit || o.tif != Tif::Day) return tag + "non-resting type on book";
                    stamp = o.stamp;
                    vis += o.visible;
                    tot += o.leaves;
                    ++count;
                    prev = n;
                }
                if (prev != lv.tail || count != lv.count || vis != lv.vis || tot != lv.tot)
                    return tag + "level aggregates wrong";
                counted += count;
            }
            if (best != l.best) return tag + "best level pointer wrong";
        }
        if (b.phase != Phase::Auction && b.side[0].best >= 0 && b.side[1].best >= 0 && b.side[0].best >= b.side[1].best)
            return tag + "book crossed outside an auction";
        std::uint32_t stops = 0;
        std::uint64_t stamp = 0;
        for (std::uint32_t n = b.stopHead; n != kNil; n = pool_[n].next) {
            const Node& o = pool_[n];
            if (!o.parked || find(o.id) != n || o.stamp <= stamp) return tag + "stop list broken";
            stamp = o.stamp;
            ++stops;
        }
        if (stops != b.stopCount) return tag + "stop count wrong";
        for (int s = 0; s < 2; ++s) {
            const StopIndex& si = b.stopIdx[s];
            std::vector<std::uint32_t> want(si.count.size(), 0);
            for (std::uint32_t n = b.stopHead; n != kNil; n = pool_[n].next)
                if (static_cast<int>(pool_[n].side) == s) ++want[static_cast<std::size_t>(pool_[n].stop - b.cfg.minPrice)];
            std::int64_t best = -1;
            for (std::size_t i = 0; i < want.size(); ++i) {
                const bool bit = (si.bits[i >> 6] >> (i & 63)) & 1;
                if (want[i] != si.count[i] || bit != (want[i] > 0)) return tag + "stop index disagrees with the list";
                if (want[i] && (best < 0 || s == 1)) best = static_cast<std::int64_t>(i);
            }
            if (best != si.best) return tag + "stop index best wrong";
        }
        counted += stops;
    }
    if (counted != live_) return "live order count " + std::to_string(live_) + " but found " + std::to_string(counted);
    return {};
}

namespace {
constexpr std::uint32_t kSnapMagic = 0x32534254; // "TBS2"
}

std::vector<std::uint8_t> Engine::snapshot() const {
    std::vector<std::uint8_t> out;
    ByteWriter w{out};
    w.u32(kSnapMagic);
    w.u64(stamp_);
    w.u64(feedSeq_);
    w.u32(books_.size());
    for (const Book& b : books_) {
        BookView v = view(b.cfg.id);
        w.u16(b.cfg.id);
        w.u8(static_cast<std::uint8_t>(b.phase));
        w.i64(b.last);
        w.u8(b.stopsDirty ? 1 : 0);
        for (const auto* list : {&v.bids, &v.asks, &v.stops}) {
            w.u32(list->size());
            for (const OrderView& o : *list) {
                w.u64(o.id);
                w.u64(o.stamp);
                w.u32(static_cast<std::uint64_t>(o.leaves));
                w.u32(static_cast<std::uint64_t>(o.visible));
                w.u32(static_cast<std::uint64_t>(o.display));
                w.u32(o.owner);
                w.i32(o.price);
                w.i32(o.stop);
                w.u8(static_cast<std::uint8_t>(o.side));
                w.u8(static_cast<std::uint8_t>(o.ord));
                w.u8(static_cast<std::uint8_t>(o.tif));
                w.u8(static_cast<std::uint8_t>(o.stp));
                w.u8(o.flags);
            }
        }
    }
    return out;
}

void Engine::clear_state() {
    for (Book& b : books_) {
        for (Ladder& l : b.side) {
            std::fill(l.levels.begin(), l.levels.end(), Level{});
            std::fill(l.bits.begin(), l.bits.end(), 0);
            l.best = -1;
        }
        b.phase = Phase::Continuous;
        b.last = b.tradeLo = b.tradeHi = 0;
        b.stopHead = b.stopTail = kNil;
        b.stopCount = 0;
        b.stopsDirty = false;
        for (StopIndex& si : b.stopIdx) {
            std::fill(si.count.begin(), si.count.end(), 0);
            std::fill(si.bits.begin(), si.bits.end(), 0);
            si.best = -1;
        }
    }
    std::fill(keys_.begin(), keys_.end(), 0);
    std::fill(vals_.begin(), vals_.end(), kNil);
    for (std::size_t i = 0; i < pool_.size(); ++i) {
        pool_[i].id = 0;
        pool_[i].next = (i + 1 < pool_.size()) ? static_cast<std::uint32_t>(i + 1) : kNil;
    }
    freeHead_ = pool_.empty() ? kNil : 0;
    live_ = 0;
    stamp_ = 0;
    feedSeq_ = 0;
}

bool Engine::restore(std::span<const std::uint8_t> bytes) {
    clear_state();
    if (restore_impl(bytes) && check_invariants().empty()) return true;
    clear_state();
    return false;
}

// Reads every field strictly: a value the engine could never have written is refused rather
// than masked into range, so a damaged snapshot cannot build an inconsistent book.
bool Engine::restore_impl(std::span<const std::uint8_t> bytes) {
    ByteReader r{bytes};
    if (r.u32() != kSnapMagic) return false;
    const std::uint64_t stamp = r.u64();
    const std::uint64_t feedSeq = r.u64();
    if (r.u32() != books_.size() || !r.ok) return false;
    stamp_ = stamp;
    feedSeq_ = feedSeq;
    for (std::size_t bi = 0; bi < books_.size(); ++bi) {
        Book& b = books_[bi];
        if (r.u16() != b.cfg.id) return false;
        const std::uint8_t phase = r.u8();
        if (phase > 3) return false;
        b.phase = static_cast<Phase>(phase);
        b.last = r.i64();
        if (b.last != 0 && (b.last < b.cfg.minPrice || b.last > b.cfg.maxPrice)) return false;
        b.tradeLo = b.tradeHi = b.last;
        b.stopsDirty = r.u8() != 0;
        auto inRange = [&](std::int64_t p) { return p >= b.cfg.minPrice && p <= b.cfg.maxPrice; };
        for (int list = 0; list < 3; ++list) {
            const std::uint32_t count = r.u32();
            for (std::uint32_t k = 0; k < count && r.ok; ++k) {
                const OrderId id = r.u64();
                const std::uint64_t ostamp = r.u64();
                const std::uint32_t leaves = r.u32(), visible = r.u32(), display = r.u32(), owner = r.u32();
                const std::int32_t price = r.i32(), stop = r.i32();
                const std::uint8_t side = r.u8(), ord = r.u8(), tif = r.u8(), stp = r.u8(), flags = r.u8();
                if (!r.ok || id == 0 || find(id) != kNil || ostamp == 0 || ostamp > stamp) return false;
                if (leaves == 0 || leaves > kMaxQty || display > kMaxQty || side > 1 || ord > 3 || tif > 2 || stp > 4 ||
                    (flags & ~kPostOnly))
                    return false;
                if (list < 2) {
                    if (side != list || ord != static_cast<std::uint8_t>(OrdType::Limit) || tif != 0 || !inRange(price))
                        return false;
                    if (visible == 0 || visible > leaves || (display ? visible > display : visible != leaves)) return false;
                } else {
                    if (ord < 2 || visible != 0 || !inRange(stop)) return false;
                    if (ord == static_cast<std::uint8_t>(OrdType::StopLimit) ? !inRange(price) : price != 0) return false;
                }
                std::uint32_t n = alloc_node();
                if (n == kNil) return false;
                Node& o = pool_[n];
                o.id = id;
                o.stamp = ostamp;
                o.leaves = leaves;
                o.visible = visible;
                o.display = display;
                o.owner = owner;
                o.price = price;
                o.stop = stop;
                o.side = static_cast<Side>(side);
                o.ord = static_cast<OrdType>(ord);
                o.tif = static_cast<Tif>(tif);
                o.stp = static_cast<Stp>(stp);
                o.flags = flags;
                o.book = static_cast<std::uint16_t>(bi);
                o.prev = o.next = kNil;
                o.parked = list == 2 ? 1 : 0;
                index_insert(o.id, n);
                if (list == 2) {
                    stop_link(b, n);
                } else {
                    link_tail(b, n);
                }
            }
        }
    }
    return r.ok && r.done();
}

} // namespace tb
