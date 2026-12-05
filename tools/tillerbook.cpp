// tillerbook command line: replay a journal, fuzz against the reference, benchmark,
// generate journals and record the browser session.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "tillerbook/difftest.hpp"
#include "tillerbook/engine.hpp"
#include "tillerbook/proto.hpp"
#include "tillerbook/session.hpp"
#include "tillerbook/sim.hpp"

int run_bench(std::uint64_t seed, std::uint64_t count);
int run_bench_deep(std::uint64_t seed, std::uint64_t count);

namespace {

using namespace tb;

const char* kUsage =
    "usage:\n"
    "  tillerbook replay JOURNAL [--out FILE] [--snapshot-at N]\n"
    "  tillerbook fuzz [--seed N] [--count M]\n"
    "  tillerbook bench [--seed N] [--count M]\n"
    "  tillerbook bench-deep [--seed N] [--count M]\n"
    "  tillerbook gen [--seed N] [--count M] JOURNAL\n"
    "  tillerbook session [--seed N] OUT.json\n";

struct Args {
    std::vector<std::string> pos;
    std::uint64_t seed = 1;
    std::uint64_t count = 0;
    std::string out;
    std::int64_t snapshotAt = -1;
    bool ok = true;
};

Args parse(int argc, char** argv) {
    Args a;
    for (int i = 2; i < argc; ++i) {
        std::string s = argv[i];
        auto value = [&]() -> const char* {
            if (i + 1 >= argc) {
                a.ok = false;
                return "0";
            }
            return argv[++i];
        };
        if (s == "--seed") a.seed = std::strtoull(value(), nullptr, 10);
        else if (s == "--count") a.count = std::strtoull(value(), nullptr, 10);
        else if (s == "--out") a.out = value();
        else if (s == "--snapshot-at") a.snapshotAt = std::strtoll(value(), nullptr, 10);
        else if (s.size() > 1 && s[0] == '-') a.ok = false;
        else a.pos.push_back(s);
    }
    return a;
}

bool read_file(const std::string& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

bool write_file(const std::string& path, const void* data, std::size_t n) {
    std::ofstream f(path, std::ios::binary);
    f.write(static_cast<const char*>(data), static_cast<std::streamsize>(n));
    return static_cast<bool>(f);
}

// Runs messages [from, to) and appends the encoded output.
void run_range(Engine& eng, const std::vector<Msg>& msgs, std::size_t from, std::size_t to, std::vector<std::uint8_t>& bytes,
               std::uint64_t& events, std::uint64_t& fills) {
    Output out;
    for (std::size_t i = from; i < to; ++i) {
        out.clear();
        eng.process(msgs[i], out);
        for (const Event& e : out.events) {
            encode_event(e, bytes);
            ++events;
            fills += e.kind == Ev::Fill;
        }
        for (const FeedMsg& f : out.feed) encode_feed(f, bytes);
    }
}

int cmd_replay(const Args& a) {
    if (a.pos.size() != 1) return std::fputs(kUsage, stderr), 2;
    std::vector<std::uint8_t> raw;
    if (!read_file(a.pos[0], raw)) return std::fprintf(stderr, "cannot read %s\n", a.pos[0].c_str()), 1;
    Journal j;
    std::string err;
    if (!read_journal(raw, j, err)) return std::fprintf(stderr, "%s\n", err.c_str()), 1;
    Engine eng(j.instruments);
    std::vector<std::uint8_t> bytes;
    std::uint64_t events = 0, fills = 0;
    run_range(eng, j.messages, 0, j.messages.size(), bytes, events, fills);
    const std::uint64_t h = fnv1a(bytes);
    std::printf("messages %zu  reports %llu  fills %llu  output bytes %zu  fnv1a %016llx\n", j.messages.size(),
                static_cast<unsigned long long>(events), static_cast<unsigned long long>(fills), bytes.size(),
                static_cast<unsigned long long>(h));
    if (!a.out.empty() && !write_file(a.out, bytes.data(), bytes.size()))
        return std::fprintf(stderr, "cannot write %s\n", a.out.c_str()), 1;
    if (a.snapshotAt >= 0) {
        const std::size_t cut = std::min<std::size_t>(static_cast<std::size_t>(a.snapshotAt), j.messages.size());
        Engine first(j.instruments);
        std::vector<std::uint8_t> b2;
        std::uint64_t e2 = 0, f2 = 0;
        run_range(first, j.messages, 0, cut, b2, e2, f2);
        const std::vector<std::uint8_t> snap = first.snapshot();
        Engine second(j.instruments);
        if (!second.restore(snap)) return std::fprintf(stderr, "snapshot did not restore\n"), 1;
        run_range(second, j.messages, cut, j.messages.size(), b2, e2, f2);
        const bool same = b2 == bytes;
        std::printf("snapshot at %zu (%zu bytes) + replay: fnv1a %016llx  %s\n", cut, snap.size(),
                    static_cast<unsigned long long>(fnv1a(b2)), same ? "identical" : "DIFFERENT");
        if (!same) return 1;
    }
    return 0;
}

int cmd_fuzz(const Args& a) {
    DiffOptions o;
    o.seed = a.seed;
    o.count = a.count ? a.count : 1000000;
    const DiffStats s = run_differential(o);
    std::printf("seed %llu  messages %llu  reports %llu  fills %llu  uncrosses %llu  stop triggers %llu  "
                "self-trade actions %llu  rejects %llu\n",
                static_cast<unsigned long long>(o.seed), static_cast<unsigned long long>(s.messages),
                static_cast<unsigned long long>(s.events), static_cast<unsigned long long>(s.fills),
                static_cast<unsigned long long>(s.uncrosses), static_cast<unsigned long long>(s.triggers),
                static_cast<unsigned long long>(s.selfTrades), static_cast<unsigned long long>(s.rejects));
    if (!s.ok) {
        std::printf("MISMATCH\n%s\n", s.error.c_str());
        return 1;
    }
    std::printf("engine and reference agree on every report and book\n");
    return 0;
}

int cmd_gen(const Args& a) {
    if (a.pos.size() != 1) return std::fputs(kUsage, stderr), 2;
    FlowConfig fc;
    fc.instruments = default_instruments();
    Flow flow(fc, a.seed);
    Engine eng(fc.instruments);
    Journal j;
    j.instruments = fc.instruments;
    Output out;
    const std::uint64_t n = a.count ? a.count : 100000;
    for (std::uint64_t i = 0; i < n; ++i) {
        Msg m = flow.next();
        out.clear();
        eng.process(m, out);
        flow.observe(out.events);
        j.messages.push_back(m);
    }
    const auto bytes = write_journal(j);
    if (!write_file(a.pos[0], bytes.data(), bytes.size())) return std::fprintf(stderr, "cannot write\n"), 1;
    std::printf("wrote %zu messages (%zu bytes) to %s\n", j.messages.size(), bytes.size(), a.pos[0].c_str());
    return 0;
}

int cmd_session(const Args& a) {
    if (a.pos.size() != 1) return std::fputs(kUsage, stderr), 2;
    const std::string json = record_session_json(a.seed);
    if (!write_file(a.pos[0], json.data(), json.size())) return std::fprintf(stderr, "cannot write\n"), 1;
    std::printf("wrote %zu bytes to %s\n", json.size(), a.pos[0].c_str());
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return std::fputs(kUsage, stderr), 2;
    const std::string cmd = argv[1];
    const Args a = parse(argc, argv);
    if (!a.ok) return std::fputs(kUsage, stderr), 2;
    if (cmd == "replay") return cmd_replay(a);
    if (cmd == "fuzz") return cmd_fuzz(a);
    if (cmd == "bench") return run_bench(a.seed, a.count ? a.count : 2000000);
    if (cmd == "bench-deep") return run_bench_deep(a.seed, a.count ? a.count : 200000);
    if (cmd == "gen") return cmd_gen(a);
    if (cmd == "session") return cmd_session(a);
    std::fputs(kUsage, stderr);
    return 2;
}
