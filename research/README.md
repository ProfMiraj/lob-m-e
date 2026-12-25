# Research

Python placeholder for seeded order-flow generation (T18), and the analysis narration (T33). Never in matching path. No alpha/prediction claims.

## Analysis narration (T33)

`narrate.py` reads `lob_bench` results (schema `lob-bench/1`) and `lob_replay` reports, and prints a short Markdown analysis. It is a fixed template with no model and no dependency. Each value is printed as the file holds it, followed by the name of its field, under a heading that names the file. It computes no ratio or average, because no field would hold it. It does not print the log paths that a result records.

```bash
python3 research/narrate.py docs/benchmarks/<result>.json <replay report>.json
python3 -m pytest research   # the fixtures are synthetic: never quote their numbers
```

`analysis_report.py` runs `narrate.py` on the committed results and writes the [analysis report](../docs/benchmarks/2026-12-25-analysis-report.md), with the limits of each run under its heading. Do not edit the report by hand: a test compares it with the output of the script, and checks each number against its field.

```bash
python3 research/analysis_report.py
```

Results from the Oracle VM are operability evidence only, and the tool cannot detect them. Do not narrate them as benchmarks.

## Data of the /benchmarks page (T24)

`benchmark_summary.py` writes `docs/benchmarks/summary.json` from the 24 Book A and Book B results (T21) and their report. It copies fields and text, and it computes nothing. Do not edit the JSON by hand: a test compares it with the output of the script.

```bash
python3 research/benchmark_summary.py
```
