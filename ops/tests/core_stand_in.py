"""A stand-in for lob_core with real HTTP, for the tests of the ops service.

It follows docs/api.md for what the tests use: a limit order that rests, an amend, a cancel, the open orders and the
position of an account, and the events of one order. It is not a matching engine, so no order fills and each position
is 0. `fault` makes the next commands go wrong, and `read_fault` the next reads.
test_the_stand_in_answers_as_the_real_core (test_end_to_end.py) compares it with a real lob_core.
"""
import contextlib
import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qsl

ORDER_FIELDS = ("symbol", "account", "client_id", "side", "type", "tif", "price", "quantity")
AMEND_FIELDS = ("symbol", "account", "price", "quantity")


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
    if any(isinstance(value, float) for value in given.values()):
        return error("invalid_number", "numbers must be integers from -9007199254740991 to 9007199254740991")
    if set(given) - set(accepted):
        return error("unknown_field", f"accepted {what}s: " + ", ".join(accepted))
    for name in accepted:
        if name not in given:
            return error("missing_field", f"missing {what}: {name}")
    if not 0 <= int(given["account"]) <= 9999:
        return error("invalid_value", "account must be from 0 to 9999")
    if "symbol" in accepted and given["symbol"] != "DEMO":
        return error("invalid_instrument")


class Server(ThreadingHTTPServer):
    request_queue_size = 128  # as lob_core; the 5 of Python is too few when 32 connections come at the same moment


class StandInCore:
    def __init__(self):
        self.requests = []  # (method, path with the query, body, headers) of each request that arrived
        self.orders, self.events = {}, []
        self.most = 1000  # orders in one answer
        # "hang" (answers after release), "drop", (status, body bytes), or all bytes of the answer
        self.fault = self.read_fault = None
        self.release = threading.Event()
        core = self

        class Handler(BaseHTTPRequestHandler):
            def handle_any(self):
                path, _, query = self.path.partition("?")
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                core.requests.append((self.command, self.path, body, dict(self.headers)))
                fault = core.read_fault if self.command == "GET" else core.fault
                if fault == "hang":
                    core.release.wait(30)
                    fault = None  # and then it answers
                if fault == "drop":
                    return  # closes the connection without an answer
                if isinstance(fault, bytes):
                    self.wfile.write(fault)
                    return
                status, answer = fault or core.answer(self.command, path, dict(parse_qsl(query, keep_blank_values=True)), body)
                self.send_response(status)
                self.send_header("Content-Length", str(len(answer)))
                self.end_headers()
                with contextlib.suppress(OSError):  # the client did not wait for it
                    self.wfile.write(answer)

            do_GET = do_POST = do_PATCH = do_DELETE = handle_any

            def log_message(self, *args):
                pass

        self.server = Server(("127.0.0.1", 0), Handler)
        self.server.daemon_threads = True
        self.url = f"http://127.0.0.1:{self.server.server_port}"
        threading.Thread(target=self.server.serve_forever, args=(0.02,), daemon=True).start()

    @property
    def commands(self):
        return [request for request in self.requests if request[0] != "GET"]

    @property
    def cancels(self):
        """The path of each cancel."""
        return [path for method, path, *_ in self.requests if method == "DELETE"]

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
        if method in ("PATCH", "DELETE") and path.startswith("/orders/"):
            order_id, amend = path.removeprefix("/orders/"), json.loads(body) if method == "PATCH" else None
            refused = (refusal("field", AMEND_FIELDS, amend) if amend is not None
                       else refusal("query parameter", ("symbol", "account"), query))
            if not refused and not order_id.isdigit():
                refused = error("invalid_value", "the order id must be an integer from 0 to 9007199254740991")
            if refused:
                return 400, refused
            return self._change(int(order_id), int((amend or query)["account"]), amend)
        if method == "GET" and path in ("/orders", "/position"):
            refused = refusal("query parameter", ("account",), query)
            if refused:
                return 400, refused
            account = int(query["account"])
            if path == "/position":
                return 200, {"account": account, "position": 0}
            keys = ("order_id", "client_id", "side", "price", "quantity", "remaining")
            found = [{k: o[k] for k in keys} for o in self.orders.values() if o["account"] == account and o["remaining"]]
            return 200, {"account": account, "orders": found[-self.most:], "more": len(found) > self.most}
        if (method, path) == ("GET", "/events"):
            order_id, limit = int(query["order_id"]), int(query.get("limit", 100))
            found = [e for e in self.events if e["order_id"] == order_id]
            return 200, {"events": found[-limit:], "more": len(found) > limit,
                         "oldest_record": min(1, len(self.events))}
        return 404, error("not_found", "no such route")

    def _change(self, order_id, account, amend):
        """A cancel without amend."""
        order = self.orders.get(order_id)
        if order is None or not order["remaining"]:
            reason = "already_terminal" if order else "unknown_order"
            client_id = 0  # the core no longer holds the order
            sequence = self._event("OrderRejected", order_id, account, client_id, reason=reason)
            return (422 if order else 404), {
                "error": reason, "message": "rejected by the core; see reports", "sequence": sequence, "reports": [
                    {"kind": "rejected", "account": account, "client_id": client_id, "order_id": order_id,
                     "quantity": 0, "remaining": 0, "reason": reason}]}
        client_id = order["client_id"]
        if amend:
            kind, now = "amended", {"price": amend["price"], "quantity": amend["quantity"], "remaining": amend["quantity"]}
            order.update(now)
            sequence = self._event("OrderAmended", order_id, order["account"], client_id, **now)
        else:
            kind, now = "cancelled", {"quantity": order["remaining"], "remaining": 0}
            order["remaining"] = 0
            sequence = self._event("OrderCancelled", order_id, order["account"], client_id, quantity=now["quantity"])
        # No owner check, as in lob_core today. The report belongs to the owner, and only his own answer shows it.
        return 200, {"sequence": sequence, "reports": [] if account != order["account"] else [
            {"kind": kind, "account": account, "client_id": client_id, "order_id": order_id, **now}]}
