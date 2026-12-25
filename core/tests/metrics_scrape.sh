#!/bin/sh
# T28 proof against the real binary. Start lob_core on a new log, scrape its GET /metrics and let the
# ops health check ask it. Then kill an engine under load (test_recovery, T12), start lob_core on that
# log, and check that metrics and health are right after the recovery. After each stop, the health
# check must say so. Last, inspect the logs of both runs: JSON lines, known keys only, no secret.
# Usage: metrics_scrape.sh <build directory of core/> <ops dir>
set -eu
build=$1
ops=$2
dir=$(mktemp -d)
pid=
trap '[ -z "$pid" ] || kill -9 "$pid" 2>/dev/null || true; rm -rf "$dir"' EXIT
export LOB_LOG_DIR="$dir/log" LOB_SNAPSHOT_DIR="$dir/snap"
export LOB_BENCHMARKS_FILE="$dir/none"  # one warning, with the key "what"
export LOB_LISTEN=127.0.0.1:0  # a free port, whatever else runs on this machine
m="$dir/core.prom"
secret=canary-7f3a9e1d
starts=0
: >"$dir/out"
: >"$dir/err"

fail() {
  echo "FAILED: $1"
  cat "$dir/out" "$dir/err"
  if [ -f "$m" ]; then cat "$m"; fi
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
listens() { [ "$(grep -c '"event":"listening"' "$dir/out")" -eq "$starts" ]; }
start_core() {
  starts=$((starts + 1))
  LOB_TEST_SECRET=$secret AWS_SECRET_ACCESS_KEY=$secret \
    "$build/lob_core" >>"$dir/out" 2>>"$dir/err" &
  pid=$!
  await listens
  port=$(sed -n 's/.*"event":"listening".*"port":\([0-9]*\).*/\1/p' "$dir/out" | tail -n 1)
  export LOB_CORE_URL="http://127.0.0.1:$port"
  curl -sSf --max-time 30 -o "$m" "$LOB_CORE_URL/metrics" || fail "no metrics on port $port"
}
stop_core() {
  kill -TERM "$pid"
  wait "$pid" || fail "lob_core did not stop cleanly"
  pid=
  if command -v python3 >/dev/null; then
    if health; then fail "health is good without a core: $(cat "$dir/health")"; fi
    grep -q '"error": ".*refused", .*"stale": true' "$dir/health" || fail "health: $(cat "$dir/health")"
  fi
}
health() { PYTHONPATH="$ops" python3 -m lob_ops.health >"$dir/health"; }
want() { grep -qxF "$1" "$m" || fail "missing: $1"; }
# The counters and latencies of a process start at zero, on a new log and after a recovery.
want_zero_counters() {
  test "$(grep -c '^lob_rejects_total{' "$m")" -eq 28 || fail "not 14 reasons x 2 sources"
  want 'lob_rejects_total{source="gateway",reason="Overload"} 0'
  want 'lob_rejects_total{source="core",reason="RiskLimit"} 0'
  want 'lob_rate_limited_total 0'
  want 'lob_trades_total 0'
  want 'lob_receipt_to_report_seconds{quantile="0.99"} NaN'
  want 'lob_receipt_to_report_seconds_count 0'
  want 'lob_log_commit_seconds_count 0'
  want 'lob_ring_depth 0'
  want 'lob_ring_capacity 4096'
}
checked="metrics and health are"
want_healthy() { # $1: the last sequence
  if ! command -v python3 >/dev/null; then
    checked="health was NOT checked, because there is no python3; metrics are"
    return 0
  fi
  health || fail "health: $(cat "$dir/health")"
  grep -q "\"last_sequence\": $1.0, .*\"overload\": false, .*\"stale\": false" "$dir/health" ||
    fail "health: $(cat "$dir/health")"
}

start_core
want_zero_counters
want 'lob_last_sequence 0'
want 'lob_resting_orders 0'
want_healthy 0
stop_core

"$build/test_recovery" load 28 >"$dir/acks" &
pid=$!
loaded() { [ "$(wc -l <"$dir/acks")" -ge 2000 ]; }
await loaded
kill -9 "$pid"
wait "$pid" || true
pid=
start_core
# A second opinion on the sequence: another program replays the log.
sequence=$("$build/lob_replay" "$dir/log/DEMO.log" | sed -n 's/.*"last_sequence": \([0-9]*\).*/\1/p')
[ "$sequence" -gt 0 ] || fail "the load left no command in the log"
want_zero_counters
want "lob_last_sequence $sequence"
if grep -qx 'lob_resting_orders 0' "$m"; then fail "no recovered order is counted"; fi
want_healthy "$sequence"
stop_core

if grep -q "$secret" "$dir/out" "$dir/err"; then fail "secret in logs"; fi
test ! -s "$dir/err" || fail "stderr is not empty"
grep -q '"event":"started"' "$dir/out"
grep -q '"event":"stopped","signal":15' "$dir/out"
json='^\{"ts":"[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3}Z","level":"(info|warn|error)","event":"[a-z_]+"(,"[a-z_]+":("[^"\\]*"|-?[0-9]+))*\}$'
if grep -vE "$json" "$dir/out"; then fail "not a JSON log line (above)"; fi
keys='ts|level|event|version|symbol|event_log|address|port|signal|last_order_id|last_sequence'
keys="$keys|records|snapshot_record|cut_bytes|recovery_us|state_hash|what"
if grep -oE '"[a-z_]+":' "$dir/out" | tr -d '":' | sort -u | grep -vxE "$keys"; then
  fail "unexpected log key (above)"
fi
echo "$checked right on a new log and after a crash at sequence $sequence;" \
  "$(wc -l <"$dir/out") JSON log lines with known keys and no secret"
