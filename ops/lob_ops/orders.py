"""The orders of one person, on the core (T36). Contract: docs/ops-api.md.

The service knows the person and the account, and the core decides the rest. Each function gives the status and the JSON
of the answer. A command goes out one time, never again. A 503 from here says that no command was sent, and a 504 that
the result is not known. Nothing here uses the approval queue or its log, so an order never waits for them.
"""
from __future__ import annotations

import http.client

from lob_ops import strict_json
from lob_ops.core_http import connect, parse, send
from lob_ops.tools import MAX_REPLY_BYTES

MAX_BODY = 4096  # as in the core
# Each one counts two times: for the connection, and for the answer. The page waits 3 seconds for a read and 10 for a
# command, and an amend or a cancel is a read and a command. The core itself waits 2 seconds for a report.
READ_SECONDS = 1.0
SEND_SECONDS = 3.0
STATUSES = frozenset({200, 400, 403, 404, 405, 408, 409, 411, 413, 417, 422, 429, 431, 500, 503, 504, 505})  # docs/api.md

Answer = tuple[int, dict]
UNAVAILABLE: Answer = (503, {"error": "core_unavailable",
                             "message": "the core cannot be reached or gives no clear answer; no command was sent"})
UNKNOWN: Answer = (504, {"error": "result_unknown", "message": "the core gave no clear answer, so the command may have run; "
                                                               "read the open orders before you repeat it"})


def _ask(core_url: str, method: str, path: str, fields: dict | None = None) -> Answer:
    read = method == "GET"
    unclear = UNAVAILABLE if read else UNKNOWN
    body = None if fields is None else strict_json.dumps(fields).encode()
    try:
        conn = connect(core_url, READ_SECONDS if read else SEND_SECONDS)
    except OSError:
        return UNAVAILABLE
    try:
        status, data = send(conn, method, core_url, path, MAX_REPLY_BYTES, body)
        answer = parse(data)
    except (OSError, http.client.HTTPException, ValueError):
        return unclear
    if status not in STATUSES or not isinstance(answer, dict):
        return unclear
    clear = isinstance(answer.get("error"), str) if status != 200 else read or isinstance(answer.get("reports"), list)
    return (status, answer) if clear else unclear


def read(core_url: str, path: str, account: int) -> Answer:
    return _ask(core_url, "GET", f"{path}?account={account}")


def new(core_url: str, account: int, fields: dict) -> Answer:
    return _ask(core_url, "POST", "/orders", {**fields, "account": account})
