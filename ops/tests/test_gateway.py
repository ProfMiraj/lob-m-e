"""The client that sends an approved action to the core: a reject is a result, a missing answer is not a success."""
import json
import re

import pytest
from core_stand_in import StandInCore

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
    result = CoreGateway(core.url).submit(CANCEL)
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


def test_an_order_of_another_account_is_unknown(core):
    """The core has no owner check yet: it cancels the order, and shows account 4 no report of an order of account 3."""
    result = CoreGateway(core.url).submit({**CANCEL, "account": 4})
    assert core.orders[1]["remaining"] == 0
    assert (result["status"], result["reason"], result["sequence"]) == ("unknown", "http_200", 2)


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
