"""The end-to-end approval test of issue #32: the real service in its own process, and a core behind HTTP.

One test for each clause of the issue, then restarts. The core is the stand-in, or a real lob_core:

    LOB_TEST_CORE_URL=http://127.0.0.1:8080 python -m pytest tests/test_end_to_end.py

Use a core with a log of its own: the tests leave orders in it. The tests that need a fault in the core run with
the stand-in only. With a real core, one more test compares the answers of the two, so that the stand-in stays true.
"""
import contextlib
import itertools
import json
import os
import re
import select
import signal
import stat
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

import pytest
from core_stand_in import StandInCore, answer as reply

OPS = Path(__file__).resolve().parents[1]
REAL_CORE = os.environ.get("LOB_TEST_CORE_URL")
TOKENS = {"alice": "alice-" + "7" * 32, "bob": "bob-" + "8" * 32}
ACCOUNT = 4032
ACCOUNTS = {"alice": ACCOUNT, "bob": ACCOUNT + 2}
client_ids = itertools.count(int(time.time() * 1000))  # new ones for each run: a real core remembers them


def request(method, url, body=None, token=None):
    req = urllib.request.Request(url, method=method, data=None if body is None else json.dumps(body).encode())
    if token:
        req.add_header("Authorization", f"Bearer {token}")
    try:
        with urllib.request.urlopen(req, timeout=15) as resp:
            return resp.status, json.load(resp)
    except urllib.error.HTTPError as e:
        return e.code, json.load(e)


class Service:
    def __init__(self, tmp_path, core_url):
        self.audit_file = tmp_path / "audit.log"
        self.env = {"PATH": os.environ["PATH"], "LOB_OPS_LISTEN": "127.0.0.1:0", "LOB_CORE_URL": core_url,
                    "LOB_OPS_DB": str(tmp_path / "queue.sqlite3"), "LOB_OPS_AUDIT_LOG": str(self.audit_file),
                    "LOB_OPS_TOKENS": ",".join(f"{name}:{token}:{ACCOUNTS[name]}" for name, token in TOKENS.items())}
        self.process = None

    def start(self, *command):
        self.process = subprocess.Popen([sys.executable, *(command or ("-m", "lob_ops.service"))], cwd=OPS, env=self.env,
                                        stderr=subprocess.PIPE, text=True, umask=0o022)  # the usual one of a login
        assert select.select([self.process.stderr], [], [], 20)[0], "the service said nothing for 20 seconds"
        line = self.process.stderr.readline()
        port = re.search(r"listening on 127\.0\.0\.1:(\d+), 2 token", line)
        assert port, line
        self.url = f"http://127.0.0.1:{port[1]}/ops-api"

    def stop(self, sig=signal.SIGTERM):
        self.process.send_signal(sig)
        self.stderr = self.process.communicate(timeout=20)[1]
        return self.process.returncode

    def kill(self):
        """For the end of a test, also of one that failed: no process stays, whatever state the service is in."""
        if self.process:
            self.process.kill()
            self.process.communicate()

    def __call__(self, who, method, path, body=None):
        return request(method, self.url + path, {} if method == "POST" and body is None else body, TOKENS[who])

    def propose_cancel(self, order_id, account=ACCOUNT):
        status, p = self("alice", "POST", "/proposals", {
            "title": f"Order {order_id} has no owner", "summary": "The client is gone.", "order_id": order_id,
            "query": "cancel order unknown terminal reject",
            "action": {"name": "cancel_order", "args": {"order_id": order_id, "account": account}}})
        assert status == 201, p
        return p

    def decide(self, p, approve=True, who="bob"):
        return self(who, "POST", f"/proposals/{p['id']}/decision", {"approve": approve, "digest": p["digest"]})

    def execute(self, p, who="alice"):
        return self(who, "POST", f"/proposals/{p['id']}/execute")


@pytest.fixture
def core():
    if REAL_CORE:
        yield None
    else:
        stand_in = StandInCore()
        yield stand_in
        stand_in.close()


@pytest.fixture
def core_url(core):
    return core.url if core else REAL_CORE.rstrip("/")


@pytest.fixture
def service(tmp_path, core_url):
    s = Service(tmp_path, core_url)
    try:
        s.start()
        yield s
    finally:
        s.kill()


def rest_an_order(core_url):
    status, answer = request("POST", f"{core_url}/orders", order())
    assert status == 200, answer
    return answer["reports"][0]["order_id"]


def order(**change):
    return {"symbol": "DEMO", "account": ACCOUNT, "client_id": next(client_ids), "side": "buy", "type": "limit",
            "tif": "gtc", "price": "1.00", "quantity": 1, **change}  # far below the market, so it rests


def is_working(core_url, order_id):
    orders = request("GET", f"{core_url}/orders?account={ACCOUNT}")[1]["orders"]
    return order_id in [o["order_id"] for o in orders]


@pytest.mark.skipif(not REAL_CORE, reason="compares the stand-in with a real core")
def test_the_stand_in_answers_as_the_real_core(core_url):
    body = order(account=ACCOUNT + 1)
    bad = [order(account=10_000), order(symbol="OTHER"), order(override=1), {"symbol": "DEMO"}, order(quantity=1.0), body]

    def life(url):
        """The answers about one order, from its start to a second cancel. Numbers count from its own first ones."""
        status, first = request("POST", f"{url}/orders", body)
        assert status == 200, first
        order_id, sequence = first["reports"][0]["order_id"], first["sequence"]
        orders, events = f"/orders?account={ACCOUNT + 1}", f"/events?order_id={order_id}"
        record = request("GET", url + events)[1]["events"][0]["record"]
        base = {"order_id": order_id, "sequence": sequence, "record": record}

        def own(x):
            if isinstance(x, list):
                return [own(y) for y in x]
            if isinstance(x, dict):
                return {k: v - base[k] if k in base else own(v) for k, v in x.items() if k != "oldest_record"}
            return x

        cancel, amend = f"/orders/{order_id}?symbol=DEMO&account=", f"/orders/{order_id}"
        change = {"symbol": "DEMO", "account": ACCOUNT + 1, "price": "1.01", "quantity": 3}
        steps = [("GET", orders), ("GET", events), ("PATCH", amend, change), ("GET", orders),
                 ("PATCH", amend, {**change, "account": 2, "quantity": 2}),  # of another account: 404 with a report
                 ("PATCH", amend, {**change, "side": "buy"}), ("PATCH", amend, {"symbol": "DEMO", "account": 2}),
                 ("PATCH", amend, {**change, "account": 10_000}), ("PATCH", "/orders/x", change),
                 ("GET", orders), ("GET", f"/position?account={ACCOUNT + 1}"), ("GET", "/position"), ("GET", "/orders"),
                 ("GET", "/orders?account=10000"), ("GET", "/position?account=2&symbol=DEMO"), ("DELETE", cancel + "10000"),
                 ("DELETE", f"/orders/{order_id}?symbol=DEMO"), ("DELETE", f"/orders/{order_id}?symbol=&account=1"),
                 ("DELETE", "/orders/x?symbol=DEMO&account=1"),
                 ("DELETE", cancel + "2"),  # of another account: 404 with a report
                 ("DELETE", cancel + str(ACCOUNT + 1)), ("DELETE", f"/orders/{order_id + 1000}?symbol=DEMO&account=1"),
                 ("PATCH", amend, change), ("PATCH", f"/orders/{order_id + 1000}", change),
                 ("GET", orders), ("GET", events), ("GET", events + "&limit=2"), ("GET", "/nothing")]
        answers = [("POST", request("POST", f"{url}/orders", b)) for b in bad]
        answers += [(path, request(method, url + path, *body)) for method, path, *body in steps]
        assert request("GET", url + events)[1]["oldest_record"] >= 1
        names = [re.sub(r"(/orders/|order_id=)\d+", r"\1N", path) for path, _ in answers]
        return [own(first), *((name, status, own(answer)) for name, (_, (status, answer)) in zip(names, answers))]

    stand_in = StandInCore()
    try:
        for real, ours in zip(life(core_url), life(stand_in.url), strict=True):
            assert real == ours
    finally:
        stand_in.close()


def test_each_person_can_change_only_their_own_orders(service, core_url):
    def ask(who, method, path, **fields):
        return request(method, service.url.replace("/ops-api", "/api") + path, fields or None, TOKENS[who])

    def listed(who):
        return {o["order_id"]: (o["price"], o["quantity"]) for o in ask(who, "GET", "/orders")[1]["orders"]}

    fields = {k: v for k, v in order().items() if k != "account"}
    assert ask("alice", "POST", "/orders", **{**fields, "quantity": 1.0})[1]["error"] == "invalid_number"
    status, answer = ask("alice", "POST", "/orders", **fields)
    assert status == 200 and answer["reports"][0]["kind"] == "accepted" and answer["reports"][0]["account"] == ACCOUNT
    order_id = answer["reports"][0]["order_id"]
    amend, cancel = {"symbol": "DEMO", "price": "1.01", "quantity": 2}, f"/orders/{order_id}?symbol=DEMO"
    refused = (404, {"error": "unknown_order", "message": "you have no open order with this id"})
    assert ask("bob", "PATCH", f"/orders/{order_id}", **amend) == ask("bob", "DELETE", cancel) == refused
    assert order_id not in listed("bob") and listed("alice")[order_id] == ("1.00", 1)
    assert ask("alice", "PATCH", f"/orders/{order_id}", **amend)[1]["reports"][0]["kind"] == "amended"
    assert listed("alice")[order_id] == ("1.01", 2)
    assert ask("alice", "DELETE", cancel)[1]["reports"][0]["kind"] == "cancelled" and order_id not in listed("alice")
    assert ask("alice", "DELETE", cancel) == refused
    for who, account in ACCOUNTS.items():
        assert ask(who, "GET", "/position") == (200, {"account": account, "position": 0})
        assert service(who, "GET", "/me") == (200, {"actor": who, "account": account})
    assert service.stop() == 0 and not [t for t in TOKENS.values() if t in service.stderr]


def test_after_a_lost_answer_the_same_client_id_never_trades_twice(service, core_url, serve):
    """What the 504 tells a person to do. In a real core, the order trades at once. In the stand-in, it rests."""
    lost, account = [], ACCOUNT + 3

    def between(handler):
        """Passes each request on to the core, and loses the answer to the first new order."""
        body = handler.rfile.read(int(handler.headers.get("Content-Length") or 0))
        status, answer = request(handler.command, core_url + handler.path, json.loads(body or "null"))
        if handler.command == "POST" and not lost:
            lost.append(status)
        else:
            reply(json.dumps(answer).encode(), status)(handler)

    def ask(method, path, fields=None):
        return request(method, service.url.replace("/ops-api", "/api") + path, fields, TOKENS["alice"])

    def state():
        return (ask("GET", "/position")[1]["position"], [o["client_id"] for o in ask("GET", "/orders")[1]["orders"]])

    service.stop()
    service.env.update(LOB_CORE_URL=serve(between)[0], LOB_OPS_TOKENS=f"alice:{TOKENS['alice']}:{account},bob:{TOKENS['bob']}")
    service.start()
    position, _ = state()
    assert request("POST", f"{core_url}/orders", order(account=account + 1, side="sell", price="2.00", quantity=3))[0] == 200
    new = {k: v for k, v in order(price="2.00", quantity=3).items() if k != "account"}
    status, answer = ask("POST", "/orders", new)
    assert (status, answer["error"], lost) == (504, "result_unknown", [200])
    after = state()
    assert after == ((position + 3, []) if REAL_CORE else (0, [new["client_id"]]))  # traded: not in the open orders
    status, answer = ask("POST", "/orders", new)
    assert (status, answer["error"]) == (400, "duplicate_client_order_id") and state() == after


def test_unapproved_proposal_cannot_execute(service, core_url):
    order_id = rest_an_order(core_url)
    p = service.propose_cancel(order_id)
    assert p["evidence"]["events"] and p["evidence"]["citations"]  # the core's events and the documents
    for who in TOKENS:
        assert service.execute(p, who)[0] == 409  # nobody approved it
    assert service.decide(p, who="alice")[0] == 409  # the proposer cannot
    assert service.execute(p)[0] == 409
    assert service.decide(p, approve=False)[1]["state"] == "rejected"
    assert service.execute(p)[0] == 409  # a rejected one does not run
    assert is_working(core_url, order_id)  # the core never got a cancel
    p = service.propose_cancel(order_id)
    assert service.decide(p)[1]["state"] == "approved"
    status, answer = service.execute(p)
    assert status == 200 and answer["result"]["status"] == "accepted"
    assert not is_working(core_url, order_id)  # and an approved one does what it says, one time
    assert service.execute(p)[0] == 409


def test_approval_cannot_bypass_backend_risk_checks(service, core_url):
    order_id = rest_an_order(core_url)
    first, second = service.propose_cancel(order_id), service.propose_cancel(order_id)
    assert service.decide(first)[0] == service.decide(second)[0] == 200
    assert service.execute(first)[1]["result"]["status"] == "accepted"
    status, answer = service.execute(second)  # approved, but the core says no
    assert status == 200 and answer["proposal"]["state"] == "executed"
    assert (answer["result"]["status"], answer["result"]["reason"]) == ("rejected", "already_terminal")
    override = {"name": "cancel_order", "args": {"order_id": order_id, "account": ACCOUNT, "override": 1}}
    assert service("alice", "POST", "/proposals", {"title": "t", "summary": "s", "action": override})[0] == 400


def test_an_approved_cancel_with_a_wrong_account_changes_nothing(service, core_url):
    """T40: two people can approve it, and the core still refuses it. Its answer shows no field of the order."""
    order_id, wrong = rest_an_order(core_url), ACCOUNT + 2
    p = service.propose_cancel(order_id, account=wrong)
    assert service.decide(p)[1]["state"] == "approved"
    status, answer = service.execute(p)
    assert status == 200 and answer["proposal"]["state"] == "executed"
    assert (answer["result"]["status"], answer["result"]["reason"]) == ("rejected", "unknown_order")
    assert answer["result"]["reports"] == [{"kind": "rejected", "account": wrong, "client_id": 0, "order_id": order_id,
                                            "quantity": 0, "remaining": 0, "reason": "unknown_order"}]
    assert is_working(core_url, order_id)


def test_audit_shows_actor_proposal_approval_result(service, core_url):
    order_id = rest_an_order(core_url)
    p = service.propose_cancel(order_id)
    service.execute(p, "bob")  # refused, and still in the log
    service.decide(p)
    result = service.execute(p)[1]["result"]
    records = [r for r in service("bob", "GET", "/audit?limit=200")[1]["records"] if r.get("proposal") == p["id"]][::-1]
    assert [(r["event"], r["actor"], r["outcome"]) for r in records] == [
        ("drafted", "alice", "ok"), ("executed", "bob", "denied"), ("approved", "bob", "ok"),
        ("executing", "alice", "ok"), ("executed", "alice", "ok")]
    last = records[-1]
    assert last["approver"] == "bob" and last["action"] == p["action"] and last["result"] == result
    assert last["result"]["sequence"] > 0  # points to the record in the event log
    on_disk = service.audit_file.read_text()
    assert len(on_disk.splitlines()) == 6  # the five steps, and the read of the events
    assert not [t for t in TOKENS.values() if t in on_disk]


def test_a_restart_keeps_the_queue(service, core_url):
    order_id = rest_an_order(core_url)
    waiting, ready = service.propose_cancel(order_id), service.propose_cancel(order_id)
    service.decide(ready)
    before = service("bob", "GET", "/proposals")[1]
    assert service.stop() == 0
    service.start()
    assert service("bob", "GET", "/proposals")[1] == before
    assert service.execute(waiting)[0] == 409
    assert service.execute(ready)[1]["result"]["status"] == "accepted" and not is_working(core_url, order_id)


@pytest.mark.skipif(bool(REAL_CORE), reason="needs a fault in the core")
def test_a_kill_during_the_send_never_sends_again(service, core):
    order_id = rest_an_order(core.url)
    p = service.propose_cancel(order_id)
    service.decide(p)
    core.fault = "hang"

    def lost():
        with pytest.raises(OSError):  # the connection dies with the service
            service.execute(p)

    client = threading.Thread(target=lost)
    client.start()
    wait_for(lambda: core.cancels)
    service.stop(signal.SIGKILL)
    client.join(5)
    core.fault = None
    service.start()
    (after,) = service("bob", "GET", "/proposals")[1]["proposals"]
    assert after["state"] == "executed" and after["result"]["status"] == "unknown"
    assert after["result"]["reason"] == "interrupted"
    assert service.execute(p)[0] == service.execute(p, "bob")[0] == 409 and len(core.cancels) == 1
    records = service("bob", "GET", "/audit")[1]["records"]
    assert [(r["actor"], r["outcome"]) for r in records if r.get("event") == "executed"][-1] == ("alice", "unknown")


@pytest.mark.skipif(bool(REAL_CORE), reason="needs a fault in the core")
def test_a_normal_stop_waits_for_the_answer_of_the_core(service, core):
    p = service.propose_cancel(rest_an_order(core.url))
    service.decide(p)
    core.fault, answers = "hang", []
    client = threading.Thread(target=lambda: answers.append(service.execute(p)))
    client.start()
    wait_for(lambda: core.cancels)
    service.process.send_signal(signal.SIGTERM)

    def closed():
        try:
            return service("bob", "GET", "/health")[0] != 200
        except OSError:
            return True

    wait_for(closed)  # it takes no new request: the stop has begun
    time.sleep(0.5)
    assert service.process.poll() is None  # but it still waits for the open one
    core.release.set()
    client.join(5)
    assert service.process.wait(5) == 0 and answers[0][1]["result"]["status"] == "accepted"
    service.start()
    assert service("bob", "GET", "/proposals")[1]["proposals"][0]["result"]["status"] == "accepted"


STOP_AFTER_A_REQUEST = """
import signal, socketserver, time
from lob_ops import service
real = socketserver.ThreadingMixIn.process_request
def process_request(self, *args):
    real(self, *args)
    time.sleep(0.5)  # the thread of the request ends in this time
    signal.raise_signal(signal.SIGTERM)
socketserver.ThreadingMixIn.process_request = process_request
service.main()
"""


def test_a_stop_is_never_lost(service):
    """SIGTERM arrives in the main thread while it still handles a new connection."""
    service.stop()
    service.start("-c", STOP_AFTER_A_REQUEST)
    assert service("bob", "GET", "/health")[0] == 200
    assert service.process.wait(5) == 0
    stderr = service.process.stderr.read()
    assert "stopped" in stderr and "Traceback" not in stderr


STOP_WHILE_AN_OLD_THREAD_IS_REMOVED = """
import signal, threading
from lob_ops import service
real = threading._maintain_shutdown_locks  # runs while Python holds the lock that each new thread needs
def maintain():
    real()
    if threading.current_thread() is threading.main_thread():
        threading._maintain_shutdown_locks = real
        signal.raise_signal(signal.SIGTERM)
threading._maintain_shutdown_locks = maintain
service.main()
"""


@pytest.mark.skipif(not hasattr(threading, "_maintain_shutdown_locks"), reason="a private name of Python 3.11 and 3.12")
def test_a_stop_never_waits_for_a_lock_that_it_holds(service):
    """SIGTERM arrives while the main thread removes the thread of an old request. The image has Python 3.12.

    No public name reaches this moment.
    """
    service.stop()
    service.start("-c", STOP_WHILE_AN_OLD_THREAD_IS_REMOVED)
    assert service("bob", "GET", "/health")[0] == 200
    time.sleep(0.3)  # its thread ends, and the next connection removes it
    with contextlib.suppress(OSError):
        urllib.request.urlopen(service.url + "/health", timeout=3).close()
    assert service.process.wait(5) == 0


def test_only_the_owner_can_read_the_files(service, tmp_path):
    service.propose_cancel(1)
    names = {f.name: stat.filemode(f.stat().st_mode) for f in tmp_path.iterdir()}
    assert names == dict.fromkeys(["audit.log", "queue.sqlite3", "queue.sqlite3-journal"], "-rw-------")


def test_a_bad_setting_stops_the_start_without_its_value(service, tmp_path):
    secret = "sk-secret"  # a person can put a key or a token into the wrong variable
    folder = tmp_path / secret
    folder.mkdir()
    queue, log, both, link = service.env["LOB_OPS_DB"], service.env["LOB_OPS_AUDIT_LOG"], str(folder / "new"), folder / "link"
    link.symlink_to(log)
    before = Path(queue).read_bytes()
    two = "LOB_OPS_DB and LOB_OPS_AUDIT_LOG must name two files"
    for change, text in [({"LOB_OPS_TOKENS": f"alice:{secret}"}, "LOB_OPS_TOKENS entry 1: the token must have at least 32"),
                         ({"LOB_OPS_DB": ""}, "LOB_OPS_DB must name"), ({"LOB_CORE_URL": secret}, "core URL must be"),
                         ({"LOB_OPS_LISTEN": secret}, "LOB_OPS_LISTEN must be host:port"),
                         ({"LOB_OPS_LISTEN": "127.0.0.1:65536"}, "LOB_OPS_LISTEN must be host:port"),
                         ({"LOB_OPS_LISTEN": ":0"}, "LOB_OPS_LISTEN must be host:port"),  # no host would mean every address
                         ({"LOB_OPS_LLM_DAILY_CALLS": secret}, "LOB_OPS_LLM_DAILY_CALLS must be"),
                         ({"LOB_OPS_SYMBOL": ""}, "LOB_OPS_SYMBOL must name"), ({"LOB_OPS_SYMBOL": " \t "}, "LOB_OPS_SYMBOL must name"),
                         ({"LOB_CORE_URL": f"http://{secret} core:8080"}, "core URL must be"),
                         ({"LOB_CORE_URL": f"http://core/{secret} x"}, "core URL must be"),
                         ({"LOB_CORE_URL": f"http://{secret}..core"}, "core URL must be"),
                         ({"LOB_OPS_DB": both, "LOB_OPS_AUDIT_LOG": both}, two), ({"LOB_OPS_DB": log}, two),
                         ({"LOB_OPS_DB": str(link)}, two), ({"LOB_OPS_DB": queue, "LOB_OPS_AUDIT_LOG": queue}, two),
                         ({"LOB_OPS_AUDIT_LOG": ""}, "LOB_OPS_AUDIT_LOG must name a file that the service can write"),
                         ({"LOB_OPS_AUDIT_LOG": str(folder)}, "can write: Is a directory"),
                         ({"LOB_OPS_AUDIT_LOG": str(folder / "none" / "audit.log")}, "can write: No such file or directory"),
                         ({"LOB_OPS_LISTEN": service.url[7:].removesuffix("/ops-api")}, "Address already in use"),
                         ({"LOB_OPS_DB": service.env["LOB_OPS_DB"]}, "database is locked")]:  # a second service
        change = {"LOB_OPS_DB": ":memory:", **change}
        run = subprocess.run([sys.executable, "-m", "lob_ops.service"], cwd=OPS, env={**service.env, **change},
                             capture_output=True, text=True, timeout=20)
        assert run.returncode == 1 and text in run.stderr and run.stderr.count("\n") == 1  # one line, no traceback
        assert "secret" not in run.stderr
    assert Path(queue).read_bytes() == before


def wait_for(ready, seconds=15):
    end = time.monotonic() + seconds
    while not ready():
        assert time.monotonic() < end, "it did not happen in time"
        time.sleep(0.01)
