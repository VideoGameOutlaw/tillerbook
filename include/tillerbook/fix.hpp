// A FIX 4.4 subset: NewOrderSingle (D), OrderCancelRequest (F), OrderCancelReplaceRequest (G)
// in; ExecutionReport (8) and OrderCancelReject (9) out. Prices travel as decimals with two
// places and map to integer ticks of 0.01 without any floating point.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "tillerbook/types.hpp"

namespace tb {

inline constexpr char kSoh = '\x01';

enum class FixError : std::uint8_t {
    None = 0,
    Truncated,
    BadBeginString,
    BadBodyLength,
    BadChecksum,
    BadField,
    TooManyFields,
    MissingTag,
    BadValue,
    UnknownSymbol,
    UnsupportedMsgType,
    DuplicateTag,
};
const char* to_string(FixError e);

struct FixField {
    int tag = 0;
    std::string_view value;
};

// A parsed message points into the caller's buffer; parsing never allocates.
struct FixMessage {
    std::array<FixField, 64> fields{};
    std::size_t count = 0;
    std::string_view msgType;
    const std::string_view* get(int tag) const {
        for (std::size_t i = 0; i < count; ++i)
            if (fields[i].tag == tag) return &fields[i].value;
        return nullptr;
    }
    std::size_t occurrences(int tag) const {
        std::size_t k = 0;
        for (std::size_t i = 0; i < count; ++i) k += fields[i].tag == tag;
        return k;
    }
};

// Validates BeginString, BodyLength (9), MsgType (35) position and CheckSum (10).
FixError fix_parse(std::string_view raw, FixMessage& out);
// Maps D, F and G onto engine messages. Instruments are looked up by Symbol (55). A tag the
// mapping reads that appears more than once is refused; other tags (such as repeating
// groups this subset does not use) are ignored.
FixError fix_to_msg(const FixMessage& fm, const std::vector<InstrumentConfig>& instruments, Msg& m);

// Builds a complete FIX message (header, body length, checksum) from body fields.
std::string fix_build(std::string_view msgType, std::uint32_t seq, std::string_view sender, std::string_view target,
                      std::string_view body);
// Renders an engine message as the FIX request a client would send.
std::string fix_from_msg(const Msg& m, const InstrumentConfig& c, std::uint32_t seq);
std::string fix_price(Price ticks);
bool fix_parse_price(std::string_view s, Price& ticks);
std::string fix_printable(std::string_view raw); // SOH shown as '|'

__extension__ typedef unsigned __int128 U128; // GCC and Clang extension

// Turns execution reports into FIX, keeping the cumulative quantity per order.
class FixReporter {
public:
    explicit FixReporter(std::vector<InstrumentConfig> instruments) : instruments_(std::move(instruments)) {}
    // Returns an empty string for engine events that have no FIX counterpart (phase, uncross).
    std::string render(const Event& e);

private:
    struct State {
        Qty cum = 0;
        U128 notional = 0; // sum of qty x price; can pass 2^63 over a long-lived order
    };
    std::vector<InstrumentConfig> instruments_;
    std::unordered_map<OrderId, State> state_;
    std::uint32_t seq_ = 0;
    std::uint64_t execId_ = 0;
};

} // namespace tb
