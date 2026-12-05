// The ITCH-like feed consumer: rebuilds the visible book from Add/Execute/Cancel/Delete/Replace.
#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <unordered_map>

#include "tillerbook/types.hpp"

namespace tb {

class BookBuilder {
public:
    // Returns false (and sets error()) when a message does not fit the current book or its
    // sequence number is not exactly one more than the previous message's (gap, duplicate or
    // reordering). After a failure the builder is out of step and should be rebuilt.
    bool apply(const FeedMsg& f);
    VisBook book(std::uint16_t instr) const;
    const std::string& error() const { return error_; }
    std::size_t size() const { return orders_.size(); }

private:
    struct Entry {
        std::uint16_t instr;
        Side side;
        Price price;
        Qty qty;
        std::uint64_t seq;
    };
    std::unordered_map<OrderId, Entry> orders_;
    std::uint64_t seq_ = 0;
    std::string error_;
};

} // namespace tb
