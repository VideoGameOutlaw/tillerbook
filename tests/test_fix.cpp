// FIX subset: framing validation, field mapping, price conversion and execution reports.
#include <cstdint>
#include <string>

#include "check.hpp"
#include "tillerbook/fix.hpp"

using namespace th;
using tb::FixError;
using tb::FixMessage;

namespace {
std::string soh(std::string s) {
    for (char& c : s)
        if (c == '|') c = tb::kSoh;
    return s;
}
// Body length 113 and checksum 110 were computed independently of this library.
const std::string kGood = soh("8=FIX.4.4|9=113|35=D|49=SIMCLIENT|56=TILLERBOOK|34=7|52=20260105-09:30:00.007|"
                              "11=42|55=SIM.ALDER|54=1|38=150|40=2|44=101.25|59=0|10=110|");
} // namespace

static void framing() {
    FixMessage fm;
    CHECK(tb::fix_parse(kGood, fm) == FixError::None);
    CHECK(fm.msgType == "D");
    CHECK(*fm.get(44) == "101.25");
    std::string bad = kGood;
    bad[bad.size() - 2] = '1'; // checksum 111
    CHECK(tb::fix_parse(bad, fm) == FixError::BadChecksum);
    bad = kGood;
    bad.replace(bad.find("9=113"), 5, "9=112");
    CHECK(tb::fix_parse(bad, fm) == FixError::BadBodyLength);
    CHECK(tb::fix_parse(kGood.substr(0, 40), fm) == FixError::Truncated);
    bad = kGood;
    bad.replace(0, 9, "8=FIX.4.2");
    CHECK(tb::fix_parse(bad, fm) == FixError::BadBeginString);
    bad = kGood;
    bad.replace(bad.find("38=150"), 6, "38=1x0");
    // the body length still matches but the checksum does not
    CHECK(tb::fix_parse(bad, fm) == FixError::BadChecksum);
    CHECK(tb::fix_parse(soh("8=FIX.4.4|9=5|35=D|=1|10=000|"), fm) == FixError::BadField);
    CHECK(tb::fix_parse(kGood + "x", fm) == FixError::BadField);
}

static void mapping() {
    FixMessage fm;
    Msg m;
    CHECK(tb::fix_parse(kGood, fm) == FixError::None);
    CHECK(tb::fix_to_msg(fm, instruments(), m) == FixError::None);
    CHECK(m.type == MsgType::New);
    CHECK_EQ(m.id, 42u);
    CHECK_EQ(m.price, 10125);
    CHECK_EQ(m.qty, 150);
    CHECK(m.side == Side::Buy && m.ord == OrdType::Limit && m.tif == Tif::Day);

    // every request type round-trips through text
    std::vector<Msg> samples;
    Msg a = limit(9001, Side::Sell, 777, 40, Tif::Day);
    a.display = 5;
    a.owner = 12;
    a.stp = Stp::CancelBoth;
    samples.push_back(a);
    Msg b = limit(9002, Side::Buy, 12, 3, Tif::IOC);
    b.ord = OrdType::StopLimit;
    b.stop = 15;
    samples.push_back(b);
    Msg c = market(9003, Side::Buy, 8, Tif::FOK);
    samples.push_back(c);
    Msg d = limit(9004, Side::Buy, 500, 1);
    d.flags = kPostOnly;
    samples.push_back(d);
    samples.push_back(cancel(9001));
    samples.push_back(replace(9004, 501, 2));
    std::uint32_t seq = 1;
    for (const Msg& s : samples) {
        const std::string text = tb::fix_from_msg(s, instruments()[0], seq++);
        Msg back;
        CHECK(tb::fix_parse(text, fm) == FixError::None);
        CHECK(tb::fix_to_msg(fm, instruments(), back) == FixError::None);
        Msg want = s;
        if (want.type == MsgType::Cancel) want.side = Side::Buy;
        CHECK(back == want);
    }

    auto parse_body = [&](const std::string& body) {
        const std::string text = tb::fix_build("D", 1, "A", "B", soh(body));
        CHECK(tb::fix_parse(text, fm) == FixError::None);
        return tb::fix_to_msg(fm, instruments(), m);
    };
    CHECK(parse_body("11=1|54=1|38=5|40=2|44=1.00|") == FixError::MissingTag);
    CHECK(parse_body("11=1|55=NOPE|54=1|38=5|40=2|44=1.00|") == FixError::UnknownSymbol);
    CHECK(parse_body("11=1|55=SIM.ALDER|54=1|38=5|40=2|44=1.005|") == FixError::BadValue);
    CHECK(parse_body("11=1|55=SIM.ALDER|54=3|38=5|40=2|44=1.00|") == FixError::BadValue);
    CHECK(parse_body("11=1|55=SIM.ALDER|54=1|38=5|40=2|") == FixError::MissingTag);
    // a repeated tag is ambiguous (which quantity?) and must not silently take the first value
    CHECK(parse_body("11=1|55=SIM.ALDER|54=1|38=5|38=999999|40=2|44=1.00|") == FixError::DuplicateTag);
    CHECK(parse_body("11=1|55=SIM.ALDER|54=1|38=5|40=2|44=1.00|55=SIM.BIRCH|") == FixError::DuplicateTag);
    // tags the subset does not read, such as a parties repeating group, may repeat
    CHECK(parse_body("11=1|55=SIM.ALDER|54=1|38=5|40=2|44=1.00|453=2|448=A|452=3|448=B|452=3|") == FixError::None);
    CHECK(parse_body("41=1|11=2|55=SIM.ALDER|54=1|38=1000000001|40=2|44=1.00|") == FixError::BadValue);
    const std::string order = tb::fix_build("8", 1, "A", "B", soh("37=1|55=SIM.ALDER|54=1|"));
    CHECK(tb::fix_parse(order, fm) == FixError::None);
    CHECK(tb::fix_to_msg(fm, instruments(), m) == FixError::UnsupportedMsgType);
}

static void prices() {
    Price p = 0;
    CHECK(tb::fix_parse_price("101.5", p) && p == 10150);
    CHECK(tb::fix_parse_price("0.01", p) && p == 1);
    CHECK(tb::fix_parse_price("7", p) && p == 700);
    CHECK(tb::fix_parse_price("1.230", p) && p == 123);
    CHECK(!tb::fix_parse_price("1.2.3", p));
    CHECK(!tb::fix_parse_price("-1", p));
    CHECK(!tb::fix_parse_price("", p));
    CHECK(tb::fix_parse_price("21474836.47", p) && p == 2147483647); // the largest engine price
    CHECK(!tb::fix_parse_price("21474836.48", p));
    CHECK(!tb::fix_parse_price("99999999999999999999", p));
    CHECK(tb::fix_price(10125) == "101.25");
    CHECK(tb::fix_price(5) == "0.05");
}

static void execution_reports() {
    Engine e(instruments());
    tb::FixReporter rep(instruments());
    std::vector<std::string> out;
    for (const Msg& m : {limit(1, Side::Sell, 100, 10), limit(2, Side::Sell, 101, 10), limit(3, Side::Buy, 101, 15)})
        for (const Event& ev : run(e, m)) out.push_back(rep.render(ev));
    // reports: ack 1, ack 2, ack 3, fill 3 (5 left), fill 1 (done), fill 3 (done), fill 2 (5 left)
    CHECK_EQ(out.size(), 7u);
    FixMessage fm;
    CHECK(tb::fix_parse(out[6], fm) == FixError::None);
    CHECK(fm.msgType == "8");
    CHECK(*fm.get(37) == "2");
    CHECK(*fm.get(150) == "F");
    CHECK(*fm.get(39) == "1");
    CHECK(*fm.get(151) == "5");
    CHECK(*fm.get(31) == "1.01");
    CHECK(tb::fix_parse(out[5], fm) == FixError::None);
    CHECK(*fm.get(37) == "3");
    CHECK(*fm.get(39) == "2");
    CHECK(*fm.get(14) == "15");
    CHECK(*fm.get(6) == "1.00"); // (10*100 + 5*101) / 15 = 100.33 ticks, floored
    const std::string rej = rep.render(run(e, cancel(99))[0]);
    CHECK(tb::fix_parse(rej, fm) == FixError::None);
    CHECK(fm.msgType == "9");

    // cumulative notional of a long-lived order passes 2^63 (six fills of 10^9 at the top
    // price); the average price must stay exact instead of wrapping negative
    const tb::InstrumentConfig wide{1, "SIM.WIDE", 1, 2147483647, 5};
    tb::FixReporter big({wide});
    std::string last;
    for (int i = 0; i < 6; ++i)
        last = big.render(Event{Ev::Fill, Reason::None, Side::Buy, 1, 9, 8, 2147483647, 1000000000, 1});
    CHECK(tb::fix_parse(last, fm) == FixError::None);
    CHECK(*fm.get(14) == "6000000000");
    CHECK(*fm.get(6) == "21474836.47");
}

// Mutated and random input must give a clean error code, never a crash (run under ASan).
static void parser_robustness() {
    FixMessage fm;
    std::uint64_t x = 12345;
    auto rnd = [&]() {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        return x;
    };
    int ok = 0;
    for (int i = 0; i < 20000; ++i) {
        std::string s = kGood;
        const std::uint64_t edits = 1 + rnd() % 4;
        for (std::uint64_t k = 0; k < edits; ++k) {
            const std::uint64_t r = rnd();
            const std::size_t at_ = static_cast<std::size_t>(r >> 8) % s.size();
            static const char pool[] = {'\x01', '=', '0', '9', '1', 'A', '.'};
            const char c = pool[(r >> 4) % sizeof pool];
            switch (r % 3) {
            case 0: s[at_] = c; break;
            case 1: s.erase(at_, 1); break;
            default: s.insert(at_, 1, c); break;
            }
        }
        const FixError e = tb::fix_parse(s, fm);
        CHECK(static_cast<int>(e) <= static_cast<int>(FixError::DuplicateTag));
        if (e == FixError::None) {
            ++ok;
            tb::Msg m;
            (void)tb::fix_to_msg(fm, instruments(), m);
        }
    }
    CHECK(ok < 200); // a random edit almost always breaks the length or the checksum
    CHECK(tb::fix_parse(std::string(500, 'A'), fm) == FixError::BadBeginString); // no SOH at all
    CHECK(tb::fix_parse(soh("8=FIX.4.4|9=99999999999999999999|35=D|10=000|"), fm) == FixError::BadBodyLength);
    CHECK(tb::fix_parse(soh("8=FIX.4.4|9=5|35=D|123456=1|10=000|"), fm) == FixError::BadField); // tag too large
    std::string many = "8=FIX.4.4|9=1|35=D|";
    for (int i = 0; i < 70; ++i) many += "58=x|";
    CHECK(tb::fix_parse(soh(many), fm) == FixError::TooManyFields);
}

int main() {
    framing();
    mapping();
    prices();
    execution_reports();
    parser_robustness();
    return finish("test_fix");
}
