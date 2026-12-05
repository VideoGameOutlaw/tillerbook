#include "tillerbook/fix.hpp"

#include <cstdio>
#include <cstdint>
#include <string>
#include <utility>

namespace tb {

const char* to_string(FixError e) {
    static const char* names[] = {"None",     "Truncated",     "BadBeginString", "BadBodyLength",
                                  "BadChecksum", "BadField",   "TooManyFields",  "MissingTag",
                                  "BadValue", "UnknownSymbol", "UnsupportedMsgType", "DuplicateTag"};
    return names[static_cast<int>(e)];
}

namespace {

bool parse_uint(std::string_view s, std::uint64_t& v) {
    if (s.empty() || s.size() > 19) return false;
    v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return true;
}

unsigned checksum(std::string_view s) {
    unsigned sum = 0;
    for (char c : s) sum += static_cast<unsigned char>(c);
    return sum % 256;
}

} // namespace

FixError fix_parse(std::string_view raw, FixMessage& out) {
    out.count = 0;
    out.msgType = {};
    constexpr std::string_view begin = "8=FIX.4.4\x01";
    if (raw.size() < begin.size() || raw.substr(0, begin.size()) != begin) {
        return raw.size() < begin.size() ? FixError::Truncated : FixError::BadBeginString;
    }
    std::size_t pos = 0;
    std::size_t bodyStart = 0, checksumStart = 0;
    std::uint64_t bodyLen = 0;
    while (pos < raw.size()) {
        const std::size_t eq = raw.find('=', pos);
        const std::size_t soh = raw.find(kSoh, pos);
        if (soh == std::string_view::npos) return FixError::Truncated;
        if (eq == std::string_view::npos || eq > soh || eq == pos) return FixError::BadField;
        std::uint64_t tag = 0;
        if (!parse_uint(raw.substr(pos, eq - pos), tag) || tag == 0 || tag > 99999) return FixError::BadField;
        const std::string_view value = raw.substr(eq + 1, soh - eq - 1);
        if (value.empty()) return FixError::BadField;
        if (out.count == out.fields.size()) return FixError::TooManyFields;
        const std::size_t index = out.count;
        out.fields[out.count++] = FixField{static_cast<int>(tag), value};
        if (index == 1) {
            if (tag != 9 || !parse_uint(value, bodyLen)) return FixError::BadBodyLength;
            bodyStart = soh + 1;
        } else if (index == 2) {
            if (tag != 35) return FixError::BadField;
            out.msgType = value;
        } else if (tag == 10) {
            checksumStart = pos;
            if (soh + 1 != raw.size()) return FixError::BadField; // CheckSum must be last
            if (bodyLen != checksumStart - bodyStart) return FixError::BadBodyLength;
            std::uint64_t sum = 0;
            if (value.size() != 3 || !parse_uint(value, sum) || sum != checksum(raw.substr(0, checksumStart)))
                return FixError::BadChecksum;
            return FixError::None;
        }
        pos = soh + 1;
    }
    return FixError::Truncated;
}

bool fix_parse_price(std::string_view s, Price& ticks) {
    const std::size_t dot = s.find('.');
    const std::string_view whole = s.substr(0, dot);
    std::string_view frac = dot == std::string_view::npos ? std::string_view{} : s.substr(dot + 1);
    std::uint64_t w = 0;
    if (!parse_uint(whole, w) || w > 21'474'836) return false;
    while (frac.size() > 2 && frac.back() == '0') frac.remove_suffix(1);
    if (frac.size() > 2) return false; // finer than one tick
    std::uint64_t f = 0;
    if (!frac.empty()) {
        if (!parse_uint(frac, f)) return false;
        if (frac.size() == 1) f *= 10;
    } else if (dot != std::string_view::npos && dot + 1 != s.size()) {
        return false;
    }
    if (w * 100 + f > 0x7fffffffu) return false; // ticks must fit the engine's 32-bit prices
    ticks = static_cast<Price>(w * 100 + f);
    return true;
}

std::string fix_price(Price ticks) {
    const bool neg = ticks < 0;
    const std::uint64_t a = static_cast<std::uint64_t>(neg ? -ticks : ticks);
    std::string s = (neg ? "-" : "") + std::to_string(a / 100) + ".";
    const std::uint64_t f = a % 100;
    s += static_cast<char>('0' + f / 10);
    s += static_cast<char>('0' + f % 10);
    return s;
}

FixError fix_to_msg(const FixMessage& fm, const std::vector<InstrumentConfig>& instruments, Msg& m) {
    m = Msg{};
    auto need = [&](int tag) { return fm.get(tag); };
    auto u64 = [&](int tag, std::uint64_t& v) -> FixError {
        const std::string_view* f = need(tag);
        if (!f) return FixError::MissingTag;
        return parse_uint(*f, v) ? FixError::None : FixError::BadValue;
    };
    if (fm.msgType != "D" && fm.msgType != "F" && fm.msgType != "G") return FixError::UnsupportedMsgType;
    for (int tag : {1, 11, 18, 38, 40, 41, 44, 54, 55, 59, 99, 111, 8000})
        if (fm.occurrences(tag) > 1) return FixError::DuplicateTag;
    const std::string_view* sym = need(55);
    if (!sym) return FixError::MissingTag;
    const InstrumentConfig* inst = nullptr;
    for (const auto& c : instruments)
        if (c.symbol == *sym) inst = &c;
    if (!inst) return FixError::UnknownSymbol;
    m.instr = inst->id;
    const std::string_view* side = need(54);
    if (!side) return FixError::MissingTag;
    if (*side != "1" && *side != "2") return FixError::BadValue;
    m.side = *side == "1" ? Side::Buy : Side::Sell;
    std::uint64_t v = 0;
    FixError e;
    if (fm.msgType == "F") {
        m.type = MsgType::Cancel;
        if ((e = u64(41, v)) != FixError::None) return e;
        m.id = v;
        return FixError::None;
    }
    if (fm.msgType == "G") {
        m.type = MsgType::Replace;
        if ((e = u64(41, v)) != FixError::None) return e;
        m.id = v;
        if ((e = u64(38, v)) != FixError::None) return e;
        if (v > static_cast<std::uint64_t>(kMaxQty)) return FixError::BadValue;
        m.qty = static_cast<Qty>(v);
        const std::string_view* px = need(44);
        if (!px) return FixError::MissingTag;
        if (!fix_parse_price(*px, m.price)) return FixError::BadValue;
        return FixError::None;
    }
    m.type = MsgType::New;
    if ((e = u64(11, v)) != FixError::None) return e;
    m.id = v;
    if ((e = u64(38, v)) != FixError::None) return e;
    if (v > static_cast<std::uint64_t>(kMaxQty)) return FixError::BadValue;
    m.qty = static_cast<Qty>(v);
    const std::string_view* ot = need(40);
    if (!ot) return FixError::MissingTag;
    if (*ot == "1") m.ord = OrdType::Market;
    else if (*ot == "2") m.ord = OrdType::Limit;
    else if (*ot == "3") m.ord = OrdType::Stop;
    else if (*ot == "4") m.ord = OrdType::StopLimit;
    else return FixError::BadValue;
    if (m.ord == OrdType::Limit || m.ord == OrdType::StopLimit) {
        const std::string_view* px = need(44);
        if (!px) return FixError::MissingTag;
        if (!fix_parse_price(*px, m.price)) return FixError::BadValue;
    }
    if (m.ord == OrdType::Stop || m.ord == OrdType::StopLimit) {
        const std::string_view* px = need(99);
        if (!px) return FixError::MissingTag;
        if (!fix_parse_price(*px, m.stop)) return FixError::BadValue;
    }
    if (const std::string_view* tif = need(59)) {
        if (*tif == "0") m.tif = Tif::Day;
        else if (*tif == "3") m.tif = Tif::IOC;
        else if (*tif == "4") m.tif = Tif::FOK;
        else return FixError::BadValue;
    }
    if (const std::string_view* ei = need(18)) {
        if (ei->find('6') != std::string_view::npos) m.flags |= kPostOnly; // ParticipateDontInitiate
    }
    if (need(111)) {
        if ((e = u64(111, v)) != FixError::None) return e;
        if (v > static_cast<std::uint64_t>(kMaxQty)) return FixError::BadValue;
        m.display = static_cast<Qty>(v);
    }
    if (need(1)) {
        if ((e = u64(1, v)) != FixError::None || v > 0xFFFFFFFFu) return FixError::BadValue;
        m.owner = static_cast<std::uint32_t>(v);
    }
    if (need(8000)) { // user-defined: self-trade prevention mode 0..4
        if ((e = u64(8000, v)) != FixError::None || v > 4) return FixError::BadValue;
        m.stp = static_cast<Stp>(v);
    }
    return FixError::None;
}

std::string fix_build(std::string_view msgType, std::uint32_t seq, std::string_view sender, std::string_view target,
                      std::string_view body) {
    // SendingTime is derived from the sequence number so output stays deterministic.
    const std::uint32_t ms = seq;
    const std::uint32_t sec = 9 * 3600 + 30 * 60 + ms / 1000;
    char time[32];
    std::snprintf(time, sizeof time, "20260105-%02u:%02u:%02u.%03u", sec / 3600, (sec / 60) % 60, sec % 60, ms % 1000);
    std::string inner = "35=" + std::string(msgType) + kSoh + "49=" + std::string(sender) + kSoh + "56=" +
                        std::string(target) + kSoh + "34=" + std::to_string(seq) + kSoh + "52=" + time + kSoh +
                        std::string(body);
    std::string msg = std::string("8=FIX.4.4") + kSoh + "9=" + std::to_string(inner.size()) + kSoh + inner;
    const unsigned sum = checksum(msg);
    char cs[8];
    std::snprintf(cs, sizeof cs, "%03u", sum);
    msg += "10=";
    msg += cs;
    msg += kSoh;
    return msg;
}

namespace {
void field(std::string& s, int tag, std::string_view v) {
    s += std::to_string(tag);
    s += '=';
    s += v;
    s += kSoh;
}
} // namespace

std::string fix_from_msg(const Msg& m, const InstrumentConfig& c, std::uint32_t seq) {
    std::string b;
    const std::string side = m.side == Side::Buy ? "1" : "2";
    switch (m.type) {
    case MsgType::New: {
        field(b, 11, std::to_string(m.id));
        if (m.owner) field(b, 1, std::to_string(m.owner));
        field(b, 55, c.symbol);
        field(b, 54, side);
        field(b, 60, "20260105-09:30:00.000");
        field(b, 38, std::to_string(m.qty));
        static const char* ot[] = {"2", "1", "3", "4"};
        field(b, 40, ot[static_cast<int>(m.ord)]);
        if (m.ord == OrdType::Limit || m.ord == OrdType::StopLimit) field(b, 44, fix_price(m.price));
        if (m.ord == OrdType::Stop || m.ord == OrdType::StopLimit) field(b, 99, fix_price(m.stop));
        static const char* tif[] = {"0", "3", "4"};
        field(b, 59, tif[static_cast<int>(m.tif)]);
        if (m.flags & kPostOnly) field(b, 18, "6");
        if (m.display) field(b, 111, std::to_string(m.display));
        if (m.stp != Stp::None) field(b, 8000, std::to_string(static_cast<int>(m.stp)));
        return fix_build("D", seq, "SIMCLIENT", "TILLERBOOK", b);
    }
    case MsgType::Cancel:
        field(b, 41, std::to_string(m.id));
        field(b, 11, std::to_string(m.id) + "C");
        field(b, 55, c.symbol);
        field(b, 54, side);
        field(b, 60, "20260105-09:30:00.000");
        return fix_build("F", seq, "SIMCLIENT", "TILLERBOOK", b);
    case MsgType::Replace:
        field(b, 41, std::to_string(m.id));
        field(b, 11, std::to_string(m.id) + "R");
        field(b, 55, c.symbol);
        field(b, 54, side);
        field(b, 60, "20260105-09:30:00.000");
        field(b, 38, std::to_string(m.qty));
        field(b, 40, "2");
        field(b, 44, fix_price(m.price));
        return fix_build("G", seq, "SIMCLIENT", "TILLERBOOK", b);
    case MsgType::SetPhase: return {};
    }
    return {};
}

std::string fix_printable(std::string_view raw) {
    std::string s(raw);
    for (char& c : s)
        if (c == kSoh) c = '|';
    return s;
}

std::string FixReporter::render(const Event& e) {
    const InstrumentConfig* inst = nullptr;
    for (const auto& c : instruments_)
        if (c.id == e.instr) inst = &c;
    if (!inst) return {};
    std::string b;
    const std::string side = e.side == Side::Buy ? "1" : "2";
    if (e.kind == Ev::CancelRejected || e.kind == Ev::ReplaceRejected) {
        field(b, 37, e.id ? std::to_string(e.id) : "NONE");
        field(b, 11, std::to_string(e.id) + (e.kind == Ev::CancelRejected ? "C" : "R"));
        field(b, 41, std::to_string(e.id));
        field(b, 39, "8");
        field(b, 434, e.kind == Ev::CancelRejected ? "1" : "2");
        field(b, 102, e.reason == Reason::UnknownOrder ? "1" : "99");
        field(b, 58, to_string(e.reason));
        return fix_build("9", ++seq_, "TILLERBOOK", "SIMCLIENT", b);
    }
    char execType = 0, ordStatus = 0;
    State& st = state_[e.id];
    switch (e.kind) {
    case Ev::Accepted: execType = '0'; ordStatus = '0'; break;
    case Ev::Rejected: execType = '8'; ordStatus = '8'; break;
    case Ev::Fill:
        st.cum += e.qty;
        st.notional += static_cast<U128>(e.qty) * static_cast<std::uint64_t>(e.price);
        execType = 'F';
        ordStatus = e.leaves ? '1' : '2';
        break;
    case Ev::Cancelled: execType = '4'; ordStatus = '4'; break;
    case Ev::Reduced: execType = 'D'; ordStatus = st.cum ? '1' : '0'; break;
    case Ev::Replaced: execType = '5'; ordStatus = st.cum ? '1' : '0'; break;
    case Ev::Triggered: execType = 'L'; ordStatus = '0'; break;
    default: state_.erase(e.id); return {};
    }
    field(b, 37, std::to_string(e.id));
    field(b, 11, std::to_string(e.id));
    field(b, 17, std::to_string(++execId_));
    field(b, 150, std::string(1, execType));
    field(b, 39, std::string(1, ordStatus));
    field(b, 55, inst->symbol);
    field(b, 54, side);
    if (e.kind == Ev::Fill) {
        field(b, 31, fix_price(e.price));
        field(b, 32, std::to_string(e.qty));
    }
    if (e.kind == Ev::Accepted || e.kind == Ev::Replaced) field(b, 38, std::to_string(e.qty));
    field(b, 151, std::to_string(e.leaves));
    field(b, 14, std::to_string(st.cum));
    field(b, 6, fix_price(st.cum ? static_cast<Price>(st.notional / static_cast<std::uint64_t>(st.cum)) : 0)); // floor
    if (e.reason != Reason::None) field(b, 58, to_string(e.reason));
    std::string out = fix_build("8", ++seq_, "TILLERBOOK", "SIMCLIENT", b);
    const bool terminal = e.kind == Ev::Rejected || e.kind == Ev::Cancelled || (e.kind == Ev::Fill && e.leaves == 0);
    if (terminal) state_.erase(e.id);
    return out;
}

} // namespace tb
