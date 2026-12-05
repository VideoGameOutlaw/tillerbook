// tillerbook bench-deep: latency on a deep book (10,000 price levels holding 40,000 orders),
// with and without 5,000 parked stops that never trigger. Every operation is timed one at a
// time; resting quantity a trade takes is put back, untimed, so the book stays deep.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "tillerbook/engine.hpp"
#include "tillerbook/sim.hpp"

using namespace tb;
using Clock = std::chrono::steady_clock;

namespace {

struct Live {
    OrderId id;
    Side side;
};

std::int64_t pick(const std::vector<std::int64_t>& sorted, double p) {
    if (sorted.empty()) return 0;
    const std::size_t i = static_cast<std::size_t>(p * static_cast<double>(sorted.size() - 1) + 0.5);
    return sorted[std::min(i, sorted.size() - 1)];
}

void run_case(std::uint64_t seed, std::uint64_t count, int stops) {
    const InstrumentConfig cfg{1, "SIM.ALDER", 1, 20000, 10000};
    Engine eng({cfg});
    Rng rng(seed);
    Output out;
    out.events.reserve(1 << 16);
    out.feed.reserve(1 << 16);
    OrderId nextId = 1;
    std::vector<Live> live;
    auto add = [&](Side s, Price px, Qty q) {
        Msg m;
        m.instr = 1;
        m.id = nextId++;
        m.side = s;
        m.price = px;
        m.qty = q;
        out.clear();
        eng.process(m, out);
        live.push_back(Live{m.id, s});
    };
    // bids 5000..9999 and asks 10001..15000, four orders per level
    for (Price px = 5000; px < 10000; ++px)
        for (int k = 0; k < 4; ++k) {
            const Qty q1 = 1 + rng.below(50);
            add(Side::Buy, px, q1);
            const Qty q2 = 1 + rng.below(50);
            add(Side::Sell, 20000 - px, q2);
        }
    for (int i = 0; i < stops; ++i) { // far from the market: they never fire
        Msg m;
        m.instr = 1;
        m.id = nextId++;
        m.ord = OrdType::Stop;
        m.side = i % 2 ? Side::Buy : Side::Sell;
        m.stop = m.side == Side::Buy ? 16000 + rng.below(3000) : 1 + rng.below(3000);
        m.qty = 10;
        out.clear();
        eng.process(m, out);
    }
    enum { Rest, Cancel, Trade, Sweep, Kinds };
    const char* names[Kinds] = {"new order, rests", "cancel", "trade at the touch", "sweep 20 levels"};
    std::vector<std::int64_t> lat[Kinds];
    for (std::uint64_t i = 0; i < count; ++i) {
        const int kind = static_cast<int>(rng.below(100));
        const int k = kind < 35 ? Rest : kind < 75 ? Cancel : kind < 97 ? Trade : Sweep;
        Msg m;
        m.instr = 1;
        const Side side = rng.chance(50) ? Side::Buy : Side::Sell;
        if (k == Rest) {
            m.id = nextId++;
            m.side = side;
            const Price off = 1 + rng.below(5000);
            m.price = side == Side::Buy ? 10000 - off : 10000 + off;
            m.qty = 1 + rng.below(50);
        } else if (k == Cancel) {
            if (live.empty()) continue;
            const std::size_t j = static_cast<std::size_t>(rng.below(static_cast<std::int64_t>(live.size())));
            m.type = MsgType::Cancel;
            m.id = live[j].id;
            live[j] = live.back();
            live.pop_back();
        } else {
            m.id = nextId++;
            m.side = side;
            m.ord = OrdType::Market;
            m.tif = Tif::IOC;
            m.qty = k == Trade ? 1 + rng.below(20) : 20 * 4 * 25;
        }
        out.clear();
        const auto a = Clock::now();
        eng.process(m, out);
        const auto b = Clock::now();
        lat[k].push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count());
        if (k == Rest) live.push_back(Live{m.id, m.side});
        // top the book back up (untimed): put back every resting quantity the trade took
        if (k == Trade || k == Sweep) {
            std::vector<Event> taken;
            for (const Event& e : out.events)
                if (e.kind == Ev::Fill && e.id != m.id) taken.push_back(e);
            for (const Event& e : taken) add(e.side, e.price, e.qty);
        }
    }
    std::printf("\n%d parked stops, %zu orders resting at the end\n", stops, eng.live_orders() - static_cast<std::size_t>(stops));
    std::printf("  %-20s %10s %8s %8s %8s\n", "type", "count", "p50", "p99", "p99.9");
    for (int k = 0; k < Kinds; ++k) {
        std::sort(lat[k].begin(), lat[k].end());
        std::printf("  %-20s %10zu %8lld %8lld %8lld\n", names[k], lat[k].size(), static_cast<long long>(pick(lat[k], 0.5)),
                    static_cast<long long>(pick(lat[k], 0.99)), static_cast<long long>(pick(lat[k], 0.999)));
    }
}

} // namespace

int run_bench_deep(std::uint64_t seed, std::uint64_t count) {
    std::printf("deep book: 10,000 levels, 40,000 resting orders, %llu timed operations per case (ns)\n",
                static_cast<unsigned long long>(count));
    run_case(seed, count, 0);
    run_case(seed, count, 5000);
    return 0;
}
