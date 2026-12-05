// The hot path must not allocate: a counting global operator new watches a long run.
#include <cstddef>
#include <cstdlib>
#include <new>

#include "check.hpp"
#include "tillerbook/sim.hpp"

static std::size_t g_allocs = 0;

void* operator new(std::size_t n) {
    ++g_allocs;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) {
    ++g_allocs;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace th;

int main() {
    FlowConfig fc;
    fc.instruments = default_instruments();
    fc.phasePermille = 6; // auctions, halts and stops included
    fc.maxLive = 2000;
    Flow flow(fc, 7);
    Engine gen(fc.instruments, 1u << 16);
    std::vector<Msg> msgs;
    Output out;
    for (int i = 0; i < 300000; ++i) {
        msgs.push_back(flow.next());
        out.clear();
        gen.process(msgs.back(), out);
        flow.observe(out.events);
    }
    Engine e(fc.instruments, 1u << 16);
    out.events.reserve(8192);
    out.feed.reserve(8192);
    for (std::size_t i = 0; i < 1000; ++i) {
        out.clear();
        e.process(msgs[i], out);
    }
    const std::size_t before = g_allocs;
    std::size_t fills = 0;
    for (std::size_t i = 1000; i < msgs.size(); ++i) {
        out.clear();
        e.process(msgs[i], out);
        for (const auto& ev : out.events) fills += ev.kind == Ev::Fill;
    }
    const std::size_t during = g_allocs - before;
    std::printf("allocations while processing %zu messages (%zu fill reports): %zu\n", msgs.size() - 1000, fills, during);
    CHECK_EQ(during, 0u);
    CHECK(fills > 10000);
    return finish("test_alloc");
}
