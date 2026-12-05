#include "tillerbook/session.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "tillerbook/engine.hpp"
#include "tillerbook/fix.hpp"
#include "tillerbook/sim.hpp"

namespace tb {

namespace {

std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        o += c;
    }
    return o;
}

struct Recorder {
    Engine eng;
    FixReporter rep;
    InstrumentConfig cfg;
    std::uint32_t fixSeq = 0;
    std::string json;
    bool first = true;
    Output out;

    explicit Recorder(const InstrumentConfig& c) : eng({c}, 1u << 14), rep({c}), cfg(c) {}

    std::string levels(const std::vector<OrderView>& orders) {
        std::vector<std::array<Qty, 3>> lv; // price, displayed qty, orders
        for (const auto& o : orders) {
            if (!lv.empty() && lv.back()[0] == o.price) {
                lv.back()[1] += o.visible;
                lv.back()[2] += 1;
            } else {
                if (lv.size() == 10) break;
                lv.push_back({o.price, o.visible, 1});
            }
        }
        std::string s = "[";
        for (std::size_t i = 0; i < lv.size(); ++i)
            s += (i ? ",[" : "[") + std::to_string(lv[i][0]) + "," + std::to_string(lv[i][1]) + "," +
                 std::to_string(lv[i][2]) + "]";
        return s + "]";
    }

    std::string auction(const BookView& v) {
        const AuctionResult r = eng.indicative(cfg.id);
        std::map<Price, std::pair<Qty, Qty>> at; // price -> bid qty, ask qty (incl. hidden)
        for (const auto& o : v.bids) at[o.price].first += o.leaves;
        for (const auto& o : v.asks) at[o.price].second += o.leaves;
        if (at.empty()) return "null";
        std::string s = "{\"price\":" + std::to_string(r.price) + ",\"volume\":" + std::to_string(r.volume) +
                        ",\"imbalance\":" + std::to_string(r.imbalance) + ",\"curve\":[";
        // cumulative demand counts bids at or above p, supply counts asks at or below p
        std::vector<Price> prices;
        for (const auto& [p, q] : at) prices.push_back(p);
        bool firstPoint = true;
        for (Price p : prices) {
            Qty d = 0, sup = 0;
            for (const auto& [q, pr] : at) {
                if (q >= p) d += pr.first;
                if (q <= p) sup += pr.second;
            }
            s += (firstPoint ? "[" : ",[") + std::to_string(p) + "," + std::to_string(d) + "," + std::to_string(sup) + "]";
            firstPoint = false;
        }
        return s + "]}";
    }

    void step(const Msg& m, const std::string& label) {
        out.clear();
        std::string fixIn = fix_from_msg(m, cfg, ++fixSeq);
        eng.process(m, out);
        std::vector<std::string> fixOut;
        std::string trades = "[";
        bool firstTrade = true;
        for (const Event& e : out.events) {
            std::string f = rep.render(e);
            if (!f.empty() && fixOut.size() < 6) fixOut.push_back(fix_printable(f));
            // one print per match: the second report of each pair carries the resting side
            if (e.kind == Ev::Fill) {
                const bool restingReport = &e != out.events.data() && (&e - 1)->kind == Ev::Fill &&
                                           (&e - 1)->other == e.id && (&e - 1)->id == e.other;
                if (restingReport) {
                    const Side aggressor = (&e - 1)->side;
                    const bool auctionPrint = out.events.front().kind == Ev::Uncross;
                    trades += (firstTrade ? "[" : ",[") + std::to_string(e.price) + "," + std::to_string(e.qty) + ",\"" +
                              (auctionPrint ? "X" : aggressor == Side::Buy ? "B" : "S") + "\"]";
                    firstTrade = false;
                }
            }
        }
        trades += "]";
        const BookView v = eng.view(cfg.id);
        std::string f = first ? "" : ",\n";
        first = false;
        f += "{\"label\":\"" + esc(label) + "\",\"phase\":\"" + to_string(v.phase) + "\",\"last\":" +
             std::to_string(v.last) + ",\"bids\":" + levels(v.bids) + ",\"asks\":" + levels(v.asks) +
             ",\"trades\":" + trades + ",\"fixIn\":\"" + esc(fix_printable(fixIn)) + "\",\"fixOut\":[";
        for (std::size_t i = 0; i < fixOut.size(); ++i) f += (i ? ",\"" : "\"") + esc(fixOut[i]) + "\"";
        f += "]";
        if (v.phase == Phase::Auction) f += ",\"auction\":" + auction(v);
        f += "}";
        json += f;
    }
};

std::string label_for(const Msg& m) {
    auto px = [](Price p) { return fix_price(p); };
    const char* side = m.side == Side::Buy ? "buy" : "sell";
    switch (m.type) {
    case MsgType::SetPhase: return std::string("Phase -> ") + to_string(m.phase);
    case MsgType::Cancel: return "Cancel #" + std::to_string(m.id);
    case MsgType::Replace: return "Replace #" + std::to_string(m.id) + " " + std::to_string(m.qty) + " @ " + px(m.price);
    case MsgType::New: break;
    }
    std::string s = "#" + std::to_string(m.id) + " " + side + " " + std::to_string(m.qty) + " ";
    switch (m.ord) {
    case OrdType::Market: s += "market"; break;
    case OrdType::Limit: s += "@ " + px(m.price); break;
    case OrdType::Stop: s += "stop " + px(m.stop); break;
    case OrdType::StopLimit: s += "stop " + px(m.stop) + " limit " + px(m.price); break;
    }
    if (m.tif == Tif::IOC) s += " IOC";
    if (m.tif == Tif::FOK) s += " FOK";
    if (m.flags & kPostOnly) s += " post-only";
    if (m.display) s += " iceberg " + std::to_string(m.display);
    return s;
}

} // namespace

std::string record_session_json(std::uint64_t seed) {
    const InstrumentConfig cfg{1, "SIM.ALDER", 1, 20000, 10000};
    Recorder rec(cfg);
    Rng rng(seed);
    OrderId nextId = 100000;
    auto phase = [&](Phase p) {
        Msg m;
        m.type = MsgType::SetPhase;
        m.instr = cfg.id;
        m.phase = p;
        rec.step(m, label_for(m));
    };
    auto call_orders = [&](int n, Price centre) {
        for (int i = 0; i < n; ++i) {
            Msg m;
            m.instr = cfg.id;
            m.id = nextId++;
            m.side = rng.chance(50) ? Side::Buy : Side::Sell;
            const std::int64_t spread = rng.below(24);
            m.price = m.side == Side::Buy ? centre - 14 + spread : centre - 10 + spread;
            const std::int64_t q = rng.below(40);
            m.qty = 5 + q * 5;
            m.owner = static_cast<std::uint32_t>(1 + rng.below(20));
            rec.step(m, label_for(m));
        }
    };
    auto continuous = [&](Flow& flow, int n) {
        for (int i = 0; i < n; ++i) {
            Msg m = flow.next();
            if (m.type == MsgType::New) m.id += 500000; // keep flow ids apart from call-phase ids
            rec.step(m, label_for(m));
            flow.observe(rec.out.events);
        }
    };
    rec.json = "{\"instrument\":\"" + cfg.symbol + "\",\"tick\":0.01,\"note\":\"Simulated session with an invented "
               "instrument. No real market data.\",\"frames\":[\n";
    phase(Phase::Auction);
    call_orders(70, 10000);
    phase(Phase::Continuous);
    FlowConfig fc;
    fc.instruments = {cfg};
    fc.instruments[0].refPrice = rec.eng.view(cfg.id).last ? rec.eng.view(cfg.id).last : 10000;
    fc.allowPhases = false;
    fc.invalidPercent = 1;
    fc.owners = 30;
    fc.maxQty = 50;
    fc.maxLive = 120;
    Flow flow(fc, seed ^ 0x5eed);
    continuous(flow, 450);
    phase(Phase::Halted);
    phase(Phase::Auction);
    call_orders(36, rec.eng.view(cfg.id).last ? rec.eng.view(cfg.id).last : 10000);
    phase(Phase::Continuous);
    continuous(flow, 300);
    phase(Phase::Auction);
    call_orders(40, rec.eng.view(cfg.id).last ? rec.eng.view(cfg.id).last : 10000);
    phase(Phase::Closed);
    rec.json += "\n]}\n";
    return rec.json;
}

} // namespace tb
