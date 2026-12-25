#!/usr/bin/env python3
"""An order through all the parts, as a browser sends it, then a stop, a new start and a part that is killed.

    python3 test_stack.py              everything: run.py builds and starts it, and the test knows only the pages
    python3 test_stack.py <lob_core>   for ctest: the core and the approval service, without a build and the pages

Each run has free ports and a new data folder. Exit code 77: skipped, because Python is too old.
"""
import base64
import json
import os
import random
import re
import signal
import socket
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
from contextlib import suppress
from pathlib import Path

ROOT = Path(__file__).resolve().parent
ACCOUNTS = {"alice": 2, "bob": 1}
http = urllib.request.build_opener(urllib.request.ProxyHandler({}))  # no proxy of this machine


def free_ports(count):
    """Below the ports that a system gives to outgoing connections: none of those can take one of these."""
    ports = set()
    while len(ports) < count:
        port = random.randrange(20000, 32000)
        try:
            socket.create_server(("127.0.0.1", port)).close()
        except OSError:
            continue
        ports.add(port)
    return list(ports)


class Stack:
    """run.py in a process of its own."""

    def __init__(self, env, lob_core):
        command = ["-c", "import sys, run; run.main(sys.argv[1])", lob_core] if lob_core else ["run.py"]
        self.process = subprocess.Popen([sys.executable, "-B", *command], cwd=ROOT, env=env, text=True,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
        self.output, self.parts = "", {}

    def ready(self):
        """Returns when all parts answer."""
        while "\n  bob " not in self.output:
            line = self.process.stdout.readline()
            self.output += line
            assert line, "run.py ended before all parts answered"
        people = re.findall(r"^  (\w+) \(account (\d)\) (\w+)$", self.output, re.M)
        assert {name: int(account) for name, account, _ in people} == ACCOUNTS, "run.py prints other people or accounts"
        self.tokens = {name: token for name, _, token in people}
        self.parts = {name: int(pid) for name, pid in re.findall(r"^The (.+) runs on .*, process (\d+)$", self.output, re.M)}

    def end(self):
        """Waits for the end of run.py and of each process that has its output, so of every part."""
        self.output += self.process.communicate(timeout=90)[0]
        for name, pid in self.parts.items():
            try:
                os.kill(pid, 0)
            except ProcessLookupError:
                continue
            raise AssertionError(f"the {name} still runs")
        return self.process.returncode


class Feed:
    """The book as a page builds it from /ws/: a snapshot, then the diffs, each with the next sequence."""

    def __init__(self, address, origin):
        self.socket = socket.create_connection(address, timeout=10)
        key = base64.b64encode(os.urandom(16)).decode()
        self.socket.sendall((f"GET /ws/ HTTP/1.1\r\nHost: {address[0]}:{address[1]}\r\nOrigin: {origin}\r\nUpgrade: websocket\r\n"
                             f"Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: {key}\r\n\r\n").encode())
        self.stream = self.socket.makefile("rb")
        status = self.stream.readline()
        assert b" 101 " in status, f"/ws/ answered {status}"
        while self.stream.readline() != b"\r\n":
            pass
        self.book, self.sequence = {}, None

    def read(self):
        kind, size = self.stream.read(2)
        if size > 125:
            size = int.from_bytes(self.stream.read(2 if size == 126 else 8), "big")
        data = self.stream.read(size)
        if kind != 0x81:  # not a text: a ping
            return
        message = json.loads(data)
        if message["type"] == "snapshot":
            self.book = {(side, level["price"]): level["quantity"]
                         for side, levels in (("buy", message["bids"]), ("sell", message["asks"])) for level in levels}
        else:
            assert message["sequence"] == self.sequence + 1, "a diff is missing"
            self.book.update(((level["side"], level["price"]), level["quantity"]) for level in message["levels"])
        self.sequence = message["sequence"]

    def shows(self, price, quantity):
        """Reads until the buy side has this quantity at the price. Fails after 10 seconds without a message."""
        while self.sequence is None or self.book.get(("buy", price), 0) != quantity:
            self.read()


def check_the_checks(env, port):
    """An old Python, an empty PATH and a port that is taken: one answer names all of them, and nothing starts."""
    with tempfile.TemporaryDirectory() as empty, socket.create_server(("127.0.0.1", port)):
        run = subprocess.run([sys.executable, "-B", "-c", "import sys; sys.version_info = (3, 9); import run; run.main()"],
                             cwd=ROOT, env={**env, "PATH": empty}, capture_output=True, text=True, timeout=30)
    assert run.returncode == 1 and run.stdout == "", run
    assert re.findall(r"^(Python 3.11 or later is needed|\w+ is missing|The core needs 127.0.0.1:\d+)", run.stderr, re.M) == [
        "Python 3.11 or later is needed", "cmake is missing", "node is missing", "npm is missing",
        f"The core needs 127.0.0.1:{port}"], run.stderr
    print("ok 0: run.py names each missing tool and the port that is taken")


def test(lob_core, folder):
    core, ops, pages = free_ports(3)
    # No setting of the caller, and no key: a test never calls the language model.
    env = {name: value for name, value in os.environ.items() if not name.startswith("LOB_") and name != "ANTHROPIC_API_KEY"}
    env |= {"LOB_LISTEN": f"127.0.0.1:{core}", "LOB_OPS_LISTEN": f"127.0.0.1:{ops}", "LOB_PAGES_LISTEN": f"127.0.0.1:{pages}",
            "LOB_LOG_DIR": f"{folder}/log", "LOB_SNAPSHOT_DIR": f"{folder}/snapshots",
            "LOB_OPS_DB": f"{folder}/queue.sqlite3", "LOB_OPS_AUDIT_LOG": f"{folder}/audit.log"}
    check_the_checks(env, core)
    stack = Stack(env, lob_core)
    try:
        stack.ready()
        if lob_core:
            origin = "http://127.0.0.1:5173"
            ops_url, feed_at = f"http://127.0.0.1:{ops}", ("127.0.0.1", core)
        else:
            origin = re.search(r"^Open (http://.*)/ and", stack.output, re.M)[1]
            ops_url, feed_at = origin, ("127.0.0.1", pages)

        def ask(method, url, body=None, token=None):
            request = urllib.request.Request(url, method=method, data=None if body is None else json.dumps(body).encode())
            if method != "GET":
                request.add_header("Origin", origin)
            if token:
                request.add_header("Authorization", f"Bearer {token}")
            try:
                with http.open(request, timeout=15) as answer:
                    return answer.status, answer.read()
            except urllib.error.HTTPError as e:
                return e.code, e.read()

        def orders(who, method, path="", **fields):
            """No request names an account: the token gives it."""
            status, answer = ask(method, f"{ops_url}/api/orders{path}", {"symbol": "DEMO", **fields} if fields else None,
                                 stack.tokens.get(who))
            return status, json.loads(answer)

        def order(method, path="", **fields):
            status, answer = orders("alice", method, path, **fields)
            assert status == 200, (status, answer)
            return answer["reports"][0]

        def new_order(client_id, price):
            report = order("POST", client_id=client_id, side="buy", type="limit", tif="gtc", price=price, quantity=4)
            assert (report["kind"], report["remaining"], report["account"]) == ("accepted", 4, ACCOUNTS["alice"]), report
            feed.shows(price, 4)
            return report["order_id"]

        def open_orders():
            return orders("alice", "GET")[1]["orders"]

        def queue(who, method, path, body=None):
            status, answer = ask(method, f"{ops_url}/ops-api{path}", {} if method == "POST" and body is None else body,
                                 stack.tokens[who])
            return status, json.loads(answer)

        def propose(order_id):
            status, proposal = queue("alice", "POST", "/proposals", {
                "title": "The client is gone", "summary": "Cancel the order.", "order_id": order_id,
                "action": {"name": "cancel_order", "args": {"order_id": order_id, "account": ACCOUNTS["alice"]}}})
            assert status == 201 and proposal["evidence"]["events"], proposal
            return proposal

        if not lob_core:
            for site in (origin, origin.replace("127.0.0.1", "localhost")):
                for path in ("/", "/book"):
                    status, page = ask("GET", site + path)
                    assert status == 200 and b'<div id="root">' in page, (site + path, status)
                name = re.search(rb'src="(/assets/[^"]+\.js)"', page)[1].decode()
                status, script = ask("GET", site + name)
                assert status == 200 and script != page, "the page server has no script, and gives the page in its place"
            print("ok 1: a page and its script load, on 127.0.0.1 and on localhost")

        feed = Feed(feed_at, origin)
        feed.read()
        assert feed.book == {}
        print("ok 2: /ws/ gives the empty book")

        first = new_order(1, "99.50")
        print("ok 3: a new order gets its report, and /ws/ shows it")

        before = open_orders()
        assert before[0]["order_id"] == first and orders("bob", "GET")[1]["orders"] == []
        assert orders("nobody", "GET")[0] == 401
        for status, answer in (orders("bob", "DELETE", f"/{first}?symbol=DEMO"),
                               orders("bob", "PATCH", f"/{first}", price="99.40", quantity=3)):
            assert (status, answer.get("error")) == (404, "unknown_order"), (status, answer)
        assert open_orders() == before
        print("ok 4: bob can neither see, cancel nor amend the order of alice, and a request without a token gets a 401")

        if not lob_core:
            assert json.loads(ask("GET", f"{origin}/api/health")[1])["symbol"] == "DEMO"
            assert json.loads(ask("GET", f"{origin}/api/book/DEMO")[1])["bids"][0]["price"] == "99.50"
            other = {"symbol": "DEMO", "account": 9, "client_id": 1, "side": "buy", "type": "limit", "tif": "gtc",
                     "price": "99.10", "quantity": 4}

            def commands():
                return re.search(rb"^lob_last_sequence (\d+)$", ask("GET", f"{origin}/api/metrics")[1], re.M)[1]
            before = commands()
            for path in ("/api//orders", "/apiorders", "/API/orders", "/api/%6Frders", "/api/book/../orders", "/api/book%2Fx/../orders",
                         "/api/\\orders", "/api/book/..\\orders", "/api//position", "/api/events"):
                assert ask("GET", f"{origin}{path}?account=2")[1] == page, f"{path} gives another answer than the page"
                ask("POST", origin + path, other)
                assert commands() == before, f"the core got an order through {path}"
            for path, refusal in (("/ws/../orders", (404, "not_found")), ("/ops-api/../orders", (401, "unauthorized"))):
                for method, body in (("GET", None), ("POST", other)):  # they go to the core and to the ops service as they are
                    status, answer = ask(method, f"{origin}{path}?account=2", body)
                    assert (status, json.loads(answer)["error"]) == refusal, (path, status, answer)
            assert commands() == before
            print("ok 5: no other spelling of an order route, and not /api/events, gets an answer of an order route of the core")

        assert order("PATCH", f"/{first}", price="99.40", quantity=3)["kind"] == "amended"
        feed.shows("99.50", 0)
        feed.shows("99.40", 3)
        assert order("DELETE", f"/{first}?symbol=DEMO")["kind"] == "cancelled"
        feed.shows("99.40", 0)
        print("ok 6: an amend and a cancel show on /ws/")

        second = new_order(2, "99.30")
        proposal = propose(second)
        decision = f"/proposals/{proposal['id']}/decision", {"approve": True, "digest": proposal["digest"]}
        assert queue("alice", "POST", *decision)[0] == 409, "the proposer approved"
        assert open_orders()[0]["order_id"] == second
        assert queue("bob", "POST", *decision)[0] == 200
        status, answer = queue("alice", "POST", f"/proposals/{proposal['id']}/execute")
        assert (status, answer["result"]["status"]) == (200, "accepted"), answer
        feed.shows("99.30", 0)
        assert open_orders() == []
        steps = [(r["event"], r["actor"], r["outcome"]) for r in reversed(queue("bob", "GET", "/audit")[1]["records"])
                 if r.get("proposal") == proposal["id"]]
        assert steps == [("drafted", "alice", "ok"), ("approved", "alice", "denied"), ("approved", "bob", "ok"),
                         ("executing", "alice", "ok"), ("executed", "alice", "ok")], steps
        print("ok 7: a cancel needs a second person, runs, and the audit log has each step with its actor")

        propose(new_order(3, "99.20"))
        before = open_orders(), queue("bob", "GET", "/proposals")[1]["proposals"]
        os.killpg(stack.process.pid, signal.SIGINT)  # as a terminal does at Ctrl-C
        assert stack.end() == 0
        last_words = [stack.output.index(text) for text in ("INFO stopped", '"event":"stopped","signal":15')]
        assert last_words == sorted(last_words), "the core stopped before the approval service"
        for port in (core, ops, pages):
            socket.create_server(("127.0.0.1", port)).close()
        stack = Stack(env, lob_core)
        stack.ready()
        assert (open_orders(), queue("bob", "GET", "/proposals")[1]["proposals"]) == before
        assert [p["state"] for p in before[1]] == ["drafted", "executed"] and len(before[0]) == 1
        Feed(feed_at, origin.replace("127.0.0.1", "localhost")).shows("99.20", 4)  # the other address that a person can type
        print("ok 8: Ctrl-C leaves no process, and a new start has the same orders and the same queue")

        os.kill(stack.parts["approval service"], signal.SIGKILL)
        assert stack.end() == 1
        assert "\nThe approval service ended by itself with code -9." in stack.output
        print("ok 9: when one part is killed, run.py stops the others, names it and exits with 1")
    except BaseException:
        if not stack.process.stdout.closed:
            stack.process.terminate()
            stack.process.wait()
            for pid in stack.parts.values():  # one that run.py left behind would keep its output open
                with suppress(ProcessLookupError):
                    os.kill(pid, signal.SIGKILL)
            stack.output += stack.process.communicate()[0]
        output = re.sub("[0-9a-f]{64}", "(token)", stack.output)  # everybody can read the log of a CI run
        print(f"--- the output of run.py ---\n{output}---")
        raise


if __name__ == "__main__":
    if sys.version_info < (3, 11):
        print("skipped: Python 3.11 or later is needed")
        sys.exit(77)
    with tempfile.TemporaryDirectory() as data:
        test(sys.argv[1] if len(sys.argv) > 1 else None, data)
    print("PASS")
