"""T28: overload and stale-data states are observable from the core's metrics."""
from lob_ops import health

NOW = 1_767_225_600


def snapshot(depth=0, at=NOW, last_report=NOW - 3600, last_overload=0, cap=4096):
    return health.parse(f"""# TYPE lob_ring_depth gauge
lob_rejects_total{{source="gateway",reason="Overload"}} 3
lob_ring_depth {depth}
lob_ring_capacity {cap}
lob_last_sequence 42
lob_last_report_timestamp_seconds {last_report}
lob_last_overload_timestamp_seconds {last_overload}
lob_metrics_timestamp_seconds {at}
""")


def test_quiet_core_is_ok():
    r = health.check(snapshot(), NOW)
    assert r["ok"] and r == {"ok": True, "stale": False, "overload": False, "disk": None, "backup": None,
                             "ring_depth": 0, "last_sequence": 42}
    assert snapshot()['lob_rejects_total{source="gateway",reason="Overload"}'] == 3


def test_stale_states():
    assert health.check(snapshot(at=NOW - 11), NOW)["stale"]  # the core stopped writing
    assert health.check(snapshot(depth=5), NOW)["stale"]  # commands wait, nothing reported for an hour
    assert not health.check(snapshot(depth=5, last_report=NOW - 2), NOW)["stale"]
    assert health.check(None, NOW) == {"ok": False, "stale": True, "overload": None, "disk": None,
                                       "backup": None, "ring_depth": None, "last_sequence": None}


def test_overload_states():
    assert health.check(snapshot(depth=3687, last_report=NOW), NOW)["overload"]  # 90% of 4096
    assert health.check(snapshot(last_overload=NOW - 30), NOW)["overload"]
    assert not health.check(snapshot(last_overload=NOW - 61), NOW)["overload"]


def test_disk_and_backup_states():
    r = health.check(snapshot(), NOW, disk_used=0.95, backup_age=27 * 3600)
    assert not r["ok"] and r["disk"] and r["backup"]
    assert health.check(snapshot(), NOW, disk_used=0.5, backup_age=3600)["ok"]


def test_cli_exit_code(tmp_path):
    f = tmp_path / "core.prom"
    f.write_text("lob_metrics_timestamp_seconds 0\n")
    assert health.main(["--metrics", str(f)]) == 1
    assert health.main(["--metrics", str(tmp_path / "missing")]) == 1
