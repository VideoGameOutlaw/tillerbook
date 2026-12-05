// Names for enums and one-line descriptions used by the CLI and the tests.
#include <string>

#include "tillerbook/types.hpp"

namespace tb {

const char* to_string(Ev e) {
    switch (e) {
    case Ev::Accepted: return "Accepted";
    case Ev::Rejected: return "Rejected";
    case Ev::Fill: return "Fill";
    case Ev::Cancelled: return "Cancelled";
    case Ev::Reduced: return "Reduced";
    case Ev::Replaced: return "Replaced";
    case Ev::Triggered: return "Triggered";
    case Ev::CancelRejected: return "CancelRejected";
    case Ev::ReplaceRejected: return "ReplaceRejected";
    case Ev::PhaseChanged: return "PhaseChanged";
    case Ev::Uncross: return "Uncross";
    }
    return "?";
}

const char* to_string(Reason r) {
    static const char* names[] = {"None",       "UnknownInstrument", "DuplicateId",  "MarketClosed", "BadQty",
                                  "BadPrice",   "BadFlags",          "AuctionPhase", "WouldCross",   "UnknownOrder",
                                  "NotReplaceable", "User",          "IocRemainder", "FokUnfilled",  "SelfTrade",
                                  "BadPhase",   "Capacity"};
    const auto i = static_cast<unsigned>(r);
    return i < sizeof(names) / sizeof(names[0]) ? names[i] : "?";
}

const char* to_string(OrdType o) {
    switch (o) {
    case OrdType::Limit: return "Limit";
    case OrdType::Market: return "Market";
    case OrdType::Stop: return "Stop";
    case OrdType::StopLimit: return "StopLimit";
    }
    return "?";
}

const char* to_string(Phase p) {
    switch (p) {
    case Phase::Continuous: return "Continuous";
    case Phase::Auction: return "Auction";
    case Phase::Halted: return "Halted";
    case Phase::Closed: return "Closed";
    }
    return "?";
}

std::string describe(const Event& e) {
    std::string s = to_string(e.kind);
    if (e.reason != Reason::None) s += std::string("(") + to_string(e.reason) + ")";
    s += " instr=" + std::to_string(e.instr) + " id=" + std::to_string(e.id) + (e.side == Side::Buy ? " B" : " S");
    if (e.other) s += " other=" + std::to_string(e.other);
    s += " px=" + std::to_string(e.price) + " qty=" + std::to_string(e.qty) + " leaves=" + std::to_string(e.leaves);
    return s;
}

std::string describe(const Msg& m) {
    std::string s;
    switch (m.type) {
    case MsgType::New:
        s = std::string("New ") + to_string(m.ord) + (m.side == Side::Buy ? " buy" : " sell");
        s += " tif=" + std::to_string(static_cast<int>(m.tif));
        if (m.flags & kPostOnly) s += " post-only";
        if (m.display) s += " display=" + std::to_string(m.display);
        if (m.stop) s += " stop=" + std::to_string(m.stop);
        s += " owner=" + std::to_string(m.owner) + " stp=" + std::to_string(static_cast<int>(m.stp));
        break;
    case MsgType::Cancel: s = "Cancel"; break;
    case MsgType::Replace: s = "Replace"; break;
    case MsgType::SetPhase: return std::string("SetPhase instr=") + std::to_string(m.instr) + " " + to_string(m.phase);
    }
    s += " instr=" + std::to_string(m.instr) + " id=" + std::to_string(m.id) + " px=" + std::to_string(m.price) +
         " qty=" + std::to_string(m.qty);
    return s;
}

} // namespace tb
