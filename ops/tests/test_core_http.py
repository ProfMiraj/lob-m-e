"""The two clients of the core, one that reads and one that sends an approved action, against a core that behaves badly."""
import http.client
import json
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest

from lob_ops import tools
from lob_ops.gateway import CoreGateway

CANCEL = {"type": "cancel_order", "order_id": 1, "account": 3}
CANCELLED = {"sequence": 2, "reports": [{"kind": "cancelled", "order_id": 1}]}


@pytest.fixture
def serve():
    """serve(reply): a server that calls reply(handler) for each request. Gives its URL and the paths it got."""
    servers = []

    def start(reply):
        seen = []

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                seen.append(self.path)
                reply(self)

            do_DELETE = do_GET

            def log_message(self, *args):
                pass

        server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        server.daemon_threads = True
        threading.Thread(target=server.serve_forever, args=(0.02,), daemon=True).start()
        servers.append(server)
        return f"http://127.0.0.1:{server.server_port}", seen

    yield start
    for server in servers:
        server.shutdown()
        server.server_close()


def answer(body, status=200, **headers):
    def reply(handler):
        handler.send_response(status)
        for name, value in headers.items():
            handler.send_header(name, value)
        handler.end_headers()
        handler.wfile.write(body)
    return reply


def test_a_redirect_is_not_followed(serve):
    other, got = serve(answer(json.dumps({"events": [], **CANCELLED}).encode()))
    core, _ = serve(answer(b"", 302, Location=other + "/events"))
    with pytest.raises(ValueError, match="302"):
        tools.HttpBackend(core).events(order_id=1)
    assert CoreGateway(core).submit(CANCEL)["reason"] == "http_302"
    assert got == []


def test_a_deep_answer_is_not_used(serve):
    """Python reads 900 nested lists, but it cannot copy them: one such result in the queue would stop all of it."""
    def core(levels):  # of the whole answer: 3 are around each value below
        deep = b"[" * (levels - 3) + b"]" * (levels - 3)
        return serve(answer(b'{"events": [{"x": %s}], "reports": [{"kind": "cancelled", "order_id": 1, "x": %s}]}'
                            % (deep, deep)))[0]
    for levels in (21, 900):
        with pytest.raises(ValueError, match="nested"):
            tools.HttpBackend(core(levels)).events(order_id=1)
        result = CoreGateway(core(levels)).submit(CANCEL)
        assert (result["status"], result["reason"]) == ("unknown", "http_200") and "reports" not in result
    assert tools.HttpBackend(core(20)).events(order_id=1) and CoreGateway(core(20)).submit(CANCEL)["status"] == "accepted"


@pytest.mark.parametrize("url, address", [
    ("http://core", ("core", 80)), ("https://core", ("core", 443)), ("http://core:8080", ("core", 8080)),
    ("http://[fd00::5:9000]", ("fd00::5:9000", 80)), ("https://[::1]", ("::1", 443)), ("http://[::1]:8080", ("::1", 8080)),
])
def test_the_connection_goes_to_the_address_of_the_url(monkeypatch, url, address):
    """Without a port, http.client takes the last part of an IPv6 address for one."""
    seen = []

    def connect(where, *args):
        seen.append(where)
        raise ConnectionRefusedError
    monkeypatch.setattr(http.client.socket, "create_connection", connect)
    assert CoreGateway(url).submit(CANCEL)["reason"] == "ConnectionRefusedError"
    assert seen == [address]


def test_no_proxy_is_used(serve, monkeypatch):
    proxy, got = serve(answer(json.dumps({"events": [], **CANCELLED}).encode()))
    core, _ = serve(answer(b""))
    monkeypatch.setenv("http_proxy", proxy)
    with pytest.raises(ValueError):
        tools.HttpBackend(core).events(order_id=1)
    assert CoreGateway(core).submit(CANCEL)["reason"] == "http_200"
    assert got == []


@pytest.mark.parametrize("slow_part", ["headers", "body"])
def test_the_whole_answer_has_one_deadline(serve, slow_part):
    def drip(handler):
        handler.send_response(200)
        if slow_part == "body":
            handler.end_headers()
        handler.flush_headers()
        try:
            for _ in range(60):  # a byte now and then does not extend the time
                handler.wfile.write(b" " if slow_part == "body" else b"X-Fill: 1\r\n")
                handler.wfile.flush()
                time.sleep(0.05)
        except OSError:
            pass
    core, _ = serve(drip)
    begin = time.monotonic()
    with pytest.raises(TimeoutError):
        tools.HttpBackend(core, timeout=0.4).events(order_id=1)
    assert CoreGateway(core, timeout=0.4).submit(CANCEL)["reason"] == "TimeoutError"
    assert time.monotonic() - begin < 2


def test_an_answer_over_the_limit_is_not_used(serve, monkeypatch):
    """Spaces after the JSON: only the size is wrong."""
    core, _ = serve(answer(json.dumps({"events": [], **CANCELLED}).encode().ljust(70_000)))
    assert CoreGateway(core).submit(CANCEL)["reason"] == "TooLarge"  # its limit is 64 KiB
    assert tools.HttpBackend(core).events(order_id=1) == []
    monkeypatch.setattr(tools, "MAX_REPLY_BYTES", 69_999)
    with pytest.raises(http.client.HTTPException):
        tools.HttpBackend(core).events(order_id=1)


def test_the_time_for_a_send_is_5_seconds():
    """More than the 2 seconds that the core waits for a report (docs/api.md), and short enough for a person."""
    assert CoreGateway("http://core:8080").timeout == 5
