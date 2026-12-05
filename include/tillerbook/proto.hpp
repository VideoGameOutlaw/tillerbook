// Binary order-entry protocol, binary output encoding and the journal file format.
//
// Every input message starts with a type byte and a total-length byte, then fixed
// little-endian fields. See README "Binary protocol" for the layouts.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "tillerbook/bytes.hpp"
#include "tillerbook/types.hpp"

namespace tb {

inline constexpr std::uint8_t kLenNew = 37, kLenCancel = 13, kLenReplace = 21, kLenPhase = 5;

void encode_msg(const Msg& m, std::vector<std::uint8_t>& out);
// Decodes one message. Returns false on a short buffer, a wrong length or an out-of-range enum.
bool decode_msg(ByteReader& r, Msg& m);

void encode_event(const Event& e, std::vector<std::uint8_t>& out);
void encode_feed(const FeedMsg& f, std::vector<std::uint8_t>& out);

struct Journal {
    std::vector<InstrumentConfig> instruments;
    std::vector<Msg> messages;
};
std::vector<std::uint8_t> write_journal(const Journal& j);
bool read_journal(std::span<const std::uint8_t> bytes, Journal& j, std::string& error);

std::uint64_t fnv1a(std::span<const std::uint8_t> bytes, std::uint64_t h = 0xcbf29ce484222325ULL);

} // namespace tb
