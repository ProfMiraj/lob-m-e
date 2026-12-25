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

## The way of an order through the ops service (T39)

`order_path_cost.py` measures what this way costs. It sends a new order and a cancel by turns direct to the core and through the ops service, and it measures the cancel for a person with 0 and with 900 other open orders. It starts the core and the service itself, on free ports and empty folders. It needs a Release build of the core and a quiet machine. A refused command ends the run, and then it writes no file. It sends at most 40 commands a second, so 5 runs take about 23 minutes.

```bash
python3 research/order_path_cost.py core/build/lob_core docs/benchmarks/<date>-order-path.json
```

`page_load.py` is the load of 20 people with an open trade page and one person who sends 10 orders a second, for 60 seconds. It ends with 1 if an answer is missing, if one is an error (a 429 `rate_limited` for an order does not count), or if a read takes 3 seconds or more. CI runs it in the containers (service `load` in `deploy/docker-compose.ci.yml`), because the limit of 0.2 CPU for the ops service holds only there. It takes the people from `LOB_OPS_TOKENS`, in the form of that setting, and each one needs an account. The first one sends the orders, the next 20 read. Never run it against a core that people use: its orders expire at once, but they are in the event log.

```bash
LOB_OPS_TOKENS=... python3 research/page_load.py https://localhost
```

## Data of the /benchmarks page (T24)

`benchmark_summary.py` writes `docs/benchmarks/summary.json` from the 24 Book A and Book B results (T21) and their report. It copies fields and text, and it computes nothing. Do not edit the JSON by hand: a test compares it with the output of the script.

```bash
python3 research/benchmark_summary.py
```
