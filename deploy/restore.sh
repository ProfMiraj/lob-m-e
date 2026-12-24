#!/usr/bin/env bash
# Restore a backup set made by backup.sh into the stack's data volumes (T26).
# Usage: deploy/restore.sh SET_DIR   (SET_DIR = DEST/<UTC stamp>/ from backup.sh)
# It refuses a set whose checksums do not match, a stack that still has
# containers, and a volume that already holds data: it never overwrites data.
# Start the stack afterwards: docker compose up -d --wait
set -euo pipefail

set_dir=$(cd "${1:?usage: restore.sh SET_DIR}" && pwd)
cd "$(dirname "$0")"

(
  cd "$set_dir"
  # sha256sum -c checks only the files listed, so each file restore needs must have a line.
  for f in core.tar.gz ops.tar.gz COMMIT; do
    grep -Eq "^[0-9a-f]{64}  ${f//./\\.}\$" SHA256SUMS || { echo "restore: no checksum line for $f" >&2; exit 1; }
  done
  sha256sum --quiet --strict -c SHA256SUMS
)

if [ -n "$(docker compose ps -aq)" ]; then
  echo "restore: the stack still has containers; run 'docker compose down' first (without -v)" >&2
  exit 1
fi

# Each service's own image extracts its archive from stdin into its volumes
# (compose creates the volumes), after checking that they are empty.
extract='if [ -n "$(find "$@" -mindepth 1 | head -n 1)" ]; then
  echo "restore: volume not empty: $*" >&2; exit 1
fi
tar -C /data -xzf -'
docker compose run --rm --no-deps -T core sh -c "$extract" sh /data/event-log /data/snapshots < "$set_dir/core.tar.gz"
docker compose run --rm --no-deps -T ops sh -c "$extract" sh /data < "$set_dir/ops.tar.gz"

echo "restored $set_dir (backed up from commit $(cat "$set_dir/COMMIT")); start with: docker compose up -d --wait"
