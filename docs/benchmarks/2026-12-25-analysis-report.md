# Analysis of measured runs

Scope: the recorded runs below only. No claim about trading results or about any later run.

`research/analysis_report.py` writes this file from the result files in this folder. Do not edit it by hand. Each value is a copy, and the name of its field comes after it. This file computes nothing and compares no runs. The order is: one replay, the runs of the Book A baseline, then the runs of Book A and Book B.

For the conclusions, read the two published reports: the [Book A baseline](2026-12-24-book-a-baseline.md), and [Book A against Book B](2026-12-24-book-a-vs-book-b.md) with the rule for its verdicts.

## `2026-12-25-replay-seed1.json`

Limits: the log comes from a seeded run of the test program `test_replay`, not from `lob_core`. The live hash is the hash of the state at the end of that run. [How this file was made](README.md).

The replay matches the live hash: replay c816cfa9ece302e4 (`replay_hash`), live c816cfa9ece302e4 (`live_hash`).

The log holds 1245 (`records`) records, from sequence 1 (`first_sequence`) to 1000 (`last_sequence`), with 122 (`trades`) trades. The replay re-ran every record.

The replay took 547 (`duration_us`) microseconds. That is a single timing, not a benchmark. Build: git c8b3a52ad59988dd9af785c21470b99442091424 (`git_sha`).

## `2026-12-24-aggressive-seed1-rate100k.json`

Limits: the Mac was in normal use, not idle. The percentiles pool all repetitions of this run. The [baseline report](2026-12-24-book-a-baseline.md) uses the median of the repetitions, so its numbers can differ. It also says why it gives no headline end-to-end p99, and why a run at rate zero shows a full queue and not a latency at a set load.

Workload: mix aggressive (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0x259b9842dbf8519f (`method.stream_hash`). In percent: new 70 (`method.new_pct`), cancel 20 (`method.cancel_pct`), amend 10 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 100000 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git 7638857c2a4f13fd459e3c89ba96a70f8a429097 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1628580 (`counts.events`) events, 533105 (`counts.trades`) trades and 276764 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 292 (`core.p90_ns`), p99 625 (`core.p99_ns`), p99.9 875 (`core.p99_9_ns`), max 249667 (`core.max_ns`). Throughput: 6016135 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 584 (`core.per_rep.4.p99_ns`) ns and the highest is 625 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 37834 (`end_to_end.p50_ns`), p90 53792 (`end_to_end.p90_ns`), p99 3287250 (`end_to_end.p99_ns`), p99.9 47883042 (`end_to_end.p99_9_ns`), max 65519000 (`end_to_end.max_ns`). Throughput: 99996 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 64958 (`end_to_end.per_rep.3.p99_ns`) ns and the highest is 26630708 (`end_to_end.per_rep.6.p99_ns`) ns.

## `2026-12-24-aggressive-seed1-rate250k.json`

Limits: the Mac was in normal use, not idle. The percentiles pool all repetitions of this run. The [baseline report](2026-12-24-book-a-baseline.md) uses the median of the repetitions, so its numbers can differ. It also says why it gives no headline end-to-end p99, and why a run at rate zero shows a full queue and not a latency at a set load.

Workload: mix aggressive (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0x259b9842dbf8519f (`method.stream_hash`). In percent: new 70 (`method.new_pct`), cancel 20 (`method.cancel_pct`), amend 10 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 250000 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git 7638857c2a4f13fd459e3c89ba96a70f8a429097 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1628580 (`counts.events`) events, 533105 (`counts.trades`) trades and 276764 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 333 (`core.p90_ns`), p99 625 (`core.p99_ns`), p99.9 1000 (`core.p99_9_ns`), max 36829458 (`core.max_ns`). Throughput: 5625927 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 584 (`core.per_rep.0.p99_ns`) ns and the highest is 709 (`core.per_rep.7.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 42375 (`end_to_end.p50_ns`), p90 71125 (`end_to_end.p90_ns`), p99 21154042 (`end_to_end.p99_ns`), p99.9 50090542 (`end_to_end.p99_9_ns`), max 59928750 (`end_to_end.max_ns`). Throughput: 249997 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 133042 (`end_to_end.per_rep.5.p99_ns`) ns and the highest is 46550792 (`end_to_end.per_rep.2.p99_ns`) ns.

## `2026-12-24-aggressive-seed1.json`

Limits: the Mac was in normal use, not idle. The percentiles pool all repetitions of this run. The [baseline report](2026-12-24-book-a-baseline.md) uses the median of the repetitions, so its numbers can differ. It also says why it gives no headline end-to-end p99, and why a run at rate zero shows a full queue and not a latency at a set load.

Workload: mix aggressive (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0x259b9842dbf8519f (`method.stream_hash`). In percent: new 70 (`method.new_pct`), cancel 20 (`method.cancel_pct`), amend 10 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git 7638857c2a4f13fd459e3c89ba96a70f8a429097 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1628580 (`counts.events`) events, 533105 (`counts.trades`) trades and 276764 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 292 (`core.p90_ns`), p99 625 (`core.p99_ns`), p99.9 834 (`core.p99_9_ns`), max 271750 (`core.max_ns`). Throughput: 6113364 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 584 (`core.per_rep.0.p99_ns`) ns and the highest is 625 (`core.per_rep.1.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 6020167 (`end_to_end.p50_ns`), p90 8816917 (`end_to_end.p90_ns`), p99 13855875 (`end_to_end.p99_ns`), p99.9 71942000 (`end_to_end.p99_9_ns`), max 88964792 (`end_to_end.max_ns`). Throughput: 631298 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 10539333 (`end_to_end.per_rep.5.p99_ns`) ns and the highest is 39594125 (`end_to_end.per_rep.3.p99_ns`) ns.

## `2026-12-24-balanced-seed1-rate100k.json`

Limits: the Mac was in normal use, not idle. The percentiles pool all repetitions of this run. The [baseline report](2026-12-24-book-a-baseline.md) uses the median of the repetitions, so its numbers can differ. It also says why it gives no headline end-to-end p99, and why a run at rate zero shows a full queue and not a latency at a set load.

Workload: mix balanced (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xa1452ba66af7d56a (`method.stream_hash`). In percent: new 50 (`method.new_pct`), cancel 30 (`method.cancel_pct`), amend 20 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 100000 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git 7638857c2a4f13fd459e3c89ba96a70f8a429097 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1254615 (`counts.events`) events, 222709 (`counts.trades`) trades and 247146 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 291 (`core.p90_ns`), p99 583 (`core.p99_ns`), p99.9 1125 (`core.p99_9_ns`), max 2498209 (`core.max_ns`). Throughput: 5836416 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 542 (`core.per_rep.0.p99_ns`) ns and the highest is 667 (`core.per_rep.1.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 38500 (`end_to_end.p50_ns`), p90 54542 (`end_to_end.p90_ns`), p99 400042 (`end_to_end.p99_ns`), p99.9 14085084 (`end_to_end.p99_9_ns`), max 46379542 (`end_to_end.max_ns`). Throughput: 99999 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 83458 (`end_to_end.per_rep.6.p99_ns`) ns and the highest is 2180833 (`end_to_end.per_rep.3.p99_ns`) ns.

## `2026-12-24-balanced-seed1-rate250k.json`

Limits: the Mac was in normal use, not idle. The percentiles pool all repetitions of this run. The [baseline report](2026-12-24-book-a-baseline.md) uses the median of the repetitions, so its numbers can differ. It also says why it gives no headline end-to-end p99, and why a run at rate zero shows a full queue and not a latency at a set load.

Workload: mix balanced (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xa1452ba66af7d56a (`method.stream_hash`). In percent: new 50 (`method.new_pct`), cancel 30 (`method.cancel_pct`), amend 20 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 250000 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git 7638857c2a4f13fd459e3c89ba96a70f8a429097 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1254615 (`counts.events`) events, 222709 (`counts.trades`) trades and 247146 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 291 (`core.p90_ns`), p99 625 (`core.p99_ns`), p99.9 1167 (`core.p99_9_ns`), max 8911417 (`core.max_ns`). Throughput: 5663640 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 583 (`core.per_rep.2.p99_ns`) ns and the highest is 791 (`core.per_rep.1.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 40958 (`end_to_end.p50_ns`), p90 60375 (`end_to_end.p90_ns`), p99 4665709 (`end_to_end.p99_ns`), p99.9 27030750 (`end_to_end.p99_9_ns`), max 42479834 (`end_to_end.max_ns`). Throughput: 249997 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 90291 (`end_to_end.per_rep.9.p99_ns`) ns and the highest is 22762208 (`end_to_end.per_rep.1.p99_ns`) ns.

## `2026-12-24-balanced-seed1.json`

Limits: the Mac was in normal use, not idle. The percentiles pool all repetitions of this run. The [baseline report](2026-12-24-book-a-baseline.md) uses the median of the repetitions, so its numbers can differ. It also says why it gives no headline end-to-end p99, and why a run at rate zero shows a full queue and not a latency at a set load.

Workload: mix balanced (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xa1452ba66af7d56a (`method.stream_hash`). In percent: new 50 (`method.new_pct`), cancel 30 (`method.cancel_pct`), amend 20 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git 7638857c2a4f13fd459e3c89ba96a70f8a429097 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1254615 (`counts.events`) events, 222709 (`counts.trades`) trades and 247146 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 250 (`core.p90_ns`), p99 583 (`core.p99_ns`), p99.9 1042 (`core.p99_9_ns`), max 2076084 (`core.max_ns`). Throughput: 6001930 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 542 (`core.per_rep.0.p99_ns`) ns and the highest is 625 (`core.per_rep.2.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5918666 (`end_to_end.p50_ns`), p90 8025792 (`end_to_end.p90_ns`), p99 12570125 (`end_to_end.p99_ns`), p99.9 49785875 (`end_to_end.p99_9_ns`), max 99500833 (`end_to_end.max_ns`). Throughput: 672676 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 9669042 (`end_to_end.per_rep.4.p99_ns`) ns and the highest is 43953334 (`end_to_end.per_rep.5.p99_ns`) ns.

## `2026-12-24-cancel-heavy-seed1-rate100k.json`

Limits: the Mac was in normal use, not idle. The percentiles pool all repetitions of this run. The [baseline report](2026-12-24-book-a-baseline.md) uses the median of the repetitions, so its numbers can differ. It also says why it gives no headline end-to-end p99, and why a run at rate zero shows a full queue and not a latency at a set load.

Workload: mix cancel-heavy (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xb89d13f2328a3824 (`method.stream_hash`). In percent: new 35 (`method.new_pct`), cancel 60 (`method.cancel_pct`), amend 5 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 100000 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git 7638857c2a4f13fd459e3c89ba96a70f8a429097 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1032084 (`counts.events`) events, 21926 (`counts.trades`) trades and 27069 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 167 (`core.p90_ns`), p99 292 (`core.p99_ns`), p99.9 500 (`core.p99_9_ns`), max 6096083 (`core.max_ns`). Throughput: 6634669 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 250 (`core.per_rep.4.p99_ns`) ns and the highest is 375 (`core.per_rep.6.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 36500 (`end_to_end.p50_ns`), p90 50834 (`end_to_end.p90_ns`), p99 1091792 (`end_to_end.p99_ns`), p99.9 23036459 (`end_to_end.p99_9_ns`), max 50182250 (`end_to_end.max_ns`). Throughput: 99999 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 60458 (`end_to_end.per_rep.7.p99_ns`) ns and the highest is 12328167 (`end_to_end.per_rep.9.p99_ns`) ns.

## `2026-12-24-cancel-heavy-seed1-rate250k.json`

Limits: the Mac was in normal use, not idle. The percentiles pool all repetitions of this run. The [baseline report](2026-12-24-book-a-baseline.md) uses the median of the repetitions, so its numbers can differ. It also says why it gives no headline end-to-end p99, and why a run at rate zero shows a full queue and not a latency at a set load.

Workload: mix cancel-heavy (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xb89d13f2328a3824 (`method.stream_hash`). In percent: new 35 (`method.new_pct`), cancel 60 (`method.cancel_pct`), amend 5 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 250000 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git 7638857c2a4f13fd459e3c89ba96a70f8a429097 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1032084 (`counts.events`) events, 21926 (`counts.trades`) trades and 27069 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 167 (`core.p90_ns`), p99 291 (`core.p99_ns`), p99.9 458 (`core.p99_9_ns`), max 10080958 (`core.max_ns`). Throughput: 6754465 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 250 (`core.per_rep.0.p99_ns`) ns and the highest is 333 (`core.per_rep.9.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 39916 (`end_to_end.p50_ns`), p90 57708 (`end_to_end.p90_ns`), p99 5274875 (`end_to_end.p99_ns`), p99.9 26173000 (`end_to_end.p99_9_ns`), max 40789916 (`end_to_end.max_ns`). Throughput: 249997 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 107958 (`end_to_end.per_rep.2.p99_ns`) ns and the highest is 14830708 (`end_to_end.per_rep.4.p99_ns`) ns.

## `2026-12-24-cancel-heavy-seed1.json`

Limits: the Mac was in normal use, not idle. The percentiles pool all repetitions of this run. The [baseline report](2026-12-24-book-a-baseline.md) uses the median of the repetitions, so its numbers can differ. It also says why it gives no headline end-to-end p99, and why a run at rate zero shows a full queue and not a latency at a set load.

Workload: mix cancel-heavy (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xb89d13f2328a3824 (`method.stream_hash`). In percent: new 35 (`method.new_pct`), cancel 60 (`method.cancel_pct`), amend 5 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git 7638857c2a4f13fd459e3c89ba96a70f8a429097 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1032084 (`counts.events`) events, 21926 (`counts.trades`) trades and 27069 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 167 (`core.p90_ns`), p99 291 (`core.p99_ns`), p99.9 417 (`core.p99_9_ns`), max 68584 (`core.max_ns`). Throughput: 6846664 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 250 (`core.per_rep.1.p99_ns`) ns and the highest is 292 (`core.per_rep.3.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5285250 (`end_to_end.p50_ns`), p90 6943833 (`end_to_end.p90_ns`), p99 8831625 (`end_to_end.p99_ns`), p99.9 58553042 (`end_to_end.p99_9_ns`), max 165561166 (`end_to_end.max_ns`). Throughput: 754080 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 7060625 (`end_to_end.per_rep.7.p99_ns`) ns and the highest is 38788792 (`end_to_end.per_rep.6.p99_ns`) ns.

## `2026-12-24-ab-aggressive-1a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix aggressive (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0x259b9842dbf8519f (`method.stream_hash`). In percent: new 70 (`method.new_pct`), cancel 20 (`method.cancel_pct`), amend 10 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1628580 (`counts.events`) events, 533105 (`counts.trades`) trades and 276764 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 333 (`core.p90_ns`), p99 625 (`core.p99_ns`), p99.9 917 (`core.p99_9_ns`), max 461958 (`core.max_ns`). Throughput: 5876314 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 625 (`core.per_rep.0.p99_ns`) ns and the highest is 666 (`core.per_rep.4.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5887167 (`end_to_end.p50_ns`), p90 8649959 (`end_to_end.p90_ns`), p99 13682041 (`end_to_end.p99_ns`), p99.9 69169208 (`end_to_end.p99_9_ns`), max 71524042 (`end_to_end.max_ns`). Throughput: 631296 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 9776458 (`end_to_end.per_rep.4.p99_ns`) ns and the highest is 38151208 (`end_to_end.per_rep.8.p99_ns`) ns.

## `2026-12-24-ab-aggressive-2b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix aggressive (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0x259b9842dbf8519f (`method.stream_hash`). In percent: new 70 (`method.new_pct`), cancel 20 (`method.cancel_pct`), amend 10 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1628580 (`counts.events`) events, 533105 (`counts.trades`) trades and 276764 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 84 (`core.p50_ns`), p90 292 (`core.p90_ns`), p99 583 (`core.p99_ns`), p99.9 792 (`core.p99_9_ns`), max 97042 (`core.max_ns`). Throughput: 6699966 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 542 (`core.per_rep.2.p99_ns`) ns and the highest is 583 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5762333 (`end_to_end.p50_ns`), p90 8962250 (`end_to_end.p90_ns`), p99 12179916 (`end_to_end.p99_ns`), p99.9 68702792 (`end_to_end.p99_9_ns`), max 126810875 (`end_to_end.max_ns`). Throughput: 633332 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 9433959 (`end_to_end.per_rep.4.p99_ns`) ns and the highest is 21175625 (`end_to_end.per_rep.2.p99_ns`) ns.

## `2026-12-24-ab-aggressive-3b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix aggressive (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0x259b9842dbf8519f (`method.stream_hash`). In percent: new 70 (`method.new_pct`), cancel 20 (`method.cancel_pct`), amend 10 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1628580 (`counts.events`) events, 533105 (`counts.trades`) trades and 276764 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 84 (`core.p50_ns`), p90 292 (`core.p90_ns`), p99 583 (`core.p99_ns`), p99.9 833 (`core.p99_9_ns`), max 785792 (`core.max_ns`). Throughput: 6665426 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 542 (`core.per_rep.2.p99_ns`) ns and the highest is 625 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5817625 (`end_to_end.p50_ns`), p90 9175667 (`end_to_end.p90_ns`), p99 12395417 (`end_to_end.p99_ns`), p99.9 70495250 (`end_to_end.p99_9_ns`), max 90358000 (`end_to_end.max_ns`). Throughput: 626277 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 10042584 (`end_to_end.per_rep.0.p99_ns`) ns and the highest is 51534041 (`end_to_end.per_rep.6.p99_ns`) ns.

## `2026-12-24-ab-aggressive-4a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix aggressive (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0x259b9842dbf8519f (`method.stream_hash`). In percent: new 70 (`method.new_pct`), cancel 20 (`method.cancel_pct`), amend 10 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1628580 (`counts.events`) events, 533105 (`counts.trades`) trades and 276764 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 333 (`core.p90_ns`), p99 666 (`core.p99_ns`), p99.9 1042 (`core.p99_9_ns`), max 998667 (`core.max_ns`). Throughput: 5775619 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 625 (`core.per_rep.0.p99_ns`) ns and the highest is 958 (`core.per_rep.4.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5888125 (`end_to_end.p50_ns`), p90 8948459 (`end_to_end.p90_ns`), p99 12692084 (`end_to_end.p99_ns`), p99.9 72481000 (`end_to_end.p99_9_ns`), max 157208750 (`end_to_end.max_ns`). Throughput: 625092 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 10190375 (`end_to_end.per_rep.1.p99_ns`) ns and the highest is 22165250 (`end_to_end.per_rep.5.p99_ns`) ns.

## `2026-12-24-ab-aggressive-5b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix aggressive (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0x259b9842dbf8519f (`method.stream_hash`). In percent: new 70 (`method.new_pct`), cancel 20 (`method.cancel_pct`), amend 10 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1628580 (`counts.events`) events, 533105 (`counts.trades`) trades and 276764 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 84 (`core.p50_ns`), p90 292 (`core.p90_ns`), p99 542 (`core.p99_ns`), p99.9 792 (`core.p99_9_ns`), max 66750 (`core.max_ns`). Throughput: 6749277 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 542 (`core.per_rep.2.p99_ns`) ns and the highest is 583 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5736500 (`end_to_end.p50_ns`), p90 8822750 (`end_to_end.p90_ns`), p99 12659541 (`end_to_end.p99_ns`), p99.9 68339916 (`end_to_end.p99_9_ns`), max 106993750 (`end_to_end.max_ns`). Throughput: 629343 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 9365500 (`end_to_end.per_rep.0.p99_ns`) ns and the highest is 17430958 (`end_to_end.per_rep.9.p99_ns`) ns.

## `2026-12-24-ab-aggressive-6a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix aggressive (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0x259b9842dbf8519f (`method.stream_hash`). In percent: new 70 (`method.new_pct`), cancel 20 (`method.cancel_pct`), amend 10 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1628580 (`counts.events`) events, 533105 (`counts.trades`) trades and 276764 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 333 (`core.p90_ns`), p99 625 (`core.p99_ns`), p99.9 917 (`core.p99_9_ns`), max 241500 (`core.max_ns`). Throughput: 5939044 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 625 (`core.per_rep.0.p99_ns`) ns and the highest is 667 (`core.per_rep.2.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5761167 (`end_to_end.p50_ns`), p90 8474708 (`end_to_end.p90_ns`), p99 11642458 (`end_to_end.p99_ns`), p99.9 71740958 (`end_to_end.p99_9_ns`), max 74535542 (`end_to_end.max_ns`). Throughput: 641997 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 8615833 (`end_to_end.per_rep.1.p99_ns`) ns and the highest is 39935917 (`end_to_end.per_rep.9.p99_ns`) ns.

## `2026-12-24-ab-aggressive-7a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix aggressive (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0x259b9842dbf8519f (`method.stream_hash`). In percent: new 70 (`method.new_pct`), cancel 20 (`method.cancel_pct`), amend 10 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1628580 (`counts.events`) events, 533105 (`counts.trades`) trades and 276764 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 333 (`core.p90_ns`), p99 625 (`core.p99_ns`), p99.9 875 (`core.p99_9_ns`), max 119500 (`core.max_ns`). Throughput: 5985665 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 625 (`core.per_rep.1.p99_ns`) ns and the highest is 666 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5787041 (`end_to_end.p50_ns`), p90 9124291 (`end_to_end.p90_ns`), p99 12717583 (`end_to_end.p99_ns`), p99.9 72534958 (`end_to_end.p99_9_ns`), max 165750250 (`end_to_end.max_ns`). Throughput: 629218 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 10458083 (`end_to_end.per_rep.9.p99_ns`) ns and the highest is 25701333 (`end_to_end.per_rep.6.p99_ns`) ns.

## `2026-12-24-ab-aggressive-8b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix aggressive (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0x259b9842dbf8519f (`method.stream_hash`). In percent: new 70 (`method.new_pct`), cancel 20 (`method.cancel_pct`), amend 10 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1628580 (`counts.events`) events, 533105 (`counts.trades`) trades and 276764 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 84 (`core.p50_ns`), p90 291 (`core.p90_ns`), p99 542 (`core.p99_ns`), p99.9 791 (`core.p99_9_ns`), max 51500 (`core.max_ns`). Throughput: 6778264 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 542 (`core.per_rep.0.p99_ns`) ns and the highest is 542 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5694167 (`end_to_end.p50_ns`), p90 8534209 (`end_to_end.p90_ns`), p99 12951000 (`end_to_end.p99_ns`), p99.9 69201625 (`end_to_end.p99_9_ns`), max 70811833 (`end_to_end.max_ns`). Throughput: 645285 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 9164334 (`end_to_end.per_rep.3.p99_ns`) ns and the highest is 16522625 (`end_to_end.per_rep.9.p99_ns`) ns.

## `2026-12-24-ab-balanced-1a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix balanced (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xa1452ba66af7d56a (`method.stream_hash`). In percent: new 50 (`method.new_pct`), cancel 30 (`method.cancel_pct`), amend 20 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1254615 (`counts.events`) events, 222709 (`counts.trades`) trades and 247146 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 292 (`core.p90_ns`), p99 625 (`core.p99_ns`), p99.9 1167 (`core.p99_9_ns`), max 1986292 (`core.max_ns`). Throughput: 5654998 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 583 (`core.per_rep.0.p99_ns`) ns and the highest is 666 (`core.per_rep.5.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5887708 (`end_to_end.p50_ns`), p90 8171875 (`end_to_end.p90_ns`), p99 14859958 (`end_to_end.p99_ns`), p99.9 69060708 (`end_to_end.p99_9_ns`), max 108750916 (`end_to_end.max_ns`). Throughput: 648231 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 9974875 (`end_to_end.per_rep.9.p99_ns`) ns and the highest is 26391875 (`end_to_end.per_rep.6.p99_ns`) ns.

## `2026-12-24-ab-balanced-2b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix balanced (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xa1452ba66af7d56a (`method.stream_hash`). In percent: new 50 (`method.new_pct`), cancel 30 (`method.cancel_pct`), amend 20 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1254615 (`counts.events`) events, 222709 (`counts.trades`) trades and 247146 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 250 (`core.p90_ns`), p99 542 (`core.p99_ns`), p99.9 1083 (`core.p99_9_ns`), max 1339542 (`core.max_ns`). Throughput: 6413682 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 542 (`core.per_rep.1.p99_ns`) ns and the highest is 583 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5641291 (`end_to_end.p50_ns`), p90 7744000 (`end_to_end.p90_ns`), p99 13749916 (`end_to_end.p99_ns`), p99.9 65569000 (`end_to_end.p99_9_ns`), max 103308667 (`end_to_end.max_ns`). Throughput: 674586 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 8723834 (`end_to_end.per_rep.8.p99_ns`) ns and the highest is 25545958 (`end_to_end.per_rep.9.p99_ns`) ns.

## `2026-12-24-ab-balanced-3b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix balanced (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xa1452ba66af7d56a (`method.stream_hash`). In percent: new 50 (`method.new_pct`), cancel 30 (`method.cancel_pct`), amend 20 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1254615 (`counts.events`) events, 222709 (`counts.trades`) trades and 247146 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 250 (`core.p90_ns`), p99 583 (`core.p99_ns`), p99.9 1083 (`core.p99_9_ns`), max 1816458 (`core.max_ns`). Throughput: 6411876 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 542 (`core.per_rep.9.p99_ns`) ns and the highest is 583 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5560666 (`end_to_end.p50_ns`), p90 7954334 (`end_to_end.p90_ns`), p99 12376125 (`end_to_end.p99_ns`), p99.9 128333083 (`end_to_end.p99_9_ns`), max 263043708 (`end_to_end.max_ns`). Throughput: 659985 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 7444209 (`end_to_end.per_rep.7.p99_ns`) ns and the highest is 17230375 (`end_to_end.per_rep.1.p99_ns`) ns.

## `2026-12-24-ab-balanced-4a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix balanced (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xa1452ba66af7d56a (`method.stream_hash`). In percent: new 50 (`method.new_pct`), cancel 30 (`method.cancel_pct`), amend 20 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1254615 (`counts.events`) events, 222709 (`counts.trades`) trades and 247146 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 292 (`core.p90_ns`), p99 625 (`core.p99_ns`), p99.9 1250 (`core.p99_9_ns`), max 2455250 (`core.max_ns`). Throughput: 5506728 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 584 (`core.per_rep.6.p99_ns`) ns and the highest is 708 (`core.per_rep.4.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5810042 (`end_to_end.p50_ns`), p90 7708750 (`end_to_end.p90_ns`), p99 12040292 (`end_to_end.p99_ns`), p99.9 70770375 (`end_to_end.p99_9_ns`), max 73285917 (`end_to_end.max_ns`). Throughput: 674807 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 9211792 (`end_to_end.per_rep.3.p99_ns`) ns and the highest is 37522334 (`end_to_end.per_rep.1.p99_ns`) ns.

## `2026-12-24-ab-balanced-5b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix balanced (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xa1452ba66af7d56a (`method.stream_hash`). In percent: new 50 (`method.new_pct`), cancel 30 (`method.cancel_pct`), amend 20 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1254615 (`counts.events`) events, 222709 (`counts.trades`) trades and 247146 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 250 (`core.p90_ns`), p99 583 (`core.p99_ns`), p99.9 1125 (`core.p99_9_ns`), max 2320416 (`core.max_ns`). Throughput: 6273103 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 583 (`core.per_rep.2.p99_ns`) ns and the highest is 625 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5694250 (`end_to_end.p50_ns`), p90 7605584 (`end_to_end.p90_ns`), p99 13096667 (`end_to_end.p99_ns`), p99.9 68210708 (`end_to_end.p99_9_ns`), max 71749500 (`end_to_end.max_ns`). Throughput: 675722 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 8328417 (`end_to_end.per_rep.3.p99_ns`) ns and the highest is 35110000 (`end_to_end.per_rep.4.p99_ns`) ns.

## `2026-12-24-ab-balanced-6a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix balanced (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xa1452ba66af7d56a (`method.stream_hash`). In percent: new 50 (`method.new_pct`), cancel 30 (`method.cancel_pct`), amend 20 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1254615 (`counts.events`) events, 222709 (`counts.trades`) trades and 247146 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 292 (`core.p90_ns`), p99 625 (`core.p99_ns`), p99.9 1250 (`core.p99_9_ns`), max 8004417 (`core.max_ns`). Throughput: 5447745 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 583 (`core.per_rep.0.p99_ns`) ns and the highest is 875 (`core.per_rep.8.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5746208 (`end_to_end.p50_ns`), p90 8016333 (`end_to_end.p90_ns`), p99 12420000 (`end_to_end.p99_ns`), p99.9 71816250 (`end_to_end.p99_9_ns`), max 76108084 (`end_to_end.max_ns`). Throughput: 669385 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 10270292 (`end_to_end.per_rep.3.p99_ns`) ns and the highest is 47324250 (`end_to_end.per_rep.2.p99_ns`) ns.

## `2026-12-24-ab-balanced-7a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix balanced (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xa1452ba66af7d56a (`method.stream_hash`). In percent: new 50 (`method.new_pct`), cancel 30 (`method.cancel_pct`), amend 20 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1254615 (`counts.events`) events, 222709 (`counts.trades`) trades and 247146 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 291 (`core.p90_ns`), p99 584 (`core.p99_ns`), p99.9 1083 (`core.p99_9_ns`), max 1729417 (`core.max_ns`). Throughput: 5811013 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 583 (`core.per_rep.2.p99_ns`) ns and the highest is 625 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5683084 (`end_to_end.p50_ns`), p90 7717125 (`end_to_end.p90_ns`), p99 10730708 (`end_to_end.p99_ns`), p99.9 72609834 (`end_to_end.p99_9_ns`), max 81712375 (`end_to_end.max_ns`). Throughput: 690652 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 9253875 (`end_to_end.per_rep.5.p99_ns`) ns and the highest is 14071250 (`end_to_end.per_rep.4.p99_ns`) ns.

## `2026-12-24-ab-balanced-8b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix balanced (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xa1452ba66af7d56a (`method.stream_hash`). In percent: new 50 (`method.new_pct`), cancel 30 (`method.cancel_pct`), amend 20 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1254615 (`counts.events`) events, 222709 (`counts.trades`) trades and 247146 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 250 (`core.p90_ns`), p99 583 (`core.p99_ns`), p99.9 1084 (`core.p99_9_ns`), max 2481167 (`core.max_ns`). Throughput: 6291730 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 542 (`core.per_rep.1.p99_ns`) ns and the highest is 625 (`core.per_rep.6.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 5511625 (`end_to_end.p50_ns`), p90 7751917 (`end_to_end.p90_ns`), p99 10296958 (`end_to_end.p99_ns`), p99.9 68789209 (`end_to_end.p99_9_ns`), max 70180000 (`end_to_end.max_ns`). Throughput: 703272 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 7997916 (`end_to_end.per_rep.6.p99_ns`) ns and the highest is 17843959 (`end_to_end.per_rep.4.p99_ns`) ns.

## `2026-12-24-ab-cancel-heavy-1a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix cancel-heavy (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xb89d13f2328a3824 (`method.stream_hash`). In percent: new 35 (`method.new_pct`), cancel 60 (`method.cancel_pct`), amend 5 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1032084 (`counts.events`) events, 21926 (`counts.trades`) trades and 27069 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 208 (`core.p90_ns`), p99 292 (`core.p99_ns`), p99.9 458 (`core.p99_9_ns`), max 297250 (`core.max_ns`). Throughput: 6656687 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 291 (`core.per_rep.3.p99_ns`) ns and the highest is 292 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 4973125 (`end_to_end.p50_ns`), p90 7254083 (`end_to_end.p90_ns`), p99 9252917 (`end_to_end.p99_ns`), p99.9 68295416 (`end_to_end.p99_9_ns`), max 148832333 (`end_to_end.max_ns`). Throughput: 751115 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 6469625 (`end_to_end.per_rep.9.p99_ns`) ns and the highest is 12750875 (`end_to_end.per_rep.8.p99_ns`) ns.

## `2026-12-24-ab-cancel-heavy-2b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix cancel-heavy (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xb89d13f2328a3824 (`method.stream_hash`). In percent: new 35 (`method.new_pct`), cancel 60 (`method.cancel_pct`), amend 5 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1032084 (`counts.events`) events, 21926 (`counts.trades`) trades and 27069 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 84 (`core.p50_ns`), p90 166 (`core.p90_ns`), p99 250 (`core.p99_ns`), p99.9 416 (`core.p99_9_ns`), max 237083 (`core.max_ns`). Throughput: 8192602 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 209 (`core.per_rep.1.p99_ns`) ns and the highest is 292 (`core.per_rep.6.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 4775458 (`end_to_end.p50_ns`), p90 7148291 (`end_to_end.p90_ns`), p99 9433417 (`end_to_end.p99_ns`), p99.9 70070958 (`end_to_end.p99_9_ns`), max 79846416 (`end_to_end.max_ns`). Throughput: 779980 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 5599625 (`end_to_end.per_rep.4.p99_ns`) ns and the highest is 24446709 (`end_to_end.per_rep.5.p99_ns`) ns.

## `2026-12-24-ab-cancel-heavy-3b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix cancel-heavy (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xb89d13f2328a3824 (`method.stream_hash`). In percent: new 35 (`method.new_pct`), cancel 60 (`method.cancel_pct`), amend 5 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1032084 (`counts.events`) events, 21926 (`counts.trades`) trades and 27069 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 84 (`core.p50_ns`), p90 166 (`core.p90_ns`), p99 250 (`core.p99_ns`), p99.9 375 (`core.p99_9_ns`), max 439916 (`core.max_ns`). Throughput: 8191119 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 209 (`core.per_rep.1.p99_ns`) ns and the highest is 250 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 4803125 (`end_to_end.p50_ns`), p90 7161041 (`end_to_end.p90_ns`), p99 9366541 (`end_to_end.p99_ns`), p99.9 67701166 (`end_to_end.p99_9_ns`), max 83511541 (`end_to_end.max_ns`). Throughput: 771360 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 7381917 (`end_to_end.per_rep.0.p99_ns`) ns and the highest is 16398208 (`end_to_end.per_rep.2.p99_ns`) ns.

## `2026-12-24-ab-cancel-heavy-4a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix cancel-heavy (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xb89d13f2328a3824 (`method.stream_hash`). In percent: new 35 (`method.new_pct`), cancel 60 (`method.cancel_pct`), amend 5 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1032084 (`counts.events`) events, 21926 (`counts.trades`) trades and 27069 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 208 (`core.p90_ns`), p99 292 (`core.p99_ns`), p99.9 458 (`core.p99_9_ns`), max 282958 (`core.max_ns`). Throughput: 6643980 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 291 (`core.per_rep.8.p99_ns`) ns and the highest is 292 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 4982292 (`end_to_end.p50_ns`), p90 7401875 (`end_to_end.p90_ns`), p99 9136167 (`end_to_end.p99_ns`), p99.9 66970250 (`end_to_end.p99_9_ns`), max 135415541 (`end_to_end.max_ns`). Throughput: 747496 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 7336375 (`end_to_end.per_rep.7.p99_ns`) ns and the highest is 26858959 (`end_to_end.per_rep.4.p99_ns`) ns.

## `2026-12-24-ab-cancel-heavy-5b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix cancel-heavy (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xb89d13f2328a3824 (`method.stream_hash`). In percent: new 35 (`method.new_pct`), cancel 60 (`method.cancel_pct`), amend 5 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1032084 (`counts.events`) events, 21926 (`counts.trades`) trades and 27069 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 84 (`core.p50_ns`), p90 166 (`core.p90_ns`), p99 250 (`core.p99_ns`), p99.9 375 (`core.p99_9_ns`), max 75958 (`core.max_ns`). Throughput: 8315520 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 209 (`core.per_rep.2.p99_ns`) ns and the highest is 250 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 4835708 (`end_to_end.p50_ns`), p90 6996084 (`end_to_end.p90_ns`), p99 8553083 (`end_to_end.p99_ns`), p99.9 93309834 (`end_to_end.p99_9_ns`), max 132985417 (`end_to_end.max_ns`). Throughput: 766711 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 6817333 (`end_to_end.per_rep.6.p99_ns`) ns and the highest is 13272042 (`end_to_end.per_rep.1.p99_ns`) ns.

## `2026-12-24-ab-cancel-heavy-6a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix cancel-heavy (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xb89d13f2328a3824 (`method.stream_hash`). In percent: new 35 (`method.new_pct`), cancel 60 (`method.cancel_pct`), amend 5 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1032084 (`counts.events`) events, 21926 (`counts.trades`) trades and 27069 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 208 (`core.p90_ns`), p99 333 (`core.p99_ns`), p99.9 541 (`core.p99_9_ns`), max 381500 (`core.max_ns`). Throughput: 6442866 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 291 (`core.per_rep.0.p99_ns`) ns and the highest is 417 (`core.per_rep.3.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 4998417 (`end_to_end.p50_ns`), p90 7238500 (`end_to_end.p90_ns`), p99 9425625 (`end_to_end.p99_ns`), p99.9 67708333 (`end_to_end.p99_9_ns`), max 107191416 (`end_to_end.max_ns`). Throughput: 747273 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 7098750 (`end_to_end.per_rep.1.p99_ns`) ns and the highest is 39577250 (`end_to_end.per_rep.7.p99_ns`) ns.

## `2026-12-24-ab-cancel-heavy-7a.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix cancel-heavy (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xb89d13f2328a3824 (`method.stream_hash`). In percent: new 35 (`method.new_pct`), cancel 60 (`method.cancel_pct`), amend 5 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1032084 (`counts.events`) events, 21926 (`counts.trades`) trades and 27069 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book A MapBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 125 (`core.p50_ns`), p90 167 (`core.p90_ns`), p99 292 (`core.p99_ns`), p99.9 458 (`core.p99_9_ns`), max 91917 (`core.max_ns`). Throughput: 6697098 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 291 (`core.per_rep.4.p99_ns`) ns and the highest is 292 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 4891833 (`end_to_end.p50_ns`), p90 7026875 (`end_to_end.p90_ns`), p99 8607625 (`end_to_end.p99_ns`), p99.9 65202042 (`end_to_end.p99_9_ns`), max 68263000 (`end_to_end.max_ns`). Throughput: 770987 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 7584667 (`end_to_end.per_rep.3.p99_ns`) ns and the highest is 10848958 (`end_to_end.per_rep.0.p99_ns`) ns.

## `2026-12-24-ab-cancel-heavy-8b.json`

Limits: the Mac was not idle. The percentiles pool all repetitions of this run, and end to end they describe a full queue. This is one run of a session, and one run does not show a difference between the books. The verdicts, their rule and their limits are in [Book A against Book B](2026-12-24-book-a-vs-book-b.md).

Workload: mix cancel-heavy (`method.mix`), seed 1 (`method.seed`), 1000000 (`method.commands`) commands, stream 0xb89d13f2328a3824 (`method.stream_hash`). In percent: new 35 (`method.new_pct`), cancel 60 (`method.cancel_pct`), amend 5 (`method.amend_pct`). Measured repetitions: 10 (`method.reps`), after 2 (`method.warmup`) discarded for warmup. Set rate: 0 (`method.rate_cmds_per_s`) commands/s, where zero means as fast as the ring accepts.

Machine: Apple M2 (`method.cpu`), 8 (`method.cores`) cores, Darwin 24.5.0 arm64 (`method.os`). Pinning: none: threads not pinned, CPU governor as found (`method.pinning`). Build: AppleClang 17.0.0.17000013 (`method.compiler`), Release (`method.build_type`), flags -O3 -DNDEBUG (`method.flags`), git ac105756e9b6f5f32580cd30756de9a21885d7f5 (`method.git_sha`). Clock resolution: 41 (`method.clock_resolution_ns`) ns.

Each repetition gave 1032084 (`counts.events`) events, 21926 (`counts.trades`) trades and 27069 (`counts.rejects`) rejects.

Core latency. What the clock covers: lob::submit (risk checks, match, Book B ArrayBook) for one command on one thread; no ring, no log; includes one steady_clock read (`core.definition`). Over 10000000 (`core.samples`) samples, in ns: p50 84 (`core.p50_ns`), p90 166 (`core.p90_ns`), p99 250 (`core.p99_ns`), p99.9 375 (`core.p99_9_ns`), max 28333 (`core.max_ns`). Throughput: 8329709 (`core.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 209 (`core.per_rep.1.p99_ns`) ns and the highest is 250 (`core.per_rep.0.p99_ns`) ns.

End-to-end latency, measured apart from core latency. What the clock covers: Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring (`end_to_end.definition`). Over 10000000 (`end_to_end.samples`) samples, in ns: p50 4804958 (`end_to_end.p50_ns`), p90 7013167 (`end_to_end.p90_ns`), p99 8585750 (`end_to_end.p99_ns`), p99.9 65273084 (`end_to_end.p99_9_ns`), max 162881125 (`end_to_end.max_ns`). Throughput: 776205 (`end_to_end.throughput_cmds_per_s`) commands/s. Between repetitions, the lowest p99 is 6587542 (`end_to_end.per_rep.5.p99_ns`) ns and the highest is 12716625 (`end_to_end.per_rep.7.p99_ns`) ns.
