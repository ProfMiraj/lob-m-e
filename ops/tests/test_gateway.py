"""The client that sends an approved action to the core: a reject is a result, a missing answer is not a success."""
import json
import re

import pytest
from core_stand_in import StandInCore

from lob_ops.core_http import ask
from lob_ops.gateway import CoreGateway

ORDER = {"symbol": "DEMO", "account": 3, "client_id": 1, "side": "buy", "type": "limit", "tif": "gtc",
         "price": "1.00", "quantity": 5}
CANCEL = {"type": "cancel_order", "order_id": 1, "account": 3}


@pytest.fixture
def core():
    c = StandInCore()
    c.answer("POST", "/orders", {}, json.dumps(ORDER).encode())  # order 1
    yield c
    c.close()


def test_cancel_goes_out_as_any_client_sends_it(core):
    requests, answer = [], core.answer
    core.answer = lambda method, path, *rest: requests.append((method, path)) or answer(method, path, *rest)
    result = CoreGateway(core.url).submit(CANCEL)
    assert requests == [("DELETE", "/orders/1")]  # and nothing else
    assert core.cancels == ["/orders/1?symbol=DEMO&account=3"]  # one request, and no field that skips a check
    assert result["status"] == "accepted" and result["sequence"] == 2
    assert result["reports"][0]["kind"] == "cancelled" and result["reports"][0]["quantity"] == 5


def test_a_core_reject_is_the_result_with_its_reason(core):
    gateway = CoreGateway(core.url)
    unknown = gateway.submit({**CANCEL, "order_id": 99})
    assert (unknown["status"], unknown["reason"], unknown["sequence"]) == ("rejected", "unknown_order", 2)
    gateway.submit(CANCEL)
    again = gateway.submit(CANCEL)
    assert (again["status"], again["reason"]) == ("rejected", "already_terminal")
    assert again["message"] == "rejected by the core; see reports"


GATEWAY = "rejected by the gateway; no sequence was used"
Q = {"symbol": "DEMO", "account": "3"}
AMEND = {"symbol": "DEMO", "account": 3, "price": "1.01", "quantity": 4}


@pytest.mark.parametrize("method, path, query, body, error, message", [
    ("DELETE", "/orders/1", {**Q, "force": "1"}, None, "unknown_field", "accepted query parameters: symbol, account"),
    ("DELETE", "/orders/1", {"symbol": "DEMO"}, None, "missing_field", "missing query parameter: account"),
    ("DELETE", "/orders/1", {**Q, "account": "10000"}, None, "invalid_value", "account must be from 0 to 9999"),
    ("DELETE", "/orders/x", Q, None, "invalid_value", "the order id must be an integer from 0 to 9007199254740991"),
    ("DELETE", "/orders/1", {**Q, "symbol": "NOPE"}, None, "invalid_instrument", GATEWAY),
    ("POST", "/orders", {}, {**ORDER, "colour": "red"}, "unknown_field",
     "accepted fields: symbol, account, client_id, side, type, tif, price, quantity"),
    ("POST", "/orders", {}, {k: v for k, v in ORDER.items() if k != "tif"}, "missing_field", "missing field: tif"),
    ("POST", "/orders", {}, {**ORDER, "account": 10000, "client_id": 2}, "invalid_value", "account must be from 0 to 9999"),
    ("POST", "/orders", {}, ORDER, "duplicate_client_order_id", GATEWAY),
    ("PATCH", "/orders/1", {}, {**AMEND, "side": "buy"}, "unknown_field", "accepted fields: symbol, account, price, quantity"),
    ("PATCH", "/orders/1", {}, {"symbol": "DEMO", "account": 3, "quantity": 4}, "missing_field", "missing field: price"),
    ("PATCH", "/orders/1", {}, {**AMEND, "quantity": 4.0}, "invalid_number",
     "numbers must be integers from -9007199254740991 to 9007199254740991"),
    ("PATCH", "/orders/x", {}, AMEND, "invalid_value", "the order id must be an integer from 0 to 9007199254740991"),
    ("GET", "/orders", {}, None, "missing_field", "missing query parameter: account"),
    ("GET", "/position", {"account": "3", "symbol": "DEMO"}, None, "unknown_field", "accepted query parameters: account"),
    ("GET", "/position", {"account": "10000"}, None, "invalid_value", "account must be from 0 to 9999"),
])
def test_the_stand_in_refuses_what_the_core_refuses(core, method, path, query, body, error, message):
    """The refusals of docs/api.md: nothing changed, and no sequence was used."""
    status, answer = core.answer(method, path, query, json.dumps(body).encode())
    assert (status, json.loads(answer)) == (400, {"error": error, "message": message})
    assert len(core.events) == 1 and core.orders[1]["remaining"] == 5


def test_the_stand_in_records_each_command_and_can_go_wrong_at_each_one(core):
    core.fault = (503, error("overload"))
    for method, path in (("POST", "/orders"), ("PATCH", "/orders/1"), ("DELETE", "/orders/1")):
        assert ask(method, core.url, path, 5, 1000) == core.fault
    assert ask("GET", core.url, "/position?account=3", 5, 1000) == (200, b'{"account": 3, "position": 0}')
    core.read_fault = b"HTTP/1.1 299 \r\n\r\nhalf"  # as it is
    assert ask("GET", core.url, "/orders?account=3", 5, 1000) == (299, b"half")
    assert [(method, path) for method, path, *_ in core.commands] == [
        ("POST", "/orders"), ("PATCH", "/orders/1"), ("DELETE", "/orders/1")]
    assert len(core.requests) == 5 and core.cancels == ["/orders/1"] and len(core.events) == 1


def test_the_stand_in_gives_the_newest_open_orders(core):
    core.most = 2
    for client_id in (2, 3):
        core.answer("POST", "/orders", {}, json.dumps({**ORDER, "client_id": client_id}).encode())
        answer = json.loads(core.answer("GET", "/orders", {"account": "3"}, b"")[1])
        assert ([o["order_id"] for o in answer["orders"]], answer["more"]) == ([client_id - 1, client_id], client_id > 2)


def test_a_reject_of_the_stand_in_has_the_form_of_the_core(core):
    core.answer("DELETE", "/orders/1", Q, b"")
    for order_id, status, reason in [(1, 422, "already_terminal"), (99, 404, "unknown_order")]:
        got, answer = core.answer("DELETE", f"/orders/{order_id}", Q, b"")
        assert (got, json.loads(answer)) == (status, {
            "error": reason, "message": "rejected by the core; see reports", "sequence": len(core.events), "reports": [
                {"kind": "rejected", "account": 3, "client_id": 0, "order_id": order_id, "quantity": 0, "remaining": 0,
                 "reason": reason}]})  # client_id 0: the core no longer holds the order


def test_an_order_of_another_account_is_unknown(core):
    """The core refuses the cancel, and its answer to account 4 shows nothing of the order of account 3."""
    result = CoreGateway(core.url).submit({**CANCEL, "account": 4})
    assert core.orders[1]["remaining"] == 5
    assert result == {"status": "rejected", "reason": "unknown_order", "message": "rejected by the core; see reports",
                      "sequence": 2, "reports": [{"kind": "rejected", "account": 4, "client_id": 0, "order_id": 1,
                                                  "quantity": 0, "remaining": 0, "reason": "unknown_order"}]}


def error(code, **more):
    return json.dumps({"error": code, "message": "text", **more}).encode()


@pytest.mark.parametrize("answer, status, reason", [
    ((503, error("overload")), "rejected", "overload"),  # docs/api.md: nothing reached the core
    ((429, error("rate_limited")), "rejected", "rate_limited"),
    ((400, error("invalid_value")), "rejected", "invalid_value"),
    ((504, error("report_timeout", sequence=9)), "unknown", "report_timeout"),  # the core will still run it
    ((500, error("internal_error")), "unknown", "internal_error"),
    ((502, b"<html>bad gateway</html>"), "unknown", "http_502"),
    ((404, b"not the core"), "unknown", "http_404"),  # no reason of the core, so it is not the core's reject
    ((302, b""), "unknown", "http_302"),
    ((200, b"not json"), "unknown", "http_200"),
    ((200, b"[]"), "unknown", "http_200"),
    ((200, b'{"sequence": 2, "reports": []}'), "unknown", "http_200"),  # a success must show the cancel
    ((200, b'{"sequence": 2, "reports": [{"kind": "cancelled", "order_id": 8}]}'), "unknown", "http_200"),
    ((200, b'{"sequence": 2, "reports": 5}'), "unknown", "http_200"),
    ((500, b'{"sequence": 2, "reports": [{"kind": "cancelled", "order_id": 1}]}'), "unknown", "http_500"),
    ((503, error("too_many_connections")), "rejected", "too_many_connections"),
    ((503, error("starting")), "rejected", "starting"),  # each 503 with a code: the command changed nothing
    ((503, b"<html>no core here</html>"), "unknown", "http_503"),
    ((422, b'{"error": 5}'), "unknown", "http_422"),
    # A reject whose report shows the cancel says two things: no person may read "nothing changed".
    ((404, error("unknown_order", reports=[{"kind": "cancelled", "order_id": 1}])), "unknown", "unknown_order"),
    ((503, error("overload", reports=[{"kind": "cancelled", "order_id": 1}])), "unknown", "overload"),
    ((404, error("unknown_order", reports=[{"kind": "cancelled", "order_id": 8}])), "rejected", "unknown_order"),
    ((200, b"[" * 60_000), "unknown", "http_200"),
])
def test_only_a_clear_answer_is_a_success_or_a_reject(core, answer, status, reason):
    core.fault = answer
    result = CoreGateway(core.url).submit(CANCEL)
    assert (result["status"], result["reason"]) == (status, reason)
    assert len(core.cancels) == 1
    in_the_answer = re.search(rb'"sequence": (\d)', answer[1])  # it points to the record in the core's log
    assert result.get("sequence") == (int(in_the_answer[1]) if in_the_answer else None)


def test_a_timeout_is_unknown_and_is_not_sent_again(core):
    core.fault = "hang"
    result = CoreGateway(core.url, timeout=0.2).submit(CANCEL)
    assert (result["status"], result["reason"]) == ("unknown", "TimeoutError") and len(core.cancels) == 1


def test_a_broken_connection_is_unknown_and_is_not_sent_again(core):
    core.fault = "drop"
    result = CoreGateway(core.url).submit(CANCEL)
    assert (result["status"], result["reason"]) == ("unknown", "RemoteDisconnected") and len(core.cancels) == 1


def test_no_core_is_unknown():
    core = StandInCore()
    core.close()
    assert CoreGateway(core.url).submit(CANCEL)["reason"] == "ConnectionRefusedError"


def test_only_known_commands():
    with pytest.raises(ValueError):
        CoreGateway("http://core:8080").submit({"type": "halt", "order_id": 1, "account": 3})
