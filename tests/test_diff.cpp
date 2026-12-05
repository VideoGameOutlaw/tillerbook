// Differential test against the reference matcher. Message count can be raised with
// TILLERBOOK_FUZZ_COUNT; the CLI runs millions with `tillerbook fuzz`.
#include <cstdio>
#include <cstdlib>

#include "check.hpp"
#include "tillerbook/difftest.hpp"

int main() {
    std::uint64_t count = 150000;
    if (const char* env = std::getenv("TILLERBOOK_FUZZ_COUNT")) count = std::strtoull(env, nullptr, 10);
    for (std::uint64_t seed : {1u, 2u, 3u}) {
        tb::DiffOptions o;
        o.seed = seed;
        o.count = count;
        const tb::DiffStats s = tb::run_differential(o);
        std::printf("seed %llu: %llu messages, %llu fills, %llu uncrosses, %llu triggers, %llu self-trade actions\n",
                    static_cast<unsigned long long>(seed), static_cast<unsigned long long>(s.messages),
                    static_cast<unsigned long long>(s.fills), static_cast<unsigned long long>(s.uncrosses),
                    static_cast<unsigned long long>(s.triggers), static_cast<unsigned long long>(s.selfTrades));
        if (!s.ok) std::printf("%s\n", s.error.c_str());
        CHECK(s.ok);
        CHECK(s.fills > count / 4);
        CHECK(s.uncrosses > 10);
        CHECK(s.triggers > 100);
        CHECK(s.selfTrades > 100);
    }
    return finish("test_diff");
}
