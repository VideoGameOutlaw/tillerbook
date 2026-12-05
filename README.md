# Tillerbook

[Open the live demo](https://videogameoutlaw.github.io/tillerbook/)

Tillerbook is a limit order book and matching engine in dependency-free C++20, checked message by message against a slow reference matcher, with a browser page that replays a recorded simulated session.

![The browser page replaying a simulated session: depth ladder, time and sales](docs/hero.png)

> Built by Claude Opus 5.5, published as an experiment.

This is a simulation and engineering study. It has no connection to any real exchange, broker or market data, and it does not trade. The instruments (`SIM.ALDER`, `SIM.BIRCH`, `SIM.CEDAR`) are invented and every order is produced by a seeded random generator.

## Features

- Price-time priority with integer prices (ticks) and integer quantities. There is no floating point anywhere in matching.
- Order types: limit, market, IOC, FOK, post-only, stop and stop-limit (elected by any trade at or through the trigger), iceberg (display size plus hidden reserve), cancel, and cancel/replace.
- Cancel/replace keeps time priority only when the price is unchanged and the size does not go up; a price change or a size increase sends the order to the back of its level (and may trade).
- Self-trade prevention per order owner: cancel newest, cancel oldest, cancel both, or decrement both.
- Several instruments in one engine, each with its own phase: continuous trading, call auction, halted, closed. Halted and closed books reject new orders and replaces (nothing is queued); cancels still work.
- Opening, reopening and closing call auctions. The equilibrium price maximises executable volume, then minimises imbalance, then sits nearest the reference price.
- A binary order-entry protocol, a FIX 4.4 subset (NewOrderSingle, OrderCancelRequest, OrderCancelReplaceRequest in; ExecutionReport and OrderCancelReject out) with body length and checksum validation, and an ITCH-like feed (add, execute, cancel, delete, replace, cross) with sequence numbers and a book builder that refuses gaps, duplicates and reordering.
- Deterministic: a journal of input messages replays to byte-identical output, and snapshot plus replay of the rest gives the same bytes as a straight run.
- No allocation while processing messages once the output buffers are reserved, measured with a counting `operator new` over 299,000 messages.
- A reference matcher, a randomized differential tester, invariant checks after every message and a planted-bug script.

## How it works

**Book layout.** Each instrument has two price ladders, one per side, as flat arrays indexed by `price - minPrice`. A level holds the head and tail of an intrusive doubly linked list of orders plus its displayed and total quantity. A bitmap per side marks non-empty levels, so finding the next best price after a level empties is a `countl_zero`/`countr_zero` scan over 64-level words. Orders live in a preallocated pool of 56-byte nodes with a free list; an open-addressing hash table (linear probing, backward-shift deletion, no tombstones) maps order id to node, so cancel is O(1). Output goes into caller-owned vectors that are reused, so the hot path never allocates.

**Continuous matching.** An incoming order walks the opposite ladder from the best level while it still crosses. At each step it meets the head of the best level. If both orders belong to the same owner and the incoming order asked for self-trade prevention, the chosen mode cancels one or both sides or decrements both by the smaller open quantity. Otherwise it trades `min(incoming open, resting displayed)` at the resting price. When an iceberg's displayed slice reaches zero with reserve left, it is refreshed to `min(display, reserve)` and moved to the tail of its level with a new priority stamp. A FOK order is checked first: it walks the levels it would touch, adding total (displayed and hidden) quantity, and fails if the quantity is not there or if any level it would touch holds one of its owner's orders (with self-trade prevention on). That rule is conservative: it also kills a FOK whose own order sits behind enough other liquidity at the last level. A post-only order that would cross is rejected. Market and IOC remainders are cancelled; limit day remainders rest.

**Stops.** Stop and stop-limit orders wait in a per-instrument list in arrival order. The engine tracks the lowest and highest trade price printed during the current message. A stop is elected when any of those trades printed at or through its trigger (buy: price >= stop, sell: price <= stop), so a buy that sweeps 100, 101, 102 elects a sell stop at 100 even though the last price ends at 102. Elected stops fire one at a time, earliest entry first; each becomes a market or limit order and matches at once, and its own trades widen the range and may elect more, so cascades run to completion inside the message. A stop entered when the last price already satisfies it fires immediately. A per-price count of parked stops with a bitmap (lowest buy trigger, highest sell trigger) answers "can any stop fire?" in O(1), so a trade that elects nothing never walks the list.

**Call auction.** During the call phase orders rest without matching, so the book may cross. On leaving the phase the engine scans every tick from the best ask to the best bid, keeping cumulative demand (bids at or above the tick) and supply (asks at or below it) including hidden quantity. It picks the tick with the most volume `min(demand, supply)`, then the smallest `|demand - supply|`, then the one nearest the reference price (last trade, or the configured reference before the first trade), then the lower price. All crossing orders then match pairwise by priority at that single price. Greedy pairwise crossing executes exactly the maximum volume: every unit matched at a candidate price is counted by both curves there, and after the greedy pass the remaining book is uncrossed, so no price can do better. Self-trade prevention does not apply inside the uncross.

**Reference matcher.** `Reference` stores orders in plain vectors, finds the best order by a full scan (best price, then lowest priority stamp), counts FOK liquidity by sorting prices, and computes the auction by brute force over every price between the lowest and highest order. It shares no data structure and no code path with the engine except the message and report types.

**Differential testing.** `run_differential` feeds the same seeded random flow (limit, market, IOC, FOK, post-only, iceberg, stop, cancel, replace, phase changes, deliberate invalid messages, four owners with random self-trade modes) to both matchers. After every message it compares the full list of execution reports, the full book of the touched instrument including priority stamps and hidden quantity, the stop list, the indicative auction result, the engine's structural invariants (links, level aggregates, bitmap, best pointers, monotonic stamps, no zero-quantity order, never crossed outside an auction), a quantity ledger built only from the reports, and the visible book rebuilt from the ITCH-like feed.

**Planted bugs.** `scripts/planted-bugs.sh` rebuilds the library seven times with one realistic bug compiled in each time and requires both a hand-written test and the differential fuzzer to fail:

| Bug | Caught by |
| --- | --- |
| Replace with a size increase keeps time priority | `test_engine`, fuzz |
| Iceberg refresh keeps time priority | `test_engine`, fuzz |
| FOK skips its liquidity check and partially fills | `test_engine`, fuzz |
| Post-only order may cross | `test_engine`, fuzz |
| STP decrement leaves a zero-quantity order in the queue | `test_engine`, fuzz |
| Auction ignores the minimum-imbalance rule | `test_auction`, fuzz |
| Stops see only the final trade price of a sweep | `test_engine`, fuzz |

## Measurements

Measured on this machine: an Intel Xeon E5-1680 v2 (2013, 3.0 GHz), macOS, Apple clang 17, `-O3` Release build, single thread. The machine was busy with other work (load average 6 to 9 on 16 hardware threads) during every run, so treat the numbers as rough; run-to-run spread is about 20%.

`tillerbook bench` (2,000,000 generated messages on two instruments, stops on, no phase changes). The generated book is shallow: the flow cancels and trades about as fast as it adds, and 31 orders were resting or parked at the end.

| | |
| --- | --- |
| Throughput, median of 5 runs | 6.3 million messages/s (min 6.2, max 6.4), load average about 9 |

| Message type | Count | p50 | p99 | p99.9 |
| --- | ---: | ---: | ---: | ---: |
| New order that rests | 899,187 | 196 ns | 435 ns | 577 ns |
| New order that trades | 260,419 | 342 ns | 2,229 ns | 5,044 ns |
| Cancel | 440,959 | 103 ns | 279 ns | 429 ns |
| Replace | 399,435 | 116 ns | 256 ns | 434 ns |

An earlier run of the same benchmark at load about 6 gave 7.6 million messages/s and p50 latencies 15 to 20% lower. Latencies are `steady_clock` readings around each call and include the timer itself (about 45 ns at p50 here).

`tillerbook bench-deep` starts from a deep book: 10,000 price levels holding 40,000 orders (about 105,000 by the end, because trades are refilled), then times 200,000 random operations one by one, once with no stops and once with 5,000 parked stops that never trigger. Resting quantity a trade takes is put back, untimed, after each trade.

| Operation (5,000 parked stops) | Count | p50 | p99 | p99.9 |
| --- | ---: | ---: | ---: | ---: |
| New order that rests | 70,045 | 269 ns | 510 ns | 651 ns |
| Cancel | 79,811 | 132 ns | 463 ns | 716 ns |
| Small market order at the touch | 44,031 | 1,055 ns | 2,184 ns | 13,853 ns |
| Market order sweeping about 20 levels | 6,113 | 30,330 ns | 69,361 ns | 104,755 ns |

With no stops the figures are within noise of these (touch trade p50 1,073 ns). Before the stop index, when every trade walked the stop list, the same run gave 16,680 ns p50 and 42,138 ns p99.9 for the touch trade and 51,653 ns p50 for the sweep. Trades cost more here than in the shallow benchmark because refilled levels hold many small orders, so one market order makes several fills, each with an execution report pair and a feed message.

FIX NewOrderSingle parse, validate and map to an engine message: median 655 ns per 176-byte message at load 9 (461 ns at load 6). Field lookup is a linear scan of the parsed fields.

Differential fuzzing: `tillerbook fuzz` with seeds 11 and 12, 2,500,000 messages each, agreed on every report and book (about 1.44 million fills, 4,100 auction uncrosses, 124,000 stop triggers and 113,000 self-trade actions per run). The test suite runs 3 x 150,000 messages.

## Build, test, use

Requirements: CMake 3.20 and a C++20 compiler (tested with Apple clang 17; CI uses g++ and clang++ on Ubuntu and clang on macOS 15).

```sh
./build.sh            # release build into out/release and run the tests
./build.sh asan       # AddressSanitizer + UndefinedBehaviorSanitizer build and tests
./build.sh session    # rebuild and regenerate web/session.json
sh scripts/planted-bugs.sh
```

Or directly with CMake:

```sh
cmake -S . -B out -DCMAKE_BUILD_TYPE=Release
cmake --build out -j4
ctest --test-dir out --output-on-failure
```

The command line tool:

```sh
out/tillerbook gen --seed 9 --count 100000 journal.bin    # write a journal of random messages
out/tillerbook replay journal.bin                          # replay, print counts and an FNV-1a hash of the output
out/tillerbook replay journal.bin --snapshot-at 50000      # also check snapshot + replay gives identical bytes
out/tillerbook fuzz --seed 42 --count 1000000              # differential test against the reference matcher
out/tillerbook bench                                       # throughput, latency percentiles, FIX parsing cost
out/tillerbook bench-deep                                  # latency on a 10,000-level book, with and without parked stops
out/tillerbook session --seed 2026 web/session.json        # record the browser session
```

Using the engine as a library:

```cpp
#include "tillerbook/engine.hpp"

tb::Engine engine({tb::InstrumentConfig{1, "SIM.ALDER", 1, 20000, 10000}});
tb::Output out;
tb::Msg m;
m.type = tb::MsgType::New;
m.instr = 1;
m.id = 1;
m.side = tb::Side::Buy;
m.price = 10010; // ticks
m.qty = 50;
engine.process(m, out); // out.events: execution reports, out.feed: market data
```

### Binary protocol

Every input message is a type byte, a total-length byte and fixed little-endian fields:

| Type | Length | Fields after the two header bytes |
| --- | ---: | --- |
| 1 New | 37 | instr u16, side u8, ordType u8, tif u8, flags u8, stp u8, id u64, owner u32, qty u32, display u32, price i32, stopPrice i32 |
| 2 Cancel | 13 | instr u16, side u8, id u64 |
| 3 Replace | 21 | instr u16, side u8, id u64, qty u32, price i32 |
| 4 SetPhase | 5 | instr u16, phase u8 |

A journal is the magic `TBJ1`, the instrument table (each range must start at 1 or above, end at or below 2^31-1 and span at most 2^24 ticks; the `Engine` constructor throws `std::invalid_argument` otherwise, because 0 marks "no trade yet"), then messages back to back. A snapshot (`TBS2`) also carries the feed sequence number; `restore` checks every field and the book invariants, and on failure leaves the engine empty instead of half restored. FIX prices are decimals with two places mapped to ticks of 0.01 by integer parsing; owner is tag 1 (Account), display size tag 111 (MaxFloor), post-only is ExecInst 6, and the self-trade mode uses the user-defined tag 8000. A tag the mapping reads that appears twice is refused (`DuplicateTag`); other repeated tags, such as a parties repeating group, are ignored. Prices go up to 21474836.47, the largest 32-bit tick.

## The browser page

`web/` is a static page with no build step. Emscripten was not available on the machine that built it, so instead of running the engine in the browser it replays `web/session.json`, recorded by `tillerbook session`: an opening auction, continuous trading, a halt and reopening auction, more trading and a closing auction on the invented instrument `SIM.ALDER`. It shows a depth ladder, a time-and-sales tape, the cumulative supply and demand curves with the equilibrium price for the most recent auction, and a FIX inspector that names each tag and re-checks body length and checksum in JavaScript. `web/test/smoke.mjs` (Playwright) checks it at 375, 1024 and 1200 px with Verdana forced, including that nothing overflows sideways and that there are no page or console errors.

## Limitations

- The engine is single-threaded and has no network layer, session layer or persistence beyond the journal and snapshot functions. The FIX support is a message codec, not a FIX session (no logon, heartbeats, resend or sequence checks).
- Price ladders are flat arrays sized by each instrument's price range, which suits narrow ranges and wastes memory on wide ones. Prices must fit in 32 bits and quantities are capped at one billion.
- When a stop does fire, the engine still walks the stop list to find the earliest elected one, so a cascade of k stops over n parked stops costs O(k n). The stop index only makes the common "nothing fires" case O(1).
- Stops are elected by the trades of the message being processed. A stop entered later is checked against the last trade price only, never against earlier prints.
- Self-trade prevention for FOK orders is conservative (see above), and the self-trade mode of the incoming order decides; the resting order's mode is ignored.
- Feed sequence numbers are global across instruments, as on a single multicast channel; the book builder stops at the first gap and has no recovery or snapshot request.
- Order ids are global and must be unique among live orders; a FIX replace keeps the original ClOrdID as the order id rather than following ClOrdID chains.
- The auction uncross ignores self-trade prevention, auctions reject market orders, and there is no price band, volatility interruption or auction extension.
- The differential tester is only as good as the random flow and the reference's reading of the rules; both matchers implement the same written rules, so a misunderstanding shared by both would not be caught. The auction examples and scenario tests were worked out by hand to guard against that.
- The benchmark numbers come from one busy 2013 desktop machine and include timer overhead.
- The browser page replays a recording rather than running the engine.

## License

MIT. See [LICENSE](LICENSE).
