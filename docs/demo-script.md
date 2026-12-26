# Demo script

For the person who gives the demo live. Each step has a command, what appears on the screen, and what to say.

The demo shows an engine whose rules are tested, and then a live order in the web pages. Everything runs on your machine. Steps 1 to 12 need no Docker.

To start everything with one command, use `python3 run.py` ([README.md](../README.md#build-and-test)). The steps below do not use it, because they show the parts one by one.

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

4. Open five terminals, all at the repo root. The ports 8080, 8000 and 5173 must be free.
   - **Terminal A** stays at the root.
   - **Terminal B**: run `cd ops`.
   - **Terminal C**: run `cd frontend && npm run dev`. Leave it running. It prints a `localhost` address. The steps below use `http://localhost:5173`. It sends the requests of the pages to the engine and to the ops service. While one of them does not run, this terminal can show `proxy error` lines.
   - **Terminal D** is for the engine (step 7).
   - **Terminal E** is for the ops service (step 9). It has the login, the orders of the pages and the approval queue. Run `cd ops`.

5. Do every step below one time. If a step fails now, leave it out of the demo. Then stop the engine and the ops service with Ctrl-C. Step 7 starts with a new, empty log each time, so the order numbers below come out the same.

## The demo

### 1. Say what it is

Show the architecture diagram in [README.md](../README.md#architecture).

> "This is a limit order book and matching engine in C++20. It is a showcase project. It has never traded on a real venue. It exists to show three things: the design, the correctness and the measurement."

### 2. Run all core tests (terminal A)

```bash
ctest --test-dir core/build --output-on-failure
```

On the screen: 37 tests, then `100% tests passed`. It takes about 90 seconds.

> "The matching, risk, gateway, log and recovery rules each have tests. Three of the 37 also start the Python service of step 9, with the real engine behind it. One sends an order through all parts, one attacks the order routes, and one kills the parts while orders flow. CI runs the same tests again with the address, undefined-behaviour and thread sanitizers."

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

On the screen: a line that ends with `core on Book A, core on Book B and reference agree after every command`. Then a self-test with the word `DIVERGED`. This is correct: the test puts a bug in the reference on purpose. The last lines show a `minimal stream: 3 commands`.

> "The reference is a simple matcher, written from the design document and not from the core. Both books agree with it after every command. The self-test shows that the test finds a real difference and cuts it down to 3 commands."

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

### 7. Start the engine and send an order (terminals D, A and B)

In terminal D:

```bash
DATA=$(mktemp -d)
LOB_LOG_DIR=$DATA LOB_SNAPSHOT_DIR=$DATA core/build/lob_core
```

On the screen: three JSON lines. The first one has `"event":"recovered"` and `"records":0`, the second one has `"event":"started"`, the third one has `"event":"listening"` and `"port":8080`.

> "This is the real process. It recovers from its log on every start, and this log is empty. Each log line is JSON, and a test checks that no secret gets into it."

Leave it running until the end. In terminal A, send two orders:

```bash
curl -s http://127.0.0.1:8080/orders -d '{"symbol":"DEMO","account":1,"client_id":1,"side":"sell","type":"limit","tif":"gtc","price":"100.50","quantity":10}'; echo
curl -s http://127.0.0.1:8080/orders -d '{"symbol":"DEMO","account":1,"client_id":2,"side":"sell","type":"limit","tif":"gtc","price":"100.505","quantity":10}'; echo
```

On the screen: `"sequence":1` and a report with `"kind":"accepted"` and `"order_id":1`. Then `"error":"invalid_tick"`.

> "The first order rests in the book. Its answer came after the write to the log, not before. The second price is between two ticks, so the gateway refuses it, and it never reaches the engine."

In terminal B:

```bash
curl -s http://127.0.0.1:8080/metrics | grep -E '^lob_(ring_depth|receipt_to_report)'
LOB_CORE_URL=http://127.0.0.1:8080 python3 -m lob_ops.health
```

On the screen: `lob_ring_depth 0`, the latency quantiles in seconds and a count of 1. Then one JSON line with `"ok": true`, `"overload": false` and `"stale": false`.

> "The engine gives its metrics as text, and the health check asks for them over HTTP. The count is 1, because one order reached the engine. One value is not a measurement: the measured numbers come at the end."

### 8. Kill the engine and recover (terminal A)

```bash
sh docs/runbooks/crash-recovery-drill.sh core/build
```

On the screen, in a few seconds: three cycles. Each one shows `Killed`, a `recovered` line, the number of acknowledgements `all in the recovered log`, and `a full replay from record 1 gives the same state hash`. Then `damaged log: lob_core refused to start and exited with 1` and `DRILL PASSED`. The drill has a log of its own, so the engine in terminal D goes on.

> "A test program runs the engine under load, and the drill kills it three times. Each time, `lob_core` recovers from the snapshot and the log, and every order that the client had an answer for is still in the log."

> "There are limits. The drill kills the process, not the machine, and no test cuts the power of a real disk. If the log is damaged, the engine refuses to start, and there is no automatic repair."

### 9. Trade in the web terminal (terminals E, A and D, browser)

In terminal E, start the ops service. Each of two people gets a token and an account:

```bash
dir=$(mktemp -d)
export LOB_OPS_DB="$dir/queue.sqlite3" LOB_OPS_AUDIT_LOG="$dir/audit.log" LOB_CORE_URL=http://127.0.0.1:8080
ALICE=$(openssl rand -hex 32) BOB=$(openssl rand -hex 32)
export LOB_OPS_TOKENS="alice:$ALICE:2,bob:$BOB:1"
echo "alice $ALICE"; echo "bob   $BOB"
python3 -m lob_ops.service
```

On the screen: two tokens, then `listening on 127.0.0.1:8000, 2 token(s)`. The tokens are good only for this process on your machine. Leave it running until the end.

> "The engine has no login. This Python service in front of it has one. A token says who the person is, and which account belongs to this person. The service does no matching and no risk check: the engine does both."

Now go to the browser. The number keys open the pages. They do not work while the cursor is in a field: click on an empty place first. Do not reload the page until step 12, because a reload ends the login.

1. Open `http://localhost:5173/`. On the screen: the core is `OK`, `FEED LIVE` at the top right, the ask `100.50` of your order, and the latency of one command.

2. Press `3` for the Trade page. Paste the token of alice and press **Use token**. On the screen: `SIGNED IN AS alice · ACCOUNT 2` and `NO WORKING ORDERS`. Then type the price `100.50` and the quantity `4`, and press **Send order**.

   On the screen: `accepted, fill · ORDER 2 · SEQUENCE 2`, and the fill of 4 at `100.50`.

   > "This order meets the one from the terminal, which has account 1. The page has no field for the account, because the account comes from the token. It shows what the engine said and nothing else. It does no matching of its own."

3. Change the price to `20000.00` and press **Send order**. On the screen: `REJECTED · price_collar`, also in the last panel.

   > "The risk check stops a price outside the price band of the instrument. The page shows the reason in the words of the engine."

4. Change the price to `99.50` and press **Send order**. The order appears under the working orders, with buttons to amend and to cancel it.

5. Press `2` for the Book page. On the screen: bid `99.50` with 4, ask `100.50` with 6 left, and one trade.

6. Press `4` for the Replay page, then press **Run replay**. On the screen: `RUN 1 · MATCH` and two equal hashes.

   > "The engine makes a hash of its live state. A second one reads the log from the first record and builds the state again. The hashes are equal, so the log holds the truth."

7. Press `1`. In terminal A, kill the engine:

   ```bash
   pkill -9 lob_core
   ```

   On the screen, after some seconds: `FEED NOT CONNECTED`, the core is `UNREACHABLE`, and the last numbers have the mark `LAST KNOWN DATA, NOT LIVE`. In terminal B, run the health check of step 7 again. It says `"ok": false` and `"stale": true`, and the `"error"` ends with `Connection refused`.

   > "Old data never looks like live data, and the check never calls a dead engine healthy."

8. In terminal D, run the second line of step 7 again, with the same `$DATA`. On the screen: `"records":5`. In the browser, after some seconds: `FEED LIVE`, the same bid and ask, and `THE CORE RESTARTED · THE NUMBERS BEGIN AGAIN` at the latencies.

   > "I killed it without a warning. It read its log and goes on with the same book and the next sequence number."

9. Press `5` and then `7`. On the screen: the benchmark runs with the machine and the method next to the numbers, then the design documents, the decision log D1 to D13 and the failure modes.

### 10. Call the read-only tools (terminal B)

```bash
echo '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"explain_reject","arguments":{"reason":"RiskLimit"}}}' | python3 -m lob_ops.mcp_server
echo '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"cancel_order","arguments":{"order_id":7}}}' | python3 -m lob_ops.mcp_server
tail -n 2 ops-audit.log
```

On the screen: an explanation of the reject, then `tool 'cancel_order' is not allowlisted`. The audit log then shows one line for each call, with the outcomes `ok` and `denied`.

> "A language model can use these tools to investigate. It cannot change the book: no tool can write. A refused call is also in the audit log."

### 11. Show the human approval rule (browser, terminal B)

The approval queue is in the ops service that runs since step 9. In the browser:

1. Press `6` for the Ops page. On the screen: `SIGNED IN AS alice · ACCOUNT 2`, because one login is good for both pages. If you reloaded the page after step 9, paste the token of alice again and press **Use token**.
2. Under **New proposal**, type a title and a summary. Type `1` in **Events of order**. Choose the action `cancel_order`, the order `1` and the account `1`. Press **Propose**. On the screen: the proposal `P1`, with the two events of order 1 from the log of the engine, the action and its digest.
3. Tick `I have read this action and its digest` and press **Approve**. On the screen: `refused · approval needs a human who neither proposed nor edited it`.

   > "Alice proposed it, so she cannot approve it."

4. Press **Log out**, paste the token of bob and press **Use token**. Press `P1` in the queue, tick the box and press **Approve**, then **Execute action**. On the screen: `P1 · executed · accepted`, the answer of the engine, and the audit log with each step and each name.
5. Press `2`. The ask side of the book is empty.

> "The approval queue has no way of its own into the book. It sent the same cancel that every client can send. If the engine says no, the answer is no."

Then show the tests of these rules, in terminal B:

```bash
python3 -m pytest -v tests/test_end_to_end.py
```

On the screen: 14 tests, then `13 passed, 1 skipped`. Point at these four:

- `test_unapproved_proposal_cannot_execute`
- `test_approval_cannot_bypass_backend_risk_checks`
- `test_audit_shows_actor_proposal_approval_result`
- `test_a_kill_during_the_send_never_sends_again`

> "Each test starts the real ops service and talks to it over HTTP. A proposed action runs only after a second person approves it. Then it goes in as the same command that every client sends. There is no override, and if the core says no, the answer is no. The only action today is a cancel, and for a cancel the core checks that the order still rests and is of the account in the action. If the service is killed in the middle of a send, it never sends the action again: it says that the result is not known."

> "The core in these tests is a stand-in, because some of them need a fault in the core. The skipped test compares the stand-in with the real core, and it runs when I give it the address of one. The three tests of step 2 that start this service use the real core."

### 12. Search the documents (terminal B)

```bash
python3 -m lob_ops.retrieval eval
```

On the screen: `Gate: PASS`, then a table with one line for each labelled query. The last column names the file, the lines and the heading of the best result. The last four queries are off topic, and each one has `yes` in the `flagged` column.

> "Each result names its source. If the documents do not hold the answer, the search marks the result as not safe to use. CI runs this check on each pull request."

Do not write one of these queries in a file under `docs/`. The search indexes that folder, so the file would answer its own query and the check can fail.

### 13. Optional: start the deployment (terminal A)

Do this step only if Docker runs on your machine and ports 80 and 443 are free. If not, show the latest `compose` run on the [Actions page](https://github.com/ProfMiraj/lob-m-e/actions/workflows/compose.yml). CI starts these containers with the real core, and each one gets healthy. A check there sends one order with a token through Caddy. Then 20 people with an open trade page and one person with 10 orders a second load the containers for 60 seconds. **No test opens a page in a browser, and none opens a WebSocket through Caddy.** So do this step before the audience arrives, also because the first build takes minutes.

Nobody can trade on the pages without a token in the setting `LOB_OPS_TOKENS`. The first two lines make one for alice, for this terminal only.

```bash
ALICE=$(openssl rand -hex 32); echo "alice $ALICE"
export LOB_OPS_TOKENS="alice:$ALICE:2"
docker compose -f deploy/docker-compose.yml up -d --build --wait
docker compose -f deploy/docker-compose.yml ps
curl -sk https://localhost/api/health
```

On the screen: `caddy`, `frontend`, `core` and `ops`, each healthy. Then the answer of the core, with `"status":"ok"`.

Open `https://localhost/`. The browser warns, because the certificate is from a local authority of Caddy: accept it. On the screen: the same pages, with `FEED LIVE`. This core has a log of its own on a volume: the book is empty at the first start, and later it has the orders of your last start. On `/trade`, paste the token of alice, press **Use token** and send an order, as in step 9. Then stop the containers:

```bash
docker compose -f deploy/docker-compose.yml down
```

> "This is the shape of the deployment. Caddy is the only one that listens outside, and only on this machine. The engine runs in its own container, as a user without special rights. Caddy sends the orders of the pages to the ops service, never to the engine itself. Without a token in the setting, that service is closed and nobody can trade. No cloud machine runs this today."

### 14. Close with the numbers and the limits

Show [the Book A baseline report](benchmarks/2026-12-24-book-a-baseline.md).

> "The first book was measured on an Apple M2 in normal use, not idle. For the balanced mix, the core p50 is 125 nanoseconds in all 10 repetitions. The core p99 is 542 nanoseconds, and the repetitions go from 542 to 625."

> "End to end is a separate number, because it includes the queue and the log write. At 100,000 commands per second, the p50 is 38.9 microseconds, and the repetitions go from 34.2 to 44.2. I do not give an end-to-end p99, and the report explains why."

Then show the verdict table in [the report that compares Book A and Book B](benchmarks/2026-12-24-book-a-vs-book-b.md).

> "The second book is faster in the core: about 11 percent less time per command in two of the mixes, and 20 percent less in the mix with many cancels. End to end, through the queue and the log, no gain shows. So I do not say that the second book makes the system faster, and the engine runs the first book. The rule for the verdict was fixed before the runs."

> "Still to come: a machine in the cloud. The orders of the pages have a login, one account for each person, an owner check and a limit for each person. The engine itself has only the owner check: it refuses a cancel or a change with the wrong account. It has no login, so a program that reaches its port can name each account. The first order of this demo did that. The limits on open orders and on connections are for all people together. The approval queue has no owner check, so each person with a token can read the events of every order there. So this is a demo and not a venue."

At the end, press Ctrl-C in the terminals C, D and E. The engine writes a line with `"event":"stopped"` and its last sequence.

## Before each demo

The numbers of tests in steps 2 and 11 and the number of files in step 3 change with the code. Read them again.
