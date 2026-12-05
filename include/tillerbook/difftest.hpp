// Differential tester: random flow through Engine and Reference, compared message by message.
#pragma once

#include <cstdint>
#include <string>

#include "tillerbook/sim.hpp"

namespace tb {

struct DiffOptions {
    std::uint64_t seed = 1;
    std::uint64_t count = 100000;
    bool compareBooksEveryMessage = true; // full book of the touched instrument after every message
    FlowConfig flow;                      // instruments default to fuzz_instruments()
};

struct DiffStats {
    bool ok = true;
    std::uint64_t messages = 0;
    std::uint64_t events = 0, fills = 0, uncrosses = 0, triggers = 0, selfTrades = 0, rejects = 0;
    std::string error; // first mismatch, with the failing message and both outputs
};

DiffStats run_differential(const DiffOptions& opt);

} // namespace tb
