"""The orders of one person, on the core (T36). Contract: docs/ops-api.md.

The service knows the person and the account, and the core decides the rest. Each function gives the status and the JSON
of the answer. A command goes out one time, never again. A 503 from here says that no command was sent, and a 504 that
the result is not known. Nothing here uses the approval queue or its log, so an order never waits for them.
"""
from __future__ import annotations

import http.client
import urllib.parse

from lob_ops import strict_json
from lob_ops.core_http import connect, parse, send
from lob_ops.tools import MAX_REPLY_BYTES

MAX_BODY = 4096  # as in the core
# Each one counts two times: for the connection, and for the answer. The page waits 3 seconds for a read and 10 for a
# command, and an amend or a cancel is a read and a command. The core itself waits 2 seconds for a report.
READ_SECONDS = 1.0
SEND_SECONDS = 3.0
# The ones of docs/api.md. Another one is not an answer of the core.
STATUSES = frozenset({200, 400, 403, 404, 405, 408, 409, 411, 413, 417, 422, 429, 431, 500, 503, 504, 505})

Answer = tuple[int, dict]


def _error(status: int, code: str, message: str) -> Answer:
    return status, {"error": code, "message": message}


UNKNOWN_ORDER = _error(404, "unknown_order", "you have no open order with this id")
OWNER_UNKNOWN = _error(409, "owner_unknown", "you have more open orders than the core lists, and this id is not in the list; "
                                             "nothing was sent")
UNAVAILABLE = _error(503, "core_unavailable", "the core cannot be reached or gives no clear answer; no command was sent")
UNKNOWN = _error(504, "result_unknown", "the core gave no clear answer, so the command may have run; before you repeat it, read "
                                        "the open orders and the position: an order that traded at once is not in the open "
                                        "orders; a new order with the same client_id never executes twice")


def _ask(core_url: str, method: str, path: str, fields: dict | None = None) -> Answer:
    command = method != "GET"
    unclear = UNKNOWN if command else UNAVAILABLE
    body = None if fields is None else strict_json.dumps(fields).encode()
    try:
        conn = connect(core_url, SEND_SECONDS if command else READ_SECONDS)
    except OSError:
        return UNAVAILABLE
    try:
        status, data = send(conn, method, core_url, path, MAX_REPLY_BYTES, body)
        answer = parse(data)
    except (OSError, http.client.HTTPException, ValueError):
        return unclear
    if status not in STATUSES or not isinstance(answer, dict):
        return unclear
    clear = isinstance(answer.get("error"), str) if status != 200 else not command or isinstance(answer.get("reports"), list)
    return (status, answer) if clear else unclear


def read(core_url: str, path: str, account: int) -> Answer:
    return _ask(core_url, "GET", f"{path}?account={account}")


def new(core_url: str, account: int, fields: dict) -> Answer:
    return _ask(core_url, "POST", "/orders", {**fields, "account": account})


def amend(core_url: str, account: int, order_id: int, fields: dict) -> Answer:
    return _change(core_url, "PATCH", account, order_id, "", {**fields, "account": account})


def cancel(core_url: str, account: int, order_id: int, symbol: str) -> Answer:
    query = urllib.parse.urlencode({"symbol": symbol, "account": account})
    return _change(core_url, "DELETE", account, order_id, f"?{query}")


def _change(core_url: str, method: str, account: int, order_id: int, query: str, fields: dict | None = None) -> Answer:
    """The owner check, then the command. The core checks the owner too, but its answer to a stranger shows if an order
    rests or is finished (docs/api.md). This one is the same for both, and for an id that was never issued."""
    status, answer = read(core_url, "/orders", account)
    found, more = answer.get("orders"), answer.get("more")
    if status != 200 or not isinstance(found, list) or not isinstance(more, bool) or not all(
            isinstance(order, dict) and type(order.get("order_id")) is int for order in found):
        return UNAVAILABLE
    for order in found:
        if order["order_id"] == order_id:
            return _ask(core_url, method, f"/orders/{order['order_id']}{query}", fields)
    return OWNER_UNKNOWN if more else UNKNOWN_ORDER
