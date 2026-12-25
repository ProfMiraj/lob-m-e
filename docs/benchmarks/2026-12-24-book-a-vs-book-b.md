# Book A against Book B, 2026-12-24 (T21)

Book B, the array book, needs less time per command than Book A, the sorted-map book, **in the core
path only**. The core time goes from 175.2 to 156.0 ns in `balanced` (-10.9%), from 166.7 to 147.7 ns in
`aggressive` (-11.4%) and from 150.8 to 120.7 ns in `cancel-heavy` (-19.9%). **End to end, through the
queue and the event log, no gain shows in any mix.** There, Book A and Book B take 1,487.1 and
1,503.9 ns in `balanced` (+1.1%), 1,587.7 and 1,597.8 ns in `aggressive` (+0.6%), and 1,319.1 and
1,285.7 ns in `cancel-heavy` (-2.5%). These differences are smaller than the spread between
repetitions. So this report does not show that Book B makes the system faster.

The two paths are the same as in the [Book A baseline report](2026-12-24-book-a-baseline.md):
- **core**: `lob::submit` (risk checks, matching, book update) for one command on one thread. There
  is no ring and no log.
- **end to end**: from `Gateway::submit`, through the ring and the matching thread, to the first
  execution report. The engine releases that report after the event log commit (`fsync`).

**Time per command** is the elapsed time of one repetition divided by its 1,000,000 commands. It is not
the latency of one command.

## Before the owner check

The numbers in this report are from before the owner check in the core (T40), which compares the account of each cancel and
amend with the account of the order: the check came after the runs, and nobody measured what it costs.

## Verdicts

In ns per command. The difference is Book B minus Book A, computed before rounding.

| Mix | Path | Book A | Book B | Difference | Larger IQR | Runs apart | Verdict |
|---|---|---|---|---|---|---|---|
| `balanced` | core | 175.2 | 156.0 | -19.2 (-10.9%) | 9.9 | yes | B faster |
| `aggressive` | core | 166.7 | 147.7 | -19.1 (-11.4%) | 4.0 | yes | B faster |
| `cancel-heavy` | core | 150.8 | 120.7 | -30.1 (-19.9%) | 2.4 | yes | B faster |
| `balanced` | end to end | 1,487.1 | 1,503.9 | +16.8 (+1.1%) | 129.3 | no | no difference shown |
| `aggressive` | end to end | 1,587.7 | 1,597.8 | +10.1 (+0.6%) | 106.2 | no | no difference shown |
| `cancel-heavy` | end to end | 1,319.1 | 1,285.7 | -33.4 (-2.5%) | 111.7 | no | no difference shown |

## Decision rule

The metric, the rule and the run order were fixed before the runs. The core path is the primary
comparison. The end-to-end path uses the same rule and cannot change the core verdict.

A run's value is the median of its 10 repetitions. A book's value is the median of its 4 run values.
The verdict is "B faster" or "B slower" only if all three points are true:

1. The difference is larger than the spread. The spread is the interquartile range (IQR) of a book's
   40 repetitions, and the larger IQR of the two books counts.
2. The runs are apart: all 4 run values of one book are below all 4 of the other. Chance alone does
   this in 2 of 70 orders.
3. The difference is at least 5% of Book A's value. The two programs also differ in code layout, and
   this comparison cannot separate that from the book. The 5% is a judgement, not a measurement.

If one point fails, the words are "no difference shown". That does not mean that the books are equal.

## Method

- **Runs**: 24 in one session, 8 for each mix, one at a time. In each mix the order is
  A B B A B A A B. A steady drift of the machine then adds the same total to the four runs of each book.
  But a book's value is a median, and the median position is 5 for Book A and 4 for Book B. So a steady
  slowdown would add the drift of one more run to Book A. The core verdicts do not depend on this: in each
  pair of neighbouring runs (1 and 2, 3 and 4, 5 and 6, 7 and 8), Book B is faster by about 9 to 21%.
- **Each run**: seed 1, 2 warmup repetitions, which are discarded, and 10 measured repetitions of
  1,000,000 commands at rate 0 (as fast as the ring accepts). Each run happened once. No run was
  repeated and no repetition was dropped.
- **Tests before the session**: two sessions with 20,000 commands tested the run script. Their times
  were not read and are not used.
- **Programs**: `lob_bench` holds Book A and `lob_bench_b` holds Book B. Both come from one build of
  commit `ac105756e9b6f5f32580cd30756de9a21885d7f5`. The compiler fixes the book.
- **Engine**: the end-to-end path ran the engine of that commit, from before crash recovery (T12)
  changed the engine's state. This report did not measure the engine after that change.
- **Same work**: for each mix, the stream hash and all counts are the same in all 8 runs.
- **Hardware and OS**: Apple M2, 8 cores, Darwin 24.5.0 arm64.
- **Compiler**: AppleClang 17.0.0.17000013, `Release`, flags `-O3 -DNDEBUG`, invariant checker off.
- **Quartiles**: linear interpolation between the sorted values.
- **Sources**: the 24 JSON files `2026-12-24-ab-*.json` in this folder, unchanged. The machine state
  comes from the run log, which is not committed.

| Mix | Events | Trades | Rejects | `stream_hash` |
|---|---|---|---|---|
| `balanced` | 1,254,615 | 222,709 | 247,146 | `0xa1452ba66af7d56a` |
| `aggressive` | 1,628,580 | 533,105 | 276,764 | `0x259b9842dbf8519f` |
| `cancel-heavy` | 1,032,084 | 21,926 | 27,069 | `0xb89d13f2328a3824` |

The baseline report describes the mixes. Its numbers are not used here, because Book A was measured
again next to Book B.

## Run values

In ns per command. Book A has runs 1, 4, 6 and 7 of each mix. Book B has runs 2, 3, 5 and 8.

Core:

| Mix | Book | The four run values, in run order | The 40 repetitions | IQR |
|---|---|---|---|---|
| `balanced` | A | 175.3, 182.7, 175.1, 170.9 | 169.4 to 262.3 | 9.9 |
| `balanced` | B | 156.1, 155.9, 157.8, 155.9 | 153.7 to 172.8 | 1.7 |
| `aggressive` | A | 169.3, 166.7, 166.5, 166.8 | 164.2 to 224.0 | 3.4 |
| `aggressive` | B | 150.0, 147.2, 147.7, 147.6 | 143.6 to 168.9 | 4.0 |
| `cancel-heavy` | A | 150.7, 151.1, 150.9, 149.2 | 147.0 to 190.6 | 2.4 |
| `cancel-heavy` | B | 121.2, 121.6, 119.8, 120.2 | 117.1 to 135.1 | 2.4 |

End to end:

| Mix | Book | The four run values, in run order | The 40 repetitions | IQR |
|---|---|---|---|---|
| `balanced` | A | 1,528.6, 1,462.7, 1,511.5, 1,426.3 | 1,337.7 to 1,684.6 | 125.3 |
| `balanced` | B | 1,512.9, 1,512.4, 1,495.4, 1,437.7 | 1,310.5 to 1,750.4 | 129.3 |
| `aggressive` | A | 1,592.5, 1,608.1, 1,582.9, 1,569.1 | 1,445.3 to 1,785.8 | 106.2 |
| `aggressive` | B | 1,591.2, 1,604.4, 1,604.9, 1,556.0 | 1,435.9 to 1,786.2 | 99.8 |
| `cancel-heavy` | A | 1,335.6, 1,306.5, 1,331.8, 1,280.5 | 1,213.7 to 1,472.4 | 106.1 |
| `cancel-heavy` | B | 1,287.1, 1,309.2, 1,284.4, 1,269.6 | 1,126.9 to 1,520.8 | 111.7 |

## Percentiles, not judged

These are latencies of single commands. The clock moves in 41.67 ns steps, so 84 ns is two steps and
125 ns is three. A difference of one step means nothing, so the rule does not use percentiles.

Each cell gives the lowest and the highest of the book's four runs, or one value if all four are the
same. The value of a run covers its 10,000,000 samples.

Core:

| Mix | Book | p50 (ns) | p90 (ns) | p99 (ns) | p99.9 (ns) | max (µs) |
|---|---|---|---|---|---|---|
| `balanced` | A | 125 | 291 to 292 | 584 to 625 | 1,083 to 1,250 | 1,729.4 to 8,004.4 |
| `balanced` | B | 125 | 250 | 542 to 583 | 1,083 to 1,125 | 1,339.5 to 2,481.2 |
| `aggressive` | A | 125 | 333 | 625 to 666 | 875 to 1,042 | 119.5 to 998.7 |
| `aggressive` | B | 84 | 291 to 292 | 542 to 583 | 791 to 833 | 51.5 to 785.8 |
| `cancel-heavy` | A | 125 | 167 to 208 | 292 to 333 | 458 to 541 | 91.9 to 381.5 |
| `cancel-heavy` | B | 84 | 166 | 250 | 375 to 416 | 28.3 to 439.9 |

End to end, in ms. At rate 0 these values describe a full queue, not a latency at a set load:

| Mix | Book | p50 | p90 | p99 | p99.9 | max |
|---|---|---|---|---|---|---|
| `balanced` | A | 5.68 to 5.89 | 7.71 to 8.17 | 10.73 to 14.86 | 69.06 to 72.61 | 73.29 to 108.75 |
| `balanced` | B | 5.51 to 5.69 | 7.61 to 7.95 | 10.30 to 13.75 | 65.57 to 128.33 | 70.18 to 263.04 |
| `aggressive` | A | 5.76 to 5.89 | 8.47 to 9.12 | 11.64 to 13.68 | 69.17 to 72.53 | 71.52 to 165.75 |
| `aggressive` | B | 5.69 to 5.82 | 8.53 to 9.18 | 12.18 to 12.95 | 68.34 to 70.50 | 70.81 to 126.81 |
| `cancel-heavy` | A | 4.89 to 5.00 | 7.03 to 7.40 | 8.61 to 9.43 | 65.20 to 68.30 | 68.26 to 148.83 |
| `cancel-heavy` | B | 4.78 to 4.84 | 7.00 to 7.16 | 8.55 to 9.43 | 65.27 to 93.31 | 79.85 to 162.88 |

## What did not help

### The first version of Book B

The first version (commit `d4a848d`) searched for the next best price one tick at a time. When the last
order of a side left, that search went to the end of the price band. The band of this benchmark has
1,000,000 ticks. The results were correct, but the search was long. The measured version counts the
resting orders of each side, and it does not search an empty side.

| Mix | Times a side empties | Levels searched, first version | Levels searched, measured version |
|---|---|---|---|
| `balanced` | 8 | 5,183,087 | 203,130 |
| `aggressive` | 12,853 | 6,346,993,336 | 1,489,188 |
| `cancel-heavy` | 300,757 | 150,381,088,411 | 670,863 |

These are exact counts for one pass of 1,000,000 commands with seed 1. They are not timings, and they are
not in the JSON files. They come from a small counting program that is not in the repository. To repeat
them, add a counter to the loop in `ArrayBook::settle()`.

- **No timing of the first version was made at full length.** It ran only in tests with at most 20,000
  commands per repetition. So this report cannot say how slow it was.
- **Book B was changed after a first count was known, and before any run of this comparison.** The
  metric, the rule and the run order did not change.

### Book B end to end

The core gain is 19 to 30 ns per command. End to end, a command takes 1,286 to 1,598 ns, and the larger
IQR of the two books is 106 to 129 ns. A difference counts only if it is larger than that IQR. So this
test cannot see a gain of 19 to 30 ns. "No difference shown" does not mean "no gain", and it is not
evidence of a hidden gain.

The cause of the spread is not known. The harness does not split the time between the ring, the engine,
`fsync` and the scheduler.

## Machine state

The harness method asks for an otherwise idle machine. This Mac was not idle. The run log has one check a
few seconds before each run and one after the last run, from 23:13:45 to 23:25:17 UTC.

- **Power**: AC, with the battery at 100%, in all 25 checks. Low Power Mode was off and no Time Machine
  backup ran. macOS had no thermal or performance warning on record before the first run or after the
  last run.
- **Load**: the 1-minute load average was 3.16 to 4.53.
- **CPU idle** before each run, in %:

| Mix | 1 (A) | 2 (B) | 3 (B) | 4 (A) | 5 (B) | 6 (A) | 7 (A) | 8 (B) |
|---|---|---|---|---|---|---|---|---|
| `balanced` | 17.96 | 74.31 | 75.56 | 74.30 | 75.60 | 75.96 | 77.45 | 79.34 |
| `aggressive` | 78.24 | 71.46 | 68.26 | 78.11 | 73.80 | 77.43 | 79.70 | 78.0 |
| `cancel-heavy` | 77.47 | 79.29 | 80.7 | 74.73 | 79.7 | 80.7 | 76.0 | 77.48 |

**The CPU idle before the first run was only 17.96%.** Before the other 23 runs it was 68.26 to 80.7%. The
log does not show which process was busy. The first run is a Book A run, so a busy machine there could
make Book A look slower. Its core value is 175.3 ns, and the other three Book A runs of `balanced` have
182.7, 175.1 and 170.9 ns. So the first run is not the slowest, and each of the other three is also slower
than all four Book B runs. End to end, the first run is the slowest of the four Book A runs, with
1,528.6 ns.

## Limits

- **Few price levels**: every price is within 20 ticks of the middle, so the book has at most 40 price
  levels. Then the search of Book B for the next best price is short. The result says nothing about a
  sparse or a deep book.
- **Memory**: Book B has one level for each tick of the band on each side. A level takes 32 bytes, so an
  empty Book B takes 64 MB with this band. It is built before the clock starts, so no time in this
  report includes that cost.
- **Reads of the book**: `depth()` and `orders()` of Book B can still walk to the end of the band. The
  timed paths do not call them.
- **What differs**: both books use the same `std::list` queue in each level and the same
  `std::unordered_map` to find an order. Only the way to find a price level differs. So this is not a test
  of a book without those containers.
- **Code layout**: the two programs place their code at different addresses, and that alone can change
  the speed. The 5% limit covers this only as a judgement.
- **Clock reads**: the core time includes two clock reads per command and the counting in the harness.
  They are the same for both books. So the difference in ns is a better figure to quote than the
  percentage.
- **Three mixes**: each one is a separate comparison, so there are three chances for a false difference.
- **One machine, one seed**: all runs come from one Mac, one session and one synthetic order stream per
  mix. The threads were not pinned.
- **`fsync`**: macOS `fsync(2)` does not flush the drive cache. The end-to-end times do not include the
  cost of a write that survives a power loss.
- **Scope**: these numbers say nothing about other hosts, and they are not evidence of fitness for
  production trading.

## Commands

These commands build both programs and do the 24 runs in the same order. The run script of the session
also recorded the machine state before each run. Only `$LOG_DIR` and `$OUT` are placeholders. Each JSON
records the real log folder in `log_dir`. `caffeinate -im` stops the Mac from going to sleep.

```bash
git checkout ac105756e9b6f5f32580cd30756de9a21885d7f5
cmake -S core -B build-bench -DCMAKE_BUILD_TYPE=Release
cmake --build build-bench --target lob_bench lob_bench_b

LOG_DIR=/path/on/the/disk/to/measure
OUT=/path/for/new/results
run() {  # program, mix, position in the mix and book
  caffeinate -im "build-bench/$1" --mix "$2" --seed 1 --commands 1000000 --warmup 2 --reps 10 --rate 0 \
    --log-dir "$LOG_DIR" --json "$OUT/2026-12-24-ab-$2-$3.json"
}
for mix in balanced aggressive cancel-heavy; do
  run lob_bench "$mix" 1a
  run lob_bench_b "$mix" 2b
  run lob_bench_b "$mix" 3b
  run lob_bench "$mix" 4a
  run lob_bench_b "$mix" 5b
  run lob_bench "$mix" 6a
  run lob_bench "$mix" 7a
  run lob_bench_b "$mix" 8b
done
```

The same seed, mix and commands give the same `stream_hash` and counts. The times differ from run to run.
To get the verdicts, take `elapsed_ns` of each `per_rep` entry, divide it by 1,000,000, and use the
decision rule.
