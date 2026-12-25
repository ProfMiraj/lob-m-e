# Benchmarks

The harness (T18) is `lob_bench`. The Book A baseline report (T19) is
`docs/benchmarks/2026-12-24-book-a-baseline.md`. The report that compares Book A and Book B (T21) is
`docs/benchmarks/2026-12-24-book-a-vs-book-b.md`. Quote the numbers of a report only with its limits.

There are two binaries from the same sources: `lob_bench` runs Book A (`MapBook`), and
`lob_bench_b` runs Book B (`ArrayBook`). The book is fixed at compile time (`engine::Book` in
`src/engine/engine.hpp`), so the timed path has no branch on it. The service binary, `lob_core`,
always runs Book A. The Book B engine has no recovery and no snapshots, because the log library holds
Book A: a call that passes it a recovered state or a snapshot file does not compile. Below,
`lob_bench` means either binary.

Method contract: design-doc/01 section 8. Benchmarks are kept apart from live metrics
(design-doc/02): `lob_bench` runs its own book, ring, engine and event log, and it never feeds
the service's metrics.

## What one run does

1. It generates the command stream from `--mix`, `--seed` and `--commands` (`workload.cpp`).
   Each mix is a named order flow:
   - `balanced`: 50% new, 30% cancel, 20% amend.
   - `aggressive`: crossing-heavy, 70% new.
   - `cancel-heavy`: 60% cancel.
   The JSON records each mix's percentages.
2. It runs `--warmup` repetitions and discards them. Then it runs `--reps` measured repetitions.
   Each repetition runs the whole stream twice, from a fresh state each time:
   - **core**: `lob::submit` on the binary's book, timed around each call, on one thread. There is
     no ring and no log.
   - **end_to_end**: the clock starts just before `Gateway::submit` pushes the command into the
     SPSC ring. It stops when the `Engine` releases the first `ExecutionReport` for that command,
     which happens after the event log commit (`fsync`).
3. It checks that every repetition, core and end-to-end alike, gives the same counts (events,
   trades, rejects and reports) and the same number of log records. If they differ, it exits 1.
4. It writes the JSON result (`--json`) and prints a short summary.

Each section has its own p50, p90, p99, p99.9, max and throughput (commands/s). Percentiles are
exact: the nearest rank over the sorted samples. Each section gives them pooled over all
measured repetitions, and again for each repetition in `per_rep`, so that a report can show the
median and the spread.

Every result records its method in the `method` object:
- the book, `Book A MapBook` or `Book B ArrayBook`;
- the seed, mix, mix percentages, N, warmup, reps and rate;
- the command-stream hash;
- the clock and its measured resolution;
- CPU, cores, OS and kernel;
- compiler, build type and flags;
- the git SHA, and whether the invariant checker is on (it is always `false`, and
  `bench.cpp` will not build with it on);
- the log fsync mode and log directory, thread pinning, and the UTC start time.

## Reproducibility

The same `--seed`, `--mix` and `--commands` give the same command stream (`stream_hash`) and the
same counts, on any machine. Latencies are measurements, and they differ from run to run.
`test_bench` in ctest checks this at a small N. `test_bench` (Book A) and `test_bench_b` (Book B)
also compare the stream hash and the counts of each mix with the same pinned values, so both books
get the same workload and give the same results.

## How to run the full benchmark (T19, on known hardware only)

```bash
# A fresh build directory: the git SHA is read when CMake configures.
cmake -S core -B build-bench -DCMAKE_BUILD_TYPE=Release
cmake --build build-bench --target lob_bench
# One run at a time, on an otherwise idle machine. Put the log on the disk you mean to measure.
build-bench/lob_bench --mix balanced --seed 1 --commands 1000000 --warmup 2 --reps 10 \
  --log-dir /path/on/that/disk --json docs/benchmarks/<date>-balanced-seed1.json
```

- Run each mix you report with the same seed. Keep the JSON. The report cites its
  `stream_hash`, `git_sha` and command line.
- With `--rate 0` (the default), the producer pushes as fast as the ring accepts. The result is
  the saturated throughput. The end-to-end latency then includes the time a command waits in the
  4096-slot ring. To measure latency at a set load, give `--rate` (commands/s) below that
  throughput. The clock then starts at each command's due time, so a producer that falls behind
  counts against the latency.
- Only values above `clock_resolution_ns` mean anything. Apple silicon's `steady_clock` moves in
  41.67 ns steps.
- `fsync` cost depends on the disk and the OS. macOS `fsync(2)` does not flush the drive cache.
  Compare runs only on the same machine and the same log disk.
- The Oracle VM gives operability evidence only. Never publish its numbers as benchmark results.
- Make no claim without the JSON it comes from.

CI's `bench-smoke` job runs a run of a few seconds (N = 20000, seed 1) only to prove that the
harness works and that it writes every method field. Runner hardware is unknown, so CI asserts no
latency or throughput value.
