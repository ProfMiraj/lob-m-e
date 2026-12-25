"""Sends an approved action to the core (T32), through the same route as any other client (docs/api.md).

One request, never a retry. The result says what is certain:
- accepted: the core's own report shows the cancel;
- rejected: the core, or its gateway, refused the command and gave a reason;
- unknown: anything else, for example a timeout. The command may have run.
"""
from __future__ import annotations

import http.client
import json
import urllib.parse

MAX_REPLY_BYTES = 64 * 1024
UNKNOWN = "The core gave no clear answer, so the action may have run. Check the order before you propose it again."


class CoreGateway:
    def __init__(self, base_url: str, symbol: str = "DEMO", timeout: float = 5.0):
        """timeout: more than the 2 seconds that the core itself waits for a report."""
        self.url = urllib.parse.urlsplit(base_url)
        self.port = self.url.port  # a bad port raises ValueError here, not at the first send
        if self.url.scheme not in ("http", "https") or not self.url.hostname:
            raise ValueError("the core URL must be http(s)://host[:port]")
        self.symbol, self.timeout = symbol, timeout

    def submit(self, command: dict) -> dict:
        if command["type"] != "cancel_order":
            raise ValueError("the core has no route for this command")
        order_id = int(command["order_id"])
        query = urllib.parse.urlencode({"symbol": self.symbol, "account": int(command["account"])})
        # http.client, not urllib: it follows no redirect, uses no proxy setting and never sends a request again.
        kind = http.client.HTTPSConnection if self.url.scheme == "https" else http.client.HTTPConnection
        conn = kind(self.url.hostname, self.port, timeout=self.timeout)
        try:
            conn.request("DELETE", f"{self.url.path.rstrip('/')}/orders/{order_id}?{query}")
            resp = conn.getresponse()
            body = resp.read(MAX_REPLY_BYTES)
        except (OSError, http.client.HTTPException) as e:
            return {"status": "unknown", "reason": type(e).__name__, "message": UNKNOWN}
        finally:
            conn.close()
        return _result(resp.status, body, order_id)


def _result(status: int, body: bytes, order_id: int) -> dict:
    try:
        answer = json.loads(body)
    except (ValueError, RecursionError):
        answer = None
    if not isinstance(answer, dict):
        answer = {}
    reports = answer["reports"] if isinstance(answer.get("reports"), list) else []
    more = {"sequence": answer["sequence"]} if isinstance(answer.get("sequence"), int) else {}
    if reports:
        more["reports"] = reports
    if status == 200 and any(isinstance(r, dict) and r.get("kind") == "cancelled" and r.get("order_id") == order_id
                             for r in reports):
        return {"status": "accepted", **more}
    reason = answer.get("error")
    if not isinstance(reason, str) or not reason:
        return {"status": "unknown", "reason": f"http_{status}", "message": UNKNOWN}
    # 503 overload is the one 5xx answer with which the core says that it did not take the command.
    if 400 <= status < 500 or (status, reason) == (503, "overload"):
        return {"status": "rejected", "reason": reason, "message": str(answer.get("message", "")), **more}
    return {"status": "unknown", "reason": reason, "message": UNKNOWN, **more}
