"""A stand-in for lob_core with real HTTP, for the tests of the ops service.

It follows docs/api.md for the few routes that the tests use: resting limit orders, cancel, working
orders, events. It is not a matching engine. `fault` makes the next cancels go wrong.
"""
import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qsl

ORDER_FIELDS = {"symbol", "account", "client_id", "side", "type", "tif", "price", "quantity"}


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
            if set(order) != ORDER_FIELDS:
                return 400, {"error": "unknown_field", "message": "accepted fields: " + ", ".join(sorted(ORDER_FIELDS))}
            order_id = len(self.orders) + 1
            self.orders[order_id] = {**order, "order_id": order_id, "remaining": order["quantity"]}
            sequence = self._event("OrderAccepted", order_id, order["account"], order["client_id"])
            return 200, {"sequence": sequence, "reports": [
                {"kind": "accepted", "account": order["account"], "client_id": order["client_id"], "order_id": order_id,
                 "price": order["price"], "quantity": order["quantity"], "remaining": order["quantity"]}]}
        if method == "DELETE" and path.startswith("/orders/"):
            if set(query) != {"symbol", "account"}:
                return 400, {"error": "unknown_field", "message": "accepted parameters: symbol, account"}
            return self._cancel(int(path.removeprefix("/orders/")), int(query["account"]))
        if (method, path) == ("GET", "/orders"):
            account = int(query["account"])
            keys = ("order_id", "client_id", "side", "price", "quantity", "remaining")
            return 200, {"account": account, "orders": [
                {k: o[k] for k in keys} for o in self.orders.values() if o["account"] == account and o["remaining"]]}
        if (method, path) == ("GET", "/events"):
            order_id = int(query["order_id"])
            return 200, {"events": [e for e in self.events if e["order_id"] == order_id]}
        return 404, {"error": "not_found", "message": "no such route"}

    def _cancel(self, order_id, account):
        order = self.orders.get(order_id)
        client_id = order["client_id"] if order else 0
        if order is None or not order["remaining"]:
            reason = "already_terminal" if order else "unknown_order"
            sequence = self._event("OrderRejected", order_id, account, client_id, reason=reason)
            return (422 if order else 404), {
                "error": reason, "message": "rejected by the core; see reports", "sequence": sequence, "reports": [
                    {"kind": "rejected", "account": account, "client_id": client_id, "order_id": order_id,
                     "quantity": 0, "remaining": 0, "reason": reason}]}
        quantity, order["remaining"] = order["remaining"], 0
        sequence = self._event("OrderCancelled", order_id, account, client_id)
        # No owner check, as in lob_core today. The report belongs to the owner, and only his own answer shows it.
        return 200, {"sequence": sequence, "reports": [] if account != order["account"] else [
            {"kind": "cancelled", "account": account, "client_id": client_id, "order_id": order_id,
             "quantity": quantity, "remaining": 0}]}
