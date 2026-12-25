"""A stand-in for lob_core with real HTTP, for the tests of the ops service.

It follows docs/api.md for what the tests use: a limit order that rests, a cancel, the open orders of an account
and the events of one order. It is not a matching engine. `fault` makes the next cancels go wrong.
test_the_stand_in_answers_as_the_real_core (test_end_to_end.py) compares it with a real lob_core.
"""
import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qsl

ORDER_FIELDS = ("symbol", "account", "client_id", "side", "type", "tif", "price", "quantity")


def error(code, message="rejected by the gateway; no sequence was used"):
    return {"error": code, "message": message}


def answer(body, status=200, **headers):
    """For the fixture serve (conftest.py): this one answer to each request."""
    def reply(handler):
        handler.send_response(status)
        for name, value in headers.items():
            handler.send_header(name, value)
        handler.end_headers()
        handler.wfile.write(body)
    return reply


def refusal(what, accepted, given):
    """The answer to a command that never reaches the core, or None."""
    if set(given) - set(accepted):
        return error("unknown_field", f"accepted {what}s: " + ", ".join(accepted))
    for name in accepted:
        if name not in given:
            return error("missing_field", f"missing {what}: {name}")
    if not 0 <= int(given["account"]) <= 9999:
        return error("invalid_value", "account must be from 0 to 9999")
    if given["symbol"] != "DEMO":
        return error("invalid_instrument")


class StandInCore:
    def __init__(self):
        self.cancels = []  # the path of each cancel that arrived
        self.orders, self.events = {}, []
        self.fault = None  # "hang" (answers after release), "drop", or (status, body bytes)
        self.release = threading.Event()
        core = self

        class Handler(BaseHTTPRequestHandler):
            def handle_any(self):
                path, _, query = self.path.partition("?")
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                fault = core.fault if self.command == "DELETE" else None
                if self.command == "DELETE":
                    core.cancels.append(self.path)
                if fault == "hang":
                    core.release.wait(30)
                    fault = None  # and then it answers
                if fault == "drop":
                    return  # closes the connection without an answer
                status, answer = fault or core.answer(self.command, path, dict(parse_qsl(query)), body)
                self.send_response(status)
                self.send_header("Content-Length", str(len(answer)))
                self.end_headers()
                self.wfile.write(answer)

            do_GET = do_POST = do_DELETE = handle_any

            def log_message(self, *args):
                pass

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.server.daemon_threads = True
        self.url = f"http://127.0.0.1:{self.server.server_port}"
        threading.Thread(target=self.server.serve_forever, args=(0.02,), daemon=True).start()

    def close(self):
        self.release.set()
        self.server.shutdown()
        self.server.server_close()

    def answer(self, method, path, query, body):
        status, answer = self._route(method, path, query, body)
        return status, json.dumps(answer).encode()

    def _event(self, kind, order_id, account, client_id, **more):
        n = len(self.events) + 1
        self.events.append({"record": n, "sequence": n, "type": kind, "order_id": order_id, "account": account,
                            "client_id": client_id, **more})
        return n

    def _route(self, method, path, query, body):
        if (method, path) == ("POST", "/orders"):
            order = json.loads(body)
            refused = refusal("field", ORDER_FIELDS, order)
            if not refused and any((o["account"], o["client_id"]) == (order["account"], order["client_id"])
                                   for o in self.orders.values()):
                refused = error("duplicate_client_order_id")
            if refused:
                return 400, refused
            order_id = len(self.orders) + 1
            self.orders[order_id] = {**order, "order_id": order_id, "remaining": order["quantity"]}
            sequence = self._event("OrderAccepted", order_id, order["account"], order["client_id"], side=order["side"],
                                   order_type=order["type"], tif=order["tif"], price=order["price"], quantity=order["quantity"])
            return 200, {"sequence": sequence, "reports": [
                {"kind": "accepted", "account": order["account"], "client_id": order["client_id"], "order_id": order_id,
                 "price": order["price"], "quantity": order["quantity"], "remaining": order["quantity"]}]}
        if method == "DELETE" and path.startswith("/orders/"):
            order_id = path.removeprefix("/orders/")
            refused = refusal("query parameter", ("symbol", "account"), query)
            if not refused and not order_id.isdigit():
                refused = error("invalid_value", "the order id must be an integer from 0 to 9007199254740991")
            if refused:
                return 400, refused
            return self._cancel(int(order_id), int(query["account"]))
        if (method, path) == ("GET", "/orders"):
            account = int(query["account"])
            keys = ("order_id", "client_id", "side", "price", "quantity", "remaining")
            return 200, {"account": account, "orders": [
                {k: o[k] for k in keys} for o in self.orders.values() if o["account"] == account and o["remaining"]],
                "more": False}
        if (method, path) == ("GET", "/events"):
            order_id, limit = int(query["order_id"]), int(query.get("limit", 100))
            found = [e for e in self.events if e["order_id"] == order_id]
            return 200, {"events": found[-limit:], "more": len(found) > limit,
                         "oldest_record": min(1, len(self.events))}
        return 404, error("not_found", "no such route")

    def _cancel(self, order_id, account):
        order = self.orders.get(order_id)
        if order is None or not order["remaining"]:
            reason = "already_terminal" if order else "unknown_order"
            client_id = 0  # the core no longer holds the order
            sequence = self._event("OrderRejected", order_id, account, client_id, reason=reason)
            return (422 if order else 404), {
                "error": reason, "message": "rejected by the core; see reports", "sequence": sequence, "reports": [
                    {"kind": "rejected", "account": account, "client_id": client_id, "order_id": order_id,
                     "quantity": 0, "remaining": 0, "reason": reason}]}
        client_id, quantity, order["remaining"] = order["client_id"], order["remaining"], 0
        sequence = self._event("OrderCancelled", order_id, order["account"], client_id, quantity=quantity)
        # No owner check, as in lob_core today. The report belongs to the owner, and only his own answer shows it.
        return 200, {"sequence": sequence, "reports": [] if account != order["account"] else [
            {"kind": "cancelled", "account": account, "client_id": client_id, "order_id": order_id,
             "quantity": quantity, "remaining": 0}]}
