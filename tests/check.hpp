// Minimal test helpers shared by the test programs.
#pragma once

#include <cstdio>
#include <string>
#include <vector>

#include "tillerbook/engine.hpp"
#include "tillerbook/types.hpp"

inline int g_failures = 0;

#define CHECK(cond)                                                                   \
    do {                                                                              \
        if (!(cond)) {                                                                \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);      \
            ++g_failures;                                                             \
        }                                                                             \
    } while (0)

#define CHECK_EQ(a, b)                                                                                    \
    do {                                                                                                  \
        const auto va_ = (a);                                                                             \
        const auto vb_ = (b);                                                                             \
        if (!(va_ == vb_)) {                                                                              \
            std::printf("%s:%d: CHECK_EQ failed: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, \
                        static_cast<long long>(va_), static_cast<long long>(vb_));                        \
            ++g_failures;                                                                                 \
        }                                                                                                 \
    } while (0)

inline int finish(const char* name) {
    if (g_failures) {
        std::printf("%s: %d failure(s)\n", name, g_failures);
        return 1;
    }
    std::printf("%s: all checks passed\n", name);
    return 0;
}

// Bounds-checked element access: a missing element is a failure, not a crash.
template <class V>
typename V::value_type at_impl(const V& v, std::size_t i, const char* file, int line) {
    if (i >= v.size()) {
        std::printf("%s:%d: index %zu out of range (size %zu)\n", file, line, i, v.size());
        ++g_failures;
        return typename V::value_type{};
    }
    return v[i];
}
#define CHECK_AT(v, i) at_impl((v), static_cast<std::size_t>(i), __FILE__, __LINE__)

namespace th {
using namespace tb;

inline std::vector<InstrumentConfig> instruments() {
    return {InstrumentConfig{1, "SIM.ALDER", 1, 1000, 100}, InstrumentConfig{2, "SIM.BIRCH", 1, 1000, 500}};
}

inline Msg limit(OrderId id, Side s, Price px, Qty q, Tif tif = Tif::Day, std::uint16_t instr = 1) {
    Msg m;
    m.type = MsgType::New;
    m.instr = instr;
    m.id = id;
    m.side = s;
    m.ord = OrdType::Limit;
    m.tif = tif;
    m.price = px;
    m.qty = q;
    return m;
}
inline Msg market(OrderId id, Side s, Qty q, Tif tif = Tif::IOC) {
    Msg m = limit(id, s, 0, q, tif);
    m.ord = OrdType::Market;
    return m;
}
inline Msg cancel(OrderId id, std::uint16_t instr = 1) {
    Msg m;
    m.type = MsgType::Cancel;
    m.instr = instr;
    m.id = id;
    return m;
}
inline Msg replace(OrderId id, Price px, Qty q) {
    Msg m;
    m.type = MsgType::Replace;
    m.instr = 1;
    m.id = id;
    m.price = px;
    m.qty = q;
    return m;
}
inline Msg phase(Phase p, std::uint16_t instr = 1) {
    Msg m;
    m.type = MsgType::SetPhase;
    m.instr = instr;
    m.phase = p;
    return m;
}

// Runs one message and returns its reports.
inline std::vector<Event> run(Engine& e, const Msg& m) {
    Output out;
    e.process(m, out);
    return out.events;
}

inline std::vector<Event> fills(const std::vector<Event>& v) {
    std::vector<Event> f;
    for (const auto& e : v)
        if (e.kind == Ev::Fill) f.push_back(e);
    return f;
}
} // namespace th
