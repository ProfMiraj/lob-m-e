"""T30 tool contract: no mutation path, every call audited, works without an LLM."""
import io
import json
import os
import re
import resource
import stat
import subprocess
import sys
import threading
from pathlib import Path

import pytest

from lob_ops import mcp_server, tools
from lob_ops.gateway import CoreGateway

READ_METHODS = {"book", "events", "replay_status", "benchmark_summary"}


class FakeBackend:
    def __init__(self):
        self.calls = []

    def book(self, symbol, depth):
        self.calls.append(("book", symbol, depth))
        return {"symbol": symbol, "bids": [[35506, 10]], "asks": [[35507, 5]]}

    def events(self, **f):
        self.calls.append(("events", f))
        if f.get("order_id") == 7:
            return [{"type": "OrderRejected", "order_id": 7, "reason": "PriceCollar"}]
        return []

    def replay_status(self):
        return {"match": True}

    def benchmark_summary(self):
        return {"report": "none yet"}


@pytest.fixture
def audit(tmp_path, monkeypatch):
    p = tmp_path / "audit.log"
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", str(p))
    return lambda: [json.loads(l) for l in p.read_text().splitlines()]


ARGS = {"get_book": {"symbol": "VOD"}, "explain_reject": {"order_id": 7}, "search_events": {"account": 1},
        "replay_status": {}, "benchmark_summary": {}}


def test_no_tool_can_mutate():
    # The backend interface and the HTTP backend expose only read methods...
    proto = {m for m in vars(tools.Backend) if not m.startswith("_")}
    http = {m for m in vars(tools.HttpBackend) if not m.startswith("_")}
    assert proto == READ_METHODS and http == READ_METHODS
    assert tuple(tools.TOOLS) == tools.ALLOWED_TOOLS
    # ...and the only request the module can build is GET.
    src = Path(tools.__file__).read_text()
    assert re.findall(r"\bask\((.*?),", src) == ['"GET"'] and "http.client" not in src and "urllib.request" not in src


def test_http_backend_sends_get_only(monkeypatch):
    seen = []
    monkeypatch.setattr(tools, "ask", lambda method, base, path, seconds, size: seen.append((method, base + path))
                        or (200, b'{"events": [1]}'))
    be = tools.HttpBackend("http://core:8080")
    be.book("A/b?", 5), be.replay_status(), be.benchmark_summary()
    assert be.events(order_id=1, account=None) == [1]
    assert seen == [  # without Caddy's /api. The core does not serve the last three yet (#17)
        ("GET", "http://core:8080/book/A%2Fb%3F?depth=5"), ("GET", "http://core:8080/replay"),
        ("GET", "http://core:8080/benchmarks"), ("GET", "http://core:8080/events?order_id=1")]


def test_every_call_audited(audit):
    be = FakeBackend()
    for name, args in ARGS.items():
        tools.call(be, name, args, actor="tester")
    with pytest.raises(tools.ToolError):
        tools.call(be, "cancel_order", {"order_id": 1}, actor="tester")  # not allowlisted
    with pytest.raises(tools.ToolError):
        tools.call(be, "get_book", {"symbol": "VOD", "depth": 0}, actor="tester")  # invalid arg
    recs = audit()
    assert [r["tool"] for r in recs] == list(ARGS) + ["cancel_order", "get_book"]
    assert [r["outcome"] for r in recs][-2:] == ["denied", "invalid"]
    assert all(r["actor"] == "tester" and "ts" in r for r in recs)


def test_tools_work_without_llm(audit):
    be = FakeBackend()
    assert tools.call(be, "get_book", {"symbol": "VOD", "depth": 3})["bids"] == [[35506, 10]]
    assert tools.call(be, "explain_reject", {"order_id": 7})["reason"] == "PriceCollar"
    assert tools.call(be, "explain_reject", {"order_id": 8}) == {"order_id": 8, "rejected": False}
    assert "tick" in tools.call(be, "explain_reject", {"reason": "InvalidTick"})["explanation"]


def test_mcp_stdio_lists_and_calls_audited(audit):
    lines = [{"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18"}},
             {"jsonrpc": "2.0", "method": "notifications/initialized"},
             {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
             {"jsonrpc": "2.0", "id": 3, "method": "tools/call",
              "params": {"name": "get_book", "arguments": {"symbol": "VOD"}}},
             {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "amend_order", "arguments": {}}}]
    out = io.StringIO()
    mcp_server.serve(FakeBackend(), io.StringIO("\n".join(map(json.dumps, lines))), out)
    replies = [json.loads(l) for l in out.getvalue().splitlines()]
    assert [r["id"] for r in replies] == [1, 2, 3, 4]
    assert [t["name"] for t in replies[1]["result"]["tools"]] == list(tools.ALLOWED_TOOLS)
    assert replies[2]["result"]["isError"] is False and replies[3]["result"]["isError"] is True
    assert [r["outcome"] for r in audit()] == ["ok", "denied"]


def test_reason_codes_of_the_core_api_are_explained(audit):
    for reason in ("price_collar", "PriceCollar"):  # the API's form (docs/api.md) and the C++ enum's
        assert "fat-finger" in tools.call(FakeBackend(), "explain_reject", {"reason": reason})["explanation"]
    assert "Unknown" in tools.call(FakeBackend(), "explain_reject", {"reason": "no_such_reason"})["explanation"]


def test_every_core_reject_reason_explained():
    hdr = Path(__file__).resolve().parents[2] / "core/include/lob/model.hpp"
    body = re.search(r"enum class RejectReason[^{]*\{(.*?)\};", hdr.read_text(), re.S).group(1)
    names = re.findall(r"^\s*([A-Z]\w*)", body, re.M)
    assert names and set(names) <= set(tools.REJECT_EXPLANATIONS)


def test_malformed_calls_each_write_one_denied_or_invalid_line(audit):
    be = FakeBackend()
    for name, args in [(["get_book"], {}), ({"a": 1}, {}), ("get_book", ["VOD"]), ("get_book", {"sym": "VOD"})]:
        with pytest.raises(tools.ToolError):
            tools.call(be, name, args, actor="tester")
    assert [r["outcome"] for r in audit()] == ["denied", "denied", "invalid", "invalid"]


def test_mcp_malformed_requests_audited_and_server_survives(audit):
    lines = ['{"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": ["get_book"]}}',
             '{"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": ["get_book"]}',
             "5",
             '{"jsonrpc": "2.0", "id": 3, "method": "ping"}']
    out = io.StringIO()
    mcp_server.serve(FakeBackend(), io.StringIO("\n".join(lines)), out)
    replies = [json.loads(l) for l in out.getvalue().splitlines()]
    assert [r["result"]["isError"] for r in replies[:2]] == [True, True]
    assert replies[2]["error"]["code"] == -32600 and replies[3] == {"jsonrpc": "2.0", "id": 3, "result": {}}
    assert [r["outcome"] for r in audit()] == ["denied", "denied"]


def test_mcp_reads_only_strict_json(audit):
    lines = ['{"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "get_book", "arguments": {"symbol": NaN}}}',
             "[" * 100_000, '{"jsonrpc": "2.0", "id": 3, "method": "ping"}']
    out = io.StringIO()
    mcp_server.serve(FakeBackend(), io.StringIO("\n".join(lines)), out)
    replies = [json.loads(l) for l in out.getvalue().splitlines()]
    assert [r["error"]["code"] for r in replies[:2]] == [-32700, -32700] and replies[2]["result"] == {}


def test_the_mcp_server_makes_a_private_audit_log(tmp_path):
    call = {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "amend_order", "arguments": {}}}
    log = tmp_path / "audit.log"
    subprocess.run([sys.executable, "-m", "lob_ops.mcp_server"], cwd=Path(__file__).resolve().parents[1], text=True,
                   input=json.dumps(call), env={"PATH": os.environ["PATH"], "LOB_OPS_AUDIT_LOG": str(log)},
                   umask=0o022, check=True, capture_output=True, timeout=20)
    assert stat.filemode(log.stat().st_mode) == "-rw-------"


def test_oversized_args_audit_line_is_capped(audit):
    with pytest.raises(tools.ToolError):
        tools.call(FakeBackend(), "get_book", {"symbol": "X" * 5_000_000}, actor="tester")
    rec = audit()[-1]
    assert rec["outcome"] == "invalid" and rec["args"]["length"] > 5_000_000
    assert len(json.dumps(rec)) <= tools.AUDIT_MAX_BYTES
    for name in ("y" * 5_000_000, ["y" * 5_000_000]):
        with pytest.raises(tools.ToolError):
            tools.call(FakeBackend(), name, {}, actor="tester")
        rec = audit()[-1]
        assert rec["outcome"] == "denied" and "yyy" in rec["tool"] and re.search(r"\(50000\d\d characters\)", rec["tool"])
        assert len(json.dumps(rec)) <= tools.AUDIT_MAX_BYTES


@pytest.mark.parametrize("url", ["file:///etc/passwd", "core:8080", "http://", "http://core:port", "ftp://u:pw@core"])
def test_only_an_http_url_is_a_core(url):
    for client in (tools.HttpBackend, CoreGateway):
        with pytest.raises(ValueError) as e:
            client(url)
        assert str(e.value) == "the core URL must be http(s)://host[:port]"  # without the value: it can hold a password


def test_cap_replaces_only_oversized_fields(audit):
    with pytest.raises(tools.ToolError):
        tools.call(FakeBackend(), "get_book", {"symbol": "X" * 50_000}, actor="tester")
    rec = audit()[-1]
    assert rec["tool"] == "get_book" and rec["actor"] == "tester"  # short fields kept as-is
    assert rec["args"]["length"] > 50_000 and rec["args"]["head"].startswith('{"symbol": "XXX')
    with pytest.raises(tools.ToolError):
        tools.call(FakeBackend(), "nope", {}, actor="a" * 5_000_000)
    rec = audit()[-1]
    assert rec["actor"].startswith("aaa") and len(json.dumps(rec)) <= tools.AUDIT_MAX_BYTES


def test_the_audit_log_cannot_hold_a_number_that_is_not_json(audit, tmp_path):
    for bad in (float("nan"), float("inf"), 10 ** 5000):  # a caller inside the process: no parser stopped it
        with pytest.raises(tools.ToolError):
            tools.call(FakeBackend(), "get_book", {"symbol": bad}, actor="tester")
        assert audit()[-1]["args"] == {"head": "", "length": 0} and "ts" in audit()[-1]
    with (tmp_path / "audit.log").open("a") as f:
        f.write('{"by": "hand", "x": NaN}\n')
    assert tools.read_audit(1) == [{"unreadable": '{"by": "hand", "x": NaN}'}]


def test_threads_never_mix_audit_lines(audit):
    backend, actor = FakeBackend(), "a" * 9000  # longer than one buffer of a text file

    def work():
        for _ in range(20):
            tools.call(backend, "replay_status", {}, actor)

    threads = [threading.Thread(target=work) for _ in range(8)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert len(audit()) == 160  # audit() parses each line


def test_a_cut_audit_line_does_not_swallow_the_next_one(audit, tmp_path):
    (tmp_path / "audit.log").write_bytes(b'{"event": "cut by a cra')
    tools.call(FakeBackend(), "replay_status", {}, "tester")
    records = tools.read_audit(10)
    assert records[0]["tool"] == "replay_status" and records[1] == {"unreadable": '{"event": "cut by a cra'}


def test_a_line_that_the_disk_takes_only_in_part_is_an_error(audit, tmp_path):
    tools._audit({"n": 1})
    soft, hard = resource.getrlimit(resource.RLIMIT_FSIZE)
    resource.setrlimit(resource.RLIMIT_FSIZE, ((tmp_path / "audit.log").stat().st_size + 5, hard))  # a disk with 5 bytes
    try:
        with pytest.raises(OSError, match="not written completely"):
            tools._audit({"n": 2})
    finally:
        resource.setrlimit(resource.RLIMIT_FSIZE, (soft, hard))
    assert tools.read_audit(5) == [{"unreadable": '{"n":'}, {"n": 1}]


def test_read_audit_gives_the_last_records_newest_first(audit, monkeypatch):
    assert tools.read_audit(5) == []  # no log yet
    for i in range(10, 40):
        tools._audit({"n": i})
    assert [r["n"] for r in tools.read_audit(3)] == [39, 38, 37]
    monkeypatch.setattr(tools, "AUDIT_MAX_BYTES", len('{"n": 39}'))  # each line is at the cap: the window is exact
    assert [r["n"] for r in tools.read_audit(5)] == [39, 38, 37, 36, 35]


def test_read_audit_gives_the_longest_lines_whole(audit):
    longest = [json.dumps({"n": i, "x": "a" * (tools.AUDIT_MAX_BYTES - 17)}) for i in range(3)]
    assert {len(line) for line in longest} == {tools.AUDIT_MAX_BYTES}
    for line in longest:
        tools._append((line + "\n").encode())
    assert [r.get("n") for r in tools.read_audit(2)] == [2, 1]
