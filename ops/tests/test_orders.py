"""The order routes: the account of the token, the owner check, and what each status says about the command."""
import json
import logging
import re
import socket
import threading
import time
from pathlib import Path

import pytest
from core_stand_in import StandInCore
from test_service import ALICE, BOB, CAROL, CANCEL, INCIDENT, Client, audit, core, start  # audit and core are fixtures

from lob_ops import orders, service

PEOPLE = f"alice:{ALICE}:2,bob:{BOB}:9,carol:{CAROL}"
NEW = {"symbol": "DEMO", "client_id": 7, "side": "buy", "type": "limit", "tif": "gtc", "price": "1.00", "quantity": 5}
AMEND = {"symbol": "DEMO", "price": "1.01", "quantity": 4}
COMMANDS = [("POST", "/api/orders", NEW), ("PATCH", "/api/orders/2", AMEND),
            ("DELETE", "/api/orders/2?symbol=DEMO", None)]
READS = [("GET", "/api/orders", None), ("GET", "/api/position", None)]
ROUTES = COMMANDS + READS


def with_an_order_each(core):
    """Order 1 is of account 3, which nobody has. Order 2 is of alice, order 3 of bob."""
    for account in (2, 9):
        core.answer("POST", "/orders", {}, json.dumps({**NEW, "account": account, "client_id": 1}).encode())
    return start(core, PEOPLE)


@pytest.fixture
def api(core, audit, monkeypatch):
    monkeypatch.setattr(service, "MAX_COMMANDS", 10_000)  # these tests send many: the limit has its own ones in test_limit.py
    server = with_an_order_each(core)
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

    for who, account, own in (("alice", 2, 2), ("bob", 9, 3)):
        assert sent("GET", "/api/orders", who=who) == [("GET", f"/orders?account={account}", None)]
        assert sent("GET", "/api/position", who=who) == [("GET", f"/position?account={account}", None)]
        assert sent("POST", "/api/orders", NEW, who=who) == [("POST", "/orders", {**NEW, "account": account})]
        check = ("GET", f"/orders?account={account}", None)
        assert sent("PATCH", f"/api/orders/{own}", AMEND, who=who) == [
            check, ("PATCH", f"/orders/{own}", {**AMEND, "account": account})]
        assert sent("DELETE", f"/api/orders/{own}?symbol=DEMO", who=who) == [
            check, ("DELETE", f"/orders/{own}?symbol=DEMO&account={account}", None)]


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
    *[("DELETE", "/api/orders/2" + query, None)  # it needs one symbol
      for query in ("", "?", "?symbol=DEMO&symbol=DEMO", "?symbol=DEMO&Account=2", "?x=1&symbol=DEMO", "?Symbol=DEMO",
                    "?symbol=" + "x" * 65)],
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
    for path, allow in (("/api/orders", "GET, POST"), ("/api/position", "GET"), ("/api/orders/2", "PATCH, DELETE")):
        for method in {"PUT", "OPTIONS", "get", "GET", "POST", "PATCH", "DELETE"} - set(allow.split(", ")):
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


def test_a_cancel_has_no_body_and_frees_its_place_at_once(api, core):
    path = "/api/orders/2?symbol=DEMO"
    for lines in (["Content-Length: 2"], ["Transfer-Encoding: chunked"], ["Content-Length: 0", "Content-Length: 0"]):
        assert api.raw(raw("DELETE", path, *lines) + b"{}").startswith(b"HTTP/1.0 400 ")
    assert core.requests == []
    for request in (raw("DELETE", path), raw("DELETE", path, "Content-Length: 0"), raw("DELETE", path).replace(b"Bearer", b"Basic")):
        with socket.create_connection(api.address, timeout=5) as s:  # the client keeps its side open
            s.sendall(request)
            assert s.recv(65536).startswith(b"HTTP/1.0 ")
            begin = time.monotonic()
            while api.server._slots._value < service.MAX_CONNECTIONS:
                assert time.monotonic() - begin < 0.5  # an unread body would keep the place for a second
                time.sleep(0.01)


# What comes back

ANSWERS = [
    (200, {"sequence": 9007199254740993, "reports": [{"kind": "accepted", "order_id": 18446744073709551615, "price": "1.00"}]}),
    (400, error("duplicate_client_order_id")), (400, error("unknown_field")), (404, error("unknown_order", sequence=4, reports=[])),
    (422, error("risk_limit", sequence=4, reports=[{"kind": "rejected", "reason": "risk_limit"}])), (429, error("rate_limited")),
    (500, error("internal_error")), (503, error("too_many_open_orders")), (503, error("too_many_connections")),
    (504, error("report_timeout", sequence=4)),
    # Over 64 KiB, the limit of the gateway for an approved cancel: an order that filled against 1000 others.
    (200, {"sequence": 5, "reports": [{"kind": "fill", "account": 2, "client_id": 7, "order_id": 2, "price": "1.00", "quantity": 1,
                                       "remaining": 1000 - n} for n in range(1000)]})]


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


def test_the_advice_after_an_unknown_result_prevents_a_second_trade(api, core, monkeypatch):
    """An order that traded at once is not in the open orders. Who reads only them sends it again."""
    core.fault = "drop"
    answers = [api(*command)[1] for command in COMMANDS]
    monkeypatch.setattr(orders, "new", None)  # a fault of the service
    answers.append(api("POST", "/api/orders", NEW)[1])
    assert [answer["error"] for answer in answers] == ["result_unknown"] * 3 + ["internal_error"]
    for answer in answers:
        assert "open orders" in answer["message"] and "position" in answer["message"] and "client_id" in answer["message"]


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


# The owner check

CHANGES = COMMANDS[1:]


def test_only_an_own_open_order_can_change_and_each_other_one_gets_the_same_answer(api, core):
    finished = api("POST", "/api/orders", NEW)[1]["reports"][0]["order_id"]
    assert api("DELETE", f"/api/orders/{finished}?symbol=DEMO")[0] == 200
    before = json.dumps(core.orders)
    for method, path, body in CHANGES:
        answers = []
        for order_id in (3, finished, 99, 0):  # of bob, finished, never issued, no order at all
            core.requests.clear()
            status, answer, headers = api(method, path.replace("/2", f"/{order_id}"), body)
            assert [(m, p) for m, p, *_ in core.requests] == [("GET", "/orders?account=2")]  # the check, and no command
            del headers["Date"]
            answers.append((status, answer, headers.items()))
        assert answers == answers[:1] * 4 and (answers[0][0], answers[0][1]["error"]) == (404, "unknown_order")
    assert json.dumps(core.orders) == before


@pytest.mark.parametrize("text", ["0002", "%32", "+2", "-2", "2.0", "2%20", "%202", "2%2e0", "2e0", "0x2", "２", "%EF%BC%92", "²", "٢",
                                  "2%00", "2;3", "2,3", "2%2F3", "2%3Faccount=9", "3%0a2", "1" * 21, "2" * 5000])
def test_the_text_of_the_path_never_goes_to_the_core(api, core, text):
    for method, body in (("PATCH", json.dumps(AMEND).encode()), ("DELETE", b"")):
        path = f"/api/orders/{text}" + ("" if body else "?symbol=DEMO")
        request = f"{method} {path} HTTP/1.1\r\nAuthorization: Bearer {ALICE}\r\nContent-Length: {len(body)}\r\n\r\n"
        answer = api.raw(request.encode() + body)
        if text == "0002":  # the core reads it as 2 too
            assert answer.startswith(b"HTTP/1.0 200 ") and core.commands[-1][1].partition("?")[0] == "/orders/2"
        else:
            assert answer.startswith(b"HTTP/1.0 400 ") and b"invalid_request" in answer and core.requests == []


@pytest.mark.parametrize("big", [9007199254740993, 2 ** 63 + 1, 2 ** 64 - 1])
def test_a_large_id_keeps_each_digit(api, core, big):
    core.orders[big] = {**core.orders[2], "order_id": big}
    assert [o["order_id"] for o in api("GET", "/api/orders")[1]["orders"]] == [2, big]
    for near in (big - 1, big + 1):
        assert api("DELETE", f"/api/orders/{near}?symbol=DEMO")[1]["error"] == "unknown_order"
    assert core.commands == []
    assert api("PATCH", f"/api/orders/{big}", AMEND)[0] == api("DELETE", f"/api/orders/{big}?symbol=DEMO")[0] == 200
    assert [path for _, path, *_ in core.commands] == [f"/orders/{big}", f"/orders/{big}?symbol=DEMO&account=2"]


def test_an_order_that_is_not_in_a_full_list_is_not_checked(api, core):
    """Order 2 is an own open one, order 3 is of bob, 99 does not exist: the list does not tell which."""
    core.most = 1
    newest = api("POST", "/api/orders", NEW)[1]["reports"][0]["order_id"]
    core.requests.clear()
    for method, path, body in CHANGES:
        for order_id in (2, 3, 99):
            status, answer, _ = api(method, path.replace("/2", f"/{order_id}"), body)
            assert (status, answer["error"]) == (409, "owner_unknown") and core.commands == []
        assert api(method, path.replace("/2", f"/{newest}"), body)[0] == 200  # it is in the list
        core.requests.clear()


OWN = b'{"order_id": 2}'


@pytest.mark.parametrize("fault", [
    *NOT_CLEAR.values(), *[(status, json.dumps(answer).encode()) for status, answer in ANSWERS if status != 200],
    *[(200, answer) for answer in (
        b'{}', b'{"orders": [%s]}' % OWN, b'{"orders": [%s], "more": 0}' % OWN, b'{"orders": [%s], "more": null}' % OWN,
        b'{"orders": %s, "more": false}' % OWN, b'{"orders": null, "more": false}', b'{"orders": [2], "more": false}',
        b'{"orders": [{"order_id": "2"}], "more": false}', b'{"orders": [{"order_id": 2.0}], "more": false}',
        b'{"orders": [{"id": 2}], "more": false}', b'{"orders": [%s, {"order_id": true}], "more": false}' % OWN)]])
def test_without_a_clear_list_of_the_open_orders_nothing_is_sent(api, core, fault):
    core.read_fault = fault
    for change in CHANGES:
        status, answer, _ = api(*change)
        assert (status, answer["error"]) == (503, "core_unavailable") and core.commands == []


def test_the_symbol_stays_one_value(api, core):
    for sent, received in (("DEMO%26account%3D9", "DEMO%26account%3D9"), ("DEMO;account=9", "DEMO%3Baccount%3D9"),
                           ("a%0D%0Ab", "a%0D%0Ab"), ("%F0%9F%98%80", "%F0%9F%98%80"), ("", "")):
        status, answer, _ = api("DELETE", f"/api/orders/2?symbol={sent}")
        assert (status, answer["error"]) == (400, "invalid_instrument")
        assert core.commands[-1][1] == f"/orders/2?symbol={received}&account=2"
    assert core.orders[2]["remaining"] == 5


def test_an_order_can_end_between_the_check_and_the_command(api, core):
    """Then the core says so. An id never gets another account, so the check stays right."""
    real = core.answer

    def fill_first(method, *request):
        if method != "GET":
            core.orders[2]["remaining"] = 0
        return real(method, *request)
    core.answer = fill_first
    for change in CHANGES:
        core.orders[2]["remaining"] = 5
        assert api(*change)[1]["error"] == "already_terminal"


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
    core.read_fault = None  # now the check has an answer, and the command has none
    for code, seconds in together([lambda change=change: timed(change) for change in CHANGES]):
        assert (code, seconds < 10) == ("result_unknown", True)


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
