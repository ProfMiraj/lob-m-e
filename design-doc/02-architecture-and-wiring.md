# Limit Order Book Matching Engine — Architecture and Wiring

Status: design locked 2026-12-24. Companion to `01-parts-and-inner-machinery.md`.
Principle: deterministic single-threaded core, everything else at edges. Events are truth, state is a cache.

## 1. System context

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
                    |
                    +--> Python research/backtest
                    +--> Risk/dashboard consumers
                    +--> LLM ops layer (retrieval, MCP read tools, HITL)
```

No arrow from Kafka, Python, frontend or LLM back into matching decisions. The orders of the pages come through the Python service (D13): it finds the person and the account, and checks the owner before a cancel and an amend. It makes no risk decision and no matching decision: its commands enter through the gateway like those of each other client. Approved ops actions re-enter only as normal commands through gateway, with audit identity.

## 2. Modular monolith boundaries

Core deployable modules, one process initially:
- `instrument`: config, tick/lot/band validation.
- `book`: price levels, FIFO queues, order index, depth, best bid/ask. Implementations A sorted map, B tick-indexed array behind common interface.
- `matching`: crossing logic, fills, remainder, amend/cancel application.
- `risk`: pre-trade checks, position/notional/rate/collar limits, STP.
- `events`: event types, sequencing, log writer, snapshot, replay.
- `gateway`: ingress validation, conversion, sequencing, ring producer, report routing.
- `marketdata`: depth/trades publication, snapshot/diff sequencing, throttling/coalescing.
- `metrics`: latency histograms, throughput counters, reject reasons, queue depth.
- `config`: instruments/accounts/limits loading, validation, graceful shutdown. As built, nothing is loaded: `lob_core` has one built-in instrument, `DEMO`, with fixed limits.

Edge services/processes:
- `frontend`: React/TypeScript static build served via Caddy.
- `ops`: Python service for retrieval, MCP tools, incident drafting, HITL approval queue, and the order routes with a login and an owner check (T36), which the pages use (T37).
- `research`: Python feed generation, replay/backtest, benchmark support.
- `kafka` optional Compose profile: single-broker KRaft, downstream publisher consumer only.

Dependency rule: core modules depend on value types/config only. No network, disk, clock, randomness, Kafka, HTTP or LLM calls inside matching/book/risk decision code. Time and sequence enter as command fields stamped at gateway and journaled.

## 3. Symbol sharding by design

Week one implements one shard. Interfaces assume partition by symbol:
- One matching thread owns one symbol book, no shared mutable book state.
- Commands routed by symbol to shard ring.
- Cross-symbol risk/position aggregation is downstream/event-derived, not synchronous in matching path, unless a future design explicitly trades latency for global limits.
- Scaling path: add shards/threads, then processes/nodes, without changing per-symbol matching logic.

## 4. Command flow, step by step

1. Client sends New/Cancel/Amend via API/WebSocket/simulator.
2. The Python service authenticates the person and sets the account, on its order routes (T36). For a cancel and an amend, it also checks that the order is an open order of this account. It takes at most 10 order commands in any second from each person (T38, 7.2). The orders of the pages take this way (T37). A program that reaches the port of the core skips it, because the core has no login. Gateway validates shape, symbol, side, quantity, decimal price.
3. Gateway converts price to integer ticks, rejects off-tick/invalid with a reason in the response and no ring entry; rejects by the core are sequenced events.
4. Gateway checks duplicate client order ID (key: account + client order ID), stamps sequence and ingress timestamp (wall clock, ns since Unix epoch).
5. Gateway tries push to SPSC ring. Full: overload reject, metric incremented, no silent drop. A sequence and a client order ID are used only when the push succeeds, so gateway rejects (steps 2-5) are responses without a sequence, the ring sees a gap-free sequence, and an overloaded client may retry with the same ID. Reject codes are `lob::RejectReason` (T02); malformed, out-of-range and off-tick prices all return `InvalidTick` (T14, `core/src/gateway/gateway.*`).
6. Matching thread dequeues in sequence order. This order is the fairness order.
7. Risk/STP/validity checks against current derived state before mutation. In code (T06): `lob::submit` in `core/include/lob/risk.hpp` runs the risk checks (halt, quantity, FOK, price band, order size, notional, worst-case position, rate) before any mutation. STP needs the resting order each fill would meet, so it runs inside the fill loop (`lob::execute`), before each fill; a self-cross cancels the incoming remainder.
8. If rejected: emit reject event, update metrics, return report. Book unchanged.
9. If accepted: match against opposite book by price-time priority, generating trades at resting prices, updating remaining quantities, removing filled orders/levels, updating order index.
10. Remainder handled by type/TIF: rest, cancel, or terminal.
11. Events appended to log with sequence; acknowledgement/report semantics tied to flush policy (as built: 6.1, 6.2).
12. Derived state updated: book, depth, position, risk usage.
13. Market data diffs and execution reports published. Frontend coalesces/throttles rendering.
14. Optional downstream publisher copies events to Kafka. Failure here does not block matching; lag metric, catch-up from log.

Cancel flow: gateway sequence -> ring -> core lookup order index -> if resting, remove from level queue, emit cancelled; if unknown/terminal, reject event.
Amend flow: lookup -> validate new price/quantity -> apply queue-position rule -> possible immediate cross if new price crosses -> events for amend and any trades.

## 5. Concurrency model

- Matching thread: sole writer of book/position/risk state for its shard.
- Gateway: one producer at a time. The API serves many client threads, and each one submits under one mutex, the producer lock (`api::Api`, T17). The lock covers the sequence, the duplicate check and the push, so the ring sees one producer and a sequence without gaps. A second gateway object, or a producer outside this lock, needs an MPSC ring or sequencing per gateway.
- Matching thread to API: the matching thread hands each committed batch (events and reports) to `api::Feed`, a linked list without a lock. The feed's own thread gives it to the read model. So the matching thread takes no lock of the API and waits for no client and no server thread (`matching_does_not_wait` in `core/tests/test_api.cpp`). The list has no upper bound; the limit on order commands (section 7) keeps it short.
- Read model: two mutexes. One guards the reports, the positions and the last diffs, and is held only for short steps. The other guards the copy of the book for readers. A reader can hold it as long as a large book takes to encode, and that delays other readers of the book, but no report (`a_book_reader_holds_up_no_report`).
- Market data/metrics/log writer: consumers of emitted events. Log append ordering must preserve event sequence; if asynchronous, acknowledgement semantics and crash loss window documented.
- No locks around the engine's book. Atomics, with acquire/release ordering: the ring's head and tail (cache-line padding), the engine's stop flag, and the feed.
- Frontend/ops/research never share memory with core; API/WebSocket/Kafka/log files only.

## 6. Event log, snapshot, replay wiring

Event record fields: sequence, ingress timestamp, symbol, event type, order IDs, account, side, price ticks, quantity, remaining, trade counterparty, reject reason, schema version. `sequence` and ingress timestamp are those of the command that caused the event; one command may cause several events, kept in emission order (T02, `lob::EventHeader`). Symbol comes from the book/shard that wrote the record. Binary or structured text format chosen at implementation spike; must be versioned, CRC/framed, append-only.

Snapshot fields: sequence, instrument config version, resting orders by level/FIFO, positions, risk usage, next IDs, hash.
Recovery: load latest valid snapshot, replay subsequent log events through same state-transition code, verify hash/invariants, then open gateway.
Replay/backtest: feed recorded commands/events into fresh core, compare trades/book/hash. Deterministic because core reads no clock/random/external state.

Acknowledgement policy options to lock at implementation:
- Ack after log flush: safest, higher latency.
- Group commit: batch flush, ack after batch durable, documented latency/throughput trade-off.
- Ack before flush: fastest, possible acknowledged loss on crash, not acceptable for production-ready claim unless explicitly labelled demo mode.

### 6.1 Event log as built (T09)

Code `core/src/log/event_log.{hpp,cpp}` (namespace `lob::eventlog`); tests `core/tests/test_event_log.cpp`.

- **What is logged:** every `lob::Event` the matching thread emits (accepts, core rejects, trades, cancels, amends, expiries), in emission order. Commands are not logged as such: an `OrderAccepted` carries the whole `Order`, so its `NewOrder` can be rebuilt. Gateway rejects never reach the core and are not logged.
- **Files:** one log file per instrument book. The directory is `eventlog::default_dir()`: `$LOB_LOG_DIR` (compose sets `/data/event-log`), else `./event-log`. A new log, its lock file (6.4) and a new snapshot (6.3) have the mode 0600: only the user of the core reads them. In the compose project that is the user 10001. The backup and the restore run in the image of the core as the same user, and the Kafka publisher runs as root. Any other container that needs these files must run as the user of the core.
- **Frame:** `u32 payload length | u32 CRC-32 of the payload | payload`. The CRC is CRC-32/IEEE, the one zlib computes. Payload: `u16 format version | u8 event type (index in lob::Event) | u64 record number | 16-byte symbol, NUL-padded | the event struct's bytes`. The event bytes start with `EventHeader` (schema version, gateway sequence, ingress time).
- **Byte layout:** little-endian host order; the build refuses a big-endian target. Event structs are written as the compiler lays them out, padding included. A log is read by a build with the same struct layout; reading it on another platform is not tested. Compare records by value (`operator==`), never by file bytes.
- **Versions:** `eventlog::kFormatVersion` (now 1) changes when the frame, the payload prefix or the order of `lob::Event` alternatives changes. `lob::kEventSchemaVersion` changes when an event's fields change. The reader refuses any other version as `Corrupt`; there is no migration yet.
- **Identity and gap-free:** each record has a record number: 1 for the first, +1 per event, continued when a log is reopened. That number is the dense, unique identity. The gateway sequence in `EventHeader` is shared by every event of one command. The gateway uses a sequence only for a command that reaches the core (T14, step 5 above), and each such command emits at least one event. So each record's sequence equals the previous record's or is one more; a new log starts at 1. The writer refuses an event that breaks this rule, and the reader reports it as `OutOfOrder`. After a restart, the gateway must resume at the log's last sequence + 1 (T12).
- **Reader:** `eventlog::scan(file, on_record)` reads from the start, hands over each valid record in order, and stops at the first bad one. It returns `Clean`, `Truncated` (the file ends inside a frame), `Corrupt` (bad length, CRC, type or version) or `OutOfOrder` (record number not previous + 1, or a sequence that skips or goes down), with the count of valid records and the byte where the valid prefix ends. A read that stops before the file's size, or a path that is not a regular file, throws: a read error is never reported as a clean or torn tail.
- **Writer:** the matching thread is the only writer. The file is opened with `O_APPEND`; the writer never truncates or rewrites it. Opening an existing log scans it first; a log that is not `Clean` is refused. Recovery (6.4) runs before it and cuts a torn tail.
- **Acknowledgement policy: group commit.** `append(events)` takes one command's events, buffers them in memory and returns the number of its last record. `commit()` writes the buffer, calls `fsync`, and returns `committed()`. The matching thread (T15) appends each command of a batch, commits once, then releases the execution reports of every command whose last record number is at most `committed()`. A batch of one command is "ack after log flush". Nothing is acknowledged before it is durable. A crash loses only commands that were never committed, so never acknowledged. The writer's destructor does not commit. A failed write or fsync makes every later call throw: a retried fsync can report success for data the kernel already dropped, so the shard stops and recovers from the log. Ack before flush is not built. No latency or throughput figure is claimed; batch size is T15's choice, measured in T18.
- **Durability scope:** on Linux (the deploy target) `fsync` flushes the file and, when the file is new, its directory entry. On macOS `fsync` does not flush the drive cache, so local runs make no durability claim.

### 6.2 Matching thread as built (T15)

Code `core/src/engine/engine.{hpp,cpp}` (namespace `lob::engine`); tests `core/tests/test_engine.cpp`; binary `core/src/main.cpp`.

- **One thread per instrument.** `Engine` starts the thread in its constructor. The thread is the only consumer of the instrument's `gateway::CommandRing` and the only writer of its book (`MapBook`), risk state and event log (section 5).
- **Loop.** The thread pops up to 64 commands from the ring (a batch). For each command it does the following, in this order:
  1. A `NewOrder` takes the next order id. Ids are dense: 1, 2, 3, with no gaps. A rejected new order also takes an id. The engine keeps the last id issued.
  2. `lob::submit` runs the risk checks, then the book operation (steps 7-12 above).
  3. The command's events go to `eventlog::Writer::append`.
  4. The events become execution reports, held back for now.

  After the batch, `commit()` writes the log and calls `fsync` once (group commit, 6.1). Then the reports of the whole batch go to the `ReportSink`, in order, and after them the batch's events go to the `EventSink` (section 7). A snapshot that is due (6.4) comes last. No report leaves before its command is durable. The thread reads the clock two times for each batch, before and after the commit. It publishes the batch's numbers for the metrics (section 10) after the reports and before the `EventSink` call. When the ring is empty, the thread sleeps 50 us before it polls again. The batch size of 64 and the 50 us sleep are not tuned: T18 measures them.
- **Execution reports** (`ExecutionReport`) are derived from events. Each report goes to one account: the order's owner, or for a reject the account that sent the command. `OrderAccepted`, `OrderAmended`, `OrderCancelled` and `OrderExpired` give one report each. A `Trade` gives two: one for the aggressor, then one for the resting order. An `OrderRejected` gives one report to the account in the event, which is always the requester's account. The risk checks (`lob::submit`, `risk.hpp`) and the book (`InvalidQuantity`) refuse only an amend of the order's owner, because the owner check comes first (T40). For a resting order of another account, the report has the reason `UnknownOrder`, the client id 0 and 0 open lots, so it shows nothing of the order. Each report carries the command's sequence, the account, the client order id, the order id, the price, the quantity, the lots still open and the reject or STP reason. Trades and cancels name only an order id, so the engine keeps the account and client order id of each open order. It drops them when the order reaches zero open lots. The sink runs on the matching thread and must not throw or wait. The API's feed (section 5) takes the reports from there, and the read model (section 7) hands them to the request that waits for them.
- **Gateway rejects** are responses from `Gateway::submit`. They never reach the ring, so they have no event and no report (6.1).
- **Shutdown (drain).** Stop the producer first (the gateway or API). Then `stop()` sets a flag and joins the thread. The thread reads the flag before it pops. After it sees the flag, it keeps taking batches until a pop finds the ring empty. So every command pushed before `stop()` is matched, logged, committed and reported before `stop()` returns, and the ring is left empty. A second `stop()` does nothing. The destructor calls `stop()`. `lob_core` blocks SIGINT and SIGTERM and waits for one. Then it stops the server (7.1), which returns when no request is in progress and none can come, and then the engine, and exits with 0. The scope of the server in `main.cpp` gives this order. The other one could lose a command between the two, and its client would get 504. Tested in `stop_drains_the_ring` and `stop_answers_what_it_took`; the end-to-end path is tested in `order_trade_report_end_to_end`.
- **Failure (fail-stop).** A log write or `fsync` failure, or a broken invariant (an exception on the matching thread), ends the process. No command after the last commit was acknowledged. The next start recovers from the log (6.4). Tested in `a_failed_log_write_ends_the_core` (`test_process`). Only an I/O error of the snapshot does not end the process (6.4).
- **Restart.** `Engine` starts from the `snapshot::State` that recovery rebuilt (6.4): the book, the risk state, the order ids and the owners of the resting orders. It refuses a state that does not cover the whole log.
- **Not built here:** halt and resume commands (`RiskState::halted` has no event yet). Metrics and logs: section 10 (T28).

### 6.3 Snapshot as built (T10)

Code `core/src/log/snapshot.{hpp,cpp}` (namespace `lob::snapshot`, in library `lob_log`); tests `core/tests/test_snapshot.cpp`.

- **Taken at a log record, not a sequence:** a snapshot covers the log up to record N, and records N's gateway sequence too. It is written only between commands (`State::between_commands()`), so the delta starts with a whole command. Writing one inside a command throws, and so does writing one that does not end at the log's `committed()` record: a crash could lose later records and leave the snapshot ahead of the log, and the snapshot takes the chain of the log there. Recovery (T12) must likewise refuse a snapshot whose record is past the log's last valid record.
- **State:** `snapshot::State` holds one instrument book's core state: the book (`MapBook`), the risk state (`RiskState`), `last_id` (ids 1..`last_id` were issued, design-doc/01 6), the last record number and its sequence.
- **Contents:** format version (`snapshot::kFormatVersion`, now 2), event schema version (`lob::kEventSchemaVersion`), body length, then the body: instrument config version (given by the caller, stored as given), record, the chain of the log at that record (below), sequence, `last_id`, the halt flag, the resting orders (bids then asks, each side in priority order, so FIFO within a level, every `Order` field), the per-account risk usage by account id (position, open buy and sell lots, rate window). Last, a CRC-32 (the event log's) of every byte before it. Each field is written on its own, so equal states give equal bytes and an equal CRC. The risk state's per-order map is not stored: it is the resting orders, rebuilt on restore. The halt flag is stored, but replay cannot rebuild it: halt and resume emit no events yet, so a full replay always ends with the flag off. The CRC detects damage, not tampering.
- **A snapshot names its log.** `eventlog::Record::chain` is one value for the log's records 1 to this one: `chain = (chain ^ CRC of the frame) * 0x100000001b3`, from 0. The writer and the scan have the CRC of each frame in any case, and each scan starts at record 1. So the chain costs one XOR and one multiplication for each record and no extra read, and the format of the log does not change. The CRC of record N alone would not be enough: two logs can have the same record N after different ones, for example two buys at the same price after two different first orders. For one CRC the step maps no two values to the same one. So if the CRC of one record differs, each later chain differs. Two logs that differ in more records can have the same chain only by chance. This finds mistakes, not an attacker.
- **Atomic write:** a temp file next to the snapshot (never through a symbolic link in its place), `fsync`, `rename` over the old one, `fsync` of the directory. A failure before the rename leaves the old snapshot as it was and removes the temp file. If the directory `fsync` after the rename fails, `write` throws, the file holds the new snapshot, and a crash may bring back the old one. The directory is `snapshot::default_dir()`: `$LOB_SNAPSHOT_DIR` (compose sets `/data/snapshots`), else `./snapshots`.
- **Restore validates before use:** `snapshot::read` checks, in order, the two versions (no migration: another version is refused), the length (shorter is `truncated`), the CRC, then the content: each order can rest (live, GTC limit, 0 < remaining <= quantity, id in 1..`last_id`), no id twice, the book is not crossed, and each account's open lots equal its resting orders. The first failure throws `snapshot::Invalid` naming it; an invalid snapshot is never returned. If the snapshot is from this log is a check of the caller, who reads the log (`snapshot::check_log`, in `replay::run` and in recovery). Falling back to an older snapshot or a full replay is recovery's choice (T12).
- **Replay from events:** `State::apply(record)` takes the log's records in order (each must be the previous + 1). The first event of a command re-runs that command through the matching code: `OrderAccepted` rebuilds the `NewOrder` and calls `match`, `OrderAmended` calls `amend_order`, `OrderCancelled` calls `cancel_order` (account: the resting order's, as these events do not carry it), `OrderExpired` takes the order off the book. `OrderRejected` changes nothing. Each later event of the command must equal the next event that code emitted, so a log that disagrees with the code is refused, not applied. The risk state is updated from each event (`RiskState::apply`), as `lob::submit` does live. Risk checks are not re-run: the log's accept or reject stands. So snapshot at N plus records after N, and replay from record 1, use one code path.
- **`last_id` from events:** an `OrderAccepted` or `OrderRejected` sets `last_id` to at least its order id, except a reject `UnknownOrder`, whose id may never have been issued. This holds because the engine (T15, `lob::Engine`) issues one id per new order, accepted or rejected (the reject carries it), and the core tests do the same.
- **Proof:** `snapshot_plus_delta_equals_full_replay`: 20 seeded streams of 300 commands (3 accounts, every order type and time in force, amends, cancels, expiries, risk rejects) through `lob::submit`, logged with the T09 writer; a snapshot at a seeded command; then snapshot + delta, full replay and the live state compared by value. `invalid_snapshot_rejected`: bad hash, truncated at six lengths, too long, wrong format and schema versions, and content that breaks each invariant under a valid CRC.

### 6.4 Crash recovery as built (T12)

Code `core/src/log/recovery.{hpp,cpp}` (namespace `lob::recovery`, in library `lob_log`), the snapshot schedule in `core/src/engine/engine.cpp`; tests `core/tests/test_recovery.cpp`; runbook and drill in `docs/runbooks/crash-recovery.md`.

- **Order at start.** `lob_core` takes the lock of the log (below), calls `recovery::recover(log, snapshot)`, then builds the API read model from the state it returns (section 7) and starts `Engine` on that state, then opens the gateway and the server. So a client that gets an answer sees the recovered market. If recovery throws, the process prints the reason and exits with 1: no engine runs and no gateway opens.
  1. Read the snapshot. An invalid one (6.3), also one of an older format version, is not used: the log holds every record, so recovery replays it from record 1 and reports why (`snapshot_refused`). The next snapshot of this core replaces it.
  2. Scan the log. At the snapshot's record, compare the chain (6.3): a snapshot of another log is not used, as in step 1. Apply the records after the snapshot (`State::apply`, 6.3), and note the last record that ends a command.
  3. Refuse to start if acknowledged records may be gone (below).
  4. Cut the log after the last whole command, with `fsync`. The bytes after it come from a commit that did not finish, so nothing in them was acknowledged.
  5. Build the state with `replay::run` (T11), which reads the cut log again and must find it clean, and compute its state hash. Keep the last 100 trades of this read for the API read model: the snapshot holds no trades.
- **What is verified:** the CRC of every log record and of the snapshot, the content of the snapshot and that it is from this log (6.3), and that the matching code emits exactly the logged events for every record after the snapshot. `lob_replay <log> --live-hash <hash>` repeats the check from record 1, without the snapshot.
- **When it refuses.** The log is `Corrupt` or `OutOfOrder`, or disagrees with the matching code. Or the log ends before the snapshot's record: a snapshot covers committed records only, so those records were committed and are missing. A replay of the shorter log would lose acknowledged orders without a sign. A refusal changes no file.
- **What survives a crash.** Every acknowledged command. A command that was logged but not yet acknowledged can survive too, so a client without an answer does not know the result of its order.
- **Snapshot schedule.** The matching thread writes `<symbol>.snap` after the commit that takes the log past a multiple of 10,000 records, after that batch's reports. The thread waits for the write. The number is not tuned.
- **A failed snapshot does not stop the core** (decided 2026-12-25). On an I/O error (`std::system_error`), the thread logs `snapshot_failed` with the record and the text of the error, and goes on. It tries again at the next multiple of 10,000 records. No order is lost, because the log has every record.
  - A restart starts from the old snapshot, or replays the whole log if there is none. It gives the same state and takes longer. If only the last step of the write failed, the `fsync` of the directory, the new snapshot is in place and is good (6.3).
  - A failed write does no more than a good one, except that it removes the temp file and writes one log line. This line comes from the matching thread, so a stdout that nobody reads can hold the thread.
  - A limit: no metric and no health state shows a failed snapshot, only the log line.
  - Everything else still ends the process (6.2): a snapshot inside a command or at a wrong record, and no memory.
  - Tested in `a_failed_snapshot_stops_nothing` (`test_recovery`), `a_failed_snapshot_is_logged` (`test_process`) and `a_failed_write_keeps_the_old_snapshot` (`test_snapshot`).
- **One snapshot directory for each log.** The lock (below) is on the log only, so two cores with two logs can still use one snapshot directory, and each one replaces the snapshot of the other. That costs only time: recovery refuses the snapshot of the other log and replays its own from record 1 (`a_snapshot_of_another_log_is_refused` in `test_recovery`, `the_snapshot_of_another_core_is_refused` in `test_process`). If the log ends before that snapshot's record, recovery cannot compare the two. Then it refuses to start, because its own records could be missing.
- **Recovery time.** `lob_core` measures it from the start of recovery until the matching thread runs, and prints it as `recovery_us`. A start reads the whole log three times (steps 2 and 5, and the `Writer`), so the time grows with the log. The snapshot saves only the matching work.
- **The gateway goes on where the log ends.** Its next sequence is the log's last sequence + 1. It knows the client order id of every new order in the log, accepted or rejected, so it refuses a second use after a restart too (section 4, step 4). The ids come from step 2: that scan reads every record from 1 in any case, also the records that the snapshot covers. The snapshot holds no client order ids. So the ids cost no extra read. They cost memory: one set entry for each new order since record 1, for as long as the process runs. The id of an order that step 4 cuts off is free again.
- **One process for each log.** `lob_core` takes `eventlog::Lock` before recovery, which can cut the log, and holds it until it ends. The lock is an `flock` on `<log>.lock`, not on the log: a restore replaces the log file, and a lock on the old file protects nothing. The kernel ends the lock with the process, also after a kill, so there is no stale lock to remove. A second `lob_core` on the same log prints the reason and exits with 3. The lock holds between the processes and the containers of one machine; a network file system can ignore it.

## 7. API and frontend wiring

HTTP API (edge, not hot path):
- `POST /orders`, `DELETE /orders/{id}`, `PATCH /orders/{id}` simulator/order entry, `GET /orders?account=`.
- `GET /book/{symbol}?depth=`, `GET /trades`, `GET /position`, `GET /metrics`, `GET /health`.
- `GET /events?order_id=&account=&type=&from_seq=&to_seq=&limit=` for the ops service only (section 8, `search_events`). It names the accounts of all clients, so Caddy does not pass it on.
- `POST /replay` and `GET /replay` (7.3), `GET /benchmarks`. The ops service has its own routes under `/ops-api/*`, with approval actions audited, and order routes with a login at `/api/orders`, `/api/orders/{id}` and `/api/position` (`docs/ops-api.md`). The page `/trade` uses these order routes, and no page sends an order to the core itself (T37).

WebSocket:
- Connect: snapshot with sequence.
- Then diffs: level changes and trades, each sequenced. The metrics are not in this stream (`GET /metrics`).
- Client detects gap: request resnapshot, mark stale until snapshot arrives.
- Server throttles/coalesces book updates for rendering; trades tape bounded.

As built (T17): the contract, with tested examples, is `docs/api.md`; the handlers are `core/src/api/` and open no socket; the server is `core/src/server/` (7.1). The engine's two sinks hand each committed batch to the feed (section 5). On the feed's thread, the API read model feeds `md::Publisher`, flushes one diff per batch and keeps the last 256 diffs. API threads read a copy of the published state, which takes up the diffs it lacks before each read, so a read shows every command that was answered before it. After a restart the read model starts from the state and the last trades that recovery returns (6.4): the resting orders, the positions, the trade tape, and a market data sequence that starts at the log's last command sequence (`docs/api.md`, "After a restart").

`GET /events` reads memory, never the log file (`core/src/api/event_tail.*`). The feed's thread adds each committed event to a list of the last 10,000, with its record number and the owner of each order. A request looks through this list under a lock of its own, so it can hold up the feed for one such look, and the matching thread never (section 5). After a restart, recovery fills the list from the log, so the answers are the same as before (`events_route`, `restart_after_any_command`). Each event of the list equals the record of the file (`events_match_the_log`).

`GET /benchmarks` gives the bytes of one file, at most 250,000 bytes, which the core reads at its start and keeps in memory (`LOB_BENCHMARKS_FILE`, default `docs/benchmarks/summary.json`). Without a usable file the core still starts, and the route answers 404.

Frontend routes: `/` overview, `/book`, `/trade`, `/replay`, `/benchmarks`, `/ops`, `/design`.
Frontend responsibilities: prices as the core sends them (decimal strings), tabular numerals, keyboard navigation, approval clicks, stale indicators. No matching, risk or P&L truth calculation.

Login of the pages (T37): a person enters a token one time, on `/trade` or on `/ops`, and it is good for both until `Log out`, a 401 or a reload. The token is only in the memory of the tab, and it goes only to the Python service. The account comes from the token, so no order request names one. The other pages and `/ws/` need no login, because what they show is public. Why the page holds the token, and which protection this lacks: `docs/ops-api.md`, section Decisions.

### 7.1 Server decision (T17, decided 2026-12-25)

`lob_core` serves HTTP and WebSocket with its own small server on POSIX sockets, without a library. The server is only a transport: it hands each request to `api::Api::handle` and knows one path, `/ws/`, which it needs for the WebSocket. So another server can replace it later.

- **Why:** the core has no third-party dependency today. A build downloads nothing, and no library needs security updates. Caddy stands in front: it ends TLS and speaks HTTP/1.1 to the core. So the core needs only a subset: bodies with a `Content-Length` of at most 4096 bytes, keep-alive, and WebSocket text frames.
- **The cost:** we own the parsers of bytes that we do not trust. So every limit is fixed (header bytes, header count, body, frame size, time, connections), the server refuses a request outside the subset and never guesses, and tests with malformed input run on the parsers under the sanitizers.
- **Rejected:** Boost.Beast, the proven choice, because it adds a large set of headers to every build and image. uWebSockets, because it adds its own event loop and a C library to track.

As built, in `core/src/server/`. The limits, with their numbers, are in `docs/api.md`, section Server.

- **Parsers:** `http.cpp` and `websocket.cpp` are pure functions of bytes, without a socket. Their verdict on a request does not depend on how the bytes arrive. The tests are tables of malformed input, seeded random bytes, and each input split at each position (`test_http.cpp`, `test_websocket.cpp`).
- **Request smuggling:** Caddy and the core must agree on where each request ends. So the HTTP parser refuses each form that two parsers can read in two ways: a bare CR or LF, a folded header, a space before the colon, a `Content-Length` with a sign or a list or twice, and any `Transfer-Encoding`. After such a request the connection closes, and the bytes behind it never run (`a_malformed_request_ends_the_connection`).
- **Web pages of other sites:** a browser sends a `POST` with a plain text body to any address without asking first, and a WebSocket too. So each page on the internet could send orders from its visitor's machine. The browser names the page's site in `Origin`, so the server refuses each request that has an `Origin` other than `localhost`, `127.0.0.1` or `LOB_DOMAIN` (403, before the handshake and before the limits; `origin_allowed` in `http.cpp`). If `LOB_DOMAIN` is not one plain host name, `lob_core` does not start, because it would refuse the pages of its own site (`checked_domain`). It does not compare `Origin` with `Host`: after DNS rebinding both name the other site. What stays open is in `docs/api.md`, section Server. The core does not see the `Origin` of an order of a page (T37), because the Python service builds a new request without it. For those orders the token is the protection: a browser never adds it by itself (`docs/ops-api.md`, section Decisions).
- **Threads:** one thread accepts, and each connection has its own thread, at most 128. A thread that waits for a report (section 5) blocks only its own client. Each wait has an end: a request that does not arrive, an answer that nobody reads and a silent WebSocket all close the connection.
- **The matching thread waits for none of this.** It hands its batches to the feed (section 5). A WebSocket thread looks at the read model every 50 ms and sends what is new. A client that does not read is closed after 10 seconds, and orders go on meanwhile (`a_stalled_reader_is_closed`).
- **Under load:** four clients send orders as fast as the core answers, WebSockets follow, one client does not read, and `/health` and `/metrics` must each answer within 2 seconds, the report timeout (`health_and_metrics_under_load`). This bound shows that nothing blocks. It is not a measure of speed.
- **Limits of this server.** It has one limit for all clients together, so one client can take all 128 places: 64 WebSockets, and 64 requests whose bodies never arrive, which it sends again when their 10 seconds are over (about 7 a second). Then no other client gets an answer, and the health check fails too. A limit for each client belongs to Caddy, which knows the address. One part is in the Caddyfile: for the routes of the core under `/api/`, `request_buffers 4KiB` makes Caddy collect a body before it connects to the core. This is from the documentation and the source of Caddy 2.11.9. In CI, Caddy accepts the setting; its effect on a body that never ends is not tested. 4 KiB is also the largest body that the core reads, so by the source of Caddy such a request waits in Caddy and not in the core. The Python service has the same protection for its 32 places (T37), also without a test of the effect: 4 KiB on the order routes and 64 KiB on `/ops-api/*`, the largest body of each. Caddy has no time limit for a body by default. The setting does not limit WebSockets. It is not on `/ws/*`, where the core still waits up to 10 seconds for the body of a request. So through Caddy too, one client can take all places. One reader of the book at a time encodes it, so many WebSocket clients on a very large book slow each other and `GET /book`, but not the orders. It speaks IPv4 only.

### 7.2 What a client can make the core keep (T17)

The core has no login. Caddy passes no order to it: an order of a page goes through the Python service, which takes it only from a person with a token and an account (T37). So the first four rows below need such a person, or a program that reaches the port of the core. One loop can then send orders without end, and some of what they leave behind stays. The limits at the API edge (`core/src/api/api.hpp`) hold this down. The last three rows need no login, also through Caddy.

| What grows | Size of each | What limits it |
|---|---|---|
| The event log, on disk | at most 262 bytes for each new order: an accept (147 bytes) and one trade or cancel (115 or 83), because each trade ends at least one order | 50 order commands a second: at most about 1.1 GB a day. The total has no limit |
| Client order ids, in memory (6.4) | about 50 bytes for each new order since record 1 | 50 order commands a second: at most 4.3 million ids and about 220 MB a day. The total has no limit |
| Open orders, in memory and in each snapshot | about 1,600 bytes when each order has its own price, 1,000 at one price | 100,000 in the whole core |
| Accounts that traded, in the risk state, in the read model and in each snapshot | one entry | accounts 0 to 9999 |
| Trades, in memory | 80 bytes | the last 100, also while recovery or a replay reads a long log |
| Records for `GET /events`, in memory | about 150 bytes | the last 10,000 |
| WebSockets that do not read | about 5 MB with a book of 100,000 open orders at their own prices | 64 |
| Clients that do not read `GET /benchmarks` | at most two copies of the file: 0.5 MB with a file of the largest size, 250,000 bytes | 128 connections: at most 64 MB |
| Replays (7.3) | one more book and risk state: about 25 MB with 100,000 open orders | one at a time |

- **At most 50 order commands a second,** all clients together (429 `rate_limited`, before the gateway). The window is a fixed second, so up to 100 can pass around a boundary. The order routes of the Python service have one more limit before this one: at most 10 in any second for each person (T38, the last point of this list).
- **At most 100,000 open orders** in the whole core. Over it, a new order that can rest (a `gtc` limit order) gets 503 `too_many_open_orders`, before the gateway: no sequence is used and nothing happens. Cancels, amends, market orders and `ioc` orders always pass, because they make room or take none. The check reads the count of the last batch, so the orders on their way at that moment can go over the limit: one from each connection, or more if a connection got a 504 and sent another order while its first one still waited in the ring. A core that recovers more open orders than the limit starts, and refuses new resting orders until there is room (`open_order_limit` in `test_api.cpp`).
  - Without this limit, the resting orders would be the first to fill the 2 GB of the `core` container, in 7 to 12 hours at 50 a second.
  - A program at the port of the core can fill the limit in about 33 minutes at 50 a second. One person on the order routes of the Python service needs about 2.8 hours at 10 a second. Nobody else can then rest an order until some of them fill or are cancelled. This demo accepts that.
  - A restart does not clear a full book: the orders come back from the log. The operator cancels them, or moves the log and the snapshot away together and starts with an empty book.
- **Accounts 0 to 9999.** A program at the port of the core can choose any account number. The rate alone would allow millions of accounts a day, and the matching thread writes them all into each snapshot.
- **What stays open.** The limits slow the growth of the log and of the ids, but do not end it. An operator must watch the disk and the memory, and move the log and the snapshot away in time. With 100,000 open orders and 64 WebSockets that do not read, the core took between 410 and 540 MB in several runs. The clients of `GET /benchmarks` can add 64 MB, and the ids come on top. So at the full rate, day and night, the 2 GB of the container last about a week.
- **A restart needs no more than this.** The numbers are those after a start, and recovery keeps no trades but the last 100. It takes 2 seconds for each million orders in the log (6.4), so about one minute after a week at the full rate.
- **Where the numbers come from:** the memory in use (RSS) of a Release build on the development Mac, one run each if no range is given, after a start on a log of 100,000 resting orders and on logs of 1,000,000 and 2,000,000 cancelled or traded ones. The days are computed from them. The sizes in the log are those of its records.
- **The log has no size limit (a stated limit of this version).** Matching must not lose a command, so a full disk is a stop: the write fails and the process ends (6.2). Nothing that was acknowledged is lost. The health check raises `disk` when the disk is 90% full (section 10), which is the warning before the stop.
- **The limits are for all clients together (a stated limit of this demo).** The core cannot tell the clients apart, because it has no login. So one client can use up the order commands of each second, the open orders, or the connections (7.1), for all others. Through Caddy, a client without a token can use up only the connections, for example with `/ws/*`.
- **The Python service can tell people apart (T38).** On its order routes, each person can send at most 10 order commands in any second (429 `rate_limited`, before the owner check, so the core gets nothing). The service keeps the times of the last 10 commands of each person and has no fixed window, so 20 can never pass around a boundary. The orders of the pages use these routes (T37). What stays open: five people at full speed use up the 50 of the core, one person can still fill the list of open orders, and one person can hold all 32 connections of the service with large answers that this person does not read (`docs/ops-api.md`, section Limits).

### 7.3 Replay of the running core (T17)

`POST /replay` replays the log that the core writes at that moment, and compares the state hash of the result with the live one (`core/src/api/replays.*`). Orders go on meanwhile. The contract is in `docs/api.md`, section Replay.

- **Both hashes are of the same record.** The matching thread makes the live hash itself, between two batches, and gives the number of the last log record with it (`Engine::live_hash`). At that moment the state is that of the log on disk, up to this record: the batch is committed. The replay reads the log from record 1 up to exactly this record and applies each one to an empty state (6.3). Records that arrive later do not matter, and the replay never reads the end of the file, where a write can be half done. `replays_match_the_live_core` runs 25 replays while four clients trade.
- **The hash has no trades.** With them, the matching thread would have to hash each trade while it matches. Nothing is lost: the replay checks each trade record against the trade that the matching code makes (6.3). The live hash covers the book, the risk state and the last order id.
- **The pause.** The matching thread does nothing else while it makes the hash, because no other thread may read the book. Each answer has the time as `pause_us`. A lock or a copy would not be better: a copy of the book takes the same walk through the same orders.
  - Measured with `pause_us` on logs of resting orders, each at its own price (Release build, development Mac): 0.4 ms with 1,000 orders and 4 ms with 10,000, one run each, and 30 to 54 ms with 100,000 in several runs while the Mac did other work. More than about 100,000 are not possible (7.2). The snapshot (6.4) causes a pause of the same kind.
- **A client cannot cause it at will.** One replay runs at a time (409), and the next one can start only 1 second after the end of the last one, or after 20 times the time that it took, if that is longer (429). The pause is a part of that time. So however many clients ask, the pauses and the processor time of the replays each stay under 1/20 of the time.
- **It runs on the thread of its connection,** so it holds up only its own client. Before the server stops, `lob_core` ends a replay that runs. On a log of 1,000,000 orders, the process ended 23 ms after the signal.
- **Memory:** one more book and risk state while it runs (7.2).
- **It never says match by mistake.** A log that cannot be read, a damaged record, a record that the matching code does not agree with, a log that ends too early, and no live hash within 2 seconds each give 500 with the reason and without a hash (`a_failed_replay_says_why`).
- **The time grows with the log (a stated limit).** It always starts at record 1, because a replay from the snapshot would trust the snapshot. 1,000,000 orders that all traded (1,500,000 records, 204 MB) took 0.8 seconds on the development Mac. So a log of about 15 GB would take the 60 seconds that the page waits, two weeks at the full rate (7.2). After that the page shows no result, and `GET /replay` has it later.

## 8. LLM ops wiring

```text
Event log / metrics / runbooks / design docs
        -> indexing/retrieval (evaluated, labelled query set)
        -> MCP read tools (allowlisted): get_book, explain_reject, search_events,
           replay_status, benchmark_summary
        -> LLM draft incident/analysis with citations to events/docs
        -> Frontend /ops approval queue (human approves/rejects/edits)
        -> Backend executes approved action via gateway command or ops action
        -> Audit log: actor, proposal, approval, action, result, sequence refs
```

Guardrails: read-mostly tools, no direct book mutation, no risk override, rate/budget limits, prompt/output logging policy, retrieval evaluation gate before trusting answers, measured numbers only in post-trade narration.

## 9. Deployment wiring (£0)

Oracle Cloud Always Free Arm VM, home region chosen for capacity, card required, idle-reclaim and allowance-shrink risks accepted, VM disposable.
Docker Compose services:
- `core`: C++ matching + gateway + market data, pinned resources where possible, health endpoint, event log volume.
- `caddy`: HTTPS reverse proxy, static frontend, API/WebSocket routing.
- `frontend`: static build artefact served by Caddy or tiny static container.
- `ops`: Python ops/retrieval/MCP service, resource capped.
- `kafka`: optional profile, KRaft single broker, small heap, short retention, capped disk, off by default.
- `metrics/logs`: lightweight open-source stack only if resource headroom measured; otherwise structured logs + metrics endpoint.

As built for the core (T17; `core/Dockerfile`, `deploy/docker-compose.yml`, `deploy/Caddyfile`):
- **Paths.** `/api/orders`, `/api/orders/*` and `/api/position` go to the ops service, unchanged (T37). For the other paths under `/api/`, Caddy takes `/api` away and passes only a fixed list to the core: `/health`, `/book/*`, `/trades`, `/metrics`, `/benchmarks` and `/replay`. All others are 404 in Caddy, also `/api/events`. `/ws/*` goes to the core, always as `/ws/`, and `/ops-api/*` to the ops service, unchanged. `/api/metrics` passes, for the latency panel: its text names no account and no order.
- **Other spellings of a path.** The core has no login, so no spelling of an order route may reach it. Caddy takes the prefix away first, which also cleans the path, and compares with the list after that. So the list sees the path that the core gets. Under `/ws/*`, Caddy compares the clean path but would send the raw one, so it writes `/ws/` in its place (T42). The page server of `run.py` and of `npm run dev` has the same list as a pattern (`frontend/vite.config.ts`).
- **Reach.** Only Caddy publishes ports, and only on `127.0.0.1` unless `LOB_PUBLISH_ADDRESS` names another address. So a stack on a laptop is not open to its network by accident.
- **The network of nginx (T42).** The core has no login, so a break-in at nginx must not reach it. nginx and Caddy share a network of their own, `pages` (`internal: true`), as Kafka has. So nginx reaches no other container but Caddy, and not the internet. Caddy is also in the network of the core and the ops service. What stays open, by the documentation of Docker: a container in such a network can reach a service of the machine itself that listens on all addresses, for example SSH.
- **Logs of the containers (T42).** Docker keeps a log without an end by default, so strangers could fill the disk, and the core stops when it cannot write its event log (6.2). Each service has the log driver `local`, which keeps at most 100 MB for each container. `check_caps.py` refuses a service without it. nginx writes no access line, because such a line has the address of the visitor. Lines about errors stay, for example of nginx for a body over 1 MB. A line of nginx names the address of Caddy, and one of Caddy names the visitor.
- **Headers for the browser (T42).** Caddy sends three with each answer. `Content-Security-Policy`: a page runs and loads only what this site has, and no other site can show it in a frame. `Referrer-Policy: no-referrer`. `X-Content-Type-Options: nosniff`. The policy names the WebSocket address of the site, because older browsers do not count it as `'self'`.
- **Idle connections.** The core closes one after 60 seconds. Caddy drops it after 30, so it does not send a `POST` into a connection that just closed.
- **User.** `lob_core` runs as the user 10001 without capabilities, as the ops service does. The image sets this user too, so it does not run as root outside compose.
- **A stop and a start.** Docker waits 30 seconds after `SIGTERM`. That is longer than the longest stop, about 4 seconds: 2 for a report that does not come, 1 for an answer that is on its way, and 1 to read what the client still sends. Without this reading, the close would be a reset, which can destroy answers (`stop_keeps_the_answers_on_their_way`). While the core reads its log at the start it cannot stop, so with a very long log Docker can kill it then. A kill loses nothing (6.4). The health check is `GET /health`, which answers only after the recovery.
- **Backup.** `deploy/backup.sh` pauses the containers of the core and the ops service, copies the volumes and lets them go on. So the log and the snapshot are from one moment, and the snapshot is never ahead of the log. The log can end in the middle of a write, and the start on the copy cuts that (6.4). The lock file is not copied. `deploy/restore.sh` refuses to write into a stack that still has containers, or into a volume that holds data.
- **Tested in CI, the containers:** the image of the core builds with GCC on Linux, on x86 and on Arm. `core`, `frontend`, `ops` and `caddy` start and get healthy. Through Caddy, `/` and `/book` answer 200.
- **Tested in CI, the backup** (on Arm): `backup.sh` makes a set, and `restore.sh` puts it into empty volumes. A marker file is back in `event-log`, `snapshots` and `ops-data`, and the four services are healthy again. A damaged set, a set without a checksum line and volumes that hold data are refused.
- **The health check of Caddy in CI** (`deploy/docker-compose.ci.yml`) asks the core and the ops service through Caddy. With a token for CI, it sends one order with a fixed client id, and looks for it in the open orders of the account of this token (T35, T37). Without the token, `/api/orders`, four other spellings of it, `/api/orders/1` and `/api/position` must give 401. `/api/events`, an unknown path and two spellings with an encoded slash must give 404. An order that goes to one of these paths must not be in the list. `/apiorders` must give the page. `/orders/1%2F..%2F..%2Fws%2F` must give 400, the answer of the core to `/ws/` without a handshake, and not the 405 of an order route. A page must have the three headers, each one time. In production, the health check asks only Caddy itself.
- **The health check of nginx in CI** (the same file, T42) starts after the core is healthy. nginx's own page must answer, and `http://core:8080/health` must not.
- **The load of the pages in CI** (the service `load` in the same file, `research/page_load.py`, T39): 20 people read their open orders every 2 seconds, and one person sends 10 orders a second, for 60 seconds, through Caddy to an ops service with 0.2 CPU. No 503, no connection without an answer, and each read in less than 3 seconds. If not, the start of the containers fails. Its 0.2 CPU come from the core, which has 0.8 in this file and 1.0 in production.
- **Not tested in CI:** a WebSocket through Caddy, a page in a browser, an amend or a cancel through the containers, whether the orders are there after a restore, and the effect of the buffers for bodies (7.1). The first two ran one time by hand (T42, 2026-12-25), on a Mac and without containers: Caddy 2.11.9 with this Caddyfile, and Chrome with the seven pages, the live book, a login, an order and a replay. No page raised `securitypolicyviolation`. Nothing of this section ran on a real cloud machine.

GitHub: repo, CI build/test/sanitizers/benchmark smoke, container image build multi-arch (Arm for Oracle, x86 for local benchmark), deploy via SSH/Compose pull, secrets outside repo.
Backups: event log/snapshots/config copied off-box on schedule; restore drill documented.
Security: SSH keys only, firewall minimal ports, Caddy TLS, dependency updates, no secrets in images/logs, a login for the orders of the pages and for the approval queue.

Resource budget: 2 OCPU / 12 GB total. Core first, frontend static, ops capped, Kafka optional. Measure headroom; disable optional profiles before degrading core.

## 10. Observability

Metrics: commands/sec, trades/sec, rejects by reason, ring depth, core latency histogram, end-to-end latency histogram, log flush latency/lag, Kafka lag if enabled, book depth/spread, snapshot/replay duration/hash status.
Logs: structured, sequence-correlated, no secrets, sampled under load.
Alerts/demo checks: health, stale market data, replay hash mismatch, overload rejects, disk pressure, backup failure.
Benchmarks separate from live metrics: controlled seeded workloads, known hardware, method recorded.

Built in T28:
- **Metrics** (`core/src/metrics/metrics.*`). `lob::metrics::Metrics` holds relaxed atomic counters. The engine's report sink bumps them after the log commit (`on_report`), and the API edge bumps them when the gateway refuses a command (`on_gateway_reject`) or its own limit does (`on_rate_limited`), both in `Api::command`. The matching thread publishes the rest itself (`engine::Stats`), once per batch, after the batch's reports and before its `EventSink` call. That call lets the API answer, so a client that has its answer finds its own command in the metrics. Any other request that the API refuses before the gateway, for example malformed JSON, is not counted. Nothing runs inside `lob::submit` or the book. `render()` gives Prometheus text: `lob_reports_total{kind}`, `lob_trades_total`, `lob_rejects_total{source="core"|"gateway",reason}` with every reason listed at 0, `lob_rate_limited_total` (7.2), `lob_ring_depth`, `lob_ring_capacity`, `lob_last_sequence`, `lob_resting_orders`, the two latency summaries below, the receipt time of the batch in work (`lob_batch_receipt_timestamp_seconds`), and the times of the last Overload, of the start and of the snapshot. `SpscRing::size()` reads the ring depth from any thread.
- **Latency.** Two Prometheus summaries, each with the quantiles 0.5, 0.99, 0.999 and 1 (the maximum), `_sum` and `_count`. Both use the same two clock reads per batch, just before and just after `eventlog::Writer::commit`.
  - `lob_receipt_to_report_seconds`: one value per command, a core reject included. It starts at the command's own `ingress_ns`, which the gateway stamps at the start of `Gateway::submit`. It ends at the clock read after the commit of its batch. From that moment the reports of the batch may leave. So it includes the wait in the ring, the matching, the wait for the rest of the batch, the log write and the `fsync`.
  - `lob_log_commit_seconds`: one value per batch, the write and the `fsync` of `commit()`.
  - Why one read is enough for a value per command: no report leaves before the commit of its batch, so all commands of a batch become reportable at the same moment. Only their starts differ, and each command carries its own.
  - Not measured: the network, Caddy, the Python service on the way of each order of a page (T37; `docs/benchmarks/2026-12-25-order-path.md` has its cost, measured one time), the parsing and the wait for the API's producer lock, all before `Gateway::submit`; the work of the report sink, which includes the wait of a report for the sink's work on the earlier reports of its batch; the way back to the client; requests that the gateway refuses, an Overload included.
  - The clock is the wall clock, because the ingress stamp is one. If the clock is stepped, the values that span the step are wrong. A negative value counts as 0.
  - Error of a quantile (`core/src/metrics/histogram.hpp`): each power of two has 32 buckets, and the top of the bucket is reported. So a quantile is never below the exact nearest-rank value, and at most 1/32 (3.2 %) above it. Below 64 ns it is exact. `_sum` and `_count` are exact.
  - The quantiles cover all values since the start of the process, not a recent window. A quantile of no values is `NaN`. For a recent mean, divide the growth of `_sum` by the growth of `_count`.
  - These are live values of one process on a shared machine, not a benchmark (section 11, T18).
- **After a restart.** The metrics live in memory only.
  - Taken up from the recovered state (6.4): `lob_last_sequence` and `lob_resting_orders`.
  - Start at zero: `lob_reports_total`, `lob_trades_total`, `lob_rejects_total` (both sources), `lob_rate_limited_total`, and `_sum` and `_count` of both latency summaries. Prometheus functions such as `rate()` expect such a reset. Totals over restarts are in the event log, except the gateway refusals, which are not logged (6.1).
  - `lob_start_timestamp_seconds` is the time when the process began to count. Another value than before means a restart: the numbers begin again.
  - `lob_batch_receipt_timestamp_seconds` starts at 0: no batch is in work. `lob_last_overload_timestamp_seconds` starts at 0, so the `overload` state does not remember an Overload from before the restart.
- **Exposure.** `GET /metrics` gives the `render()` text (`docs/api.md`). `lob_core` writes no metrics file. The page `/` shows the two latency summaries (`frontend/README.md`).
- **Logs.** `lob_core` logs JSON lines on stdout (`core/src/metrics/log.*`): `ts`, `level`, `event`, then typed fields. Fields are numbers, strings the core chooses (symbol, version), the paths and the address it was given (`LOB_LOG_DIR`, `LOB_SNAPSHOT_DIR`, `LOB_LISTEN`, `LOB_BENCHMARKS_FILE`), and in `snapshot_refused`, `snapshot_failed`, `no_benchmarks`, `replay_failed`, `locked` and `fatal` the text of the exception, which can name a file, an account id, or in `fatal` a `LOB_DOMAIN` that the core refuses. So do not put a secret in a path or in `LOB_DOMAIN`. Request payloads and other environment values are never logged. The start logs `recovered` (6.4), then `started`, then `listening` with the port. A start that fails logs `fatal`, and one that finds another process on the log logs `locked`. `--probe` is a client, so its errors go to stderr. `fatal` covers only the start. A log write or `fsync` that fails later throws on the matching thread and aborts the process (6.2): the C++ runtime writes its text to stderr, and there is no JSON line. A snapshot that fails logs `snapshot_failed` with its `record`, and the process goes on (6.4). Overload is checked once a second (`overload_log.hpp`) and logged with `last_sequence` when it starts and when it clears. It starts with an Overload reject. It clears after a second without a new one in which the ring is not full.
- **States** (`ops/lob_ops/health.py`). It asks the core at `LOB_CORE_URL` for `GET /metrics`, or reads a saved answer from a file, and reports:
  - `stale`: there are no usable metrics, they are over 10 s old (a saved answer, or two clocks that differ), or the batch in work holds a command that came in over 10 s ago: the matching thread is stuck or that far behind. A time over 10 s in the future counts as old. The matching thread sets the receipt time before the commit and clears it after the batch and its snapshot (6.4). So a log commit that hangs shows, although its commands are out of the ring. An idle core has no batch in work, so it is not stale.
  - `overload`: the ring is 90% full, or there was an Overload reject in the last 60 s. So it is raised for as long as the log has an `overload` without its `overload_cleared`, and longer.
  - `disk`: the filesystem is 90% full, or its use cannot be read.
  - `backup`: the last good backup is over 26 h old.
  It prints one JSON line and exits 1 when any state is raised. A bad argument or address, such as an empty `--disk`, exits 2.
  - Without usable metrics the check cannot judge the core. Then `stale` is true, `overload` is null, `error` says why, and the exit code is 1, never 0. The cases: nobody listens, no connection in 3 s, no whole answer in the 3 s after it (also when it arrives byte by byte), a status other than 200, a redirect (it is not followed), more than 1 MB, a text that is cut (its last line has no end, or a metric that the check needs is missing), and a needed metric that is not a number.
- **Proof.** `test_metrics` covers every reason, the counts, overload through the real gateway and ring, one latency value per command, a log commit that hangs, the log lines `overload` and `overload_cleared` on a full ring, the numbers of a command before its answer, the bound of the quantiles, the values after a recovery, and the escaping of log lines. A strict reader of the text format (`core/tests/prom_text.hpp`) accepts every text, also while the engine runs, and refuses 43 broken ones. `test_api` covers `GET /metrics` and the count of each gateway refusal, an Overload included, in process. `metrics_scrape` runs the real `lob_core` two times: on a new log, and on the log of an engine that it killed under load. Each time it gets `/metrics`, lets the health check ask the binary, stops it with SIGTERM, and lets the health check ask again. Then it checks that every log line is JSON with known keys and that a secret, planted in two environment variables that the core does not read, is in no line. `test_process` sends an order to the real binary and finds its report and its one latency value in `/metrics`, and it finds `snapshot_refused` in the log of a start with the snapshot of another log. `Overview.test.tsx` covers the latency panel. `ops/tests/test_health.py` gives the health check bad answers of each kind from a small server. Not tested: an overload of the real binary. Its limit of 50 order commands a second (7.2) cannot fill the 4096 slots of the ring while the matching thread works, so the overload log has its test one level lower, with the real gateway and ring but without a server. So no test sees that `lob_core` starts this log.
- **Not yet:** the time from the client's request to its answer, book depth/spread (T16 feed), snapshot/replay status (T10/T12; a failed snapshot has only its log line), and alert routing. Market-data staleness on screen is the frontend's (T23).

## 11. Testing wiring

- Unit: book levels, FIFO, amend/cancel, STP, risk, tick conversion.
- Property/invariant: random command streams, invariants after each operation (T07: seeded, `core/tests/test_property.cpp`; CI `property-long` runs 100000 commands per seed).
- Differential: A vs B book, core vs simple reference matcher, same events/trades/final book (T08 and T20: core A and core B vs reference, `core/tests/test_differential.cpp`; CI `property-long` runs 100000 commands per seed).
- Replay: live run hash equals replay hash, snapshot+delta equals full replay.
- Recovery: kill process, restart, recovered state equals pre-kill acknowledged state.
- Load/benchmark: seeded mixes, latency percentiles, throughput, overload behaviour.
- Frontend: snapshot/diff gap handling, stale state, formatting.
- Ops: retrieval evaluation set, MCP allowlist/audit, HITL approval cannot bypass backend checks.
- The way of an order, with the real ops service and the real core: the whole stack (`test_stack.py`, T35), attacks on the order routes (`test_attacks.py`, T39), and a part that is killed or stands still while orders flow (`test_failures.py`, T39). `ctest` runs all three. The cost of this way: `research/order_path_cost.py` measures it, and `docs/benchmarks/2026-12-25-order-path.md` is the report.
- CI: build, tests, ASan/UBSan, TSan where applicable, lint/format, container build.

## 12. Repository structure proposal

```text
design-doc/
  01-parts-and-inner-machinery.md
  02-architecture-and-wiring.md
core/            C++20 matching engine, gateway, book A/B, events, risk
core/tests/
core/bench/
frontend/        React/TypeScript finance terminal
ops/             Python retrieval, MCP tools, incident/HITL service, order routes
research/        Python feed generation, replay/backtest, analysis
deploy/          Docker Compose, Caddyfile, Oracle notes, backup scripts
docs/            runbooks, benchmark reports, failure modes, roadmap
.github/workflows/
README.md
```

## 13. Week sequence and cut lines

Sequence after design lock:
1. Core types, instrument config, book A, matching semantics, unit/invariant tests.
2. Event log, snapshot, replay, differential/reference tests.
3. Gateway, SPSC ring, API/WebSocket market data, simulator feed.
4. Benchmark harness, A measurements, book B, before/after report.
5. Frontend terminal routes, snapshot/diff wiring.
6. Deploy Oracle/Compose/Caddy, CI, backups, recovery drill.
7. Thin LLM ops slices: MCP read tools, retrieval evaluation, HITL incident draft, post-trade narration.
8. Design doc finalisation, demo script, interview deep-dive rehearsal.

Cut first if time squeezes: frontend polish, strategy complexity, post-trade LLM, FOK, Kafka enablement, extra symbols. Protect correctness, replay, benchmarks, design record.

## 14. Open implementation spikes (not design locks)

- ~~Event log format/flush/group-commit exact policy.~~ Locked by T09: section 6.1.
- Binary vs text command protocol for simulator/gateway. Resolved in T17: JSON over HTTP (`docs/api.md`).
- Array book band size from measured workloads. Rebasing is no longer open: Book B rejects a price outside its band (decided 2026-12-24; design-doc/01 section 7).
- Retrieval store choice within £0/resource budget. Resolved in T31: BM25 over markdown sections, standard library only, no separate store; scores in `docs/retrieval/eval-report.md`.
- Oracle home region capacity at signup.
These are implementation choices inside locked architecture, to be measured/documented when built, not silently assumed.
