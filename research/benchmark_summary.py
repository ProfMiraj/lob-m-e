"""Writes docs/benchmarks/summary.json, the data of the /benchmarks page (T24).

    python3 research/benchmark_summary.py

It copies the committed Book A and Book B results (T21) and seven parts of their report: the
conclusion and the sections in SECTIONS. "Method" names the engine that was measured, and "Machine
state" says that the machine was not idle. The script computes nothing, so the file holds no average
and no ratio of its own. It leaves out `per_rep`, for size (the report uses it), and `log_dir`, a
folder on the machine that ran the benchmark.
"""
from __future__ import annotations

import json
from pathlib import Path

FOLDER = Path(__file__).resolve().parents[1] / "docs" / "benchmarks"
REPORT = "2026-12-24-book-a-vs-book-b.md"
RESULTS = "2026-12-24-ab-*.json"
SECTIONS = ("Verdicts", "Decision rule", "Method", "Percentiles, not judged", "Machine state", "Limits")


def run(path: Path) -> dict:
    result = json.loads(path.read_text())
    del result["method"]["log_dir"], result["core"]["per_rep"], result["end_to_end"]["per_rep"]
    return {"file": path.name, **result}


def report() -> dict:
    conclusion, *sections = (FOLDER / REPORT).read_text().split("\n## ")
    kept = [s for s in sections if s.splitlines()[0] in SECTIONS]
    return {"file": REPORT, "text": "\n## ".join([conclusion, *kept])}


def render() -> str:
    runs = [run(path) for path in sorted(FOLDER.glob(RESULTS))]
    return json.dumps({"schema": "lob-bench-summary/1", "report": report(), "runs": runs}, indent=1) + "\n"


if __name__ == "__main__":
    (FOLDER / "summary.json").write_text(render())
