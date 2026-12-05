// A slow matcher written to be obviously correct: plain vectors and linear scans, no
// indexes and no incremental aggregates. The differential tester compares it with Engine.
#pragma once

#include <cstdint>
#include <vector>

#include "tillerbook/types.hpp"

namespace tb {

class Reference {
public:
    explicit Reference(std::vector<InstrumentConfig> instruments);
    void process(const Msg& m, std::vector<Event>& out);
    BookView view(std::uint16_t instr) const;
    AuctionResult equilibrium(std::uint16_t instr) const;

private:
    struct RBook {
        InstrumentConfig cfg;
        Phase phase = Phase::Continuous;
        Price last = 0;
        std::vector<Price> prints; // trade prices since the stops were last evaluated
        std::vector<OrderView> bids, asks, stops;
    };
    RBook* book(std::uint16_t instr);
    const RBook* book(std::uint16_t instr) const;
    bool id_live(OrderId id) const;
    static int best(const std::vector<OrderView>& v, Side s);
    static AuctionResult equilibrium(const RBook& b);
    void on_new(const Msg& m, std::vector<Event>& out);
    void on_cancel(const Msg& m, std::vector<Event>& out);
    void on_replace(const Msg& m, std::vector<Event>& out);
    void on_phase(const Msg& m, std::vector<Event>& out);
    void aggress(RBook& b, OrderView o, std::vector<Event>& out);
    bool fok_ok(const RBook& b, const OrderView& o) const;
    void rest(RBook& b, OrderView o);
    void fill_resting(RBook& b, std::vector<OrderView>& side, int i, Qty q, OrderId other, Price px,
                      std::vector<Event>& out);
    void run_stops(RBook& b, std::vector<Event>& out);
    void uncross(RBook& b, std::vector<Event>& out);
    static Event ev(Ev k, Reason r, const RBook& b, const OrderView& o, Price px, Qty q, Qty leaves, OrderId other = 0);

    std::vector<RBook> books_;
    std::uint64_t stamp_ = 0;
};

} // namespace tb
