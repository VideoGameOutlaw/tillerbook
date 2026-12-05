// Deterministic random order flow for the fuzzer, the benchmark and the recorded session.
#pragma once

#include <cstdint>
#include <cstddef>
#include <unordered_map>
#include <vector>

#include "tillerbook/types.hpp"

namespace tb {

// splitmix64: small, fast and identical on every compiler.
struct Rng {
    std::uint64_t s;
    explicit Rng(std::uint64_t seed) : s(seed) {}
    std::uint64_t next() {
        std::uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
    std::int64_t below(std::int64_t n) { return n <= 0 ? 0 : static_cast<std::int64_t>(next() % static_cast<std::uint64_t>(n)); }
    bool chance(int percent) { return below(100) < percent; }
};

struct FlowConfig {
    std::vector<InstrumentConfig> instruments;
    int band = 12;               // ticks around the mid price that orders use
    std::size_t maxLive = 160;   // above this, cancels become more likely
    int phasePermille = 4;       // chance per message of a phase change in continuous trading
    int invalidPercent = 2;      // chance that a new order is deliberately invalid
    Qty maxQty = 60;
    int owners = 4;              // owner ids 0..owners-1; 0 disables self-trade prevention
    bool allowPhases = true;
    bool allowStops = true;
};

class Flow {
public:
    Flow(FlowConfig cfg, std::uint64_t seed);
    Msg next();
    // Feed the engine's reports back so the generator knows which ids are alive.
    void observe(const std::vector<Event>& events);
    std::size_t live() const { return live_.size(); }
    Phase phase(std::uint16_t instr) const;

private:
    struct Info {
        std::uint16_t instr;
        Side side;
        Price price;
        std::size_t slot;
    };
    struct Inst {
        Price mid;
        Phase phase = Phase::Continuous;
    };
    void add_live(OrderId id, std::uint16_t instr, Side side, Price price);
    void drop_live(OrderId id);
    Msg new_order(std::uint16_t instr);

    FlowConfig cfg_;
    Rng rng_;
    std::vector<Inst> inst_;
    std::vector<OrderId> live_;
    std::unordered_map<OrderId, Info> info_;
    OrderId nextId_ = 1;
};

std::vector<InstrumentConfig> default_instruments();
std::vector<InstrumentConfig> fuzz_instruments();

} // namespace tb
