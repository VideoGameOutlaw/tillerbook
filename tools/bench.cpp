// tillerbook bench: single-threaded throughput, per-message-type latency percentiles and the
// cost of FIX parsing, all on a deterministic generated message stream.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "tillerbook/engine.hpp"
#include "tillerbook/fix.hpp"
#include "tillerbook/sim.hpp"

using namespace tb;
using Clock = std::chrono::steady_clock;

namespace {

std::int64_t ns_between(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count();
}

std::int64_t pct(const std::vector<std::int64_t>& sorted, double p) {
    if (sorted.empty()) return 0;
    std::size_t i = static_cast<std::size_t>(p * static_cast<double>(sorted.size() - 1) + 0.5);
    return sorted[std::min(i, sorted.size() - 1)];
}

std::vector<Msg> generate(std::uint64_t seed, std::uint64_t count) {
    FlowConfig fc;
    fc.instruments = default_instruments();
    fc.allowPhases = false;
    fc.invalidPercent = 0;
    fc.maxLive = 4000; // a deeper book than the fuzzer uses
    fc.band = 40;
    Flow flow(fc, seed);
    Engine eng(fc.instruments);
    Output out;
    std::vector<Msg> msgs;
    msgs.reserve(count);
    for (std::uint64_t i = 0; i < count; ++i) {
        Msg m = flow.next();
        out.clear();
        eng.process(m, out);
        flow.observe(out.events);
        msgs.push_back(m);
    }
    std::printf("resting and parked orders at the end of the stream: %zu\n", eng.live_orders());
    return msgs;
}

} // namespace

int run_bench(std::uint64_t seed, std::uint64_t count) {
    std::printf("generating %llu messages (seed %llu)...\n", static_cast<unsigned long long>(count),
                static_cast<unsigned long long>(seed));
    const std::vector<Msg> msgs = generate(seed, count);
    const auto instruments = default_instruments();

    // throughput: five full passes on fresh engines, report the median
    std::vector<double> rates;
    for (int run = 0; run < 5; ++run) {
        Engine eng(instruments);
        Output out;
        out.events.reserve(4096);
        out.feed.reserve(4096);
        std::uint64_t sink = 0;
        const auto t0 = Clock::now();
        for (const Msg& m : msgs) {
            out.clear();
            eng.process(m, out);
            sink += out.events.size();
        }
        const auto t1 = Clock::now();
        if (sink == 0) std::printf("(no output?)\n");
        rates.push_back(static_cast<double>(msgs.size()) * 1e9 / static_cast<double>(ns_between(t0, t1)));
    }
    std::sort(rates.begin(), rates.end());
    std::printf("\nthroughput (engine only, reports + feed into reused buffers)\n");
    std::printf("  median of 5 runs: %.2f million messages/s   (min %.2f, max %.2f)\n", rates[2] / 1e6, rates[0] / 1e6,
                rates[4] / 1e6);

    // timer overhead
    std::vector<std::int64_t> overhead(100000);
    for (auto& o : overhead) {
        const auto a = Clock::now();
        const auto b = Clock::now();
        o = ns_between(a, b);
    }
    std::sort(overhead.begin(), overhead.end());

    // latency per message type
    enum { NewRest, NewTrade, Cancel, Replace, Kinds };
    const char* names[Kinds] = {"new order, rests", "new order, trades", "cancel", "replace"};
    std::vector<std::int64_t> lat[Kinds];
    for (auto& v : lat) v.reserve(msgs.size());
    {
        Engine eng(instruments);
        Output out;
        out.events.reserve(4096);
        out.feed.reserve(4096);
        for (const Msg& m : msgs) {
            out.clear();
            const auto a = Clock::now();
            eng.process(m, out);
            const auto b = Clock::now();
            int kind = Cancel;
            if (m.type == MsgType::New) {
                bool traded = false;
                for (const Event& e : out.events) traded |= e.kind == Ev::Fill;
                kind = traded ? NewTrade : NewRest;
            } else if (m.type == MsgType::Replace) {
                kind = Replace;
            } else if (m.type != MsgType::Cancel) {
                continue;
            }
            lat[kind].push_back(ns_between(a, b));
        }
    }
    std::printf("\nlatency per message in ns (steady_clock around each call; timer overhead p50 %lld ns is included)\n",
                static_cast<long long>(pct(overhead, 0.5)));
    std::printf("  %-20s %10s %8s %8s %8s\n", "type", "count", "p50", "p99", "p99.9");
    for (int k = 0; k < Kinds; ++k) {
        std::sort(lat[k].begin(), lat[k].end());
        std::printf("  %-20s %10zu %8lld %8lld %8lld\n", names[k], lat[k].size(), static_cast<long long>(pct(lat[k], 0.5)),
                    static_cast<long long>(pct(lat[k], 0.99)), static_cast<long long>(pct(lat[k], 0.999)));
    }

    // FIX parsing on its own
    std::vector<std::string> fix;
    std::size_t fixBytes = 0;
    for (std::size_t i = 0; i < msgs.size() && fix.size() < 200000; ++i) {
        if (msgs[i].type != MsgType::New) continue;
        const InstrumentConfig& c = msgs[i].instr == 1 ? instruments[0] : instruments[1];
        fix.push_back(fix_from_msg(msgs[i], c, static_cast<std::uint32_t>(i + 1)));
        fixBytes += fix.back().size();
    }
    std::vector<double> fixNs;
    for (int run = 0; run < 5; ++run) {
        FixMessage fm;
        Msg m;
        std::uint64_t okCount = 0;
        const auto t0 = Clock::now();
        for (const std::string& s : fix)
            okCount += fix_parse(s, fm) == FixError::None && fix_to_msg(fm, instruments, m) == FixError::None;
        const auto t1 = Clock::now();
        if (okCount != fix.size()) std::printf("(FIX parse failures: %llu ok of %zu)\n", static_cast<unsigned long long>(okCount), fix.size());
        fixNs.push_back(static_cast<double>(ns_between(t0, t1)) / static_cast<double>(fix.size()));
    }
    std::sort(fixNs.begin(), fixNs.end());
    std::printf("\nFIX NewOrderSingle parse + validate + map to an engine message\n");
    std::printf("  %zu messages, average %zu bytes: median %.0f ns per message (%.0f MB/s)\n", fix.size(),
                fix.empty() ? 0 : fixBytes / fix.size(), fixNs[2],
                static_cast<double>(fixBytes) / static_cast<double>(fix.size()) / fixNs[2] * 1e3);
    return 0;
}
