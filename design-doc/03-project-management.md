# Project Management — Goals, Features and Ticket Breakdown
Status: derived from locked design 2026-12-24 (`01-parts-and-inner-machinery.md`, `02-architecture-and-wiring.md`). Tickets are implementation units for GitHub issues; The GitHub issues #1 to #34 are T01 to T34. #81 is the goal G9 with the design of its tickets, #82 to #87 are T35 to T40, and #88 is T41. Sequence is dependency order. Cut lines at the end.
## Goals
- **G1 Core correctness** — Deterministic price-time matching core that is provably correct before it is fast.- **G2 Determinism & recovery** — Events are truth: log, snapshot, replay and crash recovery reproduce identical state.- **G3 Gateway & market data** — Sequenced ingress through SPSC ring, execution reports, snapshot+diff market data, API edge.- **G4 Performance proof** — Measured latency/throughput with stated method; Book A baseline, Book B optimisation, honest A/B.- **G5 Finance-terminal frontend** — Dense Bloomberg/FactSet-style terminal (original UI) displaying backend truth only.- **G6 Deployment & operability** — £0 always-on Oracle deployment, Compose+Caddy, CI, observability, backups, optional Kafka downstream.- **G7 LLM ops at edges** — Retrieval, MCP read tools, HITL incident flow and post-trade narration that never touch matching.- **G8 Presentation & proof** — Demo and interview pack proving hardest decisions and measured outcomes, honest claim boundary.- **G9 End-to-end product** — A person logs in on the web page, and the order goes through the Python service to the C++ core for the account of this person. One command starts all parts, and tests prove the whole path.
## Ticket breakdown
| ID | Ticket | Goal | Feature | Dependencies | Proof / test |
|---|---|---|---|---|---|
| T01 | Core value types and instrument config | G1 Core correctness | Types & config | None | Unit tests in CTest; grep audit for float/double in core/include |
| T02 | Order, command and event model | G1 Core correctness | Domain model | T01 | Unit tests for lifecycle transitions |
| T03 | Book A: sorted-map price levels + FIFO queues | G1 Core correctness | Book A | T01,T02 | Unit + invariant tests |
| T04 | Matching loop: limit/market, partial fills, resting price | G1 Core correctness | Matching | T03 | Scenario tests + invariant checker after each op |
| T05 | Cancel and amend semantics | G1 Core correctness | Cancel/amend | T04 | Scenario tests asserting fill sequence |
| T06 | Risk checks and STP cancel-newest | G1 Core correctness | Risk/STP | T04 | Tests incl. partial self-cross cases |
| T07 | Invariant checker and property tests | G1 Core correctness | Verification | T04,T05,T06 | Property test run in CI with seed logged |
| T08 | Reference matcher and differential tests (A) | G1 Core correctness | Verification | T07 | Differential test in CTest/CI |
| T09 | Event log: append-only, sequenced, CRC-framed | G2 Determinism & recovery | Event log | T02,T04 | Log round-trip + corruption tests |
| T10 | Snapshot and restore | G2 Determinism & recovery | Snapshot | T09 | Snapshot equivalence tests |
| T11 | Replay and determinism proof | G2 Determinism & recovery | Replay | T09,T10 | Replay test + hash report |
| T12 | Crash recovery drill | G2 Determinism & recovery | Recovery | T11 | Scripted kill/restart drill in docs/runbooks |
| T13 | SPSC ring buffer | G3 Gateway & market data | Ring buffer | None (generic template) | Unit + TSan test run |
| T14 | Gateway: validation, tick conversion, sequencing | G3 Gateway & market data | Gateway | T01,T02,T13 | Gateway integration tests |
| T15 | Matching thread wiring and execution reports | G3 Gateway & market data | Wiring | T06,T09,T14 | Integration test with simulator commands |
| T16 | Market data: snapshot + diffs with gap detection | G3 Gateway & market data | Market data | T15 | Protocol tests with simulated gap |
| T17 | HTTP/WebSocket API edge | G3 Gateway & market data | API | T15,T16 | API integration tests / curl script |
| T18 | Benchmark harness and workload generator | G4 Performance proof | Benchmarks | T15 | Benchmark smoke in CI, full run documented |
| T19 | Book A baseline benchmark report | G4 Performance proof | Benchmarks | T18 | docs/benchmarks report artefact |
| T20 | Book B: tick-indexed array behind same interface | G4 Performance proof | Book B | T08,T19 | Differential tests A vs B |
| T21 | Book B benchmark and A/B comparison | G4 Performance proof | Benchmarks | T20 | docs/benchmarks A/B report |
| T22 | Frontend terminal shell and design system | G5 Finance-terminal frontend | Shell | None (scaffold) | Frontend build + manual route check |
| T23 | Frontend live book/trades wiring | G5 Finance-terminal frontend | Live data | T16,T17,T22 | Frontend tests for diff/gap/formatting |
| T24 | Frontend trade/replay/benchmarks/design pages | G5 Finance-terminal frontend | Pages | T17,T21,T23 | Manual demo script walkthrough |
| T25 | Docker Compose + Caddy deployment | G6 Deployment & operability | Deploy | T15,T22 | Compose config + local up/health check |
| T26 | Oracle Always Free deployment and backup/restore | G6 Deployment & operability | Deploy | T25 | Runbook + restore drill record |
| T27 | CI: build, tests, sanitizers, images | G6 Deployment & operability | CI | T07,T22,T25 | CI run links in PRs |
| T28 | Observability: metrics, logs, alerts/demo checks | G6 Deployment & operability | Observability | T15,T25 | Metrics scrape + log inspection |
| T29 | Kafka downstream optional profile | G6 Deployment & operability | Kafka | T09,T25 | Profile up/down + lag check |
| T30 | MCP read-only investigation tools | G7 LLM ops at edges | MCP tools | T17,T28 | Tool contract tests |
| T31 | Evaluated retrieval over runbooks/incidents/design | G7 LLM ops at edges | Retrieval | T30 | Retrieval eval report |
| T32 | HITL incident drafting and approval queue | G7 LLM ops at edges | HITL ops | T24,T30,T31 | End-to-end approval test |
| T33 | Post-trade / backtest analysis narration | G7 LLM ops at edges | Analysis | T11,T21,T31 | Analysis report artefact |
| T34 | Demo script, README proof and interview rehearsal pack | G8 Presentation & proof | Presentation | T21,T24,T26,T32 | Recorded/walked demo checklist |
| T35 | One start command and one test of the whole stack | G9 End-to-end product | Run and test the whole stack | T17,T24,T25,T32 | `test_stack.py`, ctest `stack` |
| T36 | Python service: order routes with a login, one account for each person, and an owner check | G9 End-to-end product | Order routes of the Python service | T17,T32 | `ops/tests/` with a stand-in core, end-to-end tests with a real core |
| T37 | The switch: the pages log in, and their orders go through the Python service | G9 End-to-end product | Login of the pages, and the way of their orders | T24,T25,T35,T36 | Page tests, `test_stack.py`, health check of Caddy in CI |
| T38 | A limit on order commands for each person | G9 End-to-end product | Fair use of the order routes | T36 | Tests with a clock that the test moves |
| T39 | Proof of the order path: security tests, failure tests, measured cost, demo | G9 End-to-end product | Proof of the whole path | T35,T36,T37,T38 | Attack and failure tests, report of the measured cost |
| T40 | Owner check in the C++ core as well (on hold until T39 is done) | G9 End-to-end product | Account ownership in the core | T39, then a new decision | Differential and replay tests |
| T41 | Core server: a stop keeps the answers that are on their way, and docs/api.md names the edge cases | G3 Gateway & market data | HTTP server of the core | T17 | New tests in `core/tests/test_server.cpp` |

## Ticket detail

### T01 — Core value types and instrument config

- **Goal:** G1 Core correctness
- **Feature:** Types & config
- **Scope:** C++20 types: PriceTicks int64, Quantity int64, Side, OrderType, TimeInForce, IDs, Instrument{symbol,tick,lot,band,limits,STP}; decimal<->tick conversion helpers at edge only.
- **Dependencies:** None
- **Proof/test:** Unit tests in CTest; grep audit for float/double in core/include
- **Labels:** core, g1-core

Acceptance criteria:
- [ ] No floating point in core headers
- [ ] Off-tick price rejected in conversion tests
- [ ] Tick examples £355.06=35506 at 0.01 pass

### T02 — Order, command and event model

- **Goal:** G1 Core correctness
- **Feature:** Domain model
- **Scope:** Order, New/Cancel/Amend commands, events Accepted/Rejected/Trade/Cancelled/Amended/Expired with sequence, ingress timestamp, reject reason codes, schema version.
- **Dependencies:** T01
- **Proof/test:** Unit tests for lifecycle transitions
- **Labels:** core, g1-core

Acceptance criteria:
- [ ] Terminal states never transition (tested)
- [ ] Every decision path emits event(s)
- [ ] Reject reasons enumerated, no stringly-typed reasons

### T03 — Book A: sorted-map price levels + FIFO queues

- **Goal:** G1 Core correctness
- **Feature:** Book A
- **Scope:** map<price,Level> per side, FIFO/intrusive queue, aggregate qty/count, best bid/ask, depth snapshot, hash-map order index.
- **Dependencies:** T01,T02
- **Proof/test:** Unit + invariant tests
- **Labels:** core, g1-core, book-a

Acceptance criteria:
- [ ] Best bid/ask and depth correct on seeded cases
- [ ] FIFO order preserved
- [ ] Order index corresponds to book contents

### T04 — Matching loop: limit/market, partial fills, resting price

- **Goal:** G1 Core correctness
- **Feature:** Matching
- **Scope:** Crossing logic level-by-level, partial fills, execution at resting price, market remainder cancelled, GTC rest / IOC cancel remainder.
- **Dependencies:** T03
- **Proof/test:** Scenario tests + invariant checker after each op
- **Labels:** core, g1-core, matching

Acceptance criteria:
- [ ] Price-time priority never violated
- [ ] No over-fill; quantity conserved
- [ ] Market remainder never rests

### T05 — Cancel and amend semantics

- **Goal:** G1 Core correctness
- **Feature:** Cancel/amend
- **Scope:** Cancel resting, unknown/terminal reject; amend price/qty-increase loses queue position, qty-decrease keeps it; amend may cross.
- **Dependencies:** T04
- **Proof/test:** Scenario tests asserting fill sequence
- **Labels:** core, g1-core, matching

Acceptance criteria:
- [ ] Queue-position rules proven by fill order
- [ ] Unknown/terminal cancel/amend rejected with reason
- [ ] Amended crossing order matches correctly

### T06 — Risk checks and STP cancel-newest

- **Goal:** G1 Core correctness
- **Feature:** Risk/STP
- **Scope:** Pre-mutation checks: validity, position/notional/rate limits, price collar, halted instrument, STP cancel-newest incl. partial self-cross specification.
- **Dependencies:** T04
- **Proof/test:** Tests incl. partial self-cross cases
- **Labels:** core, g1-core, risk

Acceptance criteria:
- [ ] Rejected order leaves book byte-identical
- [ ] STP resting order remains, incoming cancelled
- [ ] Limits checked before mutation

### T07 — Invariant checker and property tests

- **Goal:** G1 Core correctness
- **Feature:** Verification
- **Scope:** Debug invariant checker: uncrossed book, FIFO, conservation, index correspondence; seeded random command streams.
- **Dependencies:** T04,T05,T06
- **Proof/test:** Property test run in CI with seed logged
- **Labels:** core, g1-core, testing

Acceptance criteria:
- [ ] Invariants hold for >=100k seeded random commands
- [ ] Failures reproduce from seed
- [ ] Checker off/cheap in release benchmark build

### T08 — Reference matcher and differential tests (A)

- **Goal:** G1 Core correctness
- **Feature:** Verification
- **Scope:** Slow obviously-correct reference matcher; same seeded streams into core A and reference; compare events, trades, final book.
- **Dependencies:** T07
- **Proof/test:** Differential test in CTest/CI
- **Labels:** core, g1-core, testing

Acceptance criteria:
- [ ] Zero divergence on agreed seed set
- [ ] Divergence prints minimal reproducing stream

### T09 — Event log: append-only, sequenced, CRC-framed

- **Goal:** G2 Determinism & recovery
- **Feature:** Event log
- **Scope:** Versioned record format, strictly increasing sequence, CRC/framing, flush/group-commit policy documented and implemented, ack semantics.
- **Dependencies:** T02,T04
- **Proof/test:** Log round-trip + corruption tests
- **Labels:** core, g2-determinism

Acceptance criteria:
- [ ] Corrupt/truncated tail detected
- [ ] Ack semantics match documented policy
- [ ] Sequence gap-free for accepted commands

### T10 — Snapshot and restore

- **Goal:** G2 Determinism & recovery
- **Feature:** Snapshot
- **Scope:** Snapshot at sequence N: resting orders FIFO, positions, risk, next IDs, config version, hash; restore validates hash/invariants.
- **Dependencies:** T09
- **Proof/test:** Snapshot equivalence tests
- **Labels:** core, g2-determinism

Acceptance criteria:
- [ ] Snapshot+delta equals full replay
- [ ] Invalid snapshot rejected, not silently used

### T11 — Replay and determinism proof

- **Goal:** G2 Determinism & recovery
- **Feature:** Replay
- **Scope:** Replay log into fresh core through same transitions; compare trades/book/hash vs live; core reads no clock/random/external state.
- **Dependencies:** T09,T10
- **Proof/test:** Replay test + hash report
- **Labels:** core, g2-determinism

Acceptance criteria:
- [ ] Replay hash equals live hash on seeded workloads
- [ ] Replay report artefact generated

### T12 — Crash recovery drill

- **Goal:** G2 Determinism & recovery
- **Feature:** Recovery
- **Scope:** Kill process mid-load, restart, recover snapshot+log, verify acknowledged state, gateway opens only after verification.
- **Dependencies:** T11
- **Proof/test:** Scripted kill/restart drill in docs/runbooks
- **Labels:** core, g2-determinism, operability

Acceptance criteria:
- [ ] No acknowledged order lost under chosen ack policy
- [ ] Recovery time measured and recorded

### T13 — SPSC ring buffer

- **Goal:** G3 Gateway & market data
- **Feature:** Ring buffer
- **Scope:** Fixed-capacity preallocated SPSC ring, acquire/release atomics, cache-line padding, bounded overload signal, no steady-state allocation.
- **Dependencies:** None (generic `SpscRing<T, Capacity>`; T14 instantiates it with T02 commands)
- **Proof/test:** Unit + TSan test run
- **Labels:** core, g3-gateway

Acceptance criteria:
- [ ] FIFO order under producer/consumer threads
- [ ] Full ring signals overload, never drops silently
- [ ] TSan clean on ring tests

### T14 — Gateway: validation, tick conversion, sequencing

- **Goal:** G3 Gateway & market data
- **Feature:** Gateway
- **Scope:** Ingress validation, decimal->ticks, duplicate client ID, sequence+timestamp stamping, ring producer, overload reject, report routing.
- **Dependencies:** T01,T02,T13
- **Proof/test:** Gateway integration tests
- **Labels:** core, g3-gateway

Acceptance criteria:
- [ ] Off-tick/invalid rejected before core
- [ ] Duplicate client ID rejected
- [ ] Sequence is fairness order into core

### T15 — Matching thread wiring and execution reports

- **Goal:** G3 Gateway & market data
- **Feature:** Wiring
- **Scope:** Single matching thread per shard consuming ring, emitting events/reports/metrics; graceful shutdown draining policy.
- **Dependencies:** T06,T09,T14
- **Proof/test:** Integration test with simulator commands
- **Labels:** core, g3-gateway

Acceptance criteria:
- [ ] End-to-end order->trade->report path works
- [ ] Shutdown behaviour documented and tested

### T16 — Market data: snapshot + diffs with gap detection

- **Goal:** G3 Gateway & market data
- **Feature:** Market data
- **Scope:** Depth/trades/best/spread publication, sequenced snapshot+diffs, throttling/coalescing, resnapshot on gap.
- **Dependencies:** T15
- **Proof/test:** Protocol tests with simulated gap
- **Labels:** core, g3-gateway, market-data

Acceptance criteria:
- [ ] Client detecting gap resnapshots and marks stale
- [ ] Diff application equals fresh snapshot

### T17 — HTTP/WebSocket API edge

- **Goal:** G3 Gateway & market data
- **Feature:** API
- **Scope:** POST/DELETE/PATCH orders, GET book/trades/position/metrics/health, POST replay, GET benchmarks; WebSocket market data. Edge only, not hot path.
- **Dependencies:** T15,T16
- **Proof/test:** API integration tests / curl script
- **Labels:** api, g3-gateway

Acceptance criteria:
- [ ] API contract documented with examples
- [ ] Health/metrics endpoints respond under load

### T18 — Benchmark harness and workload generator

- **Goal:** G4 Performance proof
- **Feature:** Benchmarks
- **Scope:** Seeded order-flow mixes, warmup, repetitions, core vs end-to-end latency, p50/p90/p99/p99.9/max, throughput, environment capture.
- **Dependencies:** T15
- **Proof/test:** Benchmark smoke in CI, full run documented
- **Labels:** bench, g4-performance

Acceptance criteria:
- [ ] Method recorded with every result
- [ ] Core and end-to-end reported separately
- [ ] Results reproducible from seed+command

### T19 — Book A baseline benchmark report

- **Goal:** G4 Performance proof
- **Feature:** Benchmarks
- **Scope:** Run harness on Book A known hardware, publish report in docs/benchmarks with workload, compiler, flags, percentiles.
- **Dependencies:** T18
- **Proof/test:** docs/benchmarks report artefact
- **Labels:** bench, g4-performance

Acceptance criteria:
- [ ] Report contains no Oracle VM benchmark claims
- [ ] Median and spread across repetitions shown

### T20 — Book B: tick-indexed array behind same interface

- **Goal:** G4 Performance proof
- **Feature:** Book B
- **Scope:** Vector levels indexed by tick offset, cached best, bounded band, empty-level scan, rebasing/reject outside band.
- **Dependencies:** T08,T19
- **Proof/test:** Differential tests A vs B
- **Labels:** core, g4-performance, book-b

Acceptance criteria:
- [ ] Same interface as A, no matching-code fork
- [ ] Band/rebasing behaviour tested
- [ ] Differential A vs B zero divergence

### T21 — Book B benchmark and A/B comparison

- **Goal:** G4 Performance proof
- **Feature:** Benchmarks
- **Scope:** Identical workloads A vs B, before/after report, optimisations that did not help logged too.
- **Dependencies:** T20
- **Proof/test:** docs/benchmarks A/B report
- **Labels:** bench, g4-performance

Acceptance criteria:
- [ ] Comparison uses identical seed/workload/hardware
- [ ] Honest conclusion, including if B does not help

### T22 — Frontend terminal shell and design system

- **Goal:** G5 Finance-terminal frontend
- **Feature:** Shell
- **Scope:** React TS Vite, dark dense terminal, tabular numerals, colour-as-meaning, keyboard-first, panel layout, routes /, /book, /trade, /replay, /benchmarks, /ops, /design.
- **Dependencies:** None (scaffold)
- **Proof/test:** Frontend build + manual route check
- **Labels:** frontend, g5-frontend

Acceptance criteria:
- [ ] All seven routes render
- [ ] No consumer-style cards/hero; density matches design doc
- [ ] Keyboard navigation to routes works

### T23 — Frontend live book/trades wiring

- **Goal:** G5 Finance-terminal frontend
- **Feature:** Live data
- **Scope:** WebSocket snapshot+diffs, sequence-gap resnapshot, stale indicators, throttled rendering, tick->decimal formatting only.
- **Dependencies:** T16,T17,T22
- **Proof/test:** Frontend tests for diff/gap/formatting
- **Labels:** frontend, g5-frontend

Acceptance criteria:
- [ ] Gap triggers resnapshot and stale state
- [ ] Numerals do not jitter (tabular figures)
- [ ] Frontend performs no matching/P&L truth maths

### T24 — Frontend trade/replay/benchmarks/design pages

- **Goal:** G5 Finance-terminal frontend
- **Feature:** Pages
- **Scope:** Order-entry simulator with reject reasons, replay runner + hash compare, benchmarks report view, design docs rendered.
- **Dependencies:** T17,T21,T23
- **Proof/test:** Manual demo script walkthrough
- **Labels:** frontend, g5-frontend

Acceptance criteria:
- [ ] Reject reasons shown verbatim from backend
- [ ] Replay hash match/mismatch clearly shown
- [ ] Benchmark page labels hardware/method

### T25 — Docker Compose + Caddy deployment

- **Goal:** G6 Deployment & operability
- **Feature:** Deploy
- **Scope:** Compose services core/caddy/frontend/ops, resource caps, healthchecks, volumes for log/snapshots, Caddy HTTPS, .env.example, no secrets in repo.
- **Dependencies:** T15,T22
- **Proof/test:** Compose config + local up/health check
- **Labels:** deploy, g6-operability

Acceptance criteria:
- [ ] docker compose config validates
- [ ] Stack starts locally from README instructions
- [ ] Resource caps sum within 2 OCPU/12GB budget

### T26 — Oracle Always Free deployment and backup/restore

- **Goal:** G6 Deployment & operability
- **Feature:** Deploy
- **Scope:** Oracle Arm VM runbook, multi-arch images, firewall/SSH, off-box log/snapshot backup, restore drill, disposable-VM recovery.
- **Dependencies:** T25
- **Proof/test:** Runbook + restore drill record
- **Labels:** deploy, g6-operability

Acceptance criteria:
- [ ] Restore drill from backup succeeds
- [ ] VM loss recovery documented step-by-step
- [ ] £0 guardrails: no paid services enabled

### T27 — CI: build, tests, sanitizers, images

- **Goal:** G6 Deployment & operability
- **Feature:** CI
- **Scope:** GitHub Actions: C++ build/CTest, ASan/UBSan, frontend build, Python checks, container build, benchmark smoke.
- **Dependencies:** T07,T22,T25
- **Proof/test:** CI run links in PRs
- **Labels:** ci, g6-operability

Acceptance criteria:
- [ ] CI green on main
- [ ] Sanitizer job catches seeded fault in test branch check
- [ ] No secrets required for PR CI

### T28 — Observability: metrics, logs, alerts/demo checks

- **Goal:** G6 Deployment & operability
- **Feature:** Observability
- **Scope:** Metrics endpoint/counters/histograms, structured sequence-correlated logs, health/stale/overload/disk/backup checks.
- **Dependencies:** T15,T25
- **Proof/test:** Metrics scrape + log inspection
- **Labels:** operability, g6-operability

Acceptance criteria:
- [ ] Rejects by reason and ring depth visible
- [ ] Logs contain no secrets
- [ ] Overload and stale-data states observable

### T29 — Kafka downstream optional profile

- **Goal:** G6 Deployment & operability
- **Feature:** Kafka
- **Scope:** KRaft single broker Compose profile off by default, downstream event publisher, lag metric, catch-up from log, capped heap/retention/disk.
- **Dependencies:** T09,T25
- **Proof/test:** Profile up/down + lag check
- **Labels:** deploy, g6-operability, kafka, cut-first

Acceptance criteria:
- [ ] Core correct with Kafka down/absent
- [ ] Publisher catches up from log after outage
- [ ] Profile off by default; £0 guardrails documented

### T30 — MCP read-only investigation tools

- **Goal:** G7 LLM ops at edges
- **Feature:** MCP tools
- **Scope:** Allowlisted tools get_book, explain_reject, search_events, replay_status, benchmark_summary; audit log; no book mutation path.
- **Dependencies:** T17,T28
- **Proof/test:** Tool contract tests
- **Labels:** ops, g7-llm-ops

Acceptance criteria:
- [ ] No tool can mutate book/risk
- [ ] Every tool call audited
- [ ] Tools work with LLM layer absent (direct call tests)

### T31 — Evaluated retrieval over runbooks/incidents/design

- **Goal:** G7 LLM ops at edges
- **Feature:** Retrieval
- **Scope:** Index design docs/runbooks/incidents, labelled query set, nDCG/recall gate, citations to source chunks/events.
- **Dependencies:** T30
- **Proof/test:** Retrieval eval report
- **Labels:** ops, g7-llm-ops

Acceptance criteria:
- [ ] Evaluation set and scores published in repo
- [ ] Answers cite sources; below-gate retrieval flagged

### T32 — HITL incident drafting and approval queue

- **Goal:** G7 LLM ops at edges
- **Feature:** HITL ops
- **Scope:** LLM drafts incident/action with evidence, frontend /ops approval, backend executes only approved action via gateway/ops path, full audit.
- **Dependencies:** T24,T30,T31
- **Proof/test:** End-to-end approval test
- **Labels:** ops, frontend, g7-llm-ops

Acceptance criteria:
- [ ] Unapproved proposal cannot execute
- [ ] Approval cannot bypass backend risk checks
- [ ] Audit shows actor/proposal/approval/result

### T33 — Post-trade / backtest analysis narration

- **Goal:** G7 LLM ops at edges
- **Feature:** Analysis
- **Scope:** Python research replay/backtest driver + analysis narrating measured numbers only, no invented alpha; strategy complexity cut-first.
- **Dependencies:** T11,T21,T31
- **Proof/test:** Analysis report artefact
- **Labels:** research, ops, g7-llm-ops, cut-first

Acceptance criteria:
- [ ] Narration numbers trace to benchmark/replay artefacts
- [ ] No alpha/prediction claims

### T34 — Demo script, README proof and interview rehearsal pack

- **Goal:** G8 Presentation & proof
- **Feature:** Presentation
- **Scope:** Demo script, architecture walkthrough, decision/counterargument rehearsal, failure modes, roadmap, honest claim boundary everywhere.
- **Dependencies:** T21,T24,T26,T32
- **Proof/test:** Recorded/walked demo checklist
- **Labels:** docs, g8-presentation

Acceptance criteria:
- [ ] Demo runs from clean checkout instructions
- [ ] Every locked decision explainable without notes
- [ ] No production-experience or benchmark overclaim

### T35 to T41

The details are in the GitHub issues #82 to #88. #81 has the design of G9.

## Sequencing

1. G1 core correctness T01-T08 — nothing else matters if matching is wrong.
2. G2 determinism/recovery T09-T12 — events are truth, replay proof.
3. G3 gateway/market data T13-T17 — sequenced ingress and observable state.
4. G4 performance T18-T21 — baseline A, then B, honest A/B report.
5. G5 frontend T22-T24 — terminal shell can start in parallel after scaffold; live wiring needs T16/T17.
6. G6 deployment/operability T25-T29 — Compose shape early, Oracle proof after core service exists.
7. G7 LLM ops T30-T33 — only after core correct and measured; MCP tools first.
8. G8 presentation T34 — demo/rehearsal from measured artefacts.
9. G9 end-to-end product T35-T39 — one start command first, then the order routes, then the switch of the pages, then the proof. T40 is on hold.

## Cut lines

Protect: T01-T12 correctness/determinism, T18-T21 measurement, design record.
Cut first: T29 Kafka enablement, T33 post-trade narration depth, FOK inside T04,
frontend polish in T22-T24, extra symbols/accounts, strategy complexity.
Never cut invariant/property/differential tests to save time; cut features instead.

## Definition of done (every ticket)

Acceptance criteria checked, proof/test artefact linked in PR, design docs
updated if implementation deviates, no unmeasured performance or production
claims introduced, CI green.
