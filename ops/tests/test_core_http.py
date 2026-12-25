"""The two clients of the core, one that reads and one that sends an approved action, against a core that behaves badly."""
import http.client
import json
import time

import pytest
from core_stand_in import StandInCore, answer

from lob_ops import tools
from lob_ops.core_http import check_url, connect, send
from lob_ops.gateway import CoreGateway

CANCEL = {"type": "cancel_order", "order_id": 1, "account": 3}
CANCELLED = {"sequence": 2, "reports": [{"kind": "cancelled", "order_id": 1}]}


def test_a_connection_that_fails_shows_before_anything_is_sent():
    core = StandInCore()
    conn = connect(core.url + "/x/", 5)
    assert core.requests == []
    body = b'{"account": 3}'
    assert send(conn, "POST", core.url + "/x/", "/orders", 1000, body)[0] == 404
    ((method, path, got, headers),) = core.requests
    assert (method, path, got) == ("POST", "/x/orders", body)
    assert headers == {"Host": core.url[7:], "Accept-Encoding": "identity", "Content-Length": "14"}
    core.close()
    with pytest.raises(ConnectionRefusedError):
        connect(core.url, 5)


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


@pytest.mark.parametrize("url", [
    "http://my core:8080", "http://core ", "http://core:8080 ", "http://co\tre", "http://co\nre", "http://co\r\nre", "http://core\x00",
    "http://core\x7f", "http://core\u00a0", "http://core/a b", "http://core/a\tb", "http://core/a\nb", "http://core/\x1b",
    "http://core/\x85", "http://core/\u2003", "http://core/ \n",
    "http://a..b:8080", "http://.core", "http://core..", "http://" + "a" * 64, "http://a." + "b" * 64 + ".c",  # no name can look so
])
def test_a_core_url_with_white_space_a_control_character_or_a_wrong_host_is_refused(url):
    with pytest.raises(ValueError) as e:
        check_url(url)
    assert type(e.value) is ValueError and str(e.value) == "the core URL must be http(s)://host[:port]"  # and not the value


@pytest.mark.parametrize("host", ["core", "core.", "my_core", "a" * 63, "core.example.com", "127.0.0.1", "[::1]", "[::ffff:127.0.0.1]"])
def test_a_host_that_a_connection_can_use_is_accepted(host):
    check_url(f"http://{host}")
    check_url(f"http://{host}:8080/")


@pytest.mark.parametrize("end", ["\n", "\r\n", "/\n"])
def test_a_line_end_after_the_core_url_is_no_fault(serve, end):
    """As in a setting that comes from a file."""
    core, got = serve(answer(b'{"events": []}'))
    assert tools.HttpBackend(core + end).events(order_id=1) == [] and got == ["/events?order_id=1"]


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
