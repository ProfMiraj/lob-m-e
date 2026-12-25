# lob-m-e — Limit Order Book Matching Engine

A single-node limit order book (LOB) and matching engine in **C++20**. It keeps
buy and sell orders by price, then by arrival time, and matches them under fixed
rules. Around it are a Python ops layer and a React web page in the style of a
finance terminal. The design targets one free Oracle Cloud Arm VM, with Docker
Compose and Caddy. It is not deployed yet.

> **Honest claim boundary.** This is a portfolio/showcase system proving
> design, correctness and measurement. It is **not** production trading
> experience and not a live venue. Every benchmark number in this README comes
> from a report in `docs/benchmarks/`, with its method, its machine and its
> spread. Oracle VM numbers, when they exist, are operability/demo evidence only
> — benchmark numbers belong on known hardware, reported separately.

## What is proven today

Each line names the test that shows it. `ctest` runs the core tests. CI runs them
again with the address, undefined-behaviour and thread sanitizers.

| What | Test |
|---|---|
| Prices are integer ticks, and no float is in the core headers | `core/tests/no_float_audit.sh`, `test_price_convert.cpp` |
| Best price first, then arrival order; partial fills at the resting price | `core/tests/test_matching.cpp` |
| Cancel and amend, with the queue-position rule | `core/tests/test_cancel_amend.cpp` |
| The core refuses a cancel and an amend of a resting order of another account, on Book A and on Book B. The order does not change, and the answer goes to the account that asked and shows nothing of the order | `core/tests/test_cancel_amend.cpp`, `test_risk.cpp`, `test_engine.cpp`, `test_api.cpp` |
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
| Orders reach a running `lob_core` over HTTP. After a kill and a restart, the book, the sequence and the used client ids go on, and a second process on the same log does not start | `core/tests/test_process.cpp` |
| A WebSocket client gets the book and then each change, in order | `core/tests/test_server.cpp` |
| Each example of the [API contract](docs/api.md) is a test case | `core/tests/test_api.cpp` |
| The server refuses malformed input and the pages of other sites. It closes a client that is too slow, and orders go on meanwhile | `core/tests/test_http.cpp`, `test_websocket.cpp`, `test_server.cpp` |
| A replay on demand gives the state hash of the running engine, also while clients trade | `core/tests/test_api.cpp` |
| The metrics text of the core is valid Prometheus text. It counts rejects by reason and shows the ring depth and the latency, one value for each command | `core/tests/test_metrics.cpp` |
| The API counts each order command that the gateway refuses | `core/tests/test_api.cpp` |
| A running `lob_core` gives its metrics on `GET /metrics` and logs JSON lines without secrets. The health check asks it over HTTP and is right, also after a crash and a restart, and when the core is down | `core/tests/metrics_scrape.sh` |
| The health check raises a state for a core that is down, too slow or gives a bad answer, for old data, overload, a disk that is 90% full and an old backup | `ops/tests/test_health.py` |
| A market data client detects a gap, and is correct again after a new snapshot | `core/tests/test_market_data.cpp` |
| The pages `/` and `/book` mark old data as not live, and `/book` asks for a new snapshot after a gap (tested with a stand-in server) | `frontend/src/pages/Overview.test.tsx`, `Book.test.tsx` |
| The page `/` shows the live latency of the core with its count and since when. Without data or samples, with old numbers and after a restart of the core it says so (tested with a stand-in server) | `frontend/src/pages/Overview.test.tsx` |
| The page `/trade` shows the reason of a reject word for word, takes its working orders from the backend after each command, sends at most one command for a double click or a held key, and offers no retry when a result is not known (tested with a stand-in server) | `frontend/src/pages/Trade.test.tsx` |
| The page `/replay` shows the live hash next to the replay hash, with `MATCH` or `MISMATCH` (tested with a stand-in server) | `frontend/src/pages/Replay.test.tsx` |
| The page `/benchmarks` puts the hardware, the compiler, the method and the commit next to the numbers (tested with a stand-in server). Its data file is a copy of the committed results | `frontend/src/pages/Benchmarks.test.tsx`, `research/test_benchmark_summary.py` |
| The page `/ops` shows the action and its digest before an approval, and sends that digest with the decision (tested with a stand-in service) | `frontend/src/pages/Ops.test.tsx` |
| One login is good for `/trade` and `/ops`. The token is in the memory of the tab only and goes only to the ops service. No order request of a page names an account, and the next person sees nothing of the last one (tested with a stand-in service) | `frontend/src/session.test.ts`, `SignIn.test.tsx`, `trade.test.ts`, `pages/Trade.test.tsx`, `pages/Ops.test.tsx` |
| The order routes of the ops service need a login, and the account comes from the token. A request without a good token gets 401, one that names an account gets 400, and the core gets no command from it | `test_attacks.py`, with a stand-in core also `ops/tests/test_service.py`, `test_orders.py` |
| On these routes, nobody can see, change or cancel an order of another person | `test_attacks.py`, `test_stack.py`, with a stand-in core also `ops/tests/test_orders.py` |
| On these routes, each person can send at most 10 order commands in any second. The core does not get the 11th | `test_attacks.py`, with a stand-in core also `ops/tests/test_limit.py` |
| When the ops service is down, the book and `/ws/` go on. After a kill of the ops service or of the core while orders flow, and after a core that stood still for 5 seconds, an order with a 200 is in the event log one time and an order with a 503 is not there. An order without a clear answer can go in again with the same client id, and it never executes twice | `test_failures.py` |
| The page server of `run.py` passes only a fixed list of routes to the core, so no order and no `/api/events` goes there past the login, also with another spelling of the path | `frontend/src/dev-proxy.test.ts`, `test_stack.py` |
| The real parts work together, without containers: an order, an amend and a cancel of a person with a token show on `/ws/`, another person can neither see nor change this order, a cancel from the approval queue runs only after a second person approves it, and after a stop and a new start the open orders and the approval queue are the same. `python3 test_stack.py` goes through the page server, as a browser does. `ctest` and CI run it without the page server | `test_stack.py` |
| The ops tools cannot write, and every call is audited | `ops/tests/test_tools.py` |
| In the approval queue, an action runs only after a second person approves it. It goes in as a normal client command with no override, and a reject by the core comes back as a reject. The only action is a cancel: for it, the core checks that the order still rests and is of the account in the action, not the risk limits. The audit log names the actor, the proposal, the approval and the result (tested with a stand-in core; with `LOB_TEST_CORE_URL` the tests that need no fault run against a real `lob_core`) | `ops/tests/test_end_to_end.py` |
| The approval queue survives a restart, and an action is not sent a second time after a kill in the middle of a send (tested with a stand-in core) | `ops/tests/test_end_to_end.py`, `test_hitl.py` |
| Document search meets its quality gate | `ops/tests/test_retrieval.py`, [report](docs/retrieval/eval-report.md) |
| Each number in a generated result summary names its field in the result file | `research/test_narrate.py` |
| The Kafka copy catches up from the log after an outage (tested with synthetic records) | `ops/tests/test_kafka_publisher.py`, CI workflow `compose` |
| The containers start healthy, and a backup restores on an Arm runner. An order with a token goes through Caddy and the ops service and rests in the book. An order without a token gets 401, and other spellings of the order routes do not reach the core. With 20 open trade pages and one person with 10 orders a second, the ops service answers each request, and each read in less than 3 seconds | CI workflow `compose`, [report](docs/benchmarks/2026-12-25-order-path.md) |

**Limits of crash recovery.** The drill kills the process, not the machine, and no
test cuts the power of a real disk. `lob_core` refuses to start on a damaged log,
and there is no automatic repair. The engine that the drill kills runs in a test
program and not in `lob_core`: the server takes at most 50 order commands a second,
which is no load. See the [runbook](docs/runbooks/crash-recovery.md).

The measured numbers below are from before the owner check in the core (T40): the check came
after the runs, and nobody measured what it costs.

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
| A login in the core itself. The orders of the pages go through the ops service, which has a login, an owner check and a limit for each person ([docs/ops-api.md](docs/ops-api.md)). But a program that reaches the port of the core can send an order for any account, and it can use up the limits of all ([design-doc/02](design-doc/02-architecture-and-wiring.md), 7.2). The containers do not publish this port | - |
| A sign-up page, a password and an expiry of a login. The tokens are in a setting of the ops service, and who holds a token can trade for its account | - |
| An owner check in the approval queue. Each token opens it. So a person can read the events of every order there, and two people together can cancel an order of every account ([docs/ops-api.md](docs/ops-api.md), Limits) | - |
| A way to trade on the pages while the ops service is down | - |
| A limit for each person on open orders, on reads and on connections. Also on the order routes, one person can fill the list of open orders, or hold all connections of the ops service | - |
| A size limit for the event log and for the list of used client ids. An operator must watch the disk and the memory | - |
| In CI: a page in a browser, the page server of `run.py`, a WebSocket through Caddy, and a look for the orders after a restore | - |
| A live call of the optional model that writes the text of a proposal: its tests use a fake client | - |
| Fill-or-kill orders and a halt command | - |
| The cloud VM. The [runbook](deploy/ORACLE.md) is written, but nothing runs there yet | - |
| A report to the owner of a resting order when it trades. The owner sees the change only in `GET /orders` and `GET /position` ([docs/api.md](docs/api.md)) | - |
| Spread, mid price and risk usage in the API | - |
| Instruments and limits from a configuration. `lob_core` has one built-in instrument, `DEMO` | - |
| A Python backtest or replay driver, a risk dashboard, and any other reader of the Kafka copy. The ops tools ask the core over HTTP | - |
| Alerts. The health check reports a state, but nothing runs it on a schedule or sends a message | - |

Explicitly out of scope: price prediction/alpha, custody, clearing,
settlement, smart order routing, multi-venue aggregation, and any
non-deterministic external data inside the matching core.

To see it work, follow the [demo script](docs/demo-script.md).

## Locked decisions (2026-12-24, D13 on 2026-12-25)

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
| D13 | Orders of the pages go through the Python service: login, one account for each person, owner check. It makes no risk decision and no matching decision |

Full rationale, rejected alternatives and invariants:
[`design-doc/01-parts-and-inner-machinery.md`](design-doc/01-parts-and-inner-machinery.md)
and [`design-doc/02-architecture-and-wiring.md`](design-doc/02-architecture-and-wiring.md).
Delivery plan and ticket breakdown:
[`design-doc/03-project-management.md`](design-doc/03-project-management.md).

## Architecture

This is the full design. "What is not built yet" lists the parts that are missing.

```text
Frontend order entry --> Python service (login, account of the person, owner check)
                                |
Clients / simulator             |
        |                       |
        v                       v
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
The orders of the pages come through the Python service (D13): it knows the
person and the account, and the gateway and the core decide the rest.
Approved ops actions re-enter only as normal commands through the gateway,
with audit identity. Symbol-sharded by design; week one implements one shard.

## Repository layout

```text
design-doc/       Locked design + project management / ticket breakdown
core/             C++20 matching engine (CMake, headers, tests, benchmark harness)
frontend/         React + TypeScript + Vite finance terminal
ops/              Python ops layer (retrieval, read-only MCP tools, approval queue and order routes with a login, Kafka publisher)
research/         Result summaries from benchmark and replay files; cost of the way of an order through the ops service;
                  load of the pages; order-flow placeholder
run.py            Builds and starts everything on this machine, without Docker
test_stack.py     Sends an order through all the parts
test_attacks.py   Attacks the order routes of the ops service, with a real core behind it
test_failures.py  Kills and stops the ops service and the core while orders flow
deploy/           Docker Compose + Caddy + .env.example (Kafka optional profile)
docs/             Demo script, API contract, ops service contract, benchmark reports, crash recovery runbook and drill
.github/          CI workflow
```

## Build and test

Run each block from the repo root.

Everything, without Docker (requires all the tools that the parts below name):

```bash
python3 run.py          # builds and starts the core, the ops service and the pages, until Ctrl-C
```

- **Open** http://127.0.0.1:5173/. For `/trade` and `/ops`, `run.py` prints a token for `alice`, who has account 2,
  and one for `bob`, who has account 1. They are new at each start. It does not use a `LOB_OPS_TOKENS` of your own.
- **The data** stays in `event-log/`, `snapshots/` and `ops-data/`, and the next start goes on with it. To start
  empty, stop `run.py` and move or delete all three folders together.
- **Other ports:** `LOB_LISTEN` (core, `127.0.0.1:8080`), `LOB_OPS_LISTEN` (ops service, `127.0.0.1:8000`; `run.py`
  calls it the approval service) and `LOB_PAGES_LISTEN` (pages, `127.0.0.1:5173`). `LOB_LOG_DIR`, `LOB_SNAPSHOT_DIR`,
  `LOB_OPS_DB` and `LOB_OPS_AUDIT_LOG` give the data other places.
- **After a `kill -9` of `run.py`** the parts still run. This shows them:
  `lsof -nP -iTCP:8080 -iTCP:8000 -iTCP:5173 -sTCP:LISTEN`

The test of all parts together uses free ports and a data folder of its own:

```bash
python3 test_stack.py
```

Core (requires CMake ≥ 3.20 and a C++20 compiler):

```bash
cmake -S core -B core/build -DCMAKE_BUILD_TYPE=Release
cmake --build core/build
ctest --test-dir core/build --output-on-failure
./core/build/lob_core   # recovers from ./event-log and ./snapshots, then serves on 127.0.0.1:8080 until Ctrl-C
```

Frontend (requires Node 20 from 20.19, 22 from 22.13, or ≥ 24; dependencies not vendored):

```bash
cd frontend
npm ci
npm test
npm run build   # typecheck + production build
npm run dev     # the pages on http://localhost:5173, with the core on port 8080 and the ops service on 8000; runs until Ctrl-C
```

Ops and research (requires Python ≥ 3.11 with pytest; the tools use only the standard library):

```bash
python3 -m pytest research
cd ops
python3 -m pytest
```

Containers (requires Docker Compose ≥ 2.17). How to start, stop, back up, open the
approval queue and add Kafka: [`deploy/README.md`](deploy/README.md).

```bash
docker compose -f deploy/docker-compose.yml config --quiet   # checks the config only
```

## Frontend routes

The pages show live data when `lob_core` runs. `/trade` and `/ops` also need the ops service
and a login: a token, for `/trade` one with an account. `python3 run.py` starts both and prints
two tokens. Without them, the pages say so, and they never show sample numbers. `/design`
needs neither. The tests of the pages use a stand-in server.
`test_stack.py`, `test_attacks.py` and `test_failures.py` use the real parts, but they open no page in a browser.

| Route | Purpose |
|---|---|
| `/` | Overview: core and feed status, best bid/ask, recent trades, live latency |
| `/book` | Depth ladder, best 20 levels per side; recent trades (no queue view: the API does not serve it) |
| `/trade` | Order entry, amend and cancel for the account of the login; working orders, fills and reject reasons |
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
