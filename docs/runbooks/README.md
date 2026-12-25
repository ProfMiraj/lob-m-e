# Runbooks

- [Crash recovery](crash-recovery.md) (T12): restart after a crash, what to do when the core refuses to start, and the kill and restart drill.
- [Deploy](../../deploy/README.md): start and stop the stack, back up and restore.
- [Oracle VM](../../deploy/ORACLE.md) (T26): the deployment on the Oracle machine, its backups, and the recovery after a lost VM.
- [Health check](../../ops/README.md#health-check-t28) (T28): stale data, overload, disk and the age of the backup.

Each runbook must be drilled, not just written:

- **Crash recovery:** drilled with `crash-recovery-drill.sh`. The record is in [crash-recovery.md](crash-recovery.md#drill-record), and `ctest` runs the same script.
- **Back up and restore:** drilled in CI on Arm (the job `restore drill (arm64)`), with a log that holds one order. Nothing checks that this order is there after the restore.
- **Oracle VM:** not drilled. The deployment on the Oracle machine was never done.
- **Health check:** not drilled. It has tests (`ops/tests/test_health.py`).
