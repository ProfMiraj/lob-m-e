# Benchmark reports

Published: [Book A baseline, 2026-12-24](2026-12-24-book-a-baseline.md) (T19), [Book A against Book B, 2026-12-24](2026-12-24-book-a-vs-book-b.md) (T21) and [the way of an order through the ops service, 2026-12-25](2026-12-25-order-path.md) (T39). Each report comes with workload, hardware, compiler, flags, percentiles and reproduction command. Oracle VM figures are operability evidence only.

The [analysis report, 2026-12-25](2026-12-25-analysis-report.md) (T33) puts the values of the result files into words, each one with the name of its field. It draws no conclusion of its own. How to write it again: `research/README.md`.

How to run the harness (`lob_bench`, T18) and what each JSON result records: `core/bench/README.md`.

## The replay report

`2026-12-25-replay-seed1.json` is a `lob_replay` report (T11), not a benchmark. The test program `test_replay` writes a log from seed 1, replays it against the hash of its own final state, and then deletes the log. So the log is not in the repository, and these commands make it again. With `TMPDIR=.` the report names no folder of the machine.

```bash
git checkout c8b3a52ad59988dd9af785c21470b99442091424
cmake -S core -B build-replay -DCMAKE_BUILD_TYPE=Release
cmake --build build-replay --target test_replay
(cd build-replay && TMPDIR=. ./test_replay)   # writes build-replay/replay-report.json
```

The usage errors on the screen are part of the test. Another run gives the same records, trades and hashes. Only the process number in `log` and the time in `duration_us` differ. A build from commit `167afc0` or later gives another hash for the same log, because the trades now go into the state hash as a hash of their own. It matches the live hash of its own run in the same way.
