#!/usr/bin/env python3
"""Attacks on the order routes: through the real Python service to a real core.

    python3 test_attacks.py <lob_core>

Each attack gets the answer that attacks() names, and the core has no new command after it. The other spellings of a
path need the page server or Caddy, so they are not here. Exit code 77: skipped, because Python is too old.
"""
import http.client
import itertools
import json
import os
import re
import secrets
import signal
import socket
import subprocess
import sys
import tempfile
import time
import traceback
from concurrent.futures import ThreadPoolExecutor

from test_stack import ROOT, free_ports, http as plain_http

ACCOUNTS = {"alice": 2, "bob": 9}
PAUSE = 0.2  # between two requests of one person: a limit for each person must not answer in the place of the check


def ask(port, method, path, body=None, token=None):
    """The status and the JSON of the answer. Raises OSError or HTTPException if there is none."""
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=20)
    try:
        connection.request(method, path, None if body is None else json.dumps(body),
                           {"Authorization": f"Bearer {token}"} if token else {})
        answer = connection.getresponse()
        return answer.status, json.loads(answer.read())
    finally:
        connection.close()


def wait_for(done, what, seconds=60):
    end = time.monotonic() + seconds
    while not done():
        assert time.monotonic() < end, f"{seconds} seconds passed, waiting for {what}"
        time.sleep(0.01)


class Parts:
    """The core and the Python service, each one a process that a test can stop, kill and start again on the same data.

    run.py ends all parts when one of them ends, so it is of no use for that. In a `with`, no process stays: not after a
    failure, not after Ctrl-C, and not one that stands still.
    """

    def __init__(self, lob_core, folder, accounts):
        self.core, self.service = free_ports(2)
        self.accounts, self.tokens = accounts, {name: secrets.token_hex(32) for name in accounts}
        # No setting of the caller, and no key: a test never calls the language model.
        self.env = {name: value for name, value in os.environ.items()
                    if not name.startswith("LOB_") and name != "ANTHROPIC_API_KEY"}
        self.env |= {"LOB_LISTEN": f"127.0.0.1:{self.core}", "LOB_OPS_LISTEN": f"127.0.0.1:{self.service}",
                     "LOB_CORE_URL": f"http://127.0.0.1:{self.core}", "PYTHONPATH": str(ROOT / "ops"),
                     "LOB_LOG_DIR": f"{folder}/log", "LOB_SNAPSHOT_DIR": f"{folder}/snapshots",
                     "LOB_OPS_DB": f"{folder}/queue.sqlite3", "LOB_OPS_AUDIT_LOG": f"{folder}/audit.log",
                     "LOB_OPS_TOKENS": ",".join(f"{name}:{self.tokens[name]}:{account}" for name, account in accounts.items())}
        self.commands = {"core": ([os.path.abspath(lob_core)], self.core, "/health"),
                         "service": ([sys.executable, "-B", "-m", "lob_ops.service"], self.service, "/ops-api/health")}
        self.output = open(f"{folder}/output.txt", "w+b")
        self.processes = {}
        self.busy = self.asked_to_stop = False
        for number in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            signal.signal(number, self.interrupt)

    def interrupt(self, *_):
        self.asked_to_stop = True
        if not self.busy:
            raise KeyboardInterrupt

    def start(self, name):
        """Returns when the part answers. The core answers only after it has read its log."""
        command, port, path = self.commands[name]
        self.busy = True  # an interrupt between the start and the note of it would leave the process behind
        self.processes[name] = process = subprocess.Popen(command, env=self.env, cwd=ROOT, stdin=subprocess.DEVNULL,
                                                          stdout=self.output, stderr=subprocess.STDOUT, start_new_session=True)
        self.busy = False
        if self.asked_to_stop:
            raise KeyboardInterrupt

        def answers():
            assert process.poll() is None, f"the {name} ended at its start, with code {process.returncode}"
            try:
                return ask(port, "GET", path)[0] == 200
            except (OSError, http.client.HTTPException):
                return False
        wait_for(answers, f"the start of the {name}")

    def signal(self, name, number):
        self.processes[name].send_signal(number)

    def kill(self, name):
        self.processes[name].kill()  # SIGKILL also ends a process that stands still
        self.processes[name].wait()

    def sequence(self):
        """The number of commands that got to the core. The sequence of the book does not count a command that it rejects."""
        text = plain_http.open(f"http://127.0.0.1:{self.core}/metrics", timeout=20).read().decode()
        return int(re.search(r"^lob_last_sequence (\d+)$", text, re.M)[1])

    def __enter__(self):
        return self

    def __exit__(self, kind, error, _):
        self.busy = True
        for name in self.processes:
            self.kill(name)
        if error:
            self.output.seek(0)
            text = "".join(traceback.format_exception(error)) + "--- the output of the parts ---\n" + self.output.read().decode()
            print(re.sub("[0-9a-f]{64}", "(token)", text), flush=True)  # everybody can read the log of a CI run
            sys.exit(1)


client_ids = itertools.count(1)


def order(**more):
    """The JSON of an order that the core takes. Each one has a client_id of its own: the core refuses one that it knows."""
    return json.dumps({"symbol": "DEMO", "client_id": next(client_ids), "side": "buy", "type": "limit", "tif": "gtc",
                       "price": "1.00", "quantity": 5, **more})


def change(**more):
    return json.dumps({"symbol": "DEMO", "price": "1.01", "quantity": 4, **more})


def request(line, *headers, body=None, length=True):
    """The bytes of a request, as they go out."""
    if body is not None and length:
        headers = *headers, f"Content-Length: {len(body.encode())}"
    return "\r\n".join([f"{line} HTTP/1.1", "Host: x", *headers, "", body or ""]).encode()


def attacks(alice, bob, own, his):
    """Name, requests, status, error. alice sends them: own is her open order, and his is the one of bob."""
    a, b = f"Authorization: Bearer {alice}", f"Authorization: Bearer {bob}"
    post, patch, delete = "POST /api/orders", f"PATCH /api/orders/{own}", f"DELETE /api/orders/{own}?symbol=DEMO"
    escaped = '"' + "\\" + 'u0061ccount"'  # the first letter as an escape: the same name for every reader of JSON
    wide = "".join(chr(ord(digit) + 0xFEE0) for digit in str(his))  # ４ for 4
    coded = "".join(f"%{byte:02X}" for byte in wide.encode())
    evil = "Origin: https://evil.example"

    def each_route(*headers, query=""):
        return [request(line + (query and ("&" if "?" in line else "?") + query), *headers, body=body)
                for line, body in ((post, order()), (patch, change()), (delete, None),
                                   ("GET /api/orders", None), ("GET /api/position", None))]

    def with_field(field):
        return [request(line, a, body="{" + field + ", " + body()[1:]) for line, body in ((post, order), (patch, change))]

    def of_bob(number):
        return [request(f"DELETE /api/orders/{number}?symbol=DEMO", a), request(f"PATCH /api/orders/{number}", a, body=change())]

    def then_a_second_one(line, *headers, body):
        return request(line, a, *headers, body=body, length=False) + request(post, a, body=order())

    whole = order()
    behind = "0\r\n\r\n" + request(post, a, body=order()).decode()
    return [
        ("no token", each_route(), 401, "unauthorized"),
        ("a wrong token", each_route(f"Authorization: Bearer {secrets.token_hex(32)}"), 401, "unauthorized"),
        ("two Authorization headers", each_route(a, b) + each_route(b, a) + each_route(a, a), 401, "unauthorized"),
        ("the token in the query", each_route(query=f"token={alice}") + each_route(query=f"Authorization=Bearer%20{alice}"),
         401, "unauthorized"),

        ("account in the body", with_field('"account": 9'), 400, "unknown_field"),
        ("account in the body, with the own number", with_field('"account": 2'), 400, "unknown_field"),
        ("account in the body, with its first letter as an escape", with_field(escaped + ": 9") + with_field(escaped + ": 2"),
         400, "unknown_field"),
        ("account in the query", each_route(a, query="account=9"), 400, "unknown_field"),
        ("account in the query, with the own number", each_route(a, query="account=2"), 400, "unknown_field"),
        ("account two times in the query", each_route(a, query="account=2&account=9"), 400, "unknown_field"),
        ("account in the query, with its first letter as an escape", each_route(a, query="%61ccount=9"), 400, "unknown_field"),
        ("account two times in the body", with_field('"account": 2, "account": 9') + with_field(f'"account": 2, {escaped}: 9'),
         400, "invalid_request"),

        ("the order of bob", of_bob(his), 404, "unknown_order"),
        ("the order of bob, with zeros before its number", of_bob(f"000{his}"), 404, "unknown_order"),
        ("the order of bob, as a number with a fraction", of_bob(f"{his}.0"), 400, "invalid_request"),
        ("the order of bob, in wide digits", of_bob(wide) + of_bob(coded), 400, "invalid_request"),

        ("a symbol that carries a second parameter", [request(f"DELETE /api/orders/{own}?symbol=DEMO%26account%3D1", a)],
         400, "invalid_instrument"),

        ("Content-Length together with Transfer-Encoding, and a second request behind it", [
            then_a_second_one(post, f"Content-Length: {len(whole)}", "Transfer-Encoding: chunked", body=whole),
            request(post, a, "Transfer-Encoding: chunked", body=behind),
            then_a_second_one(post, "Content-Length: 0", "Transfer-Encoding: chunked", body=""),
            request(delete, a, "Transfer-Encoding: chunked", body=behind)], 400, "invalid_request"),
        ("two different lengths, and a second request behind it", [
            then_a_second_one(post, f"Content-Length: {len(whole)}", "Content-Length: 0", body=whole),
            then_a_second_one(post, "Content-Length: 0", f"Content-Length: {len(whole)}", body=whole)], 400, "invalid_request"),

        ("a page of another site asks if it may send", [
            request(f"OPTIONS {path}", evil, f"Access-Control-Request-Method: {method}",
                    "Access-Control-Request-Headers: authorization,content-type")
            for path, method in (("/api/orders", "POST"), (f"/api/orders/{own}", "DELETE"))], 401, "unauthorized"),
        ("a page of another site sends an order", [
            request(post, evil, "Content-Type: text/plain", body=order())], 401, "unauthorized"),
    ]


def send(port, data):
    """The status, the JSON and all bytes that come back until the service closes the connection."""
    with socket.create_connection(("127.0.0.1", port), timeout=20) as connection:
        connection.sendall(data)
        connection.shutdown(socket.SHUT_WR)  # nothing more comes: also a service that waits for a next request ends here
        answer = b"".join(iter(lambda: connection.recv(65536), b""))
    head, _, rest = answer.partition(b"\r\n\r\n")
    return int(head.split()[1]), json.JSONDecoder().raw_decode(rest.decode())[0], answer.decode()


def test(parts):
    parts.start("core")
    parts.start("service")

    def state():
        return parts.sequence(), [ask(parts.core, "GET", f"/{route}?account={account}")
                                  for route in ("orders", "position") for account in (*ACCOUNTS.values(), 1)]

    def command(who, line, body=None):
        """The same bytes as in an attack, with one good token: the core takes the command."""
        before = parts.sequence()
        status, answer, _ = send(parts.service, request(line, f"Authorization: Bearer {parts.tokens[who]}", body=body))
        assert status == 200 and parts.sequence() == before + 1, answer
        time.sleep(PAUSE)
        return answer["reports"][0]["order_id"]

    own, gone, his = (command(who, "POST /api/orders", order()) for who in ("alice", "alice", "bob"))
    command("alice", f"PATCH /api/orders/{gone}", change())
    command("alice", f"DELETE /api/orders/{gone}?symbol=DEMO")
    print("ok: the core takes an order, an amend and a cancel in the form that the attacks have")

    before = state()
    for name, requests, status, error in attacks(parts.tokens["alice"], parts.tokens["bob"], own, his):
        for data in requests:
            got, body, answer = send(parts.service, data)
            seen = f"{name}\nsent: {data.decode()}\nanswer: {answer}"
            assert (got, body.get("error")) == (status, error), f"not {status} {error}: {seen}"
            assert answer.count("HTTP/1.") == 1, f"a second answer: {seen}"
            assert "access-control-" not in answer.lower(), f"another site may read this: {seen}"
            assert state() == before, f"something changed in the core: {seen}"
            if status != 401:
                time.sleep(PAUSE)
        print(f"ok: {name}: {len(requests)} x {status} {error}, and no new command in the core")

    time.sleep(1)  # the order in a second request can run up to one second after the answer to the first one
    assert state() == before, "something changed in the core after the last attack"
    command("alice", f"DELETE /api/orders/{own}?symbol=DEMO")
    command("bob", f"DELETE /api/orders/{his}?symbol=DEMO")
    print("ok: both orders still rested, and each owner can cancel the own one")

    time.sleep(1)  # so the cancel does not count
    token, sequence = f"Authorization: Bearer {parts.tokens['alice']}", parts.sequence()
    orders = [request("POST /api/orders", token, body=order(tif="ioc")) for _ in range(11)]
    with ThreadPoolExecutor(11) as pool:  # all at the same time: one after the other, a slow machine needs over a second
        fast = sorted(((status, body.get("error")) for status, body, _ in pool.map(send, [parts.service] * 11, orders)), key=str)
    assert fast == [(200, None)] * 10 + [(429, "rate_limited")], fast
    assert parts.sequence() == sequence + 10, "the core got the order that the service refused"
    print("ok: 11 orders at the same time: 10 x 200, 1 x 429 rate_limited, and 10 new commands in the core")


if __name__ == "__main__":
    if sys.version_info < (3, 11):
        print("skipped: Python 3.11 or later is needed")
        sys.exit(77)
    with tempfile.TemporaryDirectory() as data, Parts(sys.argv[1], data, ACCOUNTS) as parts:
        test(parts)
    print("PASS")
