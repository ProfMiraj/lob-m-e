#!/bin/sh
# Crash recovery drill (T12, crash-recovery.md in this directory). Three times on one log: kill the
# engine with SIGKILL in the middle of a load, restart lob_core on the same files, check that every
# acknowledgement the client received is in the recovered log, that the recovered state equals
# a full replay from record 1, and that a second lob_core on the same log does not start. Then
# damage the log and check that lob_core refuses to start.
# Works in a temp directory only. ctest runs it (crash_recovery_drill).
# Usage: crash-recovery-drill.sh <build directory of core/>
set -eu
build=${1:?usage: crash-recovery-drill.sh <build directory of core/>}
dir=$(mktemp -d)
pid=
trap '[ -z "$pid" ] || kill -9 "$pid" 2>/dev/null || true; rm -rf "$dir"' EXIT
export LOB_LOG_DIR="$dir/event-log" LOB_SNAPSHOT_DIR="$dir/snapshots"
export LOB_LISTEN=127.0.0.1:0  # a free port, whatever else runs on this machine
log=$LOB_LOG_DIR/DEMO.log
: >"$dir/core.out"
: >"$dir/core.err"

fail() {
  echo "DRILL FAILED: $1" >&2
  cat "$dir/core.out" "$dir/core.err" >&2
  exit 1
}
# Waits up to 30 s for a command to succeed.
await() {
  i=0
  until "$@"; do
    i=$((i + 1))
    [ "$i" -lt 300 ] || fail "30 s passed, waiting for: $*"
    sleep 0.1
  done
}
under_load() { [ -s "$LOB_SNAPSHOT_DIR/DEMO.snap" ] && [ "$(wc -l <"$dir/acks")" -ge "$1" ]; }
core_spoke() { [ -s "$dir/core.out" ] || [ -s "$dir/core.err" ]; }
second_spoke() { [ -s "$dir/second.out" ] || [ -s "$dir/second.err" ]; }
start_core() {
  # Emptied before the start: await must not see what the core before this one printed.
  : >"$dir/core.out"
  : >"$dir/core.err"
  "$build/lob_core" >"$dir/core.out" 2>"$dir/core.err" &
  pid=$!
  await core_spoke
}
# A field of the line that lob_core prints when it has recovered.
field() { sed -n "s/.*\"$1\":\"\{0,1\}\([0-9a-f]*\).*/\1/p" "$dir/core.out"; }

echo "crash recovery drill, $(date -u +%Y-%m-%dT%H:%M:%SZ), $(uname -sm)"
for cycle in 1 2 3; do
  : >"$dir/acks"
  "$build/test_recovery" load "$cycle" >"$dir/acks" &
  pid=$!
  await under_load $((cycle * 20000))
  kill -9 "$pid"
  status=0
  wait "$pid" || status=$?
  pid=
  [ "$status" -eq 137 ] || fail "the load ended by itself (status $status) before the kill"

  start_core
  grep -q '"event":"recovered"' "$dir/core.out" || fail "lob_core did not recover"
  echo "cycle $cycle: $(grep '"event":"recovered"' "$dir/core.out")"
  [ "$(field snapshot_record)" -gt 0 ] || fail "lob_core did not start from the snapshot"
  "$build/test_recovery" check "$log" "$dir/acks" || fail "an acknowledged order is lost"
  "$build/lob_replay" "$log" --live-hash "$(field state_hash)" --report "$dir/replay.json" ||
    fail "the recovered state differs from a full replay"
  echo "cycle $cycle: a full replay from record 1 gives the same state hash"
  # The core above still runs: a second one on the same log must end by itself, with 3.
  : >"$dir/second.out"  # emptied before the start, as in start_core
  : >"$dir/second.err"
  "$build/lob_core" >"$dir/second.out" 2>"$dir/second.err" &
  second=$!
  await second_spoke
  grep -q '"event":"locked"' "$dir/second.out" || {
    kill -9 "$second"
    fail "a second lob_core started on the same log"
  }
  status=0
  wait "$second" || status=$?
  [ "$status" -eq 3 ] || fail "the second lob_core ended with status $status, not 3"
  kill -TERM "$pid"
  wait "$pid" || fail "lob_core did not stop cleanly"
  pid=
done
echo "a second lob_core on the log of a running one: exited with 3, in each cycle"
echo "commit $(sed -n 's/.*"git_sha": "\(.*\)".*/\1/p' "$dir/replay.json")"

# Byte 100 is inside the first two records.
printf '\377' | dd of="$log" bs=1 seek=100 conv=notrunc 2>/dev/null
start_core
grep -q '"event":"fatal"' "$dir/core.out" || fail "lob_core gave no reason to refuse a damaged log"
! grep -qE '"event":"(recovered|started)"' "$dir/core.out" || fail "lob_core started on a damaged log"
status=0
wait "$pid" || status=$?
pid=
[ "$status" -eq 1 ] || fail "lob_core ended with status $status on a damaged log, not 1"
echo "damaged log: lob_core refused to start and exited with 1"
echo "DRILL PASSED"
