// The fast matching engine: price ladders, intrusive order lists, an object pool and an
// open-addressing id index. Deterministic: the same input messages give the same output.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "tillerbook/types.hpp"

namespace tb {

class Engine {
public:
    // Throws std::invalid_argument for an unusable instrument table: duplicate ids, a minimum
    // price below 1 (0 marks "no trade yet"), a maximum above 2^31-1 or a range over 2^24 ticks.
    explicit Engine(std::vector<InstrumentConfig> instruments, std::size_t maxOrders = 1u << 20);

    // Appends the execution reports and feed messages caused by `m` to `out`.
    void process(const Msg& m, Output& out);

    BookView view(std::uint16_t instr) const;
    VisBook visible(std::uint16_t instr) const;
    AuctionResult indicative(std::uint16_t instr) const;
    const std::vector<InstrumentConfig>& instruments() const { return configs_; }
    std::size_t live_orders() const { return live_; }

    // Returns an empty string when every structural invariant holds, else a description.
    std::string check_invariants() const;

    std::vector<std::uint8_t> snapshot() const;
    // Replaces the whole state with a snapshot taken from an engine with the same instruments.
    // A snapshot that fails validation returns false and leaves the engine empty.
    bool restore(std::span<const std::uint8_t> bytes);

private:
    static constexpr std::uint32_t kNil = 0xFFFFFFFFu;

    struct Node {
        OrderId id;
        std::uint64_t stamp;
        std::uint32_t leaves, visible, display, owner;
        std::int32_t price, stop;
        std::uint32_t prev, next;
        std::uint16_t book;
        Side side;
        OrdType ord;
        Tif tif;
        Stp stp;
        std::uint8_t flags;
        std::uint8_t parked; // 1 while waiting in the stop list
    };
    struct Level {
        std::uint32_t head = kNil, tail = kNil;
        std::uint64_t vis = 0, tot = 0;
        std::uint32_t count = 0;
    };
    struct Ladder {
        std::vector<Level> levels;
        std::vector<std::uint64_t> bits; // non-empty levels
        std::int64_t best = -1;          // index of best level, -1 if empty
    };
    // Count of parked stops per trigger price, with a bitmap, for each side. Its best entry is
    // the lowest buy trigger and the highest sell trigger, so "can any stop fire?" is O(1).
    struct StopIndex {
        std::vector<std::uint32_t> count;
        std::vector<std::uint64_t> bits;
        std::int64_t best = -1;
    };
    struct Book {
        InstrumentConfig cfg;
        Phase phase = Phase::Continuous;
        Price last = 0;
        // Lowest and highest trade price since the stops were last evaluated; a stop is elected
        // when any of those trades printed at or through its trigger, not only the final one.
        Price tradeLo = 0, tradeHi = 0;
        Ladder side[2];
        std::uint32_t stopHead = kNil, stopTail = kNil, stopCount = 0;
        StopIndex stopIdx[2];
        bool stopsDirty = false;
    };

    // id index: linear probing with backward-shift deletion, no tombstones
    std::uint32_t find(OrderId id) const;
    void index_insert(OrderId id, std::uint32_t n);
    void index_erase(OrderId id);

    std::uint32_t alloc_node();
    void free_node(std::uint32_t n);
    Book* book_for(std::uint16_t instr);
    const Book* book_for(std::uint16_t instr) const;

    void on_new(const Msg& m, Output& out);
    void on_cancel(const Msg& m, Output& out);
    void on_replace(const Msg& m, Output& out);
    void on_phase(const Msg& m, Output& out);

    void aggress(Book& b, std::uint32_t n, Output& out);
    bool fok_ok(const Book& b, const Node& o) const;
    void rest(Book& b, std::uint32_t n, Output& out, bool announce);
    void link_tail(Book& b, std::uint32_t n);
    void unlink(Book& b, std::uint32_t n);
    void refresh(Book& b, std::uint32_t n, Output& out);
    void cancel_resting(Book& b, std::uint32_t n, Reason why, Output& out);
    void run_stops(Book& b, Output& out);
    void uncross(Book& b, Output& out);
    void fill_resting(Book& b, std::uint32_t r, std::uint32_t q, OrderId other, Price px, Output& out);
    AuctionResult equilibrium(const Book& b) const;
    void stop_link(Book& b, std::uint32_t n);
    void stop_unlink(Book& b, std::uint32_t n);
    bool any_stop_elected(const Book& b) const;
    static std::int64_t scan_bits(const std::vector<std::uint64_t>& bits, std::int64_t n, bool down, std::int64_t from);
    static void note_trade(Book& b, Price px);
    bool restore_impl(std::span<const std::uint8_t> bytes);
    void clear_state();
    std::int64_t next_level(const Ladder& l, Side s, std::int64_t from) const;
    bool crosses_opposite(const Book& b, Side s, Price px) const;
    Price level_price(const Book& b, std::int64_t idx) const { return b.cfg.minPrice + idx; }
    void emit(Output& out, Ev k, Reason r, const Node& n, Price px, Qty q, Qty leaves, OrderId other = 0) const;

    std::vector<InstrumentConfig> configs_;
    std::vector<Book> books_;
    std::vector<std::int32_t> bookIndex_; // instrument id -> books_ index or -1
    std::vector<Node> pool_;
    std::uint32_t freeHead_ = kNil;
    std::vector<OrderId> keys_;
    std::vector<std::uint32_t> vals_;
    std::uint64_t mask_ = 0;
    std::uint64_t stamp_ = 0;
    std::uint64_t feedSeq_ = 0; // last feed sequence number handed out
    std::size_t live_ = 0;
};

} // namespace tb
