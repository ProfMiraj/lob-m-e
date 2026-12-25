"""Ops health check (T28): stale, overload, disk and backup states from the core's metrics.

Reads a Prometheus text snapshot of the core (lob_core writes one to $LOB_METRICS_FILE every
second; the API's GET /metrics gives the same text, but no server listens until T17 part 2),
prints one JSON line of states and exits 1 if any state is raised. A bad argument exits 2, with
no JSON line. Stdlib only.

    python -m lob_ops.health [--metrics FILE] [--disk PATH] [--backup-age SECONDS]

stale:    there is no snapshot, one of the REQUIRED metrics is missing or not a number, the
          snapshot is over STALE_S old (the core stopped writing it), or the batch in work
          holds a command that came in over STALE_S ago (the matching thread is stuck, for
          example in the log commit, or it is that far behind). A time over STALE_S in the
          future is as bad as an old one.
overload: the ring is at RING_HIGH of its capacity, or an Overload reject in the last
          OVERLOAD_WINDOW_S.
disk:     the filesystem holding PATH is DISK_HIGH full, or it cannot be read (null without
          --disk).
backup:   the last good backup is older than BACKUP_MAX_S (null without --backup-age).
"""
from __future__ import annotations

import argparse
import json
import math
import os
import shutil
import sys
import time

STALE_S = 10
OVERLOAD_WINDOW_S = 60
RING_HIGH = 0.9
DISK_HIGH = 0.9
BACKUP_MAX_S = 26 * 3600  # daily backups plus two hours of slack
REQUIRED = ("lob_ring_depth", "lob_ring_capacity", "lob_last_sequence",
            "lob_batch_receipt_timestamp_seconds", "lob_last_overload_timestamp_seconds",
            "lob_metrics_timestamp_seconds")


def parse(text: str) -> dict[str, float]:
    """Sample lines only: {'name{labels}': value}."""
    out: dict[str, float] = {}
    for line in text.splitlines():
        if line and not line.startswith("#"):
            key, _, value = line.rpartition(" ")
            out[key] = float(value)
    return out


def check(m: dict[str, float] | None, now: float, disk_used: float | None = None,
          backup_age: float | None = None) -> dict:
    if m is not None and not all(math.isfinite(m.get(k, math.nan)) for k in REQUIRED):
        m = None  # not usable: another program's text, a cut file or an older core
    if m is None:  # no snapshot at all: the core is down or never wrote one
        states = {"stale": True, "overload": None}
    else:
        receipt = m["lob_batch_receipt_timestamp_seconds"]  # 0: no batch in work
        states = {
            "stale": abs(now - m["lob_metrics_timestamp_seconds"]) > STALE_S
            or (receipt != 0 and abs(now - receipt) > STALE_S),
            "overload": m["lob_ring_depth"] >= RING_HIGH * m["lob_ring_capacity"]
            or now - m["lob_last_overload_timestamp_seconds"] < OVERLOAD_WINDOW_S,
        }
    states["disk"] = None if disk_used is None else disk_used >= DISK_HIGH
    states["backup"] = None if backup_age is None else backup_age > BACKUP_MAX_S
    return {"ok": not any(states.values()), **states,
            "ring_depth": None if m is None else m.get("lob_ring_depth"),
            "last_sequence": None if m is None else m.get("lob_last_sequence")}


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(prog="python -m lob_ops.health")
    ap.add_argument("--metrics", default=os.environ.get("LOB_CORE_METRICS", "core.prom"))
    ap.add_argument("--disk", help="a path on the filesystem to check, e.g. the event log volume")
    ap.add_argument("--backup-age", type=float, help="seconds since the last good backup")
    a = ap.parse_args(argv)
    if a.disk == "":  # for example an unset variable in a cron line
        ap.error("--disk is empty")
    if a.backup_age is not None and not 0 <= a.backup_age < math.inf:  # NaN too
        ap.error("--backup-age must be a finite number, 0 or more")
    try:
        with open(a.metrics, encoding="utf-8") as f:
            m = parse(f.read())
    except (OSError, ValueError):
        m = None
    disk = None
    if a.disk is not None:
        try:
            u = shutil.disk_usage(a.disk)
            disk = u.used / u.total
        except (OSError, ZeroDivisionError):  # a volume that is not mounted; /proc has no size
            disk = 1.0
    result = check(m, time.time(), disk, a.backup_age)
    print(json.dumps(result, sort_keys=True))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
