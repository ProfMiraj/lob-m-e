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
| Docker Compose (step 11 only) | 2.17 or later | `docker compose version` |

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
   - **Terminal C**: run `cd frontend && npm run dev`. Leave it running. It prints a `localhost` address. The steps below use `http://localhost:5173`.

5. Do every step below one time. If a step fails now, leave it out of the demo.

## The demo

### 1. Say what it is

Show the architecture diagram in [README.md](../README.md#architecture).

> "This is a limit order book and matching engine in C++20. It is a showcase project. It has never traded on a real venue. It exists to show three things: the design, the correctness and the measurement."

### 2. Run all core tests (terminal A)

```bash
ctest --test-dir core/build --output-on-failure
```

On the screen: 18 tests, then `100% tests passed`.

> "The matching, risk, gateway and log rules each have tests. CI runs the same tests again with the address, undefined-behaviour and thread sanitizers."

### 3. Show that prices are integers (terminal A)

```bash
sh core/tests/no_float_audit.sh core/include
sh core/tests/no_float_audit.sh core/tests/fixtures/float_header
```

On the screen: `no floating point in 8 file(s) under core/include`. The second command then lists 6 lines from a file that is wrong on purpose.

> "A price in the core is a whole number of ticks. The first command finds no float in the core headers. The second one shows that the check can fail."

### 4. Send random orders and check the rules (terminal A)

Run this command two times:

```bash
core/build/test_property 3000 7
```

On the screen, the same line both times. It starts with `seed 7: 3000 commands` and ends with `invariants held after every command`.

> "This sends 3000 random commands. After each one, a checker compares the book with the events. For example, the book must not be crossed and no quantity may be lost. The same seed gives the same result, so any failure can be repeated."

### 5. Follow one order from start to finish (terminal A)

```bash
sed -n '/want{/,/};/p' core/tests/test_engine.cpp
core/build/test_engine && echo PASS
```

On the screen: the 16 execution reports that the test expects, then `PASS`. The columns are kind, sequence, account, client id, order id, price in ticks, quantity, quantity left and reason.

> "These orders go through the real gateway, the ring, the matching thread and the event log. Look at sequence 2: the buy fills 4 lots at the price of the resting order. Look at sequence 9: the account would trade with itself, so the engine cancels the new order."

> "The test also checks that no report leaves before its command is in the log."

### 6. Start and stop the engine (terminal A)

```bash
core/build/lob_core
```

On the screen: `DEMO matching thread running, event log event-log/DEMO.log`. Press Ctrl-C. Then: `ring drained, log committed, matching thread stopped (last order id 0)`.

> "This is the real process. The last order id is 0, because no server sends orders to it yet. That server is the next large piece."

### 7. Show the web terminal (browser)

Open `http://localhost:5173/design`. Then press `2`.

On the screen: the design documents and the decision log D1 to D12. Then the Book page, with `NO DATA` in each panel and `FEED NOT CONNECTED` at the top right.

> "The design page shows the real design documents. The other pages have no data source yet, so they say so. They never show sample numbers."

### 8. Call the read-only tools (terminal B)

```bash
echo '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"explain_reject","arguments":{"reason":"RiskLimit"}}}' | python3 -m lob_ops.mcp_server
echo '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"cancel_order","arguments":{"order_id":7}}}' | python3 -m lob_ops.mcp_server
tail -n 2 ops-audit.log
```

On the screen: an explanation of the reject, then `tool 'cancel_order' is not allowlisted`. The audit log then shows one line for each call, with the outcomes `ok` and `denied`.

> "A language model can use these tools to investigate. It cannot change the book: no tool can write. A refused call is also in the audit log."

### 9. Show the human approval rule (terminal B)

```bash
python3 -m pytest -v tests/test_hitl.py -k "end_to_end or bypass"
```

On the screen: `test_end_to_end_approval PASSED` and `test_approval_cannot_bypass_backend_risk_checks PASSED`.

> "A proposed action runs only after a human approves it. Then it goes in as a normal command, so the risk checks still apply. This test uses a stand-in for the gateway, because the server is not built."

### 10. Search the documents (terminal B)

```bash
python3 -m lob_ops.retrieval eval
```

On the screen: `Gate: PASS`, then a table with one line for each labelled query. The last column names the file, the lines and the heading of the best result. The last four queries are off topic, and each one has `yes` in the `flagged` column.

> "Each result names its source. If the documents do not hold the answer, the search marks the result as not safe to use. CI runs this check on each pull request."

Do not write one of these queries in a file under `docs/`. The search indexes that folder, so the file would answer its own query and the check can fail.

### 11. Optional: start the deployment (terminal A)

Do this step only if Docker runs on your machine and ports 80 and 443 are free. If not, show the latest `compose` run on the [Actions page](https://github.com/ProfMiraj/lob-m-e/actions/workflows/compose.yml).

```bash
docker compose -f deploy/docker-compose.yml up -d --build --wait
docker compose -f deploy/docker-compose.yml ps
docker compose -f deploy/docker-compose.yml down
```

On the screen: `caddy`, `frontend`, `core` and `ops`, each healthy.

> "This is the shape of the deployment. The core and ops containers are placeholders: the engine does not run in them yet. No cloud machine runs this today."

### 12. Close with the numbers and the limits

Show [the Book A baseline report](benchmarks/2026-12-24-book-a-baseline.md).

> "The first book was measured on an Apple M2 in normal use, not idle. For the balanced mix, the core p50 is 125 nanoseconds in all 10 repetitions. The core p99 is 542 nanoseconds, and the repetitions go from 542 to 625."

> "End to end is a separate number, because it includes the queue and the log write. At 100,000 commands per second, the p50 is 38.9 microseconds, and the repetitions go from 34.2 to 44.2. I do not give an end-to-end p99, and the report explains why."

> "Still to come: the server, replay and recovery, and the second book."

## When a pull request merges, change these places

None of this works on `main` today. The list covers this script and the [README](../README.md). For each line, also move the item in the README from "What is not built yet" to "What is proven today".

| When this is on `main` | Change |
|---|---|
| PR #59, reference matcher | Step 4: also run the differential test. |
| PR #63, Book B | Step 4: the property test runs on both books. |
| PR #56 and PR #61, snapshot and replay | After step 5: replay a log and show that the two state hashes match. |
| Issue #12, crash recovery (after PR #56 and PR #61) | After step 6, a new step: `sh docs/runbooks/crash-recovery-drill.sh core/build`. It kills the engine under load, starts it again and checks that no confirmed order is lost. Say the limits from its runbook too: the drill kills the process, not the machine, no test cuts the power of a real disk, and the engine refuses to start on a damaged log. Step 6: the start line changes. |
| PR #62, metrics | Step 6: show the metrics and the health state. |
| PR #65 and its part 2, the server | Step 6: send an order with `curl`. Remove "no server" in this script and in the README. |
| Issue #23, live book page and Overview page | Step 7: the pages connect to a feed. They show live data only with the server. README, "Frontend routes": `/book` shows the live book and trades, and `/` gets the line below this table. |
| Issues #24 and #32, trade page and approval page | Step 7: enter an order. Step 9: approve on the `/ops` page. |
| Issue #21, Book A against Book B | Step 12: add the comparison and its link. |

The new README line for the Overview page:

```text
| `/` | Overview: core and feed status, best bid/ask, recent trades (latency pending: T28) |
```

The number of tests in step 2 and the number of files in step 3 also change. Read them again before each demo.
