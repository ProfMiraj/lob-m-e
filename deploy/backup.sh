#!/usr/bin/env bash
# Back up the stack's data and config into a new set DEST/<UTC stamp>/ (T26).
# Usage: deploy/backup.sh DEST
#   DEST: a directory outside the compose project. On the VM it is a staging
#   directory that the cron job then moves off-box with rclone (deploy/ORACLE.md);
#   in CI it is a stand-in directory under $RUNNER_TEMP.
# The set: core.tar.gz (event-log and snapshots volumes), ops.tar.gz (ops audit
# log volume), docker-compose.yml, Caddyfile, COMMIT (deployed git SHA), SHA256SUMS.
# deploy/.env is never copied: it is re-created by hand on recovery (ORACLE.md).
set -euo pipefail
umask 077  # the set holds the audit log: owner-only files and directories

stamp=$(date -u +%Y%m%dT%H%M%SZ)
mkdir -p "${1:?usage: backup.sh DEST}"
mkdir "$1/$stamp"  # no -p: never write into an existing set
set_dir=$(cd "$1/$stamp" && pwd)
cd "$(dirname "$0")"

# Pause the writers, so the event log and the snapshots are copied at one point in time. The core can
# stop in the middle of a write: a start on the copy cuts a last record that is not whole, and nobody
# got an answer for it (design-doc/02 6.4).
writers=()
while IFS= read -r service; do writers+=("$service"); done \
  < <(docker compose ps --status running --services | grep -xE 'core|ops' || true)
if ((${#writers[@]})); then
  docker compose pause "${writers[@]}"
  trap 'docker compose unpause "${writers[@]}"' EXIT
fi

# shortcut: tar runs in each service's own image, so the image needs sh and tar;
# when core or ops move to a distroless image, switch to a pinned helper image.
# Without the lock file of the event log: it is empty and belongs to the running core, not to the data.
docker compose run --rm --no-deps -T core tar -C /data --exclude='*.lock' -czf - event-log snapshots > "$set_dir/core.tar.gz"
docker compose run --rm --no-deps -T ops tar -C /data -czf - . > "$set_dir/ops.tar.gz"

cp docker-compose.yml Caddyfile "$set_dir/"
git rev-parse HEAD > "$set_dir/COMMIT"
(cd "$set_dir" && sha256sum core.tar.gz ops.tar.gz docker-compose.yml Caddyfile COMMIT > SHA256SUMS)
echo "backup set: $set_dir"
