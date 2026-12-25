"""The order routes: the account of the token, and what each status says about the command. The login is in test_service.py."""
import json
import logging
import re
import threading
import time
from pathlib import Path

import pytest
from core_stand_in import StandInCore
from test_service import ALICE, BOB, CAROL, CANCEL, INCIDENT, Client, audit, core, start  # audit and core are fixtures

from lob_ops import orders, service

PEOPLE = f"alice:{ALICE}:2,bob:{BOB}:9,carol:{CAROL}"
NEW = {"symbol": "DEMO", "client_id": 7, "side": "buy", "type": "limit", "tif": "gtc", "price": "1.00", "quantity": 5}
COMMANDS = [("POST", "/api/orders", NEW)]
READS = [("GET", "/api/orders", None), ("GET", "/api/position", None)]
ROUTES = COMMANDS + READS


@pytest.fixture
def api(core, audit):
    """Order 1 is of account 3, which nobody has. Order 2 is of alice, order 3 of bob."""
    for account in (2, 9):
        core.answer("POST", "/orders", {}, json.dumps({**NEW, "account": account, "client_id": 1}).encode())
    server = start(core, PEOPLE)
    yield Client(server)
    server.shutdown()
    server.server_close()


def error(code, **more):
    return {"error": code, "message": "text", **more}


# What the core gets

def test_the_core_gets_the_account_of_the_token(api, core):
    def sent(*request, who):
        """What the core received for this request: method, path and JSON body."""
        core.requests.clear()
        assert api(*request, who=who)[0] == 200
        for _, _, body, headers in core.requests:  # nothing of the browser, and no token
            assert set(headers) == {"Host", "Accept-Encoding", *(["Content-Length"] if body else [])}
        return [(method, path, json.loads(body or "null")) for method, path, body, _ in core.requests]

    for who, account in (("alice", 2), ("bob", 9)):
        assert sent("GET", "/api/orders", who=who) == [("GET", f"/orders?account={account}", None)]
        assert sent("GET", "/api/position", who=who) == [("GET", f"/position?account={account}", None)]
        assert sent("POST", "/api/orders", NEW, who=who) == [("POST", "/orders", {**NEW, "account": account})]


@pytest.mark.parametrize("method, path, body", [
    *[(method, path, {**body, "account": account}) for method, path, body in COMMANDS if body for account in (2, 9, "2", None)],
    *[(method, path, json.dumps(body).encode().replace(b"{", b'{"\\u0061ccount": 2, ', 1)) for method, path, body in COMMANDS if body],
    *[(method, f"{path}{'&' if '?' in path else '?'}{query}", body) for method, path, body in ROUTES
      for query in ("account=2", "account=9", "%61ccount=2", "account", "x=1&account=2")],
])
def test_a_request_that_names_an_account_is_refused(api, core, method, path, body):
    status, answer, _ = api(method, path, body)
    assert (status, answer["error"]) == (400, "unknown_field") and core.requests == []


@pytest.mark.parametrize("method, path, body", [
    *[(method, path + query, body) for method, path, body in ROUTES if "?" not in path
      for query in ("?Account=2", "?symbol=DEMO", "?x", "?&", "?%2561ccount=2")],
])
def test_an_unknown_query_parameter_is_refused(api, core, method, path, body):
    status, answer, _ = api(method, path, body)
    assert (status, answer["error"]) == (400, "invalid_request") and core.requests == []


@pytest.mark.parametrize("body", [b"", b"[]", b"null", b"{", b"\xff", b'{"price": NaN}', b'{"quantity": 1e999}',
                                  b'{"side": "buy", "side": "sell"}', b'{"side": ["buy"]}', b'{"side": {"account": 9}}',
                                  b'{"side": ' + b"[" * 985 + b"]" * 985 + b"}", b"[" * 4000])
def test_a_body_that_is_not_one_flat_json_object_is_refused(api, core, body):
    for method, path, fields in COMMANDS:
        if fields:
            status, answer, _ = api(method, path, body)
            assert (status, answer["error"]) == (400, "invalid_request") and core.requests == []


@pytest.mark.parametrize("number", [
    "1", "0", "-0", "-1", "9007199254740991", "9007199254740993", "18446744073709551616", "1" * 400,  # exact in the core
    "1.0", "1.00000000000000000001", "1e2", "1E2", "1e22", "-0.0", "0.1e1", "100000000000000000000.0", "1e-9"])  # refused there
def test_a_number_keeps_its_meaning_for_the_core(api, core, number):
    """The core takes only whole numbers without a point and an exponent, so a number must not lose or get one."""
    core.fault = (400, json.dumps(error("invalid_number")).encode())
    for method, path, fields in COMMANDS:
        if fields:
            api(method, path, json.dumps({**fields, "quantity": "N"}).replace('"N"', number).encode())
            sent = re.search(rb'"quantity": ([^,}]+)', core.requests[-1][2])[1].decode()
            assert bool(re.fullmatch("-?[0-9]+", sent)) == bool(re.fullmatch("-?[0-9]+", number))
            assert (int(sent) == int(number)) if sent.lstrip("-").isdigit() else float(sent) == float(number)


# Who

def test_nothing_gets_to_the_core_without_a_person_and_an_account(api, core, audit):
    for method, path, body in ROUTES:
        for headers in ({}, {"Authorization": "Bearer " + "x" * 40}):
            status, answer, got = api(method, path, body, who=None, headers=headers)
            assert (status, answer["error"], got["WWW-Authenticate"]) == (401, "unauthorized", "Bearer")
        status, answer, _ = api(method, path, body, who="carol")
        assert (status, answer["error"]) == (403, "no_account")
    server = start(core, "")
    for method, path, body in ROUTES:
        assert Client(server)(method, path, body)[1]["error"] == "auth_not_configured"
    server.shutdown()
    server.server_close()
    assert core.requests == [] and audit() == ""


def test_other_methods_and_paths_are_refused(api, core):
    for path, allow in (("/api/orders", "GET, POST"), ("/api/position", "GET")):
        for method in ("PUT", "OPTIONS", "get", "PATCH", "DELETE"):
            status, answer, headers = api(method, path)
            assert (status, answer["error"], headers["Allow"]) == (405, "method_not_allowed", allow)
    for path in ("/api", "/api/", "/api/orders/", "/api/position/", "/api/book/DEMO", "/api/events", "/orders", "/api/orders/2/x"):
        assert api("GET", path)[1]["error"] == "not_found"
    assert core.requests == []


def raw(method, path, *lines):
    return "\r\n".join([f"{method} {path} HTTP/1.1", "Host: x", f"Authorization: Bearer {ALICE}", *lines, "", ""]).encode()


def test_an_order_body_over_4096_bytes_is_refused_before_it_is_read(api, core):
    for method, path, fields in COMMANDS:
        if fields:
            begin = time.monotonic()
            answer = api.raw(raw(method, path, "Content-Length: 4097"))  # no body follows, and the answer does not wait for one
            assert answer.startswith(b"HTTP/1.0 413 ") and b'"body_too_large"' in answer and time.monotonic() - begin < 3
            assert core.requests == []
            assert api(method, path, json.dumps(fields).encode().ljust(4096))[0] == 200  # exactly at the limit
            core.requests.clear()


# What comes back

ANSWERS = [
    (200, {"sequence": 9007199254740993, "reports": [{"kind": "accepted", "order_id": 18446744073709551615, "price": "1.00"}]}),
    (400, error("duplicate_client_order_id")), (400, error("unknown_field")), (404, error("unknown_order", sequence=4, reports=[])),
    (422, error("risk_limit", sequence=4, reports=[{"kind": "rejected", "reason": "risk_limit"}])), (429, error("rate_limited")),
    (500, error("internal_error")), (503, error("too_many_open_orders")), (503, error("too_many_connections")),
    (504, error("report_timeout", sequence=4))]


@pytest.mark.parametrize("answer", ANSWERS, ids=lambda answer: f"{answer[0]} {answer[1].get('error')}")
def test_the_answer_of_the_core_passes_on_unchanged(api, core, answer):
    fault = answer[0], json.dumps(answer[1]).encode()
    core.fault = fault
    for command in COMMANDS:
        assert api(*command)[:2] == answer
    assert len(core.commands) == len(COMMANDS)
    core.read_fault = fault
    for read in READS:
        assert api(*read)[:2] == answer


CLEAR = json.dumps(ANSWERS[0][1]).encode()
NOT_CLEAR = {
    "it closes the connection": "drop",
    "half an answer": b"HTTP/1.1 200 \r\nContent-Length: %d\r\n\r\n%s" % (len(CLEAR), CLEAR[:40]),
    "half of the headers": b"HTTP/1.1 200 \r\nContent-Le", "no HTTP": b"\x16\x03\x01\r\n\r\n",
    "not JSON": (200, b"<html>"), "an empty body": (200, b""), "a list": (200, b"[]"), "NaN": (200, b'{"reports": [NaN]}'),
    "nested too deep": (200, b'{"reports": ' + b"[" * 900 + b"]" * 900 + b"}"), "too large": (200, CLEAR.ljust(5 * 1024 * 1024)),
    "a refusal without a code": (404, b"{}"), "a code that is no text": (503, b'{"error": 5}'), "a page": (503, b"<html>"),
    "100 and no more": b"HTTP/1.1 100 \r\n\r\n",
    **{f"status {status}": (status, json.dumps(error("x", reports=[])).encode())
       for status in (101, 199, 201, 204, 206, 301, 302, 304, 401, 402, 418, 499, 501, 502, 599, 999)},
}


@pytest.mark.parametrize("fault", NOT_CLEAR.values(), ids=NOT_CLEAR)
def test_a_command_without_a_clear_answer_is_a_504_and_goes_out_one_time(api, core, fault):
    core.fault = fault
    for n, command in enumerate(COMMANDS, 1):
        status, answer, _ = api(*command)
        assert (status, answer["error"]) == (504, "result_unknown") and len(core.commands) == n


@pytest.mark.parametrize("fault", NOT_CLEAR.values(), ids=NOT_CLEAR)
def test_a_read_without_a_clear_answer_is_a_503(api, core, fault):
    core.read_fault = fault
    for read in READS:
        status, answer, _ = api(*read)
        assert (status, answer["error"]) == (503, "core_unavailable")


def test_a_200_without_reports_is_no_answer_to_a_command(api, core):
    core.fault = (200, b'{"status": "ok"}')
    for command in COMMANDS:
        assert api(*command)[1]["error"] == "result_unknown"


def test_no_connection_to_the_core_is_a_503(api, core, monkeypatch):
    core.close()
    for route in ROUTES:
        status, answer, _ = api(*route)
        assert (status, answer["error"]) == (503, "core_unavailable")

    def slow(*args):
        raise TimeoutError
    monkeypatch.setattr(orders, "connect", slow)
    for route in ROUTES:
        assert api(*route)[1]["error"] == "core_unavailable"


def test_the_known_statuses_are_those_of_the_contract_of_the_core():
    text = (Path(__file__).resolve().parents[2] / "docs" / "api.md").read_text(encoding="utf-8")
    assert orders.STATUSES == {200, *map(int, re.findall(r"^\| ([0-9]{3}) \| ", text, re.M))}


# Time

def together(calls):
    """Runs them at the same time. Gives their results."""
    results = [None] * len(calls)

    def run(i):
        results[i] = calls[i]()
    threads = [threading.Thread(target=run, args=(i,)) for i in range(len(calls))]
    for t in threads:
        t.start()
    for t in threads:
        t.join(20)
    return results


def test_a_core_that_never_answers_gets_an_answer_in_time(api, core):
    """The page waits 10 seconds for a command and 3 for a read (frontend/src/api.ts, frontend/src/trade.ts)."""
    assert 2 * orders.READ_SECONDS + 2 * orders.SEND_SECONDS < 9 and 2 * orders.READ_SECONDS < 2.5  # connection and answer
    assert orders.SEND_SECONDS > 2  # the core waits this long for a report, and then says so itself
    core.fault = core.read_fault = "hang"

    def timed(route):
        begin = time.monotonic()
        return api(*route)[1]["error"], time.monotonic() - begin
    results = together([lambda route=route: timed(route) for route in ROUTES])
    for (method, path, _), (code, seconds) in zip(ROUTES, results):
        read = method != "POST"  # an amend and a cancel begin with a read
        assert (code, seconds < (3 if read else 10)) == ("core_unavailable" if read else "result_unknown", True), (method, path)


def test_a_core_that_never_answers_does_not_keep_the_places(api, core, monkeypatch):
    monkeypatch.setattr(orders, "SEND_SECONDS", 0.5)
    core.fault = "hang"
    server = api.server
    calls = [lambda: api("POST", "/api/orders", NEW)[0]] * service.MAX_CONNECTIONS
    assert together(calls) == [504] * service.MAX_CONNECTIONS and len(core.commands) == service.MAX_CONNECTIONS
    end = time.monotonic() + 3
    while server._slots._value < service.MAX_CONNECTIONS and time.monotonic() < end:
        time.sleep(0.01)
    assert server._slots._value == service.MAX_CONNECTIONS


def test_an_order_does_not_wait_for_the_approval_queue(api, tmp_path, monkeypatch):
    """A model that does not answer, a step that holds the lock, and an audit log that nobody can write."""
    in_model, go_on = threading.Event(), threading.Event()

    class Slow:
        def write(self, trigger, evidence):
            in_model.set()
            go_on.wait(20)
            return "t", "s"
    monkeypatch.setattr(api.queue, "drafter", Slow())
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", str(tmp_path))  # a folder
    proposal = threading.Thread(target=lambda: api("POST", "/ops-api/proposals", INCIDENT))
    proposal.start()
    try:
        assert in_model.wait(5)
        with api.queue._lock:
            for route in ROUTES:
                assert api(*route)[0] == 200
    finally:
        go_on.set()
        proposal.join(5)


# Secrets

def test_no_token_in_a_log_an_answer_or_a_request_to_the_core(api, core, audit, caplog, capfd):
    caplog.set_level(logging.DEBUG)
    answers = [api(*route) for route in ROUTES]
    for fault in ((422, b'{"error": "risk_limit"}'), "drop"):
        core.fault = core.read_fault = fault
        answers += [api(*route) for route in ROUTES]
    core.close()
    answers += [api(*route) for route in ROUTES] + [api("GET", "/api/orders", who="carol")]
    seen = repr([(status, body, list(headers.items())) for status, body, headers in answers])
    assert "a" * 20 not in seen + repr(core.requests) + audit() + caplog.text + repr(capfd.readouterr())
