# Crash recovery (T12)

`lob_core` recovers on every start, before anything can send it an order. How it works and why: design-doc/02 6.4.

## Restart after a crash

1. Make sure that the old `lob_core` process is gone. Recovery can cut the end of the log, so two processes must never share a log.
2. Start `lob_core` with the same `LOB_LOG_DIR` and `LOB_SNAPSHOT_DIR`.
3. Wait for this line on stdout. The drill record below has real ones:

   ```json
   {"event":"recovered","records":RECORDS,"last_sequence":SEQUENCE,"snapshot_record":SNAPSHOT,"cut_bytes":CUT,"recovery_us":TIME,"state_hash":"HASH"}
   ```

   The gateway may open only after this line. `recovery_us` is the recovery time: from the start of recovery until the matching thread runs. `snapshot_record` is the log record where the snapshot was taken, and 0 means a replay from record 1. `cut_bytes` is the size of the unfinished write that was removed from the end of the log. Nothing in it was acknowledged.
4. To check the state again without trust in the snapshot, replay the whole log. Exit code 0 means that the state is the same:

   ```bash
   lob_replay "$LOB_LOG_DIR/DEMO.log" --live-hash HASH
   ```

   Do this before new orders arrive: they change the state.

## When `lob_core` refuses to start

It prints the reason on stderr, exits with 1 and changes no file. Each reason means that acknowledged orders may be missing, so there is no automatic repair. First copy both directories to a safe place.

| Message | Meaning | Action |
|---|---|---|
| `is damaged after record N` | Bytes before the end of the log changed: a disk or copy fault, not a crash of the process | Restore the last backup (deploy/ORACLE.md, section 7). Orders acknowledged after that backup are lost |
| `committed records are missing` | The log ends before the snapshot was taken, or it is gone | Look for the full log. After a restore, the backup can hold a snapshot that is newer than its log: move the snapshot away and start again, and the state is the one at the end of that log |
| `differs from the matching code` | The log and this build disagree | Start the build that wrote the log |

`replayed the whole log instead` on stderr is not a refusal. The snapshot was invalid, so it was not used, and the state is complete. The engine replaces the snapshot later.

To start with an empty book on purpose, move the log and the snapshot away together.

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

Then the script changes one byte of the log and starts `lob_core` again. It must refuse and exit with 1.

What the drill does not prove: `SIGKILL` stops the process, not the machine, so the kernel still writes what the process gave it. A power loss can also tear the last write. `test_recovery` covers that case: it cuts a log at every byte of its last 10 commands and recovers each one. No test cuts the power of a real disk.

## Drill record

