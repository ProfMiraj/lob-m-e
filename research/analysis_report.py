"""Writes docs/benchmarks/2026-12-25-analysis-report.md (T33): narrate.py on the committed results.

    python3 research/analysis_report.py

The sources are a replay report, the Book A baseline (T19) and every run of Book A against Book B
(T21). A result file cannot say that the machine was busy, so a note with the limits stands under
each heading. A note holds no number and no verdict: it links to the report that has them.
"""
from __future__ import annotations

from pathlib import Path

import narrate

FOLDER = Path(__file__).resolve().parents[1] / "docs" / "benchmarks"
REPORT = FOLDER / "2026-12-25-analysis-report.md"
INTRO = """\
`research/analysis_report.py` writes this file from the result files in this folder. Do not edit it by hand. \
Each value is a copy, and the name of its field comes after it. This file computes nothing and compares no runs. \
The order is: one replay, the runs of the Book A baseline, then the runs of Book A and Book B.

For the conclusions, read the two published reports: the [Book A baseline](2026-12-24-book-a-baseline.md), \
and [Book A against Book B](2026-12-24-book-a-vs-book-b.md) with the rule for its verdicts."""
NOTES = {  # the sources, in the order of the report
    "2026-12-25-replay-seed1.json":
        "Limits: the log comes from a seeded run of the test program `test_replay`, not from `lob_core`."
        " The live hash is the hash of the state at the end of that run. [How this file was made](README.md).",
    "2026-12-24-*-seed1*.json":
        "Limits: the Mac was in normal use, not idle. The percentiles pool all repetitions of this run. The"
        " [baseline report](2026-12-24-book-a-baseline.md) uses the median of the repetitions, so its numbers"
        " can differ. It also says why it gives no headline end-to-end p99, and why a run at rate zero shows a full"
        " queue and not a latency at a set load.",
    "2026-12-24-ab-*.json":
        "Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they"
        " describe a full queue. This is one run of a session, and one run does not show a difference between"
        " the books. The verdicts, their rule and their limits are in"
        " [Book A against Book B](2026-12-24-book-a-vs-book-b.md).",
}


def render() -> str:
    notes = {path: note for pattern, note in NOTES.items() for path in sorted(FOLDER.glob(pattern))}
    text = narrate.narrate(list(notes)).replace(narrate.SCOPE, f"{narrate.SCOPE}\n\n{INTRO}")
    for path, note in notes.items():
        heading = f"## `{path.name}`\n"
        text = text.replace(heading, f"{heading}\n{note}\n")
    return text


if __name__ == "__main__":
    REPORT.write_text(render())
