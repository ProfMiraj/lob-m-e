# Demo script

For the person who gives the demo live. Each step has a command, what appears on the screen, and what to say.

The demo shows an engine whose rules are tested. It does not show a live order in the web page: the HTTP and WebSocket server is not built yet, so nothing feeds the running engine or the web page. Say this early.

## Before the audience arrives

You need these tools:

| Tool | Version | Check |
|---|---|---|
| CMake | 3.20 or later | `cmake --version` |
| C++ compiler | C++20 | `c++ --version` |
| Python with pytest | Python 3.11 or later | `python3 -m pytest --version` |
| Node and npm | Node 20 from 20.19, 22 from 22.13, or 24 and later | `node --version` |
| Docker Compose (step 13 only) | 2.17 or later | `docker compose version` |

1. Get a clean checkout and go to its root folder.

   ```bash
   git clone https://github.com/ProfMiraj/lob-m-e.git
   cd lob-m-e
   ```

2. Build the core. The first line removes linker flags that some shell profiles set. This build does not need them.

   ```bash
   unset LDFLAGS CPPFLAGS
   cmake -S core -B core/build -DCMAKE_BUILD_TYPE=Release
   cmake --build core/build --parallel 4
   ```

3. Install the frontend packages.

   ```bash
   (cd frontend && npm ci)
   ```

4. Open three terminals, all at the repo root.
   - **Terminal A** stays at the root.
   - **Terminal B**: run `cd ops`.
   - **Terminal C**: run `cd frontend && npm run dev`. Leave it running. It prints a `localhost` address. The steps below use `http://localhost:5173`. When you open a page, this terminal shows `proxy error` lines: it looks for the servers that do not exist yet.

5. Do every step below one time. If a step fails now, leave it out of the demo.

## The demo

### 1. Say what it is

Show the architecture diagram in [README.md](../README.md#architecture).

> "This is a limit order book and matching engine in C++20. It is a showcase project. It has never traded on a real venue. It exists to show three things: the design, the correctness and the measurement."

### 2. Run all core tests (terminal A)

```bash
ctest --test-dir core/build --output-on-failure
```

On the screen: 30 tests, then `100% tests passed`.

> "The matching, risk, gateway, log and recovery rules each have tests. CI runs the same tests again with the address, undefined-behaviour and thread sanitizers."

### 3. Show that prices are integers (terminal A)

```bash
sh core/tests/no_float_audit.sh core/include
sh core/tests/no_float_audit.sh core/tests/fixtures/float_header
```

On the screen: `no floating point in 10 file(s) under core/include`. The second command then lists 6 lines from a file that is wrong on purpose.

> "A price in the core is a whole number of ticks. The first command finds no float in the core headers. The second one shows that the check can fail."

### 4. Send random orders and check the rules (terminal A)

Run this command two times:

```bash
core/build/test_property 3000 7
```

On the screen, the same two lines both times: one for `Book A (MapBook)` and one for `Book B (ArrayBook)`. Both lines have the same counts and end with `invariants held after every command`.

> "Book A is a sorted map. Book B is an array with one level for each price tick. This sends the same 3000 random commands to each book. After each one, a checker compares the book with the events. For example, the book must not be crossed and no quantity may be lost. The same seed gives the same result, so any failure can be repeated."

Then compare both books with a second matcher:

```bash
core/build/test_differential 3000 7
```

On the screen: a line that ends with `core on Book A, core on Book B and reference agree after every command`. Then a self-test with the word `DIVERGED`. This is correct: the test puts a bug in the reference on purpose. The last lines show a `minimal stream: 5 commands`.

> "The reference is a simple matcher, written from the design document and not from the core. Both books agree with it after every command. The self-test shows that the test finds a real difference and cuts it down to 5 commands."

### 5. Follow one order from start to finish (terminal A)

```bash
sed -n '/want{/,/};/p' core/tests/test_engine.cpp
core/build/test_engine && echo PASS
```

On the screen: the 16 execution reports that the test expects, then `PASS`. The columns are kind, sequence, account, client id, order id, price in ticks, quantity, quantity left and reason.

> "These orders go through the real gateway, the ring, the matching thread and the event log. Look at sequence 2: the buy fills 4 lots at the price of the resting order. Look at sequence 9: the account would trade with itself, so the engine cancels the new order."

> "The test also checks that no report leaves before its command is in the log."

### 6. Replay a log (terminal A)

```bash
LOG=$(mktemp -d)
LOB_LOG_DIR=$LOG LOB_SNAPSHOT_DIR=$LOG core/build/test_recovery load 7 | head -n 20000 > /dev/null
core/build/lob_replay $LOG/DEMO.log | grep -E 'start_record|replay_hash'
core/build/lob_replay $LOG/DEMO.log --snapshot $LOG/DEMO.snap | grep -E 'start_record|replay_hash'
```

On the screen: `"start_record": 0` and a `replay_hash`, then a `start_record` of about 10000 and the same `replay_hash`. Another run can give another hash, because the load can stop at another record. The two hashes of one run are equal.

> "An engine under load wrote this log, and it stopped in the middle. The first replay starts at the first record, the second one at a snapshot. Both end with the same hash of the book, the risk state and the trades. One of the tests in step 2 also compares a replay with the live run."

### 7. Start and stop the engine (terminal A)

```bash
core/build/lob_core
```

On the screen: three JSON lines. The first one has `"event":"recovered","records":0`, the second one has `"event":"started"`, the third one has `"event":"listening"` and `"port":8080`.

> "This is the real process. It recovers from its log on every start, and this log is empty. Each log line is JSON, and a test checks that no secret gets into it."

Leave it running. In terminal B:

```bash
curl -s http://127.0.0.1:8080/metrics | grep -E '^lob_(ring_depth|receipt_to_report)'
LOB_CORE_URL=http://127.0.0.1:8080 python3 -m lob_ops.health
```

On the screen: `lob_ring_depth 0`, the latency quantiles with the value `NaN` and a count of 0. Then one JSON line with `"ok": true`, `"overload": false` and `"stale": false`.

> "The engine gives its metrics as text, and the health check asks for them over HTTP. Nobody sent an order yet, so there is no latency to show, and it says so. It does not show a sample number."

Go back to terminal A and press Ctrl-C. On the screen: a line with `"event":"stopped"` and `"last_order_id":0`. In terminal B, run only the last command again. Now it says `"ok": false` and `"stale": true`, and the `"error"` ends with `Connection refused`.

> "The process is gone, so the check has nothing to judge. It says so, and it never calls that healthy."

### 8. Kill the engine and recover (terminal A)

```bash
sh docs/runbooks/crash-recovery-drill.sh core/build
```

On the screen, in a few seconds: three cycles. Each one shows `Killed`, a `recovered` line, the number of acknowledgements `all in the recovered log`, and `a full replay from record 1 gives the same state hash`. Then `damaged log: lob_core refused to start and exited with 1` and `DRILL PASSED`.

> "A test program runs the engine under load, and the drill kills it three times. Each time, `lob_core` recovers from the snapshot and the log, and every order that the client had an answer for is still in the log."

> "There are limits. The drill kills the process, not the machine, and no test cuts the power of a real disk. If the log is damaged, the engine refuses to start, and there is no automatic repair."

### 9. Show the web terminal (browser)

Open `http://localhost:5173/design`. Then press `2`, `1` and `3`.

On the screen: the design documents, the decision log D1 to D12 and the failure modes. Then the Book page, with `NO DATA` in each panel and `FEED NOT CONNECTED` at the top right. Then the Overview page, where the core is `UNREACHABLE`. Then the Trade page, with the order form and no orders. Do not send an order: no server can answer it.

> "The design page shows the real design documents. The other pages are ready for live data, and their tests use a stand-in server. The real server is not built, so they say that they have no data. They never show sample numbers."

The keys `4`, `5` and `6` open the Replay, Benchmarks and Ops pages. Without a server, their panels show `NO DATA · NO CONNECTION TO THE SERVER, HTTP 500`. The Replay page also shows its two buttons, and the Ops page a field for a token. Do not use them.

### 10. Call the read-only tools (terminal B)

```bash
echo '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"explain_reject","arguments":{"reason":"RiskLimit"}}}' | python3 -m lob_ops.mcp_server
echo '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"cancel_order","arguments":{"order_id":7}}}' | python3 -m lob_ops.mcp_server
tail -n 2 ops-audit.log
```

On the screen: an explanation of the reject, then `tool 'cancel_order' is not allowlisted`. The audit log then shows one line for each call, with the outcomes `ok` and `denied`.

> "A language model can use these tools to investigate. It cannot change the book: no tool can write. A refused call is also in the audit log."

### 11. Show the human approval rule (terminal B)

```bash
python3 -m pytest -v tests/test_end_to_end.py
```

On the screen: 10 tests, then `10 passed`. Point at these four:

- `test_unapproved_proposal_cannot_execute`
- `test_approval_cannot_bypass_backend_risk_checks`
- `test_audit_shows_actor_proposal_approval_result`
- `test_a_kill_during_the_send_never_sends_again`

> "Each test starts the real approval service and talks to it over HTTP. A proposed action runs only after a second person approves it. Then it goes in as the same command that every client sends. There is no override, and if the core says no, the answer is no. The only action today is a cancel, and for a cancel the core checks that the order exists and still rests. If the service is killed in the middle of a send, it never sends the action again: it says that the result is not known."

> "The core in these tests is a stand-in, because the server of the real core is not built."

### 12. Search the documents (terminal B)

```bash
python3 -m lob_ops.retrieval eval
```

On the screen: `Gate: PASS`, then a table with one line for each labelled query. The last column names the file, the lines and the heading of the best result. The last four queries are off topic, and each one has `yes` in the `flagged` column.

> "Each result names its source. If the documents do not hold the answer, the search marks the result as not safe to use. CI runs this check on each pull request."

Do not write one of these queries in a file under `docs/`. The search indexes that folder, so the file would answer its own query and the check can fail.

### 13. Optional: start the deployment (terminal A)

Do this step only if Docker runs on your machine and ports 80 and 443 are free. If not, show the latest `compose` run on the [Actions page](https://github.com/ProfMiraj/lob-m-e/actions/workflows/compose.yml).

```bash
docker compose -f deploy/docker-compose.yml up -d --build --wait
docker compose -f deploy/docker-compose.yml ps
docker compose -f deploy/docker-compose.yml down
```

On the screen: `caddy`, `frontend`, `core` and `ops`, each healthy.

> "This is the shape of the deployment. The core container is a placeholder: the engine does not run in it yet. The ops container runs the approval service, and it is closed because no person has a token. No cloud machine runs this today."

### 14. Close with the numbers and the limits

Show [the Book A baseline report](benchmarks/2026-12-24-book-a-baseline.md).

> "The first book was measured on an Apple M2 in normal use, not idle. For the balanced mix, the core p50 is 125 nanoseconds in all 10 repetitions. The core p99 is 542 nanoseconds, and the repetitions go from 542 to 625."

> "End to end is a separate number, because it includes the queue and the log write. At 100,000 commands per second, the p50 is 38.9 microseconds, and the repetitions go from 34.2 to 44.2. I do not give an end-to-end p99, and the report explains why."

Then show the verdict table in [the report that compares Book A and Book B](benchmarks/2026-12-24-book-a-vs-book-b.md).

> "The second book is faster in the core: about 11 percent less time per command in two of the mixes, and 20 percent less in the mix with many cancels. End to end, through the queue and the log, no gain shows. So I do not say that the second book makes the system faster, and the engine runs the first book. The rule for the verdict was fixed before the runs."

> "Still to come: the server."

## When a pull request merges, change these places

None of this works on `main` today. The list covers this script and the [README](../README.md). For each line, also move the item in the README from "What is not built yet" to "What is proven today".

| When this is on `main` | Change |
|---|---|
| PR #65 and its part 2, the server | Step 7: send an order with `curl`. Step 9: the Book and Overview pages show live data. Enter an order on `/trade`, and one with the price `20000.00` to show a reject reason. Run a replay on `/replay`. Show `/benchmarks`. This needs no Docker: `npm run dev` sends `/api` and `/ws` to a core on port 8080 of this machine. Remove "no server" in this script and in the README. |
| Issue #32, the ops service | Step 11: approve on the `/ops` page. `npm run dev` sends `/ops-api` to an ops service on port 8000 of this machine. |
| The test of the approval service against the real core | Step 11 and the README: remove "stand-in core". |

The number of tests in step 2 and the number of files in step 3 also change. Read them again before each demo.
