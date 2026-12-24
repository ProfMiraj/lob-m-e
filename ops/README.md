# Ops layer

Python skeleton for evaluated retrieval, MCP read-only tools and HITL incident flow (T30-T33). Edges only; matching continues if this layer is down.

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

## HITL incident queue, ops half (T32)

`lob_ops/hitl.py`: `Queue.draft()` turns an incident trigger into a proposal with evidence (retrieval citations plus events fetched through the audited `search_events` tool). A human then approves, rejects or edits it with `decide()` / `edit()`; the proposer and machine actors cannot approve. `execute()` runs only an approved proposal, once, by sending the same command any client would send through the gateway, so the backend's own risk checks decide the result. Every step lands in the audit log with actor, proposal, approver and result. The `TemplateDrafter` needs no model; an LLM drafter plugs into `Drafter`. The `/ops` screen (T24) and an authenticated HTTP route are not built yet.
