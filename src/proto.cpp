#include "tillerbook/proto.hpp"

#include <cstdint>
#include <string>

namespace tb {

void encode_msg(const Msg& m, std::vector<std::uint8_t>& out) {
    ByteWriter w{out};
    w.u8(static_cast<std::uint8_t>(m.type));
    switch (m.type) {
    case MsgType::New:
        w.u8(kLenNew);
        w.u16(m.instr);
        w.u8(static_cast<std::uint8_t>(m.side));
        w.u8(static_cast<std::uint8_t>(m.ord));
        w.u8(static_cast<std::uint8_t>(m.tif));
        w.u8(m.flags);
        w.u8(static_cast<std::uint8_t>(m.stp));
        w.u64(m.id);
        w.u32(m.owner);
        w.u32(static_cast<std::uint64_t>(m.qty));
        w.u32(static_cast<std::uint64_t>(m.display));
        w.i32(m.price);
        w.i32(m.stop);
        break;
    case MsgType::Cancel:
        w.u8(kLenCancel);
        w.u16(m.instr);
        w.u8(static_cast<std::uint8_t>(m.side));
        w.u64(m.id);
        break;
    case MsgType::Replace:
        w.u8(kLenReplace);
        w.u16(m.instr);
        w.u8(static_cast<std::uint8_t>(m.side));
        w.u64(m.id);
        w.u32(static_cast<std::uint64_t>(m.qty));
        w.i32(m.price);
        break;
    case MsgType::SetPhase:
        w.u8(kLenPhase);
        w.u16(m.instr);
        w.u8(static_cast<std::uint8_t>(m.phase));
        break;
    }
}

bool decode_msg(ByteReader& r, Msg& m) {
    m = Msg{};
    const std::uint8_t type = r.u8();
    const std::uint8_t len = r.u8();
    if (!r.ok) return false;
    switch (type) {
    case 1: {
        if (len != kLenNew) return false;
        m.type = MsgType::New;
        m.instr = r.u16();
        const std::uint8_t side = r.u8(), ord = r.u8(), tif = r.u8();
        m.flags = r.u8();
        const std::uint8_t stp = r.u8();
        if (side > 1 || ord > 3 || tif > 2 || stp > 4) return false;
        m.side = static_cast<Side>(side);
        m.ord = static_cast<OrdType>(ord);
        m.tif = static_cast<Tif>(tif);
        m.stp = static_cast<Stp>(stp);
        m.id = r.u64();
        m.owner = r.u32();
        m.qty = r.u32();
        m.display = r.u32();
        m.price = r.i32();
        m.stop = r.i32();
        return r.ok;
    }
    case 2: {
        if (len != kLenCancel) return false;
        m.type = MsgType::Cancel;
        m.instr = r.u16();
        const std::uint8_t side = r.u8();
        if (side > 1) return false;
        m.side = static_cast<Side>(side);
        m.id = r.u64();
        return r.ok;
    }
    case 3: {
        if (len != kLenReplace) return false;
        m.type = MsgType::Replace;
        m.instr = r.u16();
        const std::uint8_t side = r.u8();
        if (side > 1) return false;
        m.side = static_cast<Side>(side);
        m.id = r.u64();
        m.qty = r.u32();
        m.price = r.i32();
        return r.ok;
    }
    case 4: {
        if (len != kLenPhase) return false;
        m.type = MsgType::SetPhase;
        m.instr = r.u16();
        const std::uint8_t ph = r.u8();
        if (ph > 3) return false;
        m.phase = static_cast<Phase>(ph);
        return r.ok;
    }
    default: return false;
    }
}

void encode_event(const Event& e, std::vector<std::uint8_t>& out) {
    ByteWriter w{out};
    w.u8('E');
    w.u8(static_cast<std::uint8_t>(e.kind));
    w.u8(static_cast<std::uint8_t>(e.reason));
    w.u8(static_cast<std::uint8_t>(e.side));
    w.u16(e.instr);
    w.u64(e.id);
    w.u64(e.other);
    w.i64(e.price);
    w.i64(e.qty);
    w.i64(e.leaves);
}

void encode_feed(const FeedMsg& f, std::vector<std::uint8_t>& out) {
    ByteWriter w{out};
    w.u8('F');
    w.u64(f.seq);
    w.u8(static_cast<std::uint8_t>(f.type));
    w.u8(static_cast<std::uint8_t>(f.side));
    w.u16(f.instr);
    w.u64(f.id);
    w.i64(f.price);
    w.i64(f.qty);
}

namespace {
constexpr std::uint32_t kJournalMagic = 0x314a4254; // "TBJ1"
}

std::vector<std::uint8_t> write_journal(const Journal& j) {
    std::vector<std::uint8_t> out;
    ByteWriter w{out};
    w.u32(kJournalMagic);
    w.u16(j.instruments.size());
    for (const auto& c : j.instruments) {
        w.u16(c.id);
        w.i64(c.minPrice);
        w.i64(c.maxPrice);
        w.i64(c.refPrice);
        w.u8(c.symbol.size());
        for (char ch : c.symbol) w.u8(static_cast<unsigned char>(ch));
    }
    for (const auto& m : j.messages) encode_msg(m, out);
    return out;
}

bool read_journal(std::span<const std::uint8_t> bytes, Journal& j, std::string& error) {
    ByteReader r{bytes};
    j = Journal{};
    if (r.u32() != kJournalMagic) {
        error = "not a journal (bad magic)";
        return false;
    }
    const std::uint16_t n = r.u16();
    for (std::uint16_t i = 0; i < n && r.ok; ++i) {
        InstrumentConfig c;
        c.id = r.u16();
        c.minPrice = r.i64();
        c.maxPrice = r.i64();
        c.refPrice = r.i64();
        const std::uint8_t len = r.u8();
        for (std::uint8_t k = 0; k < len && r.ok; ++k) c.symbol.push_back(static_cast<char>(r.u8()));
        if (c.minPrice < 1 || c.maxPrice < c.minPrice || c.maxPrice - c.minPrice > (1 << 24) || c.maxPrice > 0x7fffffff) {
            error = "instrument " + std::to_string(c.id) + " has an unusable price range";
            return false;
        }
        j.instruments.push_back(c);
    }
    if (!r.ok) {
        error = "truncated journal header";
        return false;
    }
    while (!r.done()) {
        Msg m;
        if (!decode_msg(r, m)) {
            error = "bad message at byte " + std::to_string(r.pos);
            return false;
        }
        j.messages.push_back(m);
    }
    return true;
}

std::uint64_t fnv1a(std::span<const std::uint8_t> bytes, std::uint64_t h) {
    for (std::uint8_t b : bytes) {
        h ^= b;
        h *= 0x100000001b3ULL;
    }
    return h;
}

} // namespace tb
