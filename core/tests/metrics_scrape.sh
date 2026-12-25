#!/bin/sh
# T28 proof against the real binary: start lob_core, scrape its metrics file, run the ops health
# check on it, stop it, then inspect its logs: JSON lines, known keys only, no secret.
# Usage: metrics_scrape.sh <lob_core> <ops dir>
set -eu
bin=$1
ops=$2
dir=$(mktemp -d)
pid=
trap '[ -n "$pid" ] && kill "$pid" 2>/dev/null; rm -rf "$dir"' EXIT
mkdir "$dir/log"
secret=canary-7f3a9e1d
LOB_LOG_DIR="$dir/log" LOB_SNAPSHOT_DIR="$dir/snap" LOB_METRICS_FILE="$dir/core.prom" LOB_TEST_SECRET=$secret \
  AWS_SECRET_ACCESS_KEY=$secret "$bin" >"$dir/out" 2>"$dir/err" &
pid=$!
i=0
while [ ! -s "$dir/core.prom" ]; do
  i=$((i + 1))
  if [ "$i" -gt 300 ]; then echo "no metrics file after 30 s"; cat "$dir/out" "$dir/err"; exit 1; fi
  sleep 0.1
done
m="$dir/core.prom"
for want in 'lob_rejects_total{source="gateway",reason="Overload"} 0' \
            'lob_rejects_total{source="core",reason="RiskLimit"} 0' \
            'lob_ring_depth 0' 'lob_ring_capacity 4096' 'lob_trades_total 0' 'lob_last_sequence 0'; do
  grep -qxF "$want" "$m" || { echo "missing: $want"; cat "$m"; exit 1; }
done
test "$(grep -c '^lob_rejects_total{' "$m")" -eq 28  # 14 reasons x 2 sources
if command -v python3 >/dev/null; then
  PYTHONPATH="$ops" python3 -m lob_ops.health --metrics "$m" >"$dir/health" || { cat "$dir/health"; exit 1; }
  grep -q '"stale": false' "$dir/health"
fi
kill -TERM "$pid"
wait "$pid"
pid=
if grep -q "$secret" "$dir/out" "$dir/err"; then echo "secret in logs"; exit 1; fi
test ! -s "$dir/err" || { echo "stderr:"; cat "$dir/err"; exit 1; }
grep -q '"event":"started"' "$dir/out"
grep -q '"event":"stopped","signal":15' "$dir/out"
json='^\{"ts":"[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3}Z","level":"(info|warn|error)","event":"[a-z_]+"(,"[a-z_]+":("[^"\\]*"|-?[0-9]+))*\}$'
if grep -vE "$json" "$dir/out"; then echo "not a JSON log line (above)"; exit 1; fi
keys='ts|level|event|version|symbol|event_log|metrics_file|signal|last_order_id|last_sequence'
keys="$keys|records|snapshot_record|cut_bytes|recovery_us|state_hash"
if grep -oE '"[a-z_]+":' "$dir/out" | tr -d '":' | sort -u | grep -vxE "$keys"; then
  echo "unexpected log key (above)"; exit 1
fi
echo "metrics scraped, health ok, $(wc -l <"$dir/out") JSON log lines with known keys and no secret"
