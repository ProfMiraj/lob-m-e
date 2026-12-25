"""T28: overload and stale-data states are observable from the core's metrics."""
import json
import shutil
import socket
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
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
                             "ring_depth": 0, "last_sequence": 42, "error": None}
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
            "ring_depth": None, "last_sequence": None, "error": None}


@pytest.mark.parametrize("metric", [
    "lob_ring_depth", "lob_ring_capacity", "lob_last_sequence", "lob_batch_receipt_timestamp_seconds",
    "lob_last_overload_timestamp_seconds", "lob_metrics_timestamp_seconds"])
def test_a_metric_that_is_missing_or_no_number_is_not_healthy(metric):
    m = snapshot()
    unusable = {**UNUSABLE, "error": f"no usable value of {metric}"}
    for value in (float("nan"), float("inf")):
        assert health.check({**m, metric: value}, NOW) == unusable
    del m[metric]
    assert health.check(m, NOW) == unusable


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


@pytest.fixture
def core(monkeypatch):
    """core(reply): the health check asks a server that calls reply(handler). Gives its URL and the paths it got."""
    servers = []

    def start(reply):
        seen = []

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                seen.append(self.path)
                reply(self)

            def log_message(self, *args):
                pass

        server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        server.daemon_threads = True
        threading.Thread(target=server.serve_forever, args=(0.02,), daemon=True).start()
        servers.append(server)
        url = f"http://127.0.0.1:{server.server_port}"
        monkeypatch.setenv("LOB_CORE_URL", url)
        return url, seen

    yield start
    for server in servers:
        server.shutdown()
        server.server_close()


def answer(body, status=200, **headers):
    def reply(handler):
        handler.send_response(status)
        for name, value in {"Content-Length": len(body), **headers}.items():
            handler.send_header(name.replace("_", "-"), value)
        handler.end_headers()
        handler.wfile.write(body)
    return reply


def good():
    """A healthy core gives this. Each bad answer below has it too, so only the one fault can raise a state."""
    return text(at=int(time.time())).encode()


def test_the_metrics_come_from_the_core(core, capsys):
    _, seen = core(answer(good()))
    assert health.main([]) == 0
    r = json.loads(capsys.readouterr().out)
    assert r["ok"] and r["error"] is None and r["last_sequence"] == 42 and seen == ["/metrics"]


def cannot_judge(capsys, why):
    assert health.main([]) == 1
    out = capsys.readouterr().out
    r = json.loads(out)
    assert out.count("\n") == 1 and why in r["error"]
    assert r == {**UNUSABLE, "error": r["error"]}


@pytest.mark.parametrize("bad, why", [
    (lambda: answer(good(), 503), "status 503"),
    (lambda: answer(good(), 404), "status 404"),
    (lambda: answer(good()[:-1], Content_Length=len(good())), "cut"),  # in the last line: the number looks whole
    (lambda: answer(good()[:120], Content_Length=len(good())), "cut"),
    (lambda: answer(b""), "cut"),
    (lambda: answer(b"".join(good().splitlines(True)[:-1])), "lob_metrics_timestamp_seconds"),
    (lambda: answer(good() + b"# more\n" * (health.MAX_BYTES // 7)), f"over {health.MAX_BYTES} bytes"),
    (lambda: answer(b"<html>hello</html>\n" + good()), "line 1 "),
    (lambda: answer(good() + b"\xff\n"), "utf-8"),
    (lambda: lambda handler: None, "closed"),
], ids=["503", "404", "cut in the last line", "cut in the middle", "empty", "cut after a line", "too large",
        "another program", "no text", "no answer"])
def test_a_bad_answer_is_never_healthy(core, capsys, bad, why):
    core(bad())
    cannot_judge(capsys, why)


def test_a_redirect_is_not_followed(core, capsys):
    other, got = core(answer(good()))
    core(answer(b"", 302, Location=other + "/metrics"))
    cannot_judge(capsys, "status 302")
    assert got == []


@pytest.mark.parametrize("slow_part", ["headers", "body"])
def test_a_slow_answer_ends_at_the_deadline(core, capsys, monkeypatch, slow_part):
    def drip(handler):
        handler.send_response(200)
        if slow_part == "body":
            handler.end_headers()
        handler.flush_headers()
        try:
            for _ in range(60):  # a line now and then does not extend the time
                handler.wfile.write(b"# more\n" if slow_part == "body" else b"X-Fill: 1\r\n")
                handler.wfile.flush()
                time.sleep(0.05)
        except OSError:
            pass
    core(drip)
    monkeypatch.setattr(health, "TIMEOUT_S", 0.4)
    begin = time.monotonic()
    cannot_judge(capsys, "0.4 s")
    assert time.monotonic() - begin < 2


def test_a_core_that_is_down_is_not_healthy(capsys, monkeypatch):
    with socket.create_server(("127.0.0.1", 0)) as s:
        port = s.getsockname()[1]
    monkeypatch.setenv("LOB_CORE_URL", f"http://127.0.0.1:{port}")  # nobody listens there now
    cannot_judge(capsys, "refused")


@pytest.mark.parametrize("url", ["", "core:8080", "ftp://core", "http://:hunter2@", "http://hunter2:port"])
def test_a_bad_address_is_a_bad_argument(capsys, monkeypatch, url):
    monkeypatch.setenv("LOB_CORE_URL", url)
    with pytest.raises(SystemExit) as refused:
        health.main([])
    assert refused.value.code == 2
    out, err = capsys.readouterr()
    assert out == "" and "LOB_CORE_URL: the core URL must be http(s)://host[:port]" in err and "hunter2" not in err


def test_a_file_that_is_cut_is_not_healthy(tmp_path, capsys):
    f = tmp_path / "core.prom"
    f.write_bytes(good()[:-1])
    assert health.main(["--metrics", str(f)]) == 1
    assert "cut" in json.loads(capsys.readouterr().out)["error"]
