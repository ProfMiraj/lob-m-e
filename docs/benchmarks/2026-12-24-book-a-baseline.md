# Book A baseline, 2026-12-24 (T19)

Book A is the sorted-map order book (`MapBook`). This report gives its first published numbers,
how they were measured, and what they do not show. The harness is `lob_bench` (`core/bench/README.md`).

The numbers in this report are from before the owner check in the core (T40), which compares the account of each cancel and
amend with the account of the order: the check came after the runs, and nobody measured what it costs.

It measures two paths, and this report never blends them:
- **core**: `lob::submit` (risk checks, matching, book update) for one command on one thread. There
  is no ring and no log.
- **end to end**: from `Gateway::submit`, through the ring and the matching thread, to the first
  execution report. The engine releases that report after the event log commit (`fsync`).

## Headline

Each cell is the median of 10 repetitions, then the lowest and the highest repetition.

| Mix | Core p50 (ns) | Core p99 (ns) | Core commands/s | End-to-end p50 at 100,000/s (µs) | End-to-end p50 at 250,000/s (µs) | End-to-end commands/s, unpaced |
|---|---|---|---|---|---|---|
| `balanced` | 125 (125 to 125) | 542 (542 to 625) | 6.02 M (5.79 to 6.13) | 38.9 (34.2 to 44.2) | 40.9 (38.0 to 43.1) | 682 k (629 to 702) |
| `aggressive` | 125 (125 to 125) | 584 (584 to 625) | 6.15 M (5.83 to 6.19) | 38.2 (33.8 to 39.9) | 42.3 (39.1 to 48.0) | 634 k (598 to 651) |
| `cancel-heavy` | 125 (125 to 125) | 270.5 (250 to 292) | 6.86 M (6.70 to 6.99) | 36.6 (33.7 to 42.5) | 40.1 (39.0 to 40.9) | 758 k (693 to 830) |

- The core percentiles up to p99.9 are steady. In each baseline run, the highest repetition is at most
  1.22 times the lowest.
- **There is no headline end-to-end p99, because the data does not support one.** In a run at a set
  rate, the highest repetition's p99 is 26 to 410 times the lowest. In five of the six runs it is
  more than 100 times.
- The Mac was in normal use, not idle. See "Machine state".

## Core results

The core baseline of each mix is the core result of its rate 0 run. This rule was fixed before
run 1. The core path does not use the rate, so the two paced runs repeat the same core
measurement. They are a repeat check, not a second baseline.

| Mix | Run at rate | p50 (ns) | p90 (ns) | p99 (ns) | p99.9 (ns) | max (µs) | Commands/s |
|---|---|---|---|---|---|---|---|
| `balanced` | 0 | 125 (125 to 125) | 250 (250 to 291) | 542 (542 to 625) | 1,021 (958 to 1,166) | 978.1 (775.8 to 2,076.1) | 6.02 M (5.79 to 6.13) |
| `aggressive` | 0 | 125 (125 to 125) | 292 (292 to 333) | 584 (584 to 625) | 833 (833 to 917) | 22.0 (12.9 to 271.8) | 6.15 M (5.83 to 6.19) |
| `cancel-heavy` | 0 | 125 (125 to 125) | 167 (167 to 167) | 270.5 (250 to 292) | 417 (416 to 459) | 35.8 (13.6 to 68.6) | 6.86 M (6.70 to 6.99) |
| `balanced` | 100,000 | 125 (125 to 125) | 250 (250 to 333) | 583 (542 to 667) | 1,063 (1,000 to 1,666) | 1,057.8 (965.0 to 2,498.2) | 5.99 M (4.95 to 6.08) |
| `aggressive` | 100,000 | 125 (125 to 125) | 292 (292 to 333) | 625 (584 to 625) | 875 (834 to 917) | 44.2 (27.0 to 249.7) | 6.06 M (5.86 to 6.14) |
| `cancel-heavy` | 100,000 | 125 (125 to 125) | 167 (167 to 209) | 291 (250 to 375) | 417 (375 to 708) | 36.7 (13.8 to 6,096.1) | 6.81 M (5.37 to 6.91) |
| `balanced` | 250,000 | 125 (125 to 125) | 250 (250 to 333) | 583 (583 to 791) | 1,062.5 (1,041 to 1,792) | 1,135.9 (963.7 to 8,911.4) | 5.95 M (4.50 to 6.01) |
| `aggressive` | 250,000 | 125 (125 to 125) | 292 (292 to 334) | 625 (584 to 709) | 854.5 (833 to 1,625) | 38.9 (8.0 to 36,829.5) | 6.06 M (3.75 to 6.18) |
| `cancel-heavy` | 250,000 | 125 (125 to 125) | 167 (167 to 208) | 291 (250 to 333) | 417 (416 to 583) | 42.4 (15.4 to 10,081.0) | 6.86 M (6.16 to 6.94) |

- The p50 is 125 ns in all 90 repetitions. The medians of p90, p99 and p99.9 in the repeat checks are
  within about one clock step (41.67 ns) of the baseline.
- The repeat checks have some slower repetitions. The slowest is 3.75 M commands/s, in the
  `aggressive` run at 250,000/s.
- The max is not steady. In `balanced`, every repetition has a core max of more than 775 µs. The
  cause was not investigated.

## End-to-end results

At a set rate, in µs. The last column is the highest p99 divided by the lowest p99:

| Mix | Rate (commands/s) | p50 | p90 | p99 | p99.9 | max | p99 high/low |
|---|---|---|---|---|---|---|---|
| `balanced` | 100,000 | 38.9 (34.2 to 44.2) | 53.9 (47.6 to 60.9) | 423.1 (83.5 to 2,180.8) | 9,323.1 (1,712.6 to 38,581.6) | 13,721.2 (7,360.5 to 46,379.5) | 26 |
| `aggressive` | 100,000 | 38.2 (33.8 to 39.9) | 54.2 (47.0 to 59.7) | 1,385.1 (65.0 to 26,630.7) | 21,280.0 (530.9 to 60,299.5) | 27,142.5 (2,800.0 to 65,519.0) | 410 |
| `cancel-heavy` | 100,000 | 36.6 (33.7 to 42.5) | 50.5 (46.2 to 55.9) | 569.2 (60.5 to 12,328.2) | 16,809.3 (304.3 to 42,823.5) | 23,858.8 (1,772.2 to 50,182.3) | 204 |
| `balanced` | 250,000 | 40.9 (38.0 to 43.1) | 58.3 (56.1 to 109.4) | 367.7 (90.3 to 22,762.2) | 5,372.5 (4,122.7 to 39,960.8) | 7,668.1 (6,757.4 to 42,479.8) | 252 |
| `aggressive` | 250,000 | 42.3 (39.1 to 48.0) | 70.5 (59.0 to 485.9) | 16,798.9 (133.0 to 46,550.8) | 32,064.3 (1,695.3 to 57,674.6) | 34,062.9 (3,808.3 to 59,928.8) | 350 |
| `cancel-heavy` | 250,000 | 40.1 (39.0 to 40.9) | 57.7 (55.4 to 66.2) | 4,886.7 (108.0 to 14,830.7) | 23,211.1 (571.2 to 38,027.0) | 25,619.5 (2,679.8 to 40,789.9) | 137 |

- Supported: across all 60 repetitions, the p50 goes from 33.7 to 48.0 µs.
- Supported: every repetition has at least one command with a latency of 1.77 ms or more.
- Not supported: one tail latency for a mix and rate. The p99 of a repetition goes from 60.5 µs to
  46.6 ms.
- Not known: the cause of the stalls. The harness does not split the time between the ring, the
  engine, `fsync` and the scheduler. At a set rate, one stall delays every command that falls due
  during it, so a few stalls can set the p99 of a repetition.

At rate 0 the producer pushes as fast as the ring accepts. These percentiles describe a saturated
queue, not a latency at a set load. In ms:

| Mix | p50 | p90 | p99 | p99.9 | max | Commands/s |
|---|---|---|---|---|---|---|
| `balanced` | 6.05 (5.27 to 6.49) | 7.69 (7.14 to 9.11) | 11.75 (9.67 to 43.95) | 43.73 (21.44 to 99.13) | 43.88 (22.17 to 99.50) | 682 k (629 to 702) |
| `aggressive` | 6.14 (5.79 to 6.32) | 8.75 (8.12 to 9.10) | 13.90 (10.54 to 39.59) | 43.38 (24.18 to 88.92) | 43.43 (24.38 to 88.96) | 634 k (598 to 651) |
| `cancel-heavy` | 5.35 (4.72 to 5.73) | 6.91 (6.15 to 7.56) | 8.21 (7.06 to 38.79) | 39.69 (10.23 to 163.49) | 39.74 (10.41 to 165.56) | 758 k (693 to 830) |

The end-to-end clock includes the wait in the 4096-slot ring. To drain a full ring at the `balanced`
median of 682 k commands/s takes 6.0 ms, which is close to the p50.

## Method

- **Runs**: nine, one for each mix at rate 0, 100,000 and 250,000 commands/s. Each run has 2 warmup
  repetitions, which are discarded, and 10 measured repetitions of 1,000,000 commands. Each run
  happened once. No run was repeated and no repetition was dropped.
- **Trials**: six shorter runs came before these nine, a few minutes earlier, to test the setup. The two
  set rates were chosen below the unpaced throughput of the first trial. The trial results are not
  published and not used here. The rules in this report were fixed after the trials and before run 1.
- **Repetitions**: each one runs the core path first, then the end-to-end path, on the same commands.
- **Per repetition**: every table in this report comes from the 10 `per_rep` entries. The median of
  10 values is the mean of the 5th and the 6th in sorted order. So 270.5 ns is a midpoint between two
  measured values.
- **Pooled**: the top-level percentiles in each JSON section cover all 10,000,000 samples of a run.
  The tables do not use them, because a pooled tail hides the spread. For example, the pooled
  end-to-end p99 of `aggressive` at 100,000/s is 3,287.3 µs, but its repetitions go from 65.0 to
  26,630.7 µs.
- **Percentiles**: exact, nearest rank over the sorted samples.
- **Hardware and OS**: Apple M2, 8 cores, Darwin 24.5.0 arm64.
- **Compiler**: AppleClang 17.0.0.17000013, `Release`, flags `-O3 -DNDEBUG`, invariant checker off.
- **Code**: commit `7638857c2a4f13fd459e3c89ba96a70f8a429097`.
- **Log**: one `fsync(2)` for each engine batch.
- **Sources**: the nine JSON files in this folder, unchanged, hold every latency, throughput, count
  and method value. The machine state comes from the run log, which is not committed.

The workload is generated from seed 1: one symbol, 8 accounts, limit prices up to 20 ticks from the
middle, and quantities from 1 to 10. Cancels and amends pick among the newest 256 limit orders that
the stream has not cancelled. The counts were the same in every repetition.

| Mix | New / cancel / amend (%) | Crossing, market (% of new) | Events | Trades | Rejects | `stream_hash` |
|---|---|---|---|---|---|---|
| `balanced` | 50 / 30 / 20 | 30, 5 | 1,254,615 | 222,709 | 247,146 | `0xa1452ba66af7d56a` |
| `aggressive` | 70 / 20 / 10 | 70, 20 | 1,628,580 | 533,105 | 276,764 | `0x259b9842dbf8519f` |
| `cancel-heavy` | 35 / 60 / 5 | 10, 2 | 1,032,084 | 21,926 | 27,069 | `0xb89d13f2328a3824` |

**Pacing check.** The producer must not finish early. So `elapsed_ns` of each paced repetition must
be at least (commands - 1) / rate: 9,999,990,000 ns at 100,000/s and 3,999,996,000 ns at 250,000/s.
All 60 paced repetitions pass. The smallest margin is 21,542 ns and the largest is 3,681,875 ns.

This check does not show that each command left on time, or how late the producer was. The paced
branch in `bench.cpp` starts each clock at the command's due time, so a late producer counts against
the latency. That comes from reading the code. A harness that started the clock at the push would hide
the delay and still pass this check. `test_bench` runs only at rate 0, and no CI check covers the
paced path.

## Machine state

**Deviation:** the harness method asks for an otherwise idle machine. This Mac was in normal use, by
the owner's decision. A web browser, a code editor and several AI agent sessions were open.

The run log has one check a few seconds before each run and one after the last run:

| Before run | Mix, rate | Check (UTC) | Power | CPU idle | Load (1, 5, 15 min) |
|---|---|---|---|---|---|
| 1 | `balanced`, 0 | 22:19:07 | battery | 88.36% | 2.23, 3.45, 3.54 |
| 2 | `aggressive`, 0 | 22:19:36 | battery | 90.28% | 2.31, 3.36, 3.50 |
| 3 | `cancel-heavy`, 0 | 22:20:08 | battery | 91.74% | 2.27, 3.26, 3.46 |
| 4 | `balanced`, 100,000 | 22:20:33 | battery | 91.34% | 2.32, 3.19, 3.43 |
| 5 | `aggressive`, 100,000 | 22:22:44 | AC | 77.99% | 4.11, 3.49, 3.51 |
| 6 | `cancel-heavy`, 100,000 | 22:24:57 | AC | 78.95% | 4.36, 3.61, 3.54 |
| 7 | `balanced`, 250,000 | 22:27:07 | AC | 79.18% | 3.43, 3.60, 3.55 |
| 8 | `aggressive`, 250,000 | 22:28:06 | AC | 66.45% | 3.40, 3.58, 3.54 |
| 9 | `cancel-heavy`, 250,000 | 22:29:08 | AC | 79.19% | 3.50, 3.56, 3.54 |
| after 9 | | 22:30:05 | AC | 79.49% | 4.34, 3.80, 3.62 |

- **Power**: runs 1 to 3 started on battery, and the next check also showed battery. Run 4 started on
  battery and the check after it showed AC, so the source changed during run 4 at an unknown time.
  Runs 5 to 9 ran on AC, as far as the checks before and after each run show.
- **Other settings**: in every check, the battery was at 100%, Low Power Mode was off and no Time
  Machine backup ran. macOS had no thermal or performance warning on record before run 1 or after
  run 9.
- **Background work**, from the operator's notes and not from the run log: another local session made
  short read-only checks at 22:19Z and from 22:21Z, which overlap runs 1 and 4. From about 22:23Z,
  helper agents read and wrote code, and git worktrees were created and merged. They ran no build,
  install or test. This overlaps run 4 or 5 through run 9.
- The log does not record which processes were busy.
- The mixes and rates ran under different conditions. The runs at 250,000/s all had AC power and
  a lower CPU idle than the runs at rate 0. So do not read a difference between rates as an effect of
  the rate alone.

## Limits

- **Clock**: the recorded resolution is 41 ns, and the clock moves in 41.67 ns steps. A core p50 of
  125 ns is three steps. A difference of one step between two core numbers means nothing.
- **Core span**: design-doc/01 section 8 starts the core span at the ring dequeue. The harness starts it
  at `lob::submit`, so the dequeue is not in the core number.
- **Clock cost**: each core latency includes one clock read. The core commands/s also includes the
  harness's clock reads and counting.
- **`fsync`**: macOS `fsync(2)` does not flush the drive cache. The end-to-end numbers do not include
  the cost of a write that survives a power loss.
- **Engine poll**: an idle engine sleeps 50 µs between polls of the ring. The latency at a set rate can
  include that wait, and the harness does not measure it separately.
- **Threads**: they were not pinned. The M2 has 4 performance and 4 efficiency cores, and this report
  cannot say which ones ran the threads.
- **Spread**: the 10 repetitions of a run are in one process, a short time apart. They do not show the
  variation between days, machines or seeds.
- **Workload**: it is synthetic, with one symbol and one seed. The JSON does not record the book depth.
- **Later comparisons**: a comparison with another book must measure Book A again, next to that book
  and under the same conditions. It must not reuse these numbers.
- **Scope**: all numbers come from this one Mac and from Book A. They say nothing about other hosts,
  and they are not evidence of fitness for production trading.

## Commands

Check out the commit above and build `lob_bench` in `build-bench` as `core/bench/README.md` shows.
These are the commands of runs 1 to 9, in order. Only the three folders are placeholders: the build
folder, `$LOG_DIR` and `$OUT`. Each JSON records the real log folder in `log_dir`. `caffeinate -im`
stops the Mac from going to sleep.

```bash
LOG_DIR=/path/on/the/disk/to/measure
OUT=/path/for/new/results
caffeinate -im build-bench/lob_bench --seed 1 --commands 1000000 --warmup 2 --reps 10 --log-dir "$LOG_DIR" --json "$OUT/2026-12-24-balanced-seed1.json" --mix balanced
caffeinate -im build-bench/lob_bench --seed 1 --commands 1000000 --warmup 2 --reps 10 --log-dir "$LOG_DIR" --json "$OUT/2026-12-24-aggressive-seed1.json" --mix aggressive
caffeinate -im build-bench/lob_bench --seed 1 --commands 1000000 --warmup 2 --reps 10 --log-dir "$LOG_DIR" --json "$OUT/2026-12-24-cancel-heavy-seed1.json" --mix cancel-heavy
caffeinate -im build-bench/lob_bench --seed 1 --commands 1000000 --warmup 2 --reps 10 --log-dir "$LOG_DIR" --json "$OUT/2026-12-24-balanced-seed1-rate100k.json" --mix balanced --rate 100000
caffeinate -im build-bench/lob_bench --seed 1 --commands 1000000 --warmup 2 --reps 10 --log-dir "$LOG_DIR" --json "$OUT/2026-12-24-aggressive-seed1-rate100k.json" --mix aggressive --rate 100000
caffeinate -im build-bench/lob_bench --seed 1 --commands 1000000 --warmup 2 --reps 10 --log-dir "$LOG_DIR" --json "$OUT/2026-12-24-cancel-heavy-seed1-rate100k.json" --mix cancel-heavy --rate 100000
caffeinate -im build-bench/lob_bench --seed 1 --commands 1000000 --warmup 2 --reps 10 --log-dir "$LOG_DIR" --json "$OUT/2026-12-24-balanced-seed1-rate250k.json" --mix balanced --rate 250000
caffeinate -im build-bench/lob_bench --seed 1 --commands 1000000 --warmup 2 --reps 10 --log-dir "$LOG_DIR" --json "$OUT/2026-12-24-aggressive-seed1-rate250k.json" --mix aggressive --rate 250000
caffeinate -im build-bench/lob_bench --seed 1 --commands 1000000 --warmup 2 --reps 10 --log-dir "$LOG_DIR" --json "$OUT/2026-12-24-cancel-heavy-seed1-rate250k.json" --mix cancel-heavy --rate 250000
```

The same seed, mix and commands give the same `stream_hash` and counts. The latencies differ from run
to run.
