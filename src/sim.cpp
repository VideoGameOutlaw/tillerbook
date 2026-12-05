#include "tillerbook/sim.hpp"

#include <algorithm>
#include <utility>

namespace tb {

std::vector<InstrumentConfig> default_instruments() {
    return {InstrumentConfig{1, "SIM.ALDER", 1, 20000, 10000}, InstrumentConfig{2, "SIM.BIRCH", 1, 5000, 2500}};
}

// Narrow ladders keep the reference matcher's brute-force auction fast.
std::vector<InstrumentConfig> fuzz_instruments() {
    return {InstrumentConfig{1, "SIM.ALDER", 1, 300, 150}, InstrumentConfig{7, "SIM.CEDAR", 50, 260, 140}};
}

Flow::Flow(FlowConfig cfg, std::uint64_t seed) : cfg_(std::move(cfg)), rng_(seed) {
    for (const auto& c : cfg_.instruments) inst_.push_back(Inst{c.refPrice});
}

Phase Flow::phase(std::uint16_t instr) const {
    for (std::size_t i = 0; i < cfg_.instruments.size(); ++i)
        if (cfg_.instruments[i].id == instr) return inst_[i].phase;
    return Phase::Closed;
}

void Flow::add_live(OrderId id, std::uint16_t instr, Side side, Price price) {
    if (info_.count(id)) return;
    info_[id] = Info{instr, side, price, live_.size()};
    live_.push_back(id);
}

void Flow::drop_live(OrderId id) {
    auto it = info_.find(id);
    if (it == info_.end()) return;
    const std::size_t slot = it->second.slot;
    const OrderId moved = live_.back();
    live_[slot] = moved;
    info_[moved].slot = slot;
    live_.pop_back();
    info_.erase(id);
}

void Flow::observe(const std::vector<Event>& events) {
    for (const Event& e : events) {
        switch (e.kind) {
        case Ev::Accepted: add_live(e.id, e.instr, e.side, e.price); break;
        case Ev::Cancelled: drop_live(e.id); break;
        case Ev::Fill:
            if (e.leaves == 0) drop_live(e.id);
            break;
        case Ev::Replaced: {
            auto it = info_.find(e.id);
            if (it != info_.end()) it->second.price = e.price;
            break;
        }
        case Ev::PhaseChanged:
            for (std::size_t i = 0; i < cfg_.instruments.size(); ++i)
                if (cfg_.instruments[i].id == e.instr) inst_[i].phase = static_cast<Phase>(e.qty);
            break;
        default: break;
        }
    }
}

Msg Flow::new_order(std::uint16_t instr) {
    const std::size_t k = static_cast<std::size_t>(std::find_if(cfg_.instruments.begin(), cfg_.instruments.end(),
                                                                [&](const InstrumentConfig& c) { return c.id == instr; }) -
                                                   cfg_.instruments.begin());
    const InstrumentConfig& c = cfg_.instruments[k];
    const Price mid = inst_[k].mid;
    Msg m;
    m.type = MsgType::New;
    m.instr = instr;
    m.id = nextId_++;
    m.side = rng_.chance(50) ? Side::Buy : Side::Sell;
    const int sign = m.side == Side::Buy ? 1 : -1;
    const std::int64_t t = rng_.below(100);
    m.ord = !cfg_.allowStops ? (t < 88 ? OrdType::Limit : OrdType::Market)
            : t < 72         ? OrdType::Limit
            : t < 82         ? OrdType::Market
            : t < 91         ? OrdType::Stop
                             : OrdType::StopLimit;
    const std::int64_t tt = rng_.below(100);
    m.tif = tt < 80 ? Tif::Day : tt < 90 ? Tif::IOC : Tif::FOK;
    const bool aggressive = rng_.chance(30);
    const std::int64_t off = rng_.below(cfg_.band);
    m.price = aggressive ? mid + sign * (off / 2) : mid - sign * (1 + off);
    m.qty = 1 + rng_.below(cfg_.maxQty);
    if (rng_.chance(5)) m.qty *= 5;
    if (m.ord == OrdType::Stop || m.ord == OrdType::StopLimit) {
        const std::int64_t so = rng_.below(cfg_.band);
        m.stop = mid + sign * so;
        if (m.ord == OrdType::StopLimit) {
            const std::int64_t lo = rng_.below(4);
            m.price = m.stop + sign * lo;
        }
    }
    if (m.ord == OrdType::Limit && m.tif == Tif::Day) {
        if (rng_.chance(12)) m.flags = kPostOnly;
        else if (m.qty >= 2 && rng_.chance(14)) m.display = 1 + rng_.below(std::min<Qty>(m.qty - 1, 12));
    }
    m.owner = static_cast<std::uint32_t>(rng_.below(cfg_.owners));
    m.stp = static_cast<Stp>(rng_.below(5));
    if (m.ord != OrdType::Limit && m.ord != OrdType::StopLimit) m.price = 0;
    m.price = std::clamp(m.price, c.minPrice, c.maxPrice);
    m.stop = m.stop ? std::clamp(m.stop, c.minPrice, c.maxPrice) : 0;
    if (rng_.chance(cfg_.invalidPercent)) {
        switch (rng_.below(5)) {
        case 0: m.qty = 0; break;
        case 1: m.price = c.maxPrice + 1; m.ord = OrdType::Limit; break;
        case 2:
            if (!live_.empty()) m.id = live_[static_cast<std::size_t>(rng_.below(static_cast<std::int64_t>(live_.size())))];
            break;
        case 3: m.flags = kPostOnly; m.tif = Tif::IOC; m.ord = OrdType::Limit; break;
        default: m.display = m.qty; m.ord = OrdType::Limit; m.tif = Tif::Day; break;
        }
    }
    return m;
}

Msg Flow::next() {
    const std::size_t k = static_cast<std::size_t>(rng_.below(static_cast<std::int64_t>(cfg_.instruments.size())));
    const InstrumentConfig& c = cfg_.instruments[k];
    Inst& in = inst_[k];
    if (rng_.chance(10)) {
        const Price step = rng_.chance(50) ? 1 : -1;
        in.mid = std::clamp(in.mid + step, c.minPrice + cfg_.band + 2, c.maxPrice - cfg_.band - 2);
    }
    const int phaseOdds = in.phase == Phase::Continuous ? cfg_.phasePermille : 60;
    if (cfg_.allowPhases && rng_.below(1000) < phaseOdds) {
        Msg m;
        m.type = MsgType::SetPhase;
        m.instr = c.id;
        const std::int64_t r = rng_.below(100);
        switch (in.phase) {
        case Phase::Continuous: m.phase = r < 60 ? Phase::Auction : r < 85 ? Phase::Halted : Phase::Closed; break;
        case Phase::Auction: m.phase = r < 75 ? Phase::Continuous : r < 90 ? Phase::Halted : Phase::Closed; break;
        case Phase::Halted: m.phase = r < 50 ? Phase::Auction : Phase::Continuous; break;
        case Phase::Closed: m.phase = r < 70 ? Phase::Auction : Phase::Continuous; break;
        }
        if (rng_.chance(2)) m.phase = in.phase; // invalid: already in that phase
        return m;
    }
    const bool crowded = live_.size() > cfg_.maxLive;
    const std::int64_t r = rng_.below(100);
    const std::int64_t newCut = crowded ? 30 : 58;
    const std::int64_t cancelCut = 80;
    if (r < newCut || live_.empty()) return new_order(c.id);
    Msg m;
    const OrderId id = live_[static_cast<std::size_t>(rng_.below(static_cast<std::int64_t>(live_.size())))];
    const Info inf = info_[id];
    m.instr = inf.instr;
    m.id = id;
    m.side = inf.side;
    if (r < cancelCut) {
        m.type = MsgType::Cancel;
        if (rng_.chance(4)) m.id = nextId_ + 1000; // unknown id
        return m;
    }
    m.type = MsgType::Replace;
    m.price = inf.price;
    if (m.price == 0 || rng_.chance(50)) {
        const std::size_t ik = static_cast<std::size_t>(
            std::find_if(cfg_.instruments.begin(), cfg_.instruments.end(), [&](const InstrumentConfig& x) { return x.id == inf.instr; }) -
            cfg_.instruments.begin());
        const std::int64_t d = rng_.below(7) - 3;
        m.price = std::clamp((m.price ? m.price : inst_[ik].mid) + d, cfg_.instruments[ik].minPrice,
                             cfg_.instruments[ik].maxPrice);
    }
    m.qty = 1 + rng_.below(cfg_.maxQty);
    if (rng_.chance(2)) m.qty = 0;
    return m;
}

} // namespace tb
