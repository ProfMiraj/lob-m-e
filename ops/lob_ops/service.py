"""The HTTP service of the ops layer (T32, T36): the approval queue on /ops-api, and the order routes on /api.

Contract: docs/ops-api.md. Standard library only. A person proves who they are with a token. The token's
name is the actor, and its account is the only one that an order route uses. Without a configured token,
every route but health is closed. One request for each connection, with limits on size, time, connections and the order
commands of each person.

    LOB_OPS_DB=queue.sqlite3 LOB_OPS_TOKENS=alice:<token>:2,bob:<token> python -m lob_ops.service
"""
from __future__ import annotations

import hashlib
import hmac
import io
import json
import logging
import os
import re
import signal
import socket
import socketserver
import sqlite3
import sys
import threading
import time
import traceback
import urllib.parse
from collections import Counter, deque
from http.server import BaseHTTPRequestHandler
from typing import Any

from lob_ops import drafter, hitl, orders, retrieval, strict_json, tools
from lob_ops.core_http import DeadlineReader
from lob_ops.gateway import CoreGateway
from lob_ops.store import Store

log = logging.getLogger("lob_ops")

MAX_BODY = 64 * 1024  # the longest texts below fit: a character is at most 12 bytes of JSON
MAX_REQUEST = 128 * 1024  # request line, headers and body
READ_SECONDS = 10.0  # for the whole request, not for each read
WRITE_SECONDS = 10.0
MAX_CONNECTIONS = 32
MAX_COMMANDS = 10  # order commands of one person in any second: the core takes 50 of all people together
LOG_SECONDS = 60  # between two lines about what a stranger can cause
TEXT_LIMITS = {"title": 200, "summary": 4000, "query": 500}  # characters
AUDIT_LIMIT = 200

_NAME = re.compile(r"[a-z0-9][a-z0-9._-]{0,31}")
_TOKEN = re.compile(r"[A-Za-z0-9._~+/=-]{32,}")
_ACCOUNT = re.compile(r"0*([0-9]{1,4})")
_BEARER = re.compile(r"(?i:bearer) +(\S+)")
_PROPOSAL = re.compile(r"/ops-api/proposals/([^/]+)/(edit|decision|execute)")
_ORDER = re.compile(r"/api/orders/([^/]+)")


def parse_tokens(setting: str) -> dict[str, tuple[bytes, int | None]]:
    """name:token:account,name:token to {name: (sha256 of the token, account or None)}: the tokens themselves are not kept.

    An error gives the number of the bad entry, never its text.
    """
    people: dict[str, tuple[bytes, int | None]] = {}
    for i, entry in enumerate(setting.split(",") if setting.strip() else [], 1):
        name, _, rest = entry.strip().partition(":")
        token, colon, number = rest.partition(":")
        digest = hashlib.sha256(token.encode()).digest()
        match = _ACCOUNT.fullmatch(number)
        account = int(match[1]) if match else None
        if not _NAME.fullmatch(name) or name in hitl.MACHINE_ACTORS:
            why = ("the name must be 1 to 32 of a-z 0-9 . _ - and start with a letter or a digit, and "
                   f"{', '.join(sorted(hitl.MACHINE_ACTORS))} are reserved (name:token or name:token:account)")
        elif not _TOKEN.fullmatch(token):
            why = "the token must have at least 32 characters, only A-Z a-z 0-9 . _ ~ + / = -"
        elif colon and account is None:
            why = "the account must be a whole number from 0 to 9999, and nothing follows it"
        elif name in people or digest in [d for d, _ in people.values()]:
            why = "the name or the token is used two times"
        elif colon and account in [a for _, a in people.values()]:
            why = "another person has this account"
        else:
            people[name] = digest, account
            continue
        raise ValueError(f"LOB_OPS_TOKENS entry {i}: {why}")
    return people


class ApiError(Exception):
    def __init__(self, status: int, code: str, message: str, **headers: str):
        super().__init__(code)
        self.status, self.code, self.message, self.headers = status, code, message, headers


def _invalid(message: str) -> ApiError:
    return ApiError(400, "invalid_request", message)


class Handler(BaseHTTPRequestHandler):
    """protocol_version stays HTTP/1.0, so each connection carries one request and nothing waits behind its body."""

    server: "Server"

    def setup(self) -> None:
        super().setup()
        self.rfile = io.BufferedReader(DeadlineReader(self.rfile, self.connection, READ_SECONDS, MAX_REQUEST))
        self._unread = True  # the request can have a body that nobody read

    def version_string(self) -> str:
        return "lob-ops"

    def log_message(self, *args: Any) -> None:
        """No access log: an open route must not let a stranger fill the disk. The audit log has the steps."""

    def send_error(self, code: int, message: str | None = None, explain: str | None = None) -> None:
        """The errors of the base class (a malformed request, another method), in the form of the contract."""
        if code == 501:  # no route takes this method: each one refuses it, after the token
            self._answer()
        else:
            self._send_error(_invalid("the request is not valid HTTP"))

    def do_GET(self) -> None:
        self._unread = self.headers.get_all("Content-Length") not in (None, ["0"]) or "Transfer-Encoding" in self.headers
        self._answer()

    def do_POST(self) -> None:
        self._answer()

    do_DELETE, do_PATCH = do_GET, do_POST

    def _answer(self) -> None:
        try:
            status, payload = self._route()
        except ApiError as e:
            self._send_error(e)
        except hitl.UnknownProposal:
            self._send_error(ApiError(404, "unknown_proposal", "no such proposal"))
        except hitl.InvalidAction as e:
            self._send_error(_invalid(str(e)))
        except hitl.EvidenceError as e:
            self._send_error(ApiError(503, "core_unavailable", str(e)))
        except hitl.HitlError as e:
            self._send_error(ApiError(409, "refused", str(e)))
        except Exception as e:  # the type and the place only: an exception's text can hold anything
            at = traceback.extract_tb(e.__traceback__)[-1]
            log.error("%s failed: %s at %s:%s", self.command, type(e).__name__, os.path.basename(at.filename), at.lineno)
            self._send_error(ApiError(500, "internal_error",
                                      "the request failed; before you repeat it, read the proposal, or the open orders and "
                                      "the position; a new order with the same client_id never executes twice"))
        else:
            self._send(status, payload)

    def _send_error(self, e: ApiError) -> None:
        self._send(e.status, {"error": e.code, "message": e.message}, e.headers)

    def _send(self, status: int, payload: dict, headers: dict | None = None) -> None:
        body = json.dumps(payload).encode()
        self.connection.settimeout(WRITE_SECONDS)
        self.request_version = "HTTP/1.0"  # for HTTP/0.9, also of a line that cannot be read, the base class sends no status line
        self.send_response(status)
        for name, value in {"Content-Type": "application/json", "Content-Length": str(len(body)),
                            "Cache-Control": "no-store", "X-Content-Type-Options": "nosniff",
                            **(headers or {})}.items():
            self.send_header(name.replace("_", "-"), value)
        self.end_headers()
        self.wfile.write(body)
        if self._unread:
            self._discard()

    def _discard(self) -> None:
        """Throw an unread body away for up to a second: a close with unread bytes can destroy the answer on its way."""
        end = time.monotonic() + 1
        try:
            self.connection.shutdown(socket.SHUT_WR)
            while (seconds := end - time.monotonic()) > 0:
                self.connection.settimeout(seconds)
                if not self.connection.recv(65536):
                    return
        except OSError:
            pass

    def _route(self) -> tuple[int, dict]:
        path, _, query = self.path.partition("?")
        if self.headers.defects:
            raise _invalid("the request is not valid HTTP")
        if self.command == "GET" and self._unread:
            raise _invalid("a GET has no body")
        if path == "/ops-api/health":
            self._check(query, "GET")
            return 200, {"status": "ok"}
        actor = self._actor()
        queue = self.server.queue
        if path == "/ops-api/me":
            self._check(query, "GET")
            return 200, {"actor": actor, "account": self.server.people[actor][1]}
        if path in ("/api/orders", "/api/position") or _ORDER.fullmatch(path):
            return self._order_route(path, query, actor)
        if path == "/ops-api/audit":
            self._check("", "GET")
            return 200, {"records": tools.read_audit(self._limit(query))}
        if path == "/ops-api/proposals":
            self._check(query, "GET", "POST")
            if self.command == "GET":
                return 200, {"actor": actor, "proposals": queue.list()}
            return 201, queue.view(queue.draft(self._trigger(), actor).id)
        match = _PROPOSAL.fullmatch(path)
        if not match:
            raise ApiError(404, "not_found", "no such route")
        self._check(query, "POST")
        pid, step = match.groups()
        if step == "execute":
            self._body((), ())
            result = queue.execute(pid, actor)
            return 200, {"proposal": queue.view(pid), "result": result}
        if step == "edit":
            queue.edit(pid, actor, self._body(("action",), ())["action"])
        else:
            body = self._body(("approve", "digest"), ())
            if not isinstance(body["approve"], bool) or not isinstance(body["digest"], str):
                raise _invalid("approve must be true or false, and digest a string")
            queue.decide(pid, actor, body["approve"], body["digest"])
        return 200, queue.view(pid)

    def _order_route(self, path: str, query: str, actor: str) -> tuple[int, dict]:
        """The account comes only from the token, so a request that names one is refused."""
        account = self.server.people[actor][1]
        order = _ORDER.fullmatch(path)
        self._check("", *(("PATCH", "DELETE") if order else ("GET", "POST") if path == "/api/orders" else ("GET",)))
        if account is None:
            raise ApiError(403, "no_account", "this person has no account, so no orders and no position")
        fields = self._object(orders.MAX_BODY) if self.command in ("POST", "PATCH") else {}
        params = urllib.parse.parse_qsl(query, keep_blank_values=True)
        if "account" in fields or "account" in dict(params):
            raise ApiError(400, "unknown_field", "the account comes from the token, so a request must not name one")
        if self.command == "DELETE":
            if self._unread:
                raise _invalid("a DELETE has no body")
            if [name for name, _ in params] != ["symbol"] or len(params[0][1]) > 64:
                raise _invalid("the query must have symbol, one time and with at most 64 characters, and nothing else")
        elif query:
            raise _invalid("the route takes no query parameter")
        if any(isinstance(value, (dict, list)) for value in fields.values()):
            raise _invalid("a field must be a string or an integer")
        core = self.server.core_url
        if self.command == "GET":
            return orders.read(core, path.removeprefix("/api"), account)
        if order and not re.fullmatch(r"[0-9]{1,20}", order[1]):
            raise _invalid("the order id must be a whole number")
        if not self.server.take_command(actor):  # after each refusal that needs no core, and before the owner check
            raise ApiError(429, "rate_limited", f"more than {MAX_COMMANDS} order commands in one second; nothing was sent; "
                                                "send it again a second later")
        if self.command == "POST":
            return orders.new(core, account, fields)
        if self.command == "PATCH":
            return orders.amend(core, account, int(order[1]), fields)
        return orders.cancel(core, account, int(order[1]), params[0][1])

    def _check(self, query: str, *methods: str) -> None:
        if self.command not in methods:
            allow = ", ".join(methods)
            raise ApiError(405, "method_not_allowed", f"the route takes {allow}", Allow=allow)
        if query:
            raise _invalid("the route takes no query parameter")

    def _actor(self) -> str:
        """The name of the token. Compares with every token, in constant time."""
        if not self.server.people:
            raise ApiError(503, "auth_not_configured", "no token is configured, so the service is closed")
        sent = self.headers.get_all("Authorization") or []
        match = _BEARER.fullmatch(sent[0].strip()) if len(sent) == 1 else None
        given = hashlib.sha256((match[1] if match else "").encode()).digest()
        actor = None
        for name, (digest, _) in self.server.people.items():
            if hmac.compare_digest(given, digest):
                actor = name
        if actor is None:
            if sent:
                self.server.count("wrong token(s)")
            raise ApiError(401, "unauthorized", "a valid bearer token is required", WWW_Authenticate="Bearer")
        return actor

    def _limit(self, query: str) -> int:
        if not query:
            return 50
        match = re.fullmatch(r"limit=([0-9]{1,3})", query)
        if not match or not 1 <= int(match[1]) <= AUDIT_LIMIT:
            raise _invalid(f"the only query parameter is limit, from 1 to {AUDIT_LIMIT}")
        return int(match[1])

    def _object(self, limit: int, empty: bool = False) -> dict:
        """The JSON object of a body. Its length is checked before one byte of it is read. empty: no body is {}."""
        lengths = self.headers.get_all("Content-Length") or []
        if "Transfer-Encoding" in self.headers or len(lengths) != 1 or not re.fullmatch(r"[0-9]{1,18}", lengths[0]):
            raise _invalid(f"a {self.command} needs one Content-Length and no Transfer-Encoding")
        size = int(lengths[0])
        if size > limit:
            raise ApiError(413, "body_too_large", f"the body is over {limit} bytes")
        try:
            data = self.rfile.read(size)
        except OSError:
            raise _invalid("the body did not arrive in time") from None
        self._unread = False
        try:
            body = strict_json.loads(data) if data or not empty else {}
        except ValueError:
            body = None
        if len(data) != size or not isinstance(body, dict):
            raise _invalid("the body must be one JSON object, with each field one time")
        return body

    def _body(self, required: tuple, optional: tuple) -> dict:
        """The body of a POST to the approval queue."""
        body = self._object(MAX_BODY, empty=not required)
        if not set(required) <= set(body) <= {*required, *optional}:
            raise _invalid(f"required fields: {', '.join(required) or 'none'}; optional: {', '.join(optional) or 'none'}")
        return body

    def _trigger(self) -> dict:
        body = self._body(("title", "summary"), ("query", "order_id", "action"))
        for name in TEXT_LIMITS.keys() & body.keys():
            text = body[name]
            if not isinstance(text, str) or not text.strip() or len(text) > TEXT_LIMITS[name]:
                raise _invalid(f"{name} must be a string of 1 to {TEXT_LIMITS[name]} characters, not only white space")
        order_id = body.get("order_id", 0)
        if type(order_id) is not int or not 0 <= order_id <= hitl.MAX_ARG:
            raise _invalid(f"order_id must be an integer from 0 to {hitl.MAX_ARG}")
        return body


class Server(socketserver.ThreadingTCPServer):
    """One thread for each connection, at most MAX_CONNECTIONS. server_close waits for the open requests."""

    allow_reuse_address = True
    request_queue_size = 32

    def __init__(self, address: tuple[str, int], queue: hitl.Queue, people: dict[str, tuple[bytes, int | None]],
                 core_url: str):
        self.queue, self.people, self.core_url = queue, people, core_url
        self._slots = threading.BoundedSemaphore(MAX_CONNECTIONS)
        self._counts: Counter[str] = Counter()
        self._counts_lock, self._logged_at = threading.Lock(), time.monotonic()
        self._commands = {name: deque(maxlen=MAX_COMMANDS) for name in people}  # the times of the last ones that passed
        self._commands_lock = threading.Lock()
        super().__init__(address, Handler)  # last: it calls server_close if the address is in use

    def process_request(self, request: Any, client_address: Any) -> None:
        if not self._slots.acquire(blocking=False):  # refuse at once: a queue of strangers would only grow
            request.settimeout(1)
            try:
                request.sendall(_BUSY)
            finally:
                self.shutdown_request(request)
            return
        try:
            super().process_request(request, client_address)
        except BaseException:
            self._slots.release()
            raise

    def process_request_thread(self, request: Any, client_address: Any) -> None:
        try:
            super().process_request_thread(request, client_address)
        finally:
            self._slots.release()

    def handle_error(self, request: Any, client_address: Any) -> None:
        self.count(f"connection(s) that ended with {type(sys.exc_info()[1]).__name__}")

    def take_command(self, actor: str) -> bool:
        """False: MAX_COMMANDS of this person passed less than a second ago. Then this one does not count, and must not go out."""
        with self._commands_lock:
            now, times = time.monotonic(), self._commands[actor]
            if len(times) == MAX_COMMANDS and now - times[0] < 1:
                return False
            times.append(now)  # and the oldest one goes
            return True

    def count(self, what: str) -> None:
        """For what a stranger can cause: a log line for each one would let them fill the disk."""
        with self._counts_lock:
            self._counts[what] += 1

    def _log_counts(self) -> None:
        with self._counts_lock:
            counts, self._counts = self._counts, Counter()
        self._logged_at = time.monotonic()
        if counts:
            log.warning("since the last such line: %s", ", ".join(f"{n} {what}" for what, n in counts.items()))

    def service_actions(self) -> None:
        """serve_forever calls this two times a second."""
        if time.monotonic() - self._logged_at >= LOG_SECONDS:
            self._log_counts()

    def server_close(self) -> None:
        super().server_close()
        self._log_counts()


_BUSY_BODY = b'{"error": "busy", "message": "too many open connections; try again"}'
_BUSY = (b"HTTP/1.0 503 Service Unavailable\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n%s"
         % (len(_BUSY_BODY), _BUSY_BODY))


def main() -> None:
    os.umask(0o077)  # the queue, its journal and the audit log are for the owner only
    logging.basicConfig(level=logging.INFO, format="%(levelname)s %(message)s")
    env = os.environ
    try:
        people = parse_tokens(env.get("LOB_OPS_TOKENS", ""))
        listen = re.fullmatch(r"(.+):([0-9]{1,5})", env.get("LOB_OPS_LISTEN", "127.0.0.1:8000"))
        if not listen or int(listen[2]) > 65535:  # no error shows a value: it can be a token, in the wrong variable
            raise ValueError("LOB_OPS_LISTEN must be host:port")
        core_url, symbol = env.get("LOB_CORE_URL", "http://core:8080"), env.get("LOB_OPS_SYMBOL", "DEMO")
        if not symbol.strip():
            raise ValueError("LOB_OPS_SYMBOL must name an instrument")
        gateway = CoreGateway(core_url, symbol)
        if not env.get("LOB_OPS_DB"):
            raise ValueError("LOB_OPS_DB must name the file of the approval queue")
        try:
            tools.audit_path().touch()  # samefile needs a file, and the next step can write into it
            if os.path.exists(env["LOB_OPS_DB"]) and os.path.samefile(env["LOB_OPS_DB"], tools.audit_path()):
                raise ValueError("LOB_OPS_DB and LOB_OPS_AUDIT_LOG must name two files")
            tools._append(b"")  # each step of a line, without a line
        except OSError as e:
            raise ValueError(f"LOB_OPS_AUDIT_LOG must name a file that the service can write: {e.strerror}") from None
        store = Store(env["LOB_OPS_DB"])
        queue = hitl.Queue(tools.HttpBackend(core_url), gateway, retrieval.Index(retrieval.load_corpus()),
                           drafter.from_env(store), store)
        server = Server((listen[1], int(listen[2])), queue, people, core_url)
    except (ValueError, OSError, sqlite3.Error) as e:
        sys.exit(f"lob-ops cannot start: {e}")

    def stop(*args: Any) -> None:
        # In a thread: shutdown() waits for the loop that this handler interrupts. No exception here: one that
        # arrives in the middle of a new connection can get lost, and then the service runs on.
        # A daemon: a normal thread needs a lock at its start that the interrupted main thread can hold.
        threading.Thread(target=server.shutdown, daemon=True).start()

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    log.info("listening on %s:%s, %d token(s), text by %s", *server.server_address, len(people),
             type(queue.drafter).__name__)
    server.serve_forever()
    server.server_close()  # waits for the open requests, so a send in progress gets its result
    store.close()
    log.info("stopped")


if __name__ == "__main__":
    main()
