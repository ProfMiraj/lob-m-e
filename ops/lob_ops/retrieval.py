"""Evaluated retrieval over design docs, runbooks and incidents (T31).

BM25 over markdown sections, standard library only, so it costs nothing to
run and needs no model or vector store. Every hit carries a citation
(path, line range, heading). A result whose best hit covers too few of the
query's terms is flagged low_confidence: callers (MCP tools, HITL drafts)
must not treat a flagged result as an answer. Edge only, never in the
matching path.

    python -m lob_ops.retrieval search "what happens when the ring is full"
    python -m lob_ops.retrieval eval [--write docs/retrieval/eval-report.md]
"""
from __future__ import annotations

import argparse
import hashlib
import subprocess
import json
import math
import re
import sys
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
CORPUS_GLOBS = ("design-doc/*.md", "docs/**/*.md", "deploy/**/*.md")
# The eval report quotes the queries; indexing it would let it answer itself. The analysis report (T33)
# repeats the result files in 34 sections that look alike; they push the published reports out of the results.
CORPUS_EXCLUDE = ("docs/retrieval/", "docs/benchmarks/2026-12-25-analysis-report.md")
QUERIES = Path(__file__).resolve().parent / "eval" / "retrieval_queries.json"

K = 5
GATE_RECALL = 0.8  # mean recall@5 over labelled queries
GATE_NDCG = 0.6  # mean nDCG@5 over labelled queries
MIN_COVERAGE = 0.5  # best hit must contain at least half the query's terms

STOP = frozenset(
    "a an and are as at be by can do does for from how i if in is it of on or "
    "the this to was what when where which who why with without we our".split()
)


def tokens(text: str) -> list[str]:
    out = []
    for t in re.findall(r"[a-z0-9]+", text.lower()):
        if t in STOP:
            continue
        if len(t) > 3 and t.endswith("s") and not t.endswith("ss"):
            t = t[:-1]
        out.append(t)
    return out


@dataclass
class Chunk:
    path: str
    heading: str
    start: int  # 1-based, inclusive
    end: int
    text: str
    terms: Counter = field(default_factory=Counter)

    def cite(self) -> str:
        return f"{self.path}:{self.start}-{self.end} ({self.heading})"


def split_markdown(path: str, text: str) -> list[Chunk]:
    """One chunk per heading section; the heading counts twice."""
    lines = text.splitlines()
    chunks, heading, start = [], path, 1

    def flush(end: int) -> None:
        body = "\n".join(lines[start - 1 : end])
        terms = Counter(tokens(body) + tokens(heading))
        if sum(terms.values()) > len(tokens(heading)) * 2:  # skip heading-only
            chunks.append(Chunk(path, heading, start, end, body, terms))

    in_fence = False
    for i, line in enumerate(lines, 1):
        if line.startswith("```"):
            in_fence = not in_fence
        if not in_fence and re.match(r"#{1,6} ", line):
            if i > start:
                flush(i - 1)
            heading, start = line.lstrip("#").strip(), i
    flush(len(lines))
    return chunks


def load_corpus(root: Path = REPO) -> list[Chunk]:
    paths = sorted({p for g in CORPUS_GLOBS for p in root.glob(g) if p.is_file()})
    chunks = []
    for p in paths:
        rel = p.relative_to(root).as_posix()
        if not rel.startswith(CORPUS_EXCLUDE):
            chunks += split_markdown(rel, p.read_text(encoding="utf-8"))
    return chunks


@dataclass
class Hit:
    chunk: Chunk
    score: float
    citation: str


@dataclass
class Result:
    query: str
    hits: list[Hit]
    coverage: float  # share of query terms present in the best hit
    low_confidence: bool


class Index:
    def __init__(self, chunks: list[Chunk], k1: float = 1.5, b: float = 0.75):
        self.chunks, self.k1, self.b = chunks, k1, b
        self.avgdl = sum(sum(c.terms.values()) for c in chunks) / max(len(chunks), 1)
        df = Counter(t for c in chunks for t in c.terms)
        n = len(chunks)
        self.idf = {t: math.log(1 + (n - d + 0.5) / (d + 0.5)) for t, d in df.items()}

    def search(self, query: str, k: int = K) -> Result:
        q = list(dict.fromkeys(tokens(query)))
        scored = []
        for c in self.chunks:
            dl = sum(c.terms.values())
            s = 0.0
            for t in q:
                f = c.terms.get(t, 0)
                if f:
                    s += self.idf[t] * f * (self.k1 + 1) / (
                        f + self.k1 * (1 - self.b + self.b * dl / self.avgdl)
                    )
            if s > 0:
                scored.append((s, c))
        scored.sort(key=lambda x: (-x[0], x[1].path, x[1].start))
        hits = [Hit(c, s, c.cite()) for s, c in scored[:k]]
        coverage = (
            sum(1 for t in q if t in hits[0].chunk.terms) / len(q) if hits and q else 0.0
        )
        return Result(query, hits, coverage, not hits or coverage < MIN_COVERAGE)


def _key(c: Chunk) -> tuple[str, str]:
    return (c.path, c.heading)


def evaluate(index: Index, queries: list[dict], k: int = K) -> dict:
    rows = []
    for q in queries:
        res = index.search(q["query"], k)
        rel = {(r["path"], r["heading"]) for r in q.get("relevant", [])}
        got = [_key(h.chunk) for h in res.hits]
        row = {"query": q["query"], "low_confidence": res.low_confidence,
               "top": res.hits[0].citation if res.hits else "-"}
        if rel:
            found = [i for i, g in enumerate(got) if g in rel]
            dcg = sum(1 / math.log2(i + 2) for i in found)
            idcg = sum(1 / math.log2(i + 2) for i in range(min(len(rel), k)))
            row.update(recall=len(set(got) & rel) / len(rel), ndcg=dcg / idcg)
        rows.append(row)
    pos = [r for r in rows if "recall" in r]
    neg = [r for r in rows if "recall" not in r]
    recall = sum(r["recall"] for r in pos) / len(pos)
    ndcg = sum(r["ndcg"] for r in pos) / len(pos)
    neg_flagged = sum(r["low_confidence"] for r in neg)
    passed = recall >= GATE_RECALL and ndcg >= GATE_NDCG and neg_flagged == len(neg)
    return {"rows": rows, "recall": recall, "ndcg": ndcg, "positives": len(pos),
            "negatives": len(neg), "neg_flagged": neg_flagged, "passed": passed}


def corpus_digest(files: list[str], root: Path = REPO) -> str:
    h = hashlib.sha256()
    for f in files:
        h.update(f.encode() + b"\0" + (root / f).read_bytes() + b"\0")
    return h.hexdigest()[:16]


def git_head(root: Path = REPO) -> str:
    try:
        return subprocess.run(["git", "-C", str(root), "rev-parse", "--short", "HEAD"],
                              capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def report_markdown(ev: dict, chunks: list[Chunk]) -> str:
    files = sorted({c.path for c in chunks})
    out = [
        "# Retrieval evaluation report (T31)",
        "",
        "Generated by `cd ops && python -m lob_ops.retrieval eval --write "
        "../docs/retrieval/eval-report.md`. Do not edit by hand.",
        "",
        f"Measured on the working tree at commit `{git_head()}`, corpus digest "
        f"`{corpus_digest(files)}` (sha256 of the indexed files). Docs move after this, "
        "so re-run the command for current numbers; CI enforces the gate on every PR.",
        "",
        "## Method",
        "",
        f"- Corpus: {len(files)} markdown files ({', '.join(CORPUS_GLOBS)}), "
        f"split at headings into {len(chunks)} chunks.",
        "- Ranking: BM25 (k1=1.5, b=0.75) using only the standard library. "
        "No model, vector store or network.",
        f"- Labelled set: `ops/lob_ops/eval/retrieval_queries.json`. "
        f"{ev['positives']} queries labelled with their relevant sections, and "
        f"{ev['negatives']} off-topic queries that must come back flagged.",
        f"- Metrics: mean recall@{K} and mean nDCG@{K} with binary relevance.",
        f"- Gate: recall@{K} >= {GATE_RECALL}, nDCG@{K} >= {GATE_NDCG}, and every "
        f"off-topic query flagged low-confidence (best hit holds fewer than "
        f"{MIN_COVERAGE:.0%} of the query's terms).",
        "",
        "## Result",
        "",
        f"| Metric | Value | Gate |",
        "|---|---|---|",
        f"| mean recall@{K} | {ev['recall']:.3f} | >= {GATE_RECALL} |",
        f"| mean nDCG@{K} | {ev['ndcg']:.3f} | >= {GATE_NDCG} |",
        f"| off-topic flagged | {ev['neg_flagged']}/{ev['negatives']} | all |",
        "",
        f"**Gate: {'PASS' if ev['passed'] else 'FAIL'}**",
        "",
        "## Per query",
        "",
        f"| Query | recall@{K} | nDCG@{K} | flagged | top hit |",
        "|---|---|---|---|---|",
    ]
    for r in ev["rows"]:
        rec = f"{r['recall']:.2f}" if "recall" in r else "off-topic"
        nd = f"{r['ndcg']:.2f}" if "ndcg" in r else "-"
        out.append(f"| {r['query']} | {rec} | {nd} | "
                   f"{'yes' if r['low_confidence'] else 'no'} | `{r['top']}` |")
    out += ["", "Scope: retrieval quality over this repo's docs only. "
            "It makes no claim about LLM answer quality.", ""]
    return "\n".join(out)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="lob_ops.retrieval")
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("search")
    s.add_argument("query")
    e = sub.add_parser("eval")
    e.add_argument("--write", type=Path, help="write the markdown report here")
    a = ap.parse_args(argv)

    chunks = load_corpus()
    index = Index(chunks)
    if a.cmd == "search":
        res = index.search(a.query)
        if res.low_confidence:
            print(f"LOW CONFIDENCE (coverage {res.coverage:.0%}): do not trust as an answer")
        for h in res.hits:
            print(f"{h.score:6.2f}  {h.citation}")
        return 0
    ev = evaluate(index, json.loads(QUERIES.read_text(encoding="utf-8")))
    md = report_markdown(ev, chunks)
    if a.write:
        a.write.parent.mkdir(parents=True, exist_ok=True)
        a.write.write_text(md, encoding="utf-8")
    print(md)
    return 0 if ev["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
