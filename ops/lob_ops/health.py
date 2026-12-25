"""Ops health check (T28): stale, overload, disk and backup states from the core's metrics.

Asks the core at $LOB_CORE_URL for GET /metrics (or reads a saved answer from a file), prints one
JSON line of states and exits 1 if any state is raised. "error" says why there is nothing to judge.
A bad argument or address exits 2, with no JSON line. Stdlib only.

    LOB_CORE_URL=http://core:8080 python -m lob_ops.health [--metrics FILE] [--disk PATH] [--backup-age SECONDS]

stale:    there are no usable metrics (the core is down, too slow or answers with an error, the
          text is cut or too large, or one of the REQUIRED metrics is missing or not a number),
          they are over STALE_S old (a saved file, or two clocks that differ), or the batch in
          work holds a command that came in over STALE_S ago (the matching thread is stuck, for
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
import http.client
import json
import math
import os
import shutil
import sys
import time
from pathlib import Path

from lob_ops import core_http

TIMEOUT_S = 3  # for the connection, and again for the whole answer
MAX_BYTES = 1_000_000  # the text has a few thousand
STALE_S = 10
OVERLOAD_WINDOW_S = 60
RING_HIGH = 0.9
DISK_HIGH = 0.9
BACKUP_MAX_S = 26 * 3600  # daily backups plus two hours of slack
REQUIRED = ("lob_ring_depth", "lob_ring_capacity", "lob_last_sequence",
            "lob_batch_receipt_timestamp_seconds", "lob_last_overload_timestamp_seconds",
            "lob_metrics_timestamp_seconds")


def parse(text: str) -> dict[str, float]:
    """Sample lines only: {'name{labels}': value}. Raises ValueError."""
    if not text.endswith("\n"):  # as the format demands: a number that is cut can look like another one
        raise ValueError("the metrics text is empty or cut")
    out: dict[str, float] = {}
    for n, line in enumerate(text.splitlines(), 1):
        if line and not line.startswith("#"):
            key, _, value = line.rpartition(" ")
            try:
                out[key] = float(value)
            except ValueError:
                raise ValueError(f"line {n} is not a metric") from None
    return out


def fetch(core_url: str) -> str:
    """The text of GET /metrics. Raises OSError, HTTPException or ValueError."""
    status, body = core_http.ask("GET", core_url, "/metrics", TIMEOUT_S, MAX_BYTES)
    if status != 200:
        raise ValueError(f"the core answered with status {status}")
    return body.decode("utf-8")


def check(m: dict[str, float] | None, now: float, disk_used: float | None = None,
          backup_age: float | None = None, error: str | None = None) -> dict:
    """error: why there are no metrics (m is None)."""
    bad = [k for k in REQUIRED if m is not None and not math.isfinite(m.get(k, math.nan))]
    if bad:  # another program's text, a cut one or an older core
        m, error = None, f"no usable value of {bad[0]}"
    if m is None:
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
            "last_sequence": None if m is None else m.get("lob_last_sequence"), "error": error}


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(prog="python -m lob_ops.health")
    ap.add_argument("--metrics", metavar="FILE", help="a saved answer of GET /metrics, instead of the core")
    ap.add_argument("--disk", help="a path on the filesystem to check, e.g. the event log volume")
    ap.add_argument("--backup-age", type=float, help="seconds since the last good backup")
    a = ap.parse_args(argv)
    if a.disk == "":  # for example an unset variable in a cron line
        ap.error("--disk is empty")
    if a.backup_age is not None and not 0 <= a.backup_age < math.inf:  # NaN too
        ap.error("--backup-age must be a finite number, 0 or more")
    core_url = os.environ.get("LOB_CORE_URL", "http://core:8080")
    if a.metrics is None:
        try:
            core_http.check_url(core_url)
        except ValueError as e:
            ap.error(f"LOB_CORE_URL: {e}")
    m = error = None
    try:
        m = parse(fetch(core_url) if a.metrics is None else Path(a.metrics).read_text(encoding="utf-8"))
    except TimeoutError:
        error = f"no whole answer from the core in {TIMEOUT_S} s"
    except (OSError, http.client.HTTPException, ValueError) as e:
        error = str(e) or type(e).__name__
    disk = None
    if a.disk is not None:
        try:
            u = shutil.disk_usage(a.disk)
            disk = u.used / u.total
        except (OSError, ZeroDivisionError):  # a volume that is not mounted; /proc has no size
            disk = 1.0
    result = check(m, time.time(), disk, a.backup_age, error)
    print(json.dumps(result, sort_keys=True))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
