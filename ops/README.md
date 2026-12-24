# Ops layer

Python skeleton for evaluated retrieval, MCP read-only tools and HITL incident flow (T30-T33). Edges only; matching continues if this layer is down.

## MCP read tools (T30)

`lob_ops/tools.py` holds the five allowlisted tools: `get_book`, `explain_reject`, `search_events`, `replay_status` and `benchmark_summary`. They read through a `Backend` interface that has no write method. `HttpBackend` sends GET only, so no tool can change book or risk state. `tools.call()` appends every call to `$LOB_OPS_AUDIT_LOG` as one JSON line before returning, including denied, invalid and failed calls; if the audit write fails, the call fails. The tools are plain functions and work without any LLM.

`python -m lob_ops.mcp_server` serves the same tools to an MCP client over stdio (JSON-RPC 2.0, no SDK). It reads the core at `$LOB_CORE_URL`.
