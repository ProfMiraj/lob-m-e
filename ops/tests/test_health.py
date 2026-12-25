"""T28: overload and stale-data states are observable from the core's metrics."""
import json
import shutil
import time
from types import SimpleNamespace

import pytest

from lob_ops import health

NOW = 1_767_225_600


def text(depth=0, at=NOW, batch_receipt=0, last_overload=0, cap=4096):
    return f"""# TYPE lob_ring_depth gauge
lob_rejects_total{{source="gateway",reason="Overload"}} 3
lob_ring_depth {depth}
lob_ring_capacity {cap}
lob_last_sequence 42
lob_batch_receipt_timestamp_seconds {batch_receipt}
lob_last_overload_timestamp_seconds {last_overload}
lob_metrics_timestamp_seconds {at}
"""


def snapshot(**values):
    return health.parse(text(**values))


def test_quiet_core_is_ok():
    r = health.check(snapshot(), NOW)
    assert r["ok"] and r == {"ok": True, "stale": False, "overload": False, "disk": None, "backup": None,
                             "ring_depth": 0, "last_sequence": 42}
    assert snapshot()['lob_rejects_total{source="gateway",reason="Overload"}'] == 3


def test_stale_states():
    assert health.check(snapshot(at=NOW - 11), NOW)["stale"]  # the core stopped writing
    # A command without a report for 11 s. The ring can be empty: a batch leaves it before the commit.
    assert health.check(snapshot(batch_receipt=NOW - 11), NOW)["stale"]
    assert not health.check(snapshot(depth=5, batch_receipt=NOW - 2), NOW)["stale"]
    # The first commands after a quiet hour wait in the ring for a moment.
    assert not health.check(snapshot(depth=5), NOW)["stale"]
    assert health.check(None, NOW) == UNUSABLE


UNUSABLE = {"ok": False, "stale": True, "overload": None, "disk": None, "backup": None,
            "ring_depth": None, "last_sequence": None}


@pytest.mark.parametrize("metric", [
    "lob_ring_depth", "lob_ring_capacity", "lob_last_sequence", "lob_batch_receipt_timestamp_seconds",
    "lob_last_overload_timestamp_seconds", "lob_metrics_timestamp_seconds"])
def test_a_metric_that_is_missing_or_no_number_is_not_healthy(metric):
    m = snapshot()
    for value in (float("nan"), float("inf")):
        assert health.check({**m, metric: value}, NOW) == UNUSABLE
    del m[metric]
    assert health.check(m, NOW) == UNUSABLE


def test_impossible_values_are_not_healthy():
    assert health.check(snapshot(at=NOW + 3600), NOW)["stale"]
    assert not health.check(snapshot(at=NOW + 1), NOW)["stale"]  # two clocks differ a little
    assert health.check(snapshot(batch_receipt=NOW + 3600), NOW)["stale"]
    assert health.check(snapshot(cap=0), NOW)["overload"]


def test_overload_states():
    assert health.check(snapshot(depth=3687), NOW)["overload"]  # 90% of 4096
    assert health.check(snapshot(last_overload=NOW - 30), NOW)["overload"]
    assert not health.check(snapshot(last_overload=NOW - 61), NOW)["overload"]


def test_disk_and_backup_states():
    r = health.check(snapshot(), NOW, disk_used=0.95, backup_age=27 * 3600)
    assert not r["ok"] and r["disk"] and r["backup"]
    assert health.check(snapshot(), NOW, disk_used=0.5, backup_age=3600)["ok"]


def test_cli_reports_a_missing_disk(tmp_path, capsys):
    assert health.main(["--metrics", str(tmp_path / "none"), "--disk", str(tmp_path / "none")]) == 1
    assert json.loads(capsys.readouterr().out)["disk"] is True


def test_cli_reports_a_filesystem_without_a_size(tmp_path, capsys, monkeypatch):
    f = tmp_path / "core.prom"
    f.write_text(text(at=int(time.time())))
    # As /proc on Linux.
    monkeypatch.setattr(shutil, "disk_usage", lambda path: SimpleNamespace(total=0, used=0, free=0))
    assert health.main(["--metrics", str(f), "--disk", "/proc"]) == 1
    r = json.loads(capsys.readouterr().out)
    assert r["disk"] is True and r["stale"] is False


@pytest.mark.parametrize("bad", [["--disk", ""], ["--backup-age", "nan"], ["--backup-age", "inf"],
                                 ["--backup-age", "-5"]])
def test_cli_refuses_a_bad_argument(tmp_path, bad):
    f = tmp_path / "core.prom"
    f.write_text(text(at=int(time.time())))
    assert health.main(["--metrics", str(f)]) == 0
    with pytest.raises(SystemExit) as refused:
        health.main(["--metrics", str(f), *bad])
    assert refused.value.code == 2


def test_cli_exit_code(tmp_path):
    f = tmp_path / "core.prom"
    f.write_text("lob_metrics_timestamp_seconds 0\n")
    assert health.main(["--metrics", str(f)]) == 1
    assert health.main(["--metrics", str(tmp_path / "missing")]) == 1
