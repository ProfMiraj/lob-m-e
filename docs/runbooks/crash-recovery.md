# Crash recovery (T12)

`lob_core` recovers on every start, before anything can send it an order. How it works and why: design-doc/02 6.4.

## Restart after a crash

1. Make sure that the old `lob_core` process is gone. Recovery can cut the end of the log, so two processes must never share a log. `lob_core` holds a lock on `DEMO.log.lock` while it runs, and a second one on the same log does not start (exit code 3). The lock ends with the process, also after a kill. Do not delete the file.
2. Start `lob_core` with the same `LOB_LOG_DIR` and `LOB_SNAPSHOT_DIR`. A snapshot belongs to one log.

   Two cores with different logs must not use one `LOB_SNAPSHOT_DIR`: each one replaces the snapshot of the other. The book stays right, because a core never starts from the snapshot of another log. It logs `snapshot_refused` with `is not from this log` and replays its own log from record 1. But if its log ends before that snapshot, it refuses to start with `committed records are missing`: see the table below.
3. Wait for this line on stdout. The drill record below has real ones:

   ```json
   {"ts":"UTC","level":"info","event":"recovered","records":RECORDS,"last_sequence":SEQUENCE,"snapshot_record":SNAPSHOT,"cut_bytes":CUT,"recovery_us":TIME,"state_hash":"HASH"}
   ```

   `lob_core` takes orders only after a later line, with `"event":"listening"`. `recovery_us` is the recovery time: from the start of recovery until the matching thread runs. `snapshot_record` is the log record where the snapshot was taken, and 0 means a replay from record 1. `cut_bytes` is the size of the unfinished write that was removed from the end of the log. Nothing in it was acknowledged.
4. To check the state again without trust in the snapshot, replay the whole log. Exit code 0 means that the state is the same:

   ```bash
   lob_replay "$LOB_LOG_DIR/DEMO.log" --live-hash HASH
   ```

   Do this before new orders arrive: they change the state. Use the `lob_replay` of the same build: the hash of another build can differ for the same log, because the form of the hash can change (it did on 25 December 2026).

## When `lob_core` refuses to start

It logs one line with `"event":"fatal"` and the reason in `what` on stdout, exits with 1 and changes no file. Each reason means that acknowledged orders may be missing, so there is no automatic repair. First copy both directories to a safe place.

| Message | Meaning | Action |
|---|---|---|
| `is damaged after record N` | The log holds bytes that are not a valid record: a disk or copy fault, or a power loss that left garbage in the last write. A crash of the process alone cannot cause it | After a power loss, first check if record N is the last one that a client had an answer for. If it is, only the last write is bad, and the log up to the byte in the message is complete. Else restore the last backup (deploy/ORACLE.md, section 7). Orders acknowledged after that backup are lost |
| `committed records are missing` | The log ends before the snapshot was taken, or it is gone, or the snapshot is from another log | Look for the full log. After a restore, the backup can hold a snapshot that is newer than its log: move the snapshot away and start again, and the state is the one at the end of that log. Do the same if another core used this snapshot folder |
| `differs from the matching code` | The log and this build disagree | Start the build that wrote the log |

A line with `"event":"locked"` and exit code 3 is another case: a `lob_core` runs on this log. Nothing is wrong with the log. Stop that process first.

`cannot listen on` and `not an <IPv4 address>:<port>` in the `fatal` line are about `LOB_LISTEN`, not about the log. The recovery was good. Free that address or correct it, and start again. `LOB_DOMAIN must be one host name` is about that variable. The core stops before it reads the log.

A line with `"event":"snapshot_refused"` is not a refusal to start. The snapshot was not used, and the state is complete, from the whole log. `what` has the reason: the file is damaged, it is from another log, or an older build wrote it (`format version`). The engine replaces the snapshot when the log reaches the next multiple of 10,000 records.

To start with an empty book on purpose, move the log and the snapshot away together.

## When `lob_core` ends while it runs

If it ends with an uncaught exception on stderr that names the log or `DEMO.snap.tmp`, it could not write that file: the disk is full, or the folder does not let it write. It stops on purpose (design-doc/02 6.2 and 6.4). Every acknowledged order is in the log. Correct the cause before you start it again. If only the snapshot folder has the fault, a start works, but the process ends again at the next multiple of 10,000 records.

## Drill

```bash
cmake -S core -B build && cmake --build build
sh docs/runbooks/crash-recovery-drill.sh build > drill.txt; echo $?; cat drill.txt
```

`ctest` runs the same script (`crash_recovery_drill`). It works in a temp directory and never touches a live log. It repeats these steps three times on one log:

1. Start an engine under a load that keeps its ring full. The client's side writes each execution report to a file as it arrives. Each report in that file is an acknowledgement.
2. When the file is long enough and a snapshot exists, kill the process with `SIGKILL`.
3. Start `lob_core` on the same files. It must print the `recovered` line and start from the snapshot.
4. Compare the client's file with the log: every report must be there, in the same order, with the same values.
5. Replay the whole log from record 1 with `lob_replay`. Its state hash must equal the one that `lob_core` printed.
6. Start a second `lob_core` while the first one runs. It must refuse and exit with 3. The load of step 1 holds the same lock, so step 3 also shows that a kill ends it.

Then the script changes one byte of the log and starts `lob_core` again. It must refuse and exit with 1.

What the drill does not prove: `SIGKILL` stops the process, not the machine, so the kernel still writes what the process gave it. A power loss can also tear the last write. If the write is cut short, recovery works: `test_recovery` cuts a log at every byte of its last 10 commands and recovers each one. If the disk leaves zeros or garbage in the last write instead, `lob_core` cannot tell that from damage, so it refuses to start (see the table above). No test cuts the power of a real disk.

## Drill record

One run on an Apple M2 with macOS, Release build, while other builds ran on the same machine. The run is older than step 6, so its output has no line for it. `lob_core` had no `ts` and `level` in its lines then (added in T28). The output of the script, unchanged:

```text
crash recovery drill, 2026-12-24T22:37:30Z, Darwin arm64
cycle 1: {"event":"recovered","records":34612,"last_sequence":24256,"snapshot_record":30071,"cut_bytes":0,"recovery_us":35373,"state_hash":"da2f43302eb25560"}
42224 acknowledgements, sequences 1 to 24192, all in the recovered log, which ends at sequence 24256
cycle 1: a full replay from record 1 gives the same state hash
cycle 2: {"event":"recovered","records":74680,"last_sequence":52160,"snapshot_record":70024,"cut_bytes":0,"recovery_us":124311,"state_hash":"364d5a5cd2cd9dd6"}
49041 acknowledgements, sequences 24257 to 52098, all in the recovered log, which ends at sequence 52160
cycle 2: a full replay from record 1 gives the same state hash
cycle 3: {"event":"recovered","records":156585,"last_sequence":109120,"snapshot_record":150058,"cut_bytes":0,"recovery_us":217112,"state_hash":"da14bce96b9dfbc2"}
100567 acknowledgements, sequences 52161 to 109076, all in the recovered log, which ends at sequence 109120
cycle 3: a full replay from record 1 gives the same state hash
commit 882f85d8fe1a2f382281061f9d31a67b23a3824f
damaged log: lob_core refused to start and exited with 1
DRILL PASSED
```

Recovery took 35 ms, 124 ms and 217 ms for logs of 34,612, 74,680 and 156,585 records. These are three single measurements on a busy machine, not a benchmark. No kill in this run left a torn write (`cut_bytes` is 0). `test_recovery` covers torn writes.
