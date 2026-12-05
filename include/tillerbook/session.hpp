// Records a simulated trading session as JSON for the browser page.
#pragma once

#include <cstdint>
#include <string>

namespace tb {

// Opening auction, continuous trading, a halt with a reopening auction, more trading and a
// closing auction, all on one invented instrument. Deterministic for a given seed.
std::string record_session_json(std::uint64_t seed);

} // namespace tb
