# Ops layer

Python services beside the core: evaluated retrieval, MCP read-only tools, the approval queue, the order routes with a login, the health check and the Kafka publisher (T28-T32, T36). Edges only: if this layer is down, matching and market data go on. But the orders of the pages go through the HTTP service (T37), so nobody can trade on the pages then.

## Retrieval (T31)

`lob_ops/retrieval.py` ranks sections of the repo's markdown (design-doc/, docs/, deploy/) with BM25, using only the standard library. Each hit cites `path:start-end (heading)`. A result is flagged `low_confidence` when its best hit holds fewer than half the query's terms, and callers must not treat a flagged result as an answer.

```bash
cd ops
python -m lob_ops.retrieval search "what happens when the ring buffer is full"
python -m lob_ops.retrieval eval --write ../docs/retrieval/eval-report.md   # exits 1 if the gate fails
```

The labelled query set is `lob_ops/eval/retrieval_queries.json`; the published scores are in `docs/retrieval/eval-report.md`. Add queries when new runbooks or incident write-ups land.

## MCP read tools (T30)

`lob_ops/tools.py` holds the five allowlisted tools: `get_book`, `explain_reject`, `search_events`, `replay_status` and `benchmark_summary`. They read through a `Backend` interface that has no write method. `HttpBackend` sends GET only, so no tool can change book or risk state. `tools.call()` appends every call to `$LOB_OPS_AUDIT_LOG` as one JSON line before returning, including denied, invalid and failed calls; if the audit write fails, the call fails. The tools are plain functions and work without any LLM.

`python -m lob_ops.mcp_server` serves the same tools to an MCP client over stdio (JSON-RPC 2.0, no SDK). It reads the core at `$LOB_CORE_URL`.

## HTTP service: approval queue (T32) and order routes (T36)

The approval queue: a person proposes an action, another person approves it, and the service sends it to the core as a normal client. The order routes: a person with an account sends, reads, changes and cancels the orders of this account, and no other orders, with at most 10 order commands in any second for each person (T38). The contract, the states and the behaviour after a crash are in [`docs/ops-api.md`](../docs/ops-api.md). The page `/trade` uses the order routes and `/ops` the queue, with one login (T37).

| File | Part |
|---|---|
| `lob_ops/service.py` | The HTTP routes `/ops-api/*`, `/api/orders` and `/api/position`, the tokens with their accounts, and the limits |
| `lob_ops/orders.py` | The orders of one person on the core: the account, the owner check before a cancel and an amend, and what a missing answer means |
| `lob_ops/hitl.py` | The queue: evidence, edit, approve or reject, execute, and an audit line for every step, refused ones included. A step that failed can have two |
| `lob_ops/store.py` | The queue on disk (SQLite) |
| `lob_ops/gateway.py` | `DELETE /orders/{id}` on the core, one time, and what its answer means |
| `lob_ops/core_http.py` | The one way to the core for the read tools, the gateway and the order routes: no redirect, no proxy, no retry, one deadline |

The core decides the result: the command is the one that every client sends, no field or route overrides a check, and a reject by the core comes back as a reject. The only action of the queue is a cancel. For a cancel, the core checks that the order still rests and is of the account in the action. Its risk limits are for new orders and amends. The proposer, an editor and a machine name cannot approve. An approval counts for the digest that the person read, is good for 15 minutes and works one time.

```bash
cd ops
dir=$(mktemp -d)   # yours only; for a queue that you want to keep, name a folder of your own
export LOB_OPS_DB="$dir/queue.sqlite3" LOB_OPS_AUDIT_LOG="$dir/audit.log" LOB_CORE_URL=http://127.0.0.1:8080
export LOB_OPS_TOKENS="alice:$(openssl rand -hex 32):2,bob:$(openssl rand -hex 32)"   # alice has account 2, bob has none
python -m lob_ops.service   # http://127.0.0.1:8000/ops-api/health
```

The tests use a stand-in core with real HTTP (`tests/core_stand_in.py`).

### The model-backed drafter

`lob_ops/drafter.py` lets Claude (`claude-opus-5-5`) write the title and the summary of a proposal. **No live call was made in development.** The tests use a fake client, so nothing here says how good the text is.

- It is off until `ANTHROPIC_API_KEY` is set and `requirements-llm.txt` is installed. Without it, `TemplateDrafter` adds the evidence line to the text of the person. A call costs money.
- The report and the evidence go to the Claude API, as data. The model has no tool. It never sees or sets the action.
- Its text is marked as written by a model. The audit log keeps the text of the person too.
- At most `LOB_OPS_LLM_DAILY_CALLS` calls for each UTC day (default 20, 0 is never). The count is in the queue file, so a restart does not reset it. A failed call counts.
- 20 seconds for the whole call, no retry. After a timeout, a refusal, a wrong answer or the daily limit, the template writes the text. There is no second model after a refusal, because the template is free.

## Health check (T28)

`python -m lob_ops.health [--metrics FILE] [--disk PATH] [--backup-age SECONDS]` asks the core at `$LOB_CORE_URL` (`http://core:8080` without it) for `GET /metrics`, or reads a saved answer from a file. It prints one JSON line with `stale`, `overload`, `disk` and `backup`, and exits 1 if any is raised. Without usable metrics it cannot judge the core: then `stale` is true, `overload` is null, and `error` says why. This is so when the core is down, does not answer in 3 seconds, or answers with another status than 200 (a redirect is not followed), and when the text is cut, too large, or without a metric that the check needs. A bad argument or address exits 2. The thresholds and their meaning are in the module docstring and in design-doc/02 section 10.
