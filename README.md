# lob-m-e — Limit Order Book Matching Engine

Real-time queue matching of buy and sell side. A production-shaped, single-node
limit order book (LOB) and matching engine in **C++20**, with a Python
research/ops layer and a finance-terminal React frontend, deployed always-on
for £0 on an Oracle Cloud Always Free Arm VM via Docker Compose and Caddy.

> **Honest claim boundary.** This is a portfolio/showcase system proving
> design, correctness and measurement. It is **not** production trading
> experience, not a live venue, and makes no latency claims until benchmarks
> are measured and published with method in `docs/benchmarks/`. Oracle VM
> numbers, when they exist, are operability/demo evidence only — benchmark
> numbers belong on known hardware, reported separately.

## What it does (design-locked scope)

- Accepts sequenced order commands for configured instruments.
- Maintains a price-time-priority book in **integer ticks** (no floating point
  in book/matching; conversion only at gateway/display edges).
- Matches limit/market orders with partial fills, cancels and amends.
- Enforces deterministic rules: self-trade prevention (cancel-newest), risk
  limits checked before mutation, overload reject instead of unbounded queues.
- Records every decision in an append-only event log; replay reproduces
  identical state (events are truth, state is a cache).
- Reports book depth, trades, position and measured p50/p99 latency/throughput.

Explicitly out of scope: price prediction/alpha, custody, clearing,
settlement, smart order routing, multi-venue aggregation, and any
non-deterministic external data inside the matching core.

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
core/         C++20 matching engine (CMake, headers, tests, bench notes)
frontend/     React + TypeScript + Vite finance terminal (route placeholders)
ops/          Python ops layer skeleton (retrieval, MCP tools, HITL)
research/     Python feed generation, replay/backtest placeholders
deploy/       Docker Compose + Caddy + .env.example (Kafka optional profile)
docs/         Runbooks and benchmark report placeholders
.github/      CI workflow
```

Current status: **scaffold**. Core builds and smoke-tests; matching, gateway,
event log, frontend wiring and ops features are ticketed work, not yet
implemented. Do not read placeholder components as finished features.

## Build and test (scaffold-accurate)

Core (requires CMake ≥ 3.20 and a C++20 compiler):

```bash
cmake -S core -B core/build -DCMAKE_BUILD_TYPE=Release
cmake --build core/build
ctest --test-dir core/build --output-on-failure
./core/build/lob_core   # prints version banner
```

Frontend (requires Node ≥ 20; dependencies not vendored):

```bash
cd frontend
npm install
npm run dev     # Vite dev server
npm run build   # typecheck + production build
```

Ops/research Python skeletons (Python ≥ 3.11, no runtime deps yet):

```bash
python3 -m compileall ops research
```

Deployment shape (validates config; full stack lands with tickets T25–T26):

```bash
cp deploy/.env.example deploy/.env   # edit secrets locally, never commit .env
docker compose -f deploy/docker-compose.yml config
docker compose -f deploy/docker-compose.yml --profile kafka config  # optional downstream Kafka
```

## Frontend routes

| Route | Purpose |
|---|---|
| `/` | Overview: status, throughput, p50/p99, mid/spread, recent trades |
| `/book` | Live depth ladder, best bid/ask, queue visualisation |
| `/trade` | Order-entry simulator, fills and reject reasons |
| `/replay` | Replay/backtest runs, hash comparison |
| `/benchmarks` | Measured benchmark report with hardware/method |
| `/ops` | LLM ops: incidents, retrieval, MCP results, HITL approvals |
| `/design` | Design documents (rendered from design-doc/), decision log, failure modes |

Frontend displays backend truth only: formatting ticks to decimals, stale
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
