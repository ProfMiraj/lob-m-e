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
