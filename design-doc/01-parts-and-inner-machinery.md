# Limit Order Book Matching Engine — Parts and Inner Machinery

Status: design locked 2026-12-24. No implementation code in this document.
Audience: hedge funds, asset managers, trading-systems interviewers.
Claim boundary: portfolio/showcase system proving design, correctness and measurement. Not production trading experience, not a live venue.

## 1. Project definition

A production-shaped, single-node limit order book and matching engine in C++20, with a Python research/ops layer and a finance-terminal React frontend, designed to run always-on for £0 on an Oracle Cloud Always Free Arm VM via Docker Compose and Caddy (not deployed yet). It accepts sequenced order commands for configured instruments, maintains a price-time-priority book in integer ticks, matches limit/market orders with partial fills, cancels and amends under deterministic rules including self-trade prevention and risk limits, records every decision in an append-only event log that replays to identical state, and reports book depth, trades, position and p50/p99 latency/throughput from measured benchmarks. It deliberately excludes price prediction, custody, clearing, settlement and multi-venue routing. Internally it is a modular monolith with a single-threaded deterministic matching core fed by a gateway through an SPSC ring buffer, symbol-sharded by design, Kafka downstream only as an optional profile, and an LLM operations layer at the edges that never touches matching, risk enforcement or the latency path. The orders of the web pages go through the Python service, which has the login (D13).

## 2. First principles

A limit order book is the fundamental data structure of continuous double-auction markets: resting buy orders (bids) and sell orders (asks), organised by price, then arrival time.

Matching rule: price-time priority.
- Better price always has priority: highest bid, lowest ask.
- Same price: earlier arrival first (FIFO within a price level).

The matching engine is a deterministic state machine:
1. Accept incoming order commands: new limit/market, cancel, amend.
2. Validate and risk-check before any mutation.
3. Apply to the book according to fixed rules.
4. Produce trades when an incoming order crosses the opposite side.
5. Update positions, risk usage and audit trail as events.

Core insight: events are truth, state is a cache. Book, depth, position and metrics are derived from the sequenced event log and must be rebuildable by replay.

Out of scope: prediction/alpha, custody, clearing, settlement, smart order routing, multi-venue aggregation, non-deterministic external data inside the core.

## 3. Locked decisions

| # | Decision | Locked | Rationale / rejected alternatives |
|---|---|---|---|
| D1 | Integer ticks, integer quantity, no floating point in book/matching | 2026-12-24 | Exact ordering/equality, deterministic replay. Rejected float (rounding hazards), string price cast on calculation (parse cost in hot path), decimal library (collapses to ticks once tick size fixed). Conversion only at gateway/display edges. |
| D2 | Book structure A-then-B | 2026-12-24 | A sorted map first for correctness, B tick-indexed array second behind same interface, both benchmarked. Measured optimisation, not guessed. |
| D3 | Matching semantics | 2026-12-24 | See section 6. |
| D4 | C++20 core | 2026-12-23 | Performance, deterministic single-threaded core, university C++ revision inside building. |
| D5 | Modular monolith, production-ready finished-product bar | 2026-12-23 | Microservices/Kubernetes in hot path add latency/complexity. Modules with hard boundaries inside one deployable core; sidecars only at edges. |
| D6 | All four LLM layers at edges, never hot path | 2026-12-22 | Ops/incident HITL, evaluated retrieval, read-mostly MCP tools, post-trade analysis. Sequenced after core correct and measured. |
| D7 | Oracle Cloud Always Free Arm VM, £0 | 2026-12-23 | No money for servers/cloud. AWS scrapped, local-first rejected, sleeping demos rejected. VM is disposable operability proof, backups off-box, benchmarks on known hardware separately. |
| D8 | Finance-terminal frontend | 2026-12-23 | Bloomberg/FactSet-style design language without copying proprietary UI: density, dark terminal, tabular numerals, colour-as-meaning, keyboard-first, panels. |
| D9 | Gateway -> SPSC ring buffer -> single-threaded core, overload reject | 2026-12-24 | Decouples network from matching, no locks, deterministic order, bounded queue/backpressure. |
| D10 | Kafka downstream only, optional profile, £0 guardrails | 2026-12-24 | Self-hosted KRaft single broker, off by default, short retention, capped resources. Core correctness independent of Kafka. |
| D11 | Docker Compose + Caddy deployment | 2026-12-24 | Lighter than Coolify on 2 OCPU/12 GB, infrastructure visible in repo. Coolify rejected for overhead. |
| D12 | React routes | 2026-12-24 | `/`, `/book`, `/trade`, `/replay`, `/benchmarks`, `/ops`, `/design`. |
| D13 | Orders of the pages go through the Python service: login, one account for each person, owner check. It makes no risk decision and no matching decision | 2026-12-25 | The core has no people and no tokens, and the service has both. Rejected: a login in the C++ server, `forward_auth` in Caddy, cookies and passwords. |

Tick definition: smallest allowed price step per instrument. Example tick size £0.01: £355.06 = 35506 ticks, valid; £100.005 = half-tick, rejected at gateway. Valid prices are any integer multiple of tick size.

Acronyms: GTC Good Till Cancelled, IOC Immediate Or Cancel, FOK Fill Or Kill, STP Self-Trade Prevention, SPSC Single Producer Single Consumer.

## 4. Parts inventory

### 4.1 Matching core (C++20)
- Instrument config: symbol, tick size, lot size, price band, risk limits, STP mode.
- Order: engine order ID, client order ID, account/owner, symbol, side, type, price ticks, quantity, remaining, time-in-force, sequence, arrival timestamp (ingress-stamped, journaled). Symbol is implied by the per-instrument book/shard, so the `Order` struct (`core/include/lob/model.hpp`, T02) does not carry it; the event log record adds it (T09).
- Price level: aggregate quantity, order count, FIFO queue/intrusive list of orders.
- Book: bid side, ask side, best bid/ask access, depth aggregates.
- Order index: hash map order ID -> order for O(1) cancel/amend lookup. Hash map is side index, not book structure, because matching needs ordered best/next/depth queries.
- Matching loop: cross check, fill generation, level depletion, remainder handling.
- Risk/STP checks before mutation.
- Event emission: accepted, rejected, trade, cancelled, amended, expired.
- Invariant checker (test builds, switch `LOB_INVARIANTS`, T07): uncrossed book, quantity conservation, no over-fill, FIFO order, index/book correspondence, level totals.

### 4.2 Gateway
- Network/API ingress, format validation, decimal-to-tick conversion, on-tick check.
- Sequence assignment and ingress timestamping. Determinism requires time/sequence taken once at ingress and journaled, never read inside core during replay.
- Duplicate client order ID detection.
- Push to SPSC ring; overload reject when full.
- Execution report / reject response routing.

### 4.3 SPSC ring buffer
- Fixed capacity, preallocated command slots, single producer (gateway), single consumer (matching thread).
- No locks, no allocation in steady state, cache-line padding to avoid false sharing.
- Bounded: full means backpressure/reject, never unbounded queue or silent drop.

### 4.4 Event log, snapshot, replay
- Append-only log: every event the core emits, a dense record number, gap-free sequence, CRC/framing, flush policy documented (design-doc/02 6.1, T09). Commands are not logged. What the events let us rebuild:
  - An accepted `NewOrder` can be rebuilt from its `OrderAccepted`, which carries the whole order.
  - A rejected `NewOrder` cannot be rebuilt. `OrderRejected` keeps only the ids, account, reason, sequence and ingress time; side, type, time in force, price and quantity are lost.
  - Cancel and amend commands cannot be rebuilt in full. `OrderCancelled` and `OrderAmended` carry no requester account, and a refused amend loses the price and quantity that were asked for.
  - State replay from events does not need these fields. Nor does re-running commands (T11): replay re-runs each command from its first event through the matching code (design-doc/02 6.3), a rejected command changes no state, and a cancel or amend acts on the resting order's account. So a log from before the owner check (T40), in which one account cancelled an order of another one, replays to the same state.
- Snapshot: book/position/risk state at log record N (and its sequence), validated before use (design-doc/02 6.3, T10).
- Recovery: load snapshot, replay events after N; or full replay from genesis.
- Determinism proof: replay hash equals live hash for same log.
- Group commit: commands queued together share one flush; a command is acknowledged only after the flush that covers it (design-doc/02 6.1).

### 4.5 Market data / reporting
- Depth snapshot + incremental diffs, sequence numbers, gap detection and resnapshot.
- Trades tape, best bid/ask, spread, mid. As built, the API serves no spread and no mid.
- Position and risk usage per account/symbol. As built, the API serves the position only.
- Metrics: throughput, core latency, end-to-end latency, reject counts by reason, queue depth.

### 4.6 Python research/ops layer
- Feed/order-flow generation, replay/backtest driver, strategy simulation, benchmark harness support, analysis notebooks/scripts.
- Order routes for people (T36): a token gives the person, the person has one account, and before each cancel and amend the service checks that the order is an open order of this account. Each person can send at most 10 order commands in any second (T38). The service is an edge: it makes no risk decision and no matching decision, and the core decides those. The pages send and read their orders only this way (T37, D13). Contract: `docs/ops-api.md`.
- Never in matching path.

### 4.7 LLM operations layer (edges only)
- Evaluated retrieval over incidents, runbooks, reference data, design docs. Retrieval quality gated with labelled queries, e.g. nDCG/recall, mirroring financial-series retrieval discipline.
- Read-mostly MCP tools: show book, explain reject, search events, show replay status, show benchmark summary. Allowlist, audit log, no direct book mutation.
- Incident automation with human-in-the-loop approval: LLM drafts, human approves in frontend, backend executes approved action and audits actor/action/time.
- Post-trade/backtest analysis narrating measured numbers only, no invented alpha.
- Failure isolation: LLM/retrieval/MCP down means matching continues. The retrieval, the approval queue and the order routes are in one Python service. While it is down, matching and market data go on, but the pages cannot trade.

### 4.8 React finance-terminal frontend
Routes locked D12. One login for `/trade` and `/ops` (T37); the other routes need none. Display/interaction only, no matching or money maths beyond formatting. WebSocket snapshot + throttled diffs, sequence-gap resnapshot, stale-data indicators, tabular numerals, colour reserved for meaning.

Shell and design system (T22, `frontend/src/styles.css`, `frontend/src/Panel.tsx`):
- Layout: top bar (routes, feed state), page of panels in a grid with 4px gutters, status bar. A panel is a 1px-ruled box with an uppercase title and a table. No cards, hero, rounded corners or shadows.
- Type: 12px monospace base, `font-variant-numeric: tabular-nums` on `body`, 1px/6px cell padding.
- Colour tokens, one meaning each: `--bid` bid/buy/up, `--ask` ask/sell/down, `--warn` warning/degraded, `--stale` no data/stale, `--info` focus/selection/current route. Text tokens meet WCAG AA (4.5:1) on the panel background.
- Keyboard: keys `1`-`7` open `/`, `/book`, `/trade`, `/replay`, `/benchmarks`, `/ops`, `/design`, ignored with Alt/Ctrl/Meta or while typing in a field. Nav links carry `aria-keyshortcuts`; Tab/Enter and browser Back/Forward work. No router dependency: a pathname switch with `history.pushState`.
- A panel with no backend data shows its column headers and an explicit `NO DATA · <reason>` line, never sample values. The top bar shows the market data feed state (T23, `frontend/src/feed.ts`): `FEED NOT CONNECTED`, `FEED STALE` or `FEED LIVE`. When the feed is not live, `/` and `/book` keep the last known data in the stale colour, marked `LAST KNOWN DATA, NOT LIVE`.

### 4.9 Deployment/operability
Oracle Always Free Arm VM, Docker Compose services, Caddy HTTPS reverse proxy, GitHub CI, health checks, structured logs, metrics, backups of event log/snapshots off-box, restart recovery by replay. Kafka optional profile downstream.

## 5. Data model

Commands (inbound intentions): NewOrder, CancelOrder, AmendOrder.
Events (decisions/facts): OrderAccepted, OrderRejected, Trade, OrderCancelled, OrderAmended, OrderExpired. A risk reject is an OrderRejected with reason `RiskLimit`, not a separate event type (T02). OrderCancelled carries a reason too (T06, event schema version 2): `SelfTradePrevention` for an STP cancel, zero (no reason) for a client cancel or an IOC/market remainder.
State (derived): book levels, best bid/ask, depth, positions, risk usage, metrics.
Reference/config (slow-changing): instruments, tick/lot/bands, accounts, risk limits, STP mode.

Primary entities: Instrument, Order, PriceLevel, Book, Trade, Position, Event.

Invariants:
- Price-time priority never violated.
- Book never crossed after matching completes: best bid < best ask, or one side empty.
- No order over-filled; filled + remaining = original quantity, amendments accounted.
- Quantity conserved across trades.
- STP applied consistently, cancel-newest.
- Risk checked before mutation that could breach it.
- Sequence strictly increasing, gap-free for accepted commands, every decision produces event(s).
- Replay produces bit-identical state/hash.

Checked in code (`lob::InvariantChecker`, `core/include/lob/invariants.hpp`, T07). After each command the checker compares the book, read only through `lob::OrderBook`, with the events of every command so far. It checks that: each command has at least one event, and all of them carry its sequence; each order conserves quantity (traded + cancelled + resting = its current quantity, amendments included), so nothing is over-filled, and each trade's, amend's and cancel's remaining agrees; the book, its index (`find`, `front`, `best`, `size`) and the accepted, still-live orders agree; orders within a level are in time priority (accept order; an amend that moves an order puts it last); each level's total and count match its orders, and levels are in price order; the book is uncrossed. Price-time priority between levels during a sweep, and STP, are checked by the scenario tests (T04, T06), not by the checker.

The checker has a compile-time switch, `LOB_INVARIANTS`. It is off unless a target defines it to 1. Without it, `check` compiles to `return nullptr` and keeps no state (`core/tests/test_invariants_off.cpp` shows this). CMake defines it on every core test target only. `lob_core` and the release benchmark build (T18) do not use the checker.

The property test (`core/tests/test_property.cpp`) sends seeded random command streams through `lob::submit` and runs the checker after every command, once over Book A and once over Book B (T20); both runs must give the same counts. The streams mix new limit and market orders (GTC, IOC, and FOK, which is rejected), cancels and amends of resting, terminal and unknown ids, prices just outside the band, and four accounts, so STP fires often. ctest runs 3000 commands for each of seeds 1, 2 and 3. CI's `property-long` job runs 100000 commands for each of seeds 101 to 105 and logs one line per seed and book. A failure prints its seed and command index, and `test_property <commands> <seed>` replays it. The generator uses only the raw output of `std::mt19937_64`, never a `std::` distribution (those differ between standard libraries), so a stream depends only on the seed and the code.

## 6. Matching semantics (locked)

- Amend price change or quantity increase: loses queue position, goes to back of relevant level.
- Amend quantity decrease, same price: keeps queue position.
- Market order: fills against available opposite side in price-time order, remainder cancelled, never rests.
- Limit order crossing: fills at resting prices level by level until limit reached or quantity exhausted; remainder rests (GTC) or cancels (IOC).
- Execution price: resting order price, aggressor receives price improvement.
- STP cancel-newest: incoming order that would match own resting order is cancelled/rejected with STP reason, resting order remains. Partial self-cross handling must be specified in tests before implementation.
- Time-in-force: GTC and IOC in week one, FOK only if time. Until FOK is built, the core rejects it (`UnsupportedTimeInForce`, T06; decided 2026-12-24 over building FOK now).
- Partial fills supported at order and level granularity.

In code (`lob::match`, `core/include/lob/matching.hpp`, T04): one template over `lob::OrderBook`. It accepts the order, fills while the best opposite price crosses, then rests a GTC limit remainder or cancels (`OrderCancelled`) the remainder of a market order, whatever its time in force, or of an IOC limit. All of one command's events carry its sequence, in emission order: accepted, trades, cancelled. The risk checks (T06) run before it; STP is checked inside its fill loop (`lob::execute`), before each fill; FOK is rejected by the risk checks.

Cancel and amend in code (`lob::cancel_order`, `lob::amend_order`, same header, T05) act only on a resting order of the command's own account. A resting order of another account is rejected `UnknownOrder` (T40). An id that is not resting is rejected `AlreadyTerminal` if the engine issued it and `UnknownOrder` otherwise, for every account. The engine issues order ids densely from 1, so ids 1..`last_id` were issued, and an issued id that is not resting has reached a terminal state; no list of past orders is kept. Cancel emits `OrderCancelled` with the lots left. Amend sets the new price and new total quantity (filled lots included; a total at or below the filled lots is rejected `InvalidQuantity`) under the queue-position rule above: a total no larger at the same price keeps the order's place, anything else moves it to the back of the level at its new price. If the new price crosses, the amended order trades at once as the aggressor, at resting prices, through the same loop as `match`, and its remainder rests, unless STP stops it (next paragraph). Events, all with the amend's sequence: `OrderAmended`, then one `Trade` per fill, then `OrderCancelled` after an STP stop. The owner check is one comparison of two account numbers in `detail::target`. An amend has it a second time in `lob::submit`, before the risk checks. It is a second line of defence behind the owner check of the Python service on its order routes (T36), and the only one for an approved cancel. It is no login: the core trusts the account that the command names. A finished order has no account in the core, so a stranger can tell a resting order from a finished one (`docs/api.md`, section Amend and cancel).

STP in code (`lob::execute`, T06). The partial self-cross rule, specified by `core/tests/test_risk.cpp` (`stp_cancel_newest`): before each fill the loop looks at the first resting order in priority on the other side (`OrderBook::front`). If it crosses and belongs to the incoming order's account, the incoming order's remainder is cancelled (`OrderCancelled`, reason `SelfTradePrevention`) and the resting order stays untouched. Fills made before that point stand. The loop never skips the own order to reach orders behind it. This holds for any type and time in force, GTC included, so a remainder never rests into a crossed book, and for an amend that crosses. A whole self-cross (the own order is first) gives `OrderAccepted` then `OrderCancelled` with the full quantity and no trade. An incoming order filled by others before it reaches its own order, or whose own order does not cross, gets no STP. The incoming order is accepted before matching, so a self-cross is a cancel, not a reject.

Risk checks in code (`lob::RiskState`, `lob::submit`, `core/include/lob/risk.hpp`, T06). `submit` is the core's path for each command: checks, then `match`, `amend_order` or `cancel_order`, then the risk state updated from the events they appended. A failed check appends one `OrderRejected` and changes nothing (book and risk state). The first failing check gives the reason, in this order: instrument halted (`MarketHalted`; new orders and amends, not cancels); quantity <= 0 (`InvalidQuantity`); FOK (`UnsupportedTimeInForce`); limit price outside the band `min_ticks..max_ticks` (`PriceCollar`; market orders have no price to check); quantity > `max_order_quantity`; notional (price ticks x lots, at the limit price, or for a market order at the band's top, the highest price a resting order can have) > `max_notional`; worst-case position > `max_position`; orders this ingress second >= `max_orders_per_second` (all `RiskLimit`). Limits are inclusive. A limit of 0 means zero, so value-initialised `RiskLimits` reject every order (fail closed, like the zero `TickSize`); "no limit" is written as the type's max. The worst-case position counts open orders: a buy needs position + open buy lots + its lots <= `max_position`, a sell needs open sell lots - position + its lots <= `max_position`, so no later fill can breach it. The rate counts accepted new orders per account per whole second of gateway ingress time (no clock in core). The windows are fixed, so up to twice the rate can pass across a second boundary. An amend gets the same checks on its new price and total quantity, but only if its order rests and is of the command's account. If not, no risk check runs, and `amend_order` rejects it (T40). Its position check counts only the lots it adds, and amends do not count toward the rate. The state (per account: position, open buy and sell lots, the rate window; per live order: account, side, remaining) is derived from events alone (`RiskState::apply`), so replay rebuilds it. The halt flag is set by an operator command (not built yet).

Order lifecycle states: received -> validated/risk-checked -> accepted/resting or partially filled -> filled / cancelled / rejected / expired. Amend creates amended event and possible re-queue. Terminal states never transition. In code (`lob::OrderState`, T02): Received -> Accepted | Rejected; Accepted/PartiallyFilled -> PartiallyFilled | Filled | Cancelled | Expired; Filled, Cancelled, Rejected, Expired are terminal. Validation and risk checks happen before `accept`/`reject` and are not stored states. Every lifecycle operation returns the event it emits; a refused one returns OrderRejected (`AlreadyTerminal` from a terminal state; `InvalidQuantity` for an over-fill, a fill of zero or fewer lots, or an amend to the filled quantity or below; `InvalidState` otherwise) and changes nothing.

Reject reasons (event with reason code, no book mutation): invalid tick/quantity/instrument, duplicate client ID, unknown order for cancel/amend, already terminal, risk limit, price collar/fat-finger, market halted, overload/ring full, sequence/session error. In code: `lob::RejectReason` (T02), one value per reason above plus `InvalidState`, the engine guard for an operation that is not allowed from a non-terminal state (for example a fill on a Received order), `UnsupportedTimeInForce` (T06), for FOK while it is not built, and `SelfTradePrevention`, the reason an STP cancel carries. Core rejects (risk, collar, halt) are `OrderRejected` events with the command's sequence. STP is not a reject: the incoming order is accepted, then its remainder is cancelled (`OrderCancelled`, reason `SelfTradePrevention`; STP paragraph above); gateway rejects (T14) are responses without a sequence.

## 7. Book structures A and B

A sorted map: `map<price_ticks, PriceLevel>` per side.
- O(log n) level find/insert, any price, sparse book fine, ordered depth natural.
- Pointer chasing, per-level allocation, cache misses dominate at scale.

B tick-indexed array: vector of levels indexed by tick offset from base price.
- O(1) level access, contiguous, cache-friendly, cached best index.
- Needs bounded band, empty-level scanning, memory waste if sparse/wide. A price outside the band is rejected, with no rebasing (decided 2026-12-24, reason below).

Same interface, differential tests against reference/simple model, benchmark identical workloads, report before/after. Hash-map order index in both.

In code (`core/include/lob/book.hpp`, T03): the shared interface is the C++20 concept `lob::OrderBook` (add, remove, find, best, depth, orders in priority order, size), so matching (T04) is one template over it with no virtual calls, and B (T20) must satisfy the same concept. A is `lob::MapBook`: `std::map` levels per side, a `std::list` FIFO per level (not intrusive; an intrusive queue is a candidate for measured optimisation, not assumed), each level keeping its aggregate quantity, and an `std::unordered_map` index from order ID to the order's list node. The book stores only live orders with quantity remaining; validation, risk, crossing and events stay with the engine. Fill joins the concept with T04: `fill(aggressor, header)` is one match of the incoming order against the first resting order in priority on the other side, for the smaller of the two remaining quantities, through `lob::fill`; the book keeps the level total and removes a filled order. Amend joins with T05: `amend(id, price, quantity, header)` applies `lob::amend` to the resting order under the queue-position rule of section 6, keeps the level total, and does not match: a moved order can leave the book crossed until `amend_order` matches it through `execute` (section 6). Front joins with T06: `front(side)` is the first resting order in priority on that side, the one `fill` would match next, so the matching loop can check STP before each fill without copying the side.

B in code (`lob::ArrayBook`, `core/include/lob/array_book.hpp`, T20): per side, a vector with one level per tick of the instrument's `PriceBand`, indexed by the tick offset from `min_ticks`; the index of the best level holding orders is cached. Each level is a `std::list` FIFO with its aggregate quantity, and the order index is the same `std::unordered_map` as A's. When the best level empties (cancel, fill, or an amend that moves its last order) and the side still holds orders, the empty-level scan walks towards worse prices to the next level holding orders. Each side counts its resting orders, so a side that loses its last order has no best level at once, without a scan to the end of the band. `depth` and `orders` walk the same way and skip empty levels; on a side that holds orders, `orders` walks to the end of the band, and `depth` does so when the side has fewer levels than it asks for. B satisfies `lob::OrderBook`, so `lob::match`, `lob::submit` and the invariant checker run on it unchanged; the scenario tests run every scenario on both books. Outside the band B rejects; it does not rebase (decided 2026-12-24). A price outside the band is refused (`add` returns false; `amend` returns `OrderRejected` `PriceCollar`). Through the core it never gets there: `lob::submit` rejects it first (`PriceCollar`, section 6). The array covers the whole band, which is fixed per instrument, so prices cannot drift out of it. Rebasing (a window narrower than the band that moves with the price) therefore has no use here and is not built. A band with no ticks, or one too wide to index, is refused when the book is built. T21 measured B against A (`docs/benchmarks/2026-12-24-book-a-vs-book-b.md`): the core needs less time per command with B in all three mixes, and end to end no gain shows. `lob_core` runs A.

Differential test in code (T08, `core/tests/test_differential.cpp`). The reference matcher (`core/tests/reference.hpp`, test-only) is written from section 6, not from the core: one flat vector of resting orders, scanned for the best price, then the earliest arrival; open lots summed from it at each risk check. The test sends the property test's seeded streams (`core/tests/stream.hpp`, with binding risk limits and 10 commands a second, so every risk check fires) into `lob::submit` over Book A, into `lob::submit` over Book B (T20, its band the instrument's 90..110, which the stream's prices cover edge to edge) and into the reference, and after every command compares every field of every event and each side's resting orders in priority order, for each book against the reference. ctest runs 3000 commands for each of seeds 101 to 105; CI's `property-long` job runs 100000. A divergence prints its seed, command and first difference, then the stream shrunk by delta debugging (chunks, then single commands; later cancel and amend ids renumbered, since ids are dense) to one that still diverges. The test checks the shrinker itself with a bug injected in the reference: the stream shrinks to at most 10 commands.

## 8. Performance and measurement contract

Report measured numbers only, with method:
- Workload: seeded order flow mix, symbol count, book depth, cancel/amend ratio.
- Environment: CPU, cores, compiler, flags, OS, pinning/governor if used.
- Core latency: ring dequeue to event emission. As built (T18), the clock starts at `lob::submit`, after the dequeue.
- End-to-end latency: gateway receipt to event publication. Reported separately, never blended.
- Percentiles p50/p90/p99/p99.9/max, throughput orders/events per second, repetitions, median and spread.
- Oracle VM numbers labelled operability/demo only, not benchmark claims.
- Optimisations logged whether they helped or not.

## 9. Failure modes

- Crash before log flush: acknowledgement semantics define what may be lost; no acknowledged order lost is the target, group commit trade-off documented.
- Ring full: overload reject, metric and log line.
- Kafka down: matching continues, downstream catches up from log.
- Frontend disconnect/gap: resnapshot.
- Python service down: the pages cannot trade and nobody can approve an action. Matching, the book and the market data go on. An order without an answer can be in the core: the same order again, with the same client ID, never executes twice (tested: test_failures.py).
- LLM/retrieval down: ops degraded, matching unaffected.
- Oracle VM reclaimed/lost: redeploy from repo, restore log/snapshot backup, replay.
- Price drift beyond array band (B): reject outside band, no rebasing (decided 2026-12-24), tested (T20). The array covers the instrument's whole band, the band is fixed, and the core rejects a price outside it (section 7).
- Duplicate/replayed commands: client ID + sequence idempotency checks.

## 10. Reference bar

Production-level references only: exchange-core (Java LMAX Disruptor pipeline, journaling, risk separation), Liquibook (C++ matcher boundaries, licence unclear, study only), CppTrader (C++ module boundaries), LMAX Disruptor pattern. Junior portfolio LOB repos rejected as design authority. No public repo matches full system; value is assembling production patterns correctly and measurably, explaining every decision without copying.

## 11. Cut order if time squeezes

Protect: core correctness, invariants/property/differential tests, event log/replay, benchmarks, design docs.
Cut first: dashboard polish, strategy complexity, post-trade LLM layer, FOK, Kafka profile enablement, extra symbols/accounts.
LLM layers sequence after core correct and measured; thin slices, MCP tools first as substrate.
