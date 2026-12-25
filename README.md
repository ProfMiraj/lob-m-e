# lob-m-e — Limit Order Book Matching Engine

A single-node limit order book (LOB) and matching engine in **C++20**. It keeps
buy and sell orders by price, then by arrival time, and matches them under fixed
rules. Around it are a Python ops layer and a React web page in the style of a
finance terminal. The design targets one free Oracle Cloud Arm VM, with Docker
Compose and Caddy. It is not deployed yet.

> **Honest claim boundary.** This is a portfolio/showcase system proving
> design, correctness and measurement. It is **not** production trading
> experience and not a live venue. Every performance number comes from a report
> in `docs/benchmarks/`, with its method, its machine and its spread. Oracle VM
> numbers, when they exist, are operability/demo evidence only — benchmark
> numbers belong on known hardware, reported separately.

## What is proven today

Each line names the test that shows it. `ctest` runs the core tests. CI runs them
again with the address, undefined-behaviour and thread sanitizers.

| What | Test |
|---|---|
| Prices are integer ticks, and no float is in the core headers | `core/tests/no_float_audit.sh`, `test_price_convert.cpp` |
| Best price first, then arrival order; partial fills at the resting price | `core/tests/test_matching.cpp` |
| Cancel and amend, with the queue-position rule | `core/tests/test_cancel_amend.cpp` |
| Risk checks before any change to the book; self-trade prevention | `core/tests/test_risk.cpp` |
| The book's invariants hold after every command of seeded random streams, on Book A and on Book B | `core/tests/test_property.cpp` |
| Book A, Book B and an independent reference matcher agree after every command of seeded random streams | `core/tests/test_differential.cpp` |
| Book B refuses a price outside its band, and finds the next best price when a level empties | `core/tests/test_array_book.cpp` |
| The gateway refuses bad prices and duplicate ids; a full ring rejects and never drops | `core/tests/test_gateway.cpp`, `test_spsc_ring.cpp` |
| The event log detects a damaged tail | `core/tests/test_event_log.cpp` |
| A snapshot plus the later log records gives the same state as a full replay; an invalid snapshot is refused | `core/tests/test_snapshot.cpp` |
| On seeded runs, a replay of the log gives the same state hash as the live run | `core/tests/test_replay.cpp` |
| After a kill under load, `lob_core` recovers, and no acknowledged order is lost | [`crash-recovery-drill.sh`](docs/runbooks/crash-recovery-drill.sh), `core/tests/test_recovery.cpp` |
| One order goes from the gateway to its execution report, and no report leaves before the log commit | `core/tests/test_engine.cpp` |
| The metrics text of the core is valid Prometheus text. It counts rejects by reason and shows the ring depth and the latency, one value for each command | `core/tests/test_metrics.cpp` |
| The API handler for `GET /metrics` gives this text, and the API counts each request that the gateway refuses (called in the test, without a server) | `core/tests/test_api.cpp` |
| `lob_core` writes its metrics to a file each second and logs JSON lines without secrets. The health check reads the metrics correctly, also after a crash and a restart | `core/tests/metrics_scrape.sh` |
| The health check raises a state for old data, overload, a disk that is 90% full and an old backup | `ops/tests/test_health.py` |
| A market data client detects a gap, and is correct again after a new snapshot | `core/tests/test_market_data.cpp` |
| The pages `/` and `/book` mark old data as not live, and `/book` asks for a new snapshot after a gap (tested with a stand-in server) | `frontend/src/pages/Overview.test.tsx`, `Book.test.tsx` |
| The page `/trade` shows the reason of a reject word for word, takes its working orders from the backend after each command, sends at most one command for a double click or a held key, and offers no retry when a result is not known (tested with a stand-in server) | `frontend/src/pages/Trade.test.tsx` |
| The page `/replay` shows the live hash next to the replay hash, with `MATCH` or `MISMATCH` (tested with a stand-in server) | `frontend/src/pages/Replay.test.tsx` |
| The page `/benchmarks` puts the hardware, the compiler, the method and the commit next to the numbers (tested with a stand-in server). Its data file is a copy of the committed results | `frontend/src/pages/Benchmarks.test.tsx`, `research/test_benchmark_summary.py` |
| The page `/ops` shows the action and its digest before an approval, sends that digest with the decision, and keeps the token in memory only (tested with a stand-in service) | `frontend/src/pages/Ops.test.tsx` |
| The ops tools cannot write, and every call is audited | `ops/tests/test_tools.py` |
| Over HTTP, an action runs only after a second person approves it. It goes in as a normal client command with no override, and a reject by the core comes back as a reject. The only action is a cancel: for it, the core checks that the order exists and still rests, not the risk limits. The audit log names the actor, the proposal, the approval and the result (tested with a stand-in core) | `ops/tests/test_end_to_end.py` |
| The approval queue survives a restart, and an action is not sent a second time after a kill in the middle of a send (tested with a stand-in core) | `ops/tests/test_end_to_end.py`, `test_hitl.py` |
| Document search meets its quality gate | `ops/tests/test_retrieval.py`, [report](docs/retrieval/eval-report.md) |
| Each number in a generated result summary names its field in the result file | `research/test_narrate.py` |
| The Kafka copy catches up from the log after an outage | `ops/tests/test_kafka_publisher.py`, CI workflow `compose` |
| The containers start healthy, and a backup restores on an Arm runner | CI workflow `compose` |

**Limits of crash recovery.** The drill kills the process, not the machine, and no
test cuts the power of a real disk. `lob_core` refuses to start on a damaged log,
and there is no automatic repair. The killed engine runs in a test program, because
nothing feeds `lob_core` yet. See the [runbook](docs/runbooks/crash-recovery.md).

**Measured, Book A.** On an Apple M2 in normal use, not idle, `balanced` mix. Each
value is the median of 10 repetitions, then the lowest and the highest one:

- Core only: p50 125 ns (125 to 125), p99 542 ns (542 to 625).
- End to end, at 100,000 commands/s: p50 38.9 µs (34.2 to 44.2).

These are two different paths. The method, the limits, and the reason why no
single end-to-end p99 is quoted are in the
[Book A baseline report](docs/benchmarks/2026-12-24-book-a-baseline.md).

**Measured, Book B against Book A.** The core needs less time per command with Book B
in all three mixes. End to end, through the queue and the event log, no gain shows in
any mix. So this does not show that Book B makes the system faster, and `lob_core`
runs Book A.

| Mix | Core, Book A to Book B, ns per command | End to end |
|---|---|---|
| `balanced` | 175.2 to 156.0 (-10.9%) | no difference shown |
| `aggressive` | 166.7 to 147.7 (-11.4%) | no difference shown |
| `cancel-heavy` | 150.8 to 120.7 (-19.9%) | no difference shown |

The time per command is the time of a whole run divided by its commands, so it is not
the latency of one command. It comes from the same Mac, in another session than the
values above. The decision rule and the limits are in the
[A/B report](docs/benchmarks/2026-12-24-book-a-vs-book-b.md).

## What is not built yet

| Missing today | Issue |
|---|---|
| The HTTP and WebSocket server. So no order can reach a running `lob_core`, and the web pages have no live data | [#17](https://github.com/ProfMiraj/lob-m-e/issues/17), [#23](https://github.com/ProfMiraj/lob-m-e/issues/23), [#24](https://github.com/ProfMiraj/lob-m-e/issues/24) |
| A gateway that continues after a restart: today it starts at sequence 1 and forgets the earlier client order ids. A lock against a second process on the same log | - |
| A web address for the metrics. `GET /metrics` has its handler, but it needs the server. Until then the counters of a running `lob_core` stay at zero | [#28](https://github.com/ProfMiraj/lob-m-e/issues/28) |
| The engine in its container: the image is a placeholder | [#17](https://github.com/ProfMiraj/lob-m-e/issues/17) |
| A test of the approval page and service against a running `lob_core` | [#32](https://github.com/ProfMiraj/lob-m-e/issues/32) |
| A live call of the optional model that writes the text of a proposal: its tests use a fake client | - |
| The cloud VM. The [runbook](deploy/ORACLE.md) is written, but no account exists | - |
| Fill-or-kill orders, a halt command, and an owner check on cancel and amend | - |

Explicitly out of scope: price prediction/alpha, custody, clearing,
settlement, smart order routing, multi-venue aggregation, and any
non-deterministic external data inside the matching core.

To see it work, follow the [demo script](docs/demo-script.md).

## Locked decisions (2026-12-24)

| # | Decision |
|---|---|
| D1 | Integer ticks, integer quantity, no floating point in book/matching |
| D2 | Book A-then-B: sorted map first, tick-indexed array second, both benchmarked |
| D3 | Matching semantics: amend loses queue position on price/qty increase, keeps it on qty decrease; market remainder cancelled; STP cancel-newest; execution at resting price; GTC + IOC, FOK if time |
| D4 | C++20 core |
| D5 | Modular monolith, production-ready finished-product bar |
| D6 | All four LLM layers at edges, never in the hot path |
| D7 | Oracle Cloud Always Free Arm VM, £0, disposable operability proof |
| D8 | Finance-terminal frontend design language (original UI, no copied proprietary design) |
| D9 | Gateway → SPSC ring buffer → single-threaded core, overload reject |
| D10 | Kafka downstream only, optional Compose profile, £0 guardrails |
| D11 | Docker Compose + Caddy (Coolify rejected for overhead) |
| D12 | React routes `/`, `/book`, `/trade`, `/replay`, `/benchmarks`, `/ops`, `/design` |

Full rationale, rejected alternatives and invariants:
[`design-doc/01-parts-and-inner-machinery.md`](design-doc/01-parts-and-inner-machinery.md)
and [`design-doc/02-architecture-and-wiring.md`](design-doc/02-architecture-and-wiring.md).
Delivery plan and ticket breakdown:
[`design-doc/03-project-management.md`](design-doc/03-project-management.md).

## Architecture

This is the full design. "What is not built yet" lists the parts that are missing.

```text
Clients / simulator / frontend order entry
        |
        v
   Gateway (validate, tick-convert, sequence, timestamp)
        |
        v  SPSC ring buffer (bounded, overload reject)
   Matching core (C++20, single thread per symbol shard)
        |
        +--> Event log (append-only) --> Snapshot / Replay / Recovery
        +--> Market data publisher --> WebSocket snapshot+diffs --> React terminal
        +--> Execution reports / rejects --> Gateway --> Clients
        +--> Metrics / structured logs
        +--> Optional Kafka profile (downstream copy only)
                    +--> Python research/backtest
                    +--> LLM ops layer (retrieval, MCP read tools, HITL)
```

No arrow from Kafka, Python, frontend or LLM back into matching decisions.
Approved ops actions re-enter only as normal commands through the gateway,
with audit identity. Symbol-sharded by design; week one implements one shard.

## Repository layout

```text
design-doc/   Locked design + project management / ticket breakdown
core/         C++20 matching engine (CMake, headers, tests, benchmark harness)
frontend/     React + TypeScript + Vite finance terminal (no live data yet)
ops/          Python ops layer (retrieval, read-only MCP tools, approval service, Kafka publisher)
research/     Result summaries from benchmark and replay files; order-flow placeholder
deploy/       Docker Compose + Caddy + .env.example (Kafka optional profile)
docs/         Demo script, approval service contract, benchmark reports, crash recovery runbook and drill
.github/      CI workflow
```

## Build and test

Run each block from the repo root.

Core (requires CMake ≥ 3.20 and a C++20 compiler):

```bash
cmake -S core -B core/build -DCMAKE_BUILD_TYPE=Release
cmake --build core/build
ctest --test-dir core/build --output-on-failure
./core/build/lob_core   # recovers from ./event-log and ./snapshots, then runs until Ctrl-C
```

Frontend (requires Node 20 from 20.19, 22 from 22.13, or ≥ 24; dependencies not vendored):

```bash
cd frontend
npm ci
npm test
npm run build   # typecheck + production build
npm run dev     # Vite dev server; runs until Ctrl-C
```

Ops and research (requires Python ≥ 3.11 with pytest; the tools use only the standard library):

```bash
python3 -m pytest research
cd ops
python3 -m pytest
```

Containers (requires Docker Compose ≥ 2.17; the core image is a placeholder). How to
start, stop, back up, open the approval queue and add Kafka: [`deploy/README.md`](deploy/README.md).

```bash
docker compose -f deploy/docker-compose.yml config --quiet   # checks the config only
```

## Frontend routes

All the pages are built, and their tests use a stand-in server. Today only `/design` has
content, and `/ops` when the [ops service](ops/README.md) runs. The other pages have no live
data until the HTTP server (#17) exists: they say so, and they never show sample numbers.

| Route | Purpose |
|---|---|
| `/` | Overview: core and feed status, best bid/ask, recent trades (latency pending: T28) |
| `/book` | Depth ladder, best 20 levels per side; recent trades (no queue view: the planned API does not serve it) |
| `/trade` | Order entry, amend and cancel; working orders, fills and reject reasons |
| `/replay` | Run a replay; the live hash next to the replay hash of each run |
| `/benchmarks` | Each run of Book A and Book B with its hardware and method, and the conclusion of the report |
| `/ops` | Approval queue: evidence, action, decision, execution and audit log |
| `/design` | Design documents (rendered from design-doc/), decision log, failure modes |

Frontend displays backend truth only: prices as the backend sends them, stale
indicators, sequence-gap resnapshot. No matching or P&L truth maths.

## Roadmap and cut lines

Sequence: core correctness (T01–T08) → determinism/recovery (T09–T12) →
gateway/market data (T13–T17) → performance A/B (T18–T21) → frontend
(T22–T24) → deployment/operability (T25–T29) → LLM ops edges (T30–T33) →
presentation proof (T34). See `design-doc/03-project-management.md`.

Cut first if time squeezes: dashboard polish, strategy complexity,
post-trade LLM layer, FOK, Kafka profile enablement, extra symbols/accounts.
Protect: core correctness, invariant/property/differential tests, event
log/replay, benchmarks, design record.

## References (study bar)

Production-level references only: exchange-core (LMAX Disruptor pipeline,
journaling, risk separation), Liquibook (C++ matcher boundaries; licence
unclear, study only), CppTrader (module boundaries), LMAX Disruptor pattern.
No public repo matches this full system; the value is assembling production
patterns correctly and measurably, explaining every decision without copying.
