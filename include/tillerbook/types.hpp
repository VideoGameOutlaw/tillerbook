// Core value types shared by the engine, the reference matcher, the protocols and the tests.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tb {

using Price = std::int64_t;    // integer ticks
using Qty = std::int64_t;      // integer units
using OrderId = std::uint64_t; // 0 is never a valid id

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };
enum class OrdType : std::uint8_t { Limit = 0, Market = 1, Stop = 2, StopLimit = 3 };
enum class Tif : std::uint8_t { Day = 0, IOC = 1, FOK = 2 };
enum class Stp : std::uint8_t { None = 0, CancelNewest = 1, CancelOldest = 2, CancelBoth = 3, Decrement = 4 };
enum class Phase : std::uint8_t { Continuous = 0, Auction = 1, Halted = 2, Closed = 3 };
enum class MsgType : std::uint8_t { New = 1, Cancel = 2, Replace = 3, SetPhase = 4 };

inline constexpr std::uint8_t kPostOnly = 1;
inline constexpr Qty kMaxQty = 1'000'000'000;

// One input message. Fields a message type does not use are zero.
struct Msg {
    MsgType type = MsgType::New;
    std::uint16_t instr = 0;
    Side side = Side::Buy;
    OrdType ord = OrdType::Limit;
    Tif tif = Tif::Day;
    std::uint8_t flags = 0;
    Stp stp = Stp::None;
    Phase phase = Phase::Continuous;
    OrderId id = 0;
    std::uint32_t owner = 0; // 0 means "no self-trade prevention"
    Qty qty = 0;             // New: order size. Replace: new open quantity.
    Qty display = 0;         // iceberg display size, 0 for a plain order
    Price price = 0;         // limit price (New, Replace)
    Price stop = 0;          // stop trigger price
    bool operator==(const Msg&) const = default;
};

enum class Ev : std::uint8_t {
    Accepted = 1,
    Rejected,
    Fill,
    Cancelled,
    Reduced, // self-trade decrement that left the order alive
    Replaced,
    Triggered,
    CancelRejected,
    ReplaceRejected,
    PhaseChanged,
    Uncross,
};

enum class Reason : std::uint8_t {
    None = 0,
    UnknownInstrument,
    DuplicateId,
    MarketClosed,
    BadQty,
    BadPrice,
    BadFlags,
    AuctionPhase,
    WouldCross,
    UnknownOrder,
    NotReplaceable,
    User,
    IocRemainder,
    FokUnfilled,
    SelfTrade,
    BadPhase,
    Capacity,
};

// One execution report. Both engines must produce identical streams of these.
struct Event {
    Ev kind = Ev::Accepted;
    Reason reason = Reason::None;
    Side side = Side::Buy;
    std::uint16_t instr = 0;
    OrderId id = 0;
    OrderId other = 0; // counterparty order for fills
    Price price = 0;
    Qty qty = 0;
    Qty leaves = 0;
    bool operator==(const Event&) const = default;
};

enum class FeedType : std::uint8_t { Add = 1, Execute, Cancel, Delete, Replace, Cross, Phase };

// One ITCH-like market data message. Only displayed quantity is ever published.
struct FeedMsg {
    FeedType type = FeedType::Add;
    Side side = Side::Buy;
    std::uint16_t instr = 0;
    OrderId id = 0;
    Price price = 0;
    Qty qty = 0;
    std::uint64_t seq = 0; // 1, 2, 3, ... across the whole feed, set by Engine::process
    bool operator==(const FeedMsg&) const = default;
};

struct InstrumentConfig {
    std::uint16_t id = 0;
    std::string symbol;
    Price minPrice = 1;
    Price maxPrice = 1000;
    Price refPrice = 500; // auction tie-break before the first trade
};

// Full state of one resting or parked order, used to compare engines.
struct OrderView {
    OrderId id = 0;
    Side side = Side::Buy;
    OrdType ord = OrdType::Limit;
    Tif tif = Tif::Day;
    std::uint8_t flags = 0;
    Stp stp = Stp::None;
    std::uint32_t owner = 0;
    Price price = 0;
    Price stop = 0;
    Qty leaves = 0;
    Qty visible = 0;
    Qty display = 0;
    std::uint64_t stamp = 0; // priority stamp; lower is earlier
    bool operator==(const OrderView&) const = default;
};

struct BookView {
    Phase phase = Phase::Continuous;
    Price last = 0;
    std::vector<OrderView> bids; // best price first, then priority
    std::vector<OrderView> asks;
    std::vector<OrderView> stops; // entry order
    bool operator==(const BookView&) const = default;
};

// The visible book as a market data consumer sees it.
struct VisOrder {
    OrderId id = 0;
    Price price = 0;
    Qty qty = 0;
    bool operator==(const VisOrder&) const = default;
};
struct VisBook {
    std::vector<VisOrder> bids;
    std::vector<VisOrder> asks;
    bool operator==(const VisBook&) const = default;
};

struct AuctionResult {
    Price price = 0;
    Qty volume = 0;
    Qty imbalance = 0; // demand minus supply at the price
};

struct Output {
    std::vector<Event> events;
    std::vector<FeedMsg> feed;
    void clear() {
        events.clear();
        feed.clear();
    }
};

const char* to_string(Ev e);
const char* to_string(Reason r);
const char* to_string(OrdType o);
const char* to_string(Phase p);
std::string describe(const Event& e);
std::string describe(const Msg& m);

} // namespace tb
