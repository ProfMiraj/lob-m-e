"""The HTTP service: who may do what, what it refuses, and its limits. The queue's own rules are in test_hitl.py."""
import http.client
import json
import logging
import re
import socket
import struct
import threading
import time
from pathlib import Path

import pytest
from core_stand_in import StandInCore

from lob_ops import hitl, service, tools
from lob_ops.gateway import CoreGateway

ALICE, BOB, CAROL = "a" * 31 + "1", "b" * 31 + "2", "c" * 40
TOKENS = f"alice:{ALICE}, bob:{BOB},carol:{CAROL}"
BY_NAME = {"alice": ALICE, "bob": BOB, "carol": CAROL}
INCIDENT = {"title": "Stuck order 1", "summary": "Order 1 rests and its owner is gone."}
CANCEL = {"name": "cancel_order", "args": {"order_id": 1, "account": 3}}
ORDER = {"symbol": "DEMO", "account": 3, "client_id": 1, "side": "buy", "type": "limit", "tif": "gtc",
         "price": "1.00", "quantity": 5}


def not_json(name):
    raise AssertionError(f"a browser cannot read {name}")


class Client:
    def __init__(self, server):
        self.address, self.queue, self.server = server.server_address, server.queue, server

    def __call__(self, method, path, body=None, who="alice", headers=None):
        """status, JSON body, headers. body: bytes as they are, or a value to send as JSON."""
        conn = http.client.HTTPConnection(*self.address, timeout=12)
        headers = dict(headers or {})
        if who:
            headers["Authorization"] = f"Bearer {BY_NAME[who]}"
        if body is not None and not isinstance(body, bytes):
            body = json.dumps(body).encode()
        conn.request(method, path, body=body, headers=headers)
        resp = conn.getresponse()
        answer = json.loads(resp.read(), parse_constant=not_json)
        conn.close()
        return resp.status, answer, resp.headers

    def raw(self, data, timeout=5):
        """Send these bytes and return all bytes of the answer."""
        with socket.create_connection(self.address, timeout=timeout) as s:
            s.sendall(data)
            answer = b""
            while chunk := s.recv(65536):
                answer += chunk
            return answer

    def propose(self, who="alice", **more):
        status, proposal, _ = self("POST", "/ops-api/proposals", {**INCIDENT, "action": CANCEL, **more}, who)
        assert status == 201
        return proposal


def start(core, tokens=TOKENS):
    queue = hitl.Queue(tools.HttpBackend(core.url), CoreGateway(core.url))
    server = service.Server(("127.0.0.1", 0), queue, service.parse_tokens(tokens), core.url)
    threading.Thread(target=server.serve_forever, args=(0.02,), daemon=True).start()
    return server


@pytest.fixture
def core():
    c = StandInCore()
    c.answer("POST", "/orders", {}, json.dumps(ORDER).encode())  # order 1 rests
    yield c
    c.close()


@pytest.fixture
def audit(tmp_path, monkeypatch):
    p = tmp_path / "audit.log"
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", str(p))
    return lambda: p.read_text() if p.exists() else ""


@pytest.fixture
def api(core, audit):
    server = start(core)
    yield Client(server)
    server.shutdown()
    server.server_close()


# Who

def test_me_is_the_person_of_the_token_and_the_account(core, audit):
    server = start(core, f"alice:{ALICE}:2,bob:{BOB}:0,carol:{CAROL}")
    api = Client(server)
    for who, account in (("alice", 2), ("bob", 0), ("carol", None)):
        assert api("GET", "/ops-api/me", who=who)[:2] == (200, {"actor": who, "account": account})
    for headers in ({}, {"Authorization": "Bearer " + "x" * 40}):
        status, answer, _ = api("GET", "/ops-api/me", who=None, headers=headers)
        assert (status, answer["error"]) == (401, "unauthorized")
    assert api("GET", "/ops-api/me?account=2")[0] == 400 and api("POST", "/ops-api/me", {})[0] == 405
    server.shutdown()
    server.server_close()


def test_health_is_open_and_every_other_route_needs_a_token(api, audit):
    assert api("GET", "/ops-api/health", who=None)[:2] == (200, {"status": "ok"})
    pid = api.propose()["id"]
    before = audit()
    for method, path in [("GET", "/ops-api/proposals"), ("POST", "/ops-api/proposals"), ("GET", "/ops-api/audit"),
                         ("POST", f"/ops-api/proposals/{pid}/edit"), ("POST", f"/ops-api/proposals/{pid}/decision"),
                         ("POST", f"/ops-api/proposals/{pid}/execute"), ("GET", "/ops-api/nope")]:
        status, answer, headers = api(method, path, {} if method == "POST" else None, who=None)
        assert (status, answer["error"], headers["WWW-Authenticate"]) == (401, "unauthorized", "Bearer")
    assert audit() == before  # a stranger writes nothing to the disk


def test_closed_when_no_token_is_configured(core, audit):
    for setting in ("", "  "):
        server = start(core, setting)
        api = Client(server)
        assert api("GET", "/ops-api/health", who=None)[0] == 200
        for who in (None, "alice"):
            for method, path in (("GET", "/ops-api/proposals"), ("GET", "/ops-api/audit"), ("DELETE", "/ops-api/proposals"),
                                 ("GET", "/ops-api/me")):
                status, answer, _ = api(method, path, who=who)
                assert (status, answer["error"]) == (503, "auth_not_configured")
        server.shutdown()
        server.server_close()


@pytest.mark.parametrize("lines", [
    ["Authorization: Bearer " + ALICE[:-1]], ["Authorization: Bearer " + ALICE + "x"], ["Authorization: Bearer"],
    ["Authorization: Bearer "], ["Authorization: Basic " + ALICE], ["Authorization: " + ALICE],
    ["Authorization: Bearer alice:" + ALICE], ["Authorization: Bearer " + ALICE.upper()],
    ["Authorization: Bearer " + ALICE + " " + BOB], ["Authorization: Bearer " + ALICE, "Authorization: Bearer " + BOB],
    ["Authorization: Bearer \xff\xfe"], ["X-Token: " + ALICE],
])
def test_a_wrong_token_is_refused(api, lines):
    request = "\r\n".join(["GET /ops-api/proposals HTTP/1.1", "Host: x", *lines, "", ""]).encode("latin-1")
    assert api.raw(request).startswith(b"HTTP/1.0 401 ")


def test_a_token_in_the_url_is_not_a_login(api):
    assert api("GET", f"/ops-api/proposals?token={ALICE}", who=None)[0] == 401


def test_every_configured_token_is_compared(api, monkeypatch):
    compared = []
    real = service.hmac.compare_digest
    monkeypatch.setattr(service.hmac, "compare_digest", lambda a, b: compared.append(1) or real(a, b))
    assert api("GET", "/ops-api/proposals", who="alice")[1]["actor"] == "alice"  # the first token
    assert len(compared) == 3
    assert api("GET", "/ops-api/proposals", who=None)[0] == 401
    assert len(compared) == 6


@pytest.mark.parametrize("setting, entry", [
    ("alice:" + "x" * 31, 1), (ALICE, 1), (":" + ALICE, 1), ("alice:", 1), ("alice", 1),
    (f"alice:{ALICE},", 2), (f"alice:{ALICE},,bob:{BOB}", 2),
    (f"alice:{ALICE},alice:{BOB}", 2), (f"alice:{ALICE},bob:{ALICE}", 2),
    (f"Alice:{ALICE}", 1), (f"al ice:{ALICE}", 1), (f"llm:{ALICE}", 1), (f"drafter:{ALICE}", 1),
    (f"-alice:{ALICE}", 1), (f".alice:{ALICE}", 1), (f"system:{ALICE}", 1), (f"mcp-client:{ALICE}", 1), (f"unknown:{ALICE}", 1),
    (f"alice:{ALICE} {BOB}", 1), (f"alice:{ALICE}é", 1), (f"alice:{ALICE};bob:{BOB}", 1),
    *((f"alice:{ALICE}:{account}", 1) for account in ("", "-1", "10000", "+2", "2.0", " 2", "0x2", "２", "x", ALICE, "2:3", "2:")),
    (f"alice:{ALICE}:7,bob:{BOB}:7", 2), (f"alice:{ALICE}:7,bob:{BOB}:07", 2), (f"alice:{ALICE}:0,bob:{BOB}:0", 2),
])
def test_a_malformed_token_setting_stops_the_start(setting, entry):
    with pytest.raises(ValueError) as e:
        service.parse_tokens(setting)
    assert str(e.value).startswith(f"LOB_OPS_TOKENS entry {entry}: ")
    assert ALICE not in str(e.value) and "xxx" not in str(e.value)


def test_a_token_can_have_an_account():
    setting = f"alice:{ALICE}:2, bob:{BOB}:0,carol:{CAROL},dave:{'d' * 32}:0009,erin:{'e' * 32}:9999"
    accounts = {name: account for name, (_, account) in service.parse_tokens(setting).items()}
    assert accounts == {"alice": 2, "bob": 0, "carol": None, "dave": 9, "erin": 9999}


def test_no_token_in_logs_audit_answers_or_reprs(api, core, audit, caplog, capfd, monkeypatch):
    caplog.set_level(logging.DEBUG)
    answers = [api.propose(), api("GET", "/ops-api/audit")[1], api("GET", "/ops-api/nope")[1],
               api("POST", "/ops-api/proposals", b"{")[1], api("POST", "/ops-api/proposals/P1/execute")[1]]
    monkeypatch.setattr(api.queue, "list", lambda: 1 / 0)
    answers.append(api("GET", "/ops-api/proposals")[1])
    assert answers[-1]["error"] == "internal_error" and "ZeroDivisionError" in caplog.text
    seen = repr(answers) + audit() + caplog.text + repr(capfd.readouterr()) + repr(service.parse_tokens(TOKENS))
    assert "a" * 20 not in seen and "alice" in seen


# Approval rules over HTTP

def test_the_proposer_is_the_token_and_cannot_approve(api, core):
    core.answer("POST", "/orders", {}, json.dumps({**ORDER, "client_id": 2}).encode())  # order 2
    p = api.propose("alice")
    assert p["proposer"] == "alice" and p["state"] == "drafted"
    path = f"/ops-api/proposals/{p['id']}"
    yes = {"approve": True, "digest": p["digest"]}
    assert api("POST", "/ops-api/proposals", {**INCIDENT, "proposer": "bob"})[0] == 400  # nobody proposes for another
    assert api("POST", f"{path}/execute", who="bob")[1]["error"] == "refused"  # not approved
    assert api("POST", f"{path}/decision", yes, "alice")[:2] == (
        409, {"error": "refused", "message": "approval needs a human who neither proposed nor edited it"})
    status, edited, _ = api("POST", f"{path}/edit", {"action": {**CANCEL, "args": {"order_id": 2, "account": 3}}}, "bob")
    assert status == 200 and edited["editors"] == ["bob"] and edited["digest"] != p["digest"]
    assert api("POST", f"{path}/decision", {**yes, "digest": edited["digest"]}, "bob")[0] == 409  # his own edit
    assert api("POST", f"{path}/decision", yes, "carol")[0] == 409  # she read the version before the edit
    assert core.cancels == []
    status, done, _ = api("POST", f"{path}/decision", {**yes, "digest": edited["digest"]}, "carol")
    assert (status, done["state"], done["approver"]) == (200, "approved", "carol")
    status, done, _ = api("POST", f"{path}/execute", who="alice")
    assert status == 200 and done["result"]["status"] == "accepted" and done["proposal"]["state"] == "executed"
    assert done["proposal"]["result"] == done["result"] and core.cancels == ["/orders/2?symbol=DEMO&account=3"]
    assert api("POST", f"{path}/execute", who="alice")[0] == 409 and len(core.cancels) == 1


def test_a_core_reject_is_a_result_not_an_error(api):
    p = api.propose(action={"name": "cancel_order", "args": {"order_id": 99, "account": 3}})
    api("POST", f"/ops-api/proposals/{p['id']}/decision", {"approve": True, "digest": p["digest"]}, "bob")
    status, answer, _ = api("POST", f"/ops-api/proposals/{p['id']}/execute")
    assert status == 200 and (answer["result"]["status"], answer["result"]["reason"]) == ("rejected", "unknown_order")


def test_proposals_are_newest_first_with_the_events_of_the_order(api):
    api.propose(), api.propose(order_id=1)
    listed = api("GET", "/ops-api/proposals")[1]["proposals"]
    assert [p["id"] for p in listed] == ["P2", "P1"]
    assert listed[0]["evidence"]["events"][0]["type"] == "OrderAccepted" and listed[1]["evidence"]["events"] == []


def test_the_evidence_says_when_it_can_be_incomplete(api, core):
    """The core has its last 10,000 records in memory, and gives 100 of an order: an old order can show no event."""
    evidence = lambda order_id: re.search(r"Evidence: (.*?); docs: ", api.propose(order_id=order_id)["summary"])[1]
    assert evidence(99) == "0 event(s) of order 99 in the core's memory (at most the newest 100)"
    for _ in range(98):
        core._event("OrderAmended", 1, 3, 1)
    assert evidence(1) == "99 event(s) of order 1"
    for _ in range(5):
        core._event("OrderAmended", 1, 3, 1)
    assert evidence(1) == "100 event(s) of order 1 in the core's memory (at most the newest 100)"
    events = api("GET", "/ops-api/proposals")[1]["proposals"][0]["evidence"]["events"]
    assert [e["record"] for e in events] == list(range(5, 105))


def test_nothing_is_proposed_when_the_core_is_down(audit):
    core = StandInCore()
    core.close()
    server = start(core)
    api = Client(server)
    status, answer, _ = api("POST", "/ops-api/proposals", {**INCIDENT, "order_id": 1})
    assert (status, answer["error"]) == (503, "core_unavailable")
    assert api.propose(action=None)["id"] == "P1"  # an incident note still works
    server.shutdown()
    server.server_close()


@pytest.mark.parametrize("core_is_up", [True, False])
def test_an_audit_log_that_cannot_be_written_is_not_a_core_that_is_down(api, core, tmp_path, monkeypatch, caplog, core_is_up):
    if not core_is_up:
        monkeypatch.setattr(api.queue.backend, "base_url", "http://127.0.0.1:1")
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", str(tmp_path))  # a folder: every write fails
    status, answer, _ = api("POST", "/ops-api/proposals", {**INCIDENT, "order_id": 1})
    assert (status, answer["error"]) == (500, "internal_error") and api.queue.list() == []
    assert "POST failed: AuditError at tools.py" in caplog.text and str(tmp_path) not in caplog.text


@pytest.mark.parametrize("answer", [b'{"events": "abc"}', b'{"events": 5}', b'{"events": {"a": 1}}', b'{"events": null}',
                                    b"{}", b"[]", b'"events"'])
def test_events_that_are_not_a_list_never_get_into_a_proposal(api, core, answer):
    core.answer = lambda *request: (200, answer)
    status, got, _ = api("POST", "/ops-api/proposals", {**INCIDENT, "order_id": 1})
    assert (status, got["error"]) == (503, "core_unavailable") and api.queue.list() == []


def test_a_number_that_is_not_json_never_gets_from_the_core_into_a_proposal(api, core):
    core.events[0]["price"] = float("inf")  # the stand-in then sends Infinity
    status, answer, _ = api("POST", "/ops-api/proposals", {**INCIDENT, "order_id": 1})
    assert (status, answer["error"]) == (503, "core_unavailable") and api.queue.list() == []
    core.fault = (200, b'{"sequence": 2, "reports": [{"kind": "cancelled", "order_id": 1, "price": 1e999}]}')
    p = api.propose()
    api("POST", f"/ops-api/proposals/{p['id']}/decision", {"approve": True, "digest": p["digest"]}, "bob")
    result = api("POST", f"/ops-api/proposals/{p['id']}/execute")[1]["result"]
    assert result["status"] == "unknown" and "reports" not in result


def test_a_deep_answer_of_the_core_does_not_stop_the_queue(api, core):
    first, second = api.propose(), api.propose()
    for p in (first, second):
        api("POST", f"/ops-api/proposals/{p['id']}/decision", {"approve": True, "digest": p["digest"]}, "bob")
    core.fault = (200, b'{"reports": [{"kind": "cancelled", "order_id": 1, "x": ' + b"[" * 900 + b"]" * 900 + b"}]}")
    status, answer, _ = api("POST", f"/ops-api/proposals/{first['id']}/execute")
    assert status == 200 and answer["result"]["status"] == "unknown"
    core.fault = None
    assert api("GET", "/ops-api/proposals")[0] == 200
    assert api("POST", f"/ops-api/proposals/{second['id']}/execute")[1]["result"]["status"] == "accepted"


# Strict bodies

@pytest.mark.parametrize("body", [
    b"", b"[]", b"null", b"{", b'"x"', b"\xff", b"[" * 10_000, b'{"title": "a", "title": "b", "summary": "s"}',
    {}, {"title": "t"}, {**INCIDENT, "extra": 1}, {**INCIDENT, "title": 5}, {**INCIDENT, "title": ""},
    {**INCIDENT, "title": "  "}, {**INCIDENT, "title": "x" * 201}, {**INCIDENT, "summary": "x" * 4001},
    {**INCIDENT, "summary": None}, {**INCIDENT, "query": ""}, {**INCIDENT, "query": None}, {**INCIDENT, "query": "x" * 501},
    {**INCIDENT, "summary": " \n\t "}, {**INCIDENT, "query": " \n\t "},
    {**INCIDENT, "order_id": "1"}, {**INCIDENT, "order_id": 1.0}, {**INCIDENT, "order_id": True},
    {**INCIDENT, "order_id": -1}, {**INCIDENT, "order_id": 1 << 53}, {**INCIDENT, "order_id": None},
    b'{"title": "t", "summary": "s", "order_id": NaN}',
    b'{"title": "t", "summary": "s", "action": {"name": "x", "args": 1e999}}',  # Python reads it as Infinity
    b'{"title": "t", "summary": "s", "action": ' + b"[" * 600 + b"]" * 600 + b"}",
    b'{"title": "t", "summary": "s", "order_id": ' + b"9" * 5000 + b"}",
    {**INCIDENT, "action": "cancel"}, {**INCIDENT, "action": {"name": "halt", "args": {}}},
    {**INCIDENT, "action": {**CANCEL, "override": True}},
    {**INCIDENT, "action": {"name": "cancel_order", "args": {"order_id": 1}}},
    {**INCIDENT, "action": {"name": "cancel_order", "args": {"order_id": 1, "account": 3, "force": 1}}},
    {**INCIDENT, "action": {"name": "cancel_order", "args": {"order_id": 1.0, "account": 3}}},
    {**INCIDENT, "action": {"name": "cancel_order", "args": {"order_id": True, "account": 3}}},
])
def test_a_wrong_proposal_body_is_refused(api, body):
    status, answer, _ = api("POST", "/ops-api/proposals", body)
    assert (status, answer["error"]) == (400, "invalid_request") and api.queue.list() == []


def test_wrong_bodies_of_the_other_routes_are_refused(api):
    p = api.propose()
    path, digest = f"/ops-api/proposals/{p['id']}", p["digest"]
    for step, body in [("edit", {}), ("edit", {"action": CANCEL, "x": 1}), ("edit", {"action": []}), ("edit", b""), ("edit", b'{"action": -1e999}'),
                       ("edit", b'{"action": ' + b"[" * 600 + b"]" * 600 + b"}"),
                       ("decision", {"approve": True}), ("decision", {"approve": 1, "digest": digest}),
                       ("decision", {"approve": "true", "digest": digest}), ("decision", {"approve": True, "digest": 5}),
                       ("decision", {"approve": True, "digest": digest, "force": True}),
                       ("execute", {"force": True}), ("execute", b"x")]:
        status, answer, _ = api("POST", f"{path}/{step}", body, "bob")
        assert (status, answer["error"]) == (400, "invalid_request"), (step, body)
    assert api.queue.view(p["id"]) == p  # none of them changed it


def test_unknown_proposals_routes_and_methods(api):
    for path in ("P9", "p1", "%50" + "1", "x" * 5000):
        assert api("POST", f"/ops-api/proposals/{path}/execute")[1]["error"] == "unknown_proposal"
    for path in ("/", "/ops-api", "/ops-api/proposals/", "/ops-api/proposals/P1", "/ops-api/proposals/P1/void",
                 "/ops-api/proposals/P1/execute/", "/api/health"):
        status, answer, _ = api("GET", path)
        assert (status, answer["error"]) == (404, "not_found")
    for method, path, allow in [("POST", "/ops-api/audit", "GET"), ("GET", "/ops-api/proposals/P1/execute", "POST"),
                                ("DELETE", "/ops-api/proposals", "GET, POST"), ("POST", "/ops-api/health", "GET")]:
        status, answer, headers = api(method, path)
        assert (status, answer["error"], headers["Allow"]) == (405, "method_not_allowed", allow)
    assert api("GET", "/ops-api/proposals?limit=1")[0] == 400


def test_a_method_that_no_route_takes_does_nothing(api, core, audit):
    ready, drafted = api.propose(), api.propose()
    api("POST", f"/ops-api/proposals/{ready['id']}/decision", {"approve": True, "digest": ready["digest"]}, "bob")
    before, lines = api.queue.list(), audit()
    for method in ("DELETE", "PUT", "PATCH", "OPTIONS", "TRACE", "post", "get"):
        for path, body, allow in [
                ("/health", None, "GET"), ("/audit", None, "GET"), ("/proposals", INCIDENT, "GET, POST"),
                (f"/proposals/{drafted['id']}/edit", {"action": None}, "POST"),
                (f"/proposals/{drafted['id']}/decision", {"approve": True, "digest": drafted["digest"]}, "POST"),
                (f"/proposals/{ready['id']}/execute", None, "POST")]:
            status, answer, headers = api(method, f"/ops-api{path}", body, "bob")
            assert (status, answer["error"], headers["Allow"]) == (405, "method_not_allowed", allow), (method, path)
            if path != "/health":
                assert api(method, f"/ops-api{path}", body, who=None)[1]["error"] == "unauthorized"
        assert api(method, "/ops-api/nope")[1]["error"] == "not_found"
    assert api.queue.list() == before and audit() == lines and core.cancels == []


def test_audit_route(api):
    for _ in range(3):
        api.propose()
    records = api("GET", "/ops-api/audit?limit=2")[1]["records"]
    assert [(r["event"], r["actor"], r["proposal"]) for r in records] == [("drafted", "alice", "P3"), ("drafted", "alice", "P2")]
    assert len(api("GET", "/ops-api/audit")[1]["records"]) == 3
    assert api("GET", "/ops-api/audit?limit=200")[0] == 200
    for query in ("limit=0", "limit=201", "limit=-1", "limit=1.0", "limit=", "limit=1&limit=2", "x=1", "limit=%31"):
        assert api("GET", f"/ops-api/audit?{query}")[0] == 400


TYPES = {  # the table in docs/ops-api.md
    "ts": float, "kind": str, "event": str, "actor": str, "proposal": str, "state": str, "approver": str, "outcome": str,
    "error": str, "digest": str, "seen": str, "action": dict, "attempted": dict, "given": dict, "text": dict,
    "result": dict, "citations": list, "tool": str, "args": dict, "result_bytes": int}


def test_each_field_of_the_audit_log_keeps_one_type_whatever_a_person_sends(api, audit):
    pid = api.propose()["id"]
    face = "\U0001f600"  # 12 bytes as JSON
    sent = [(f"/{'%41' * 6000}/execute", b""), (f"/{pid}/decision", {"approve": True, "digest": face * 1300}),
            ("", {**INCIDENT, "title": face * 200, "summary": face * 1000})]
    for action in ("cancel", 5, True, [], [CANCEL], {}, {"name": 5, "args": "x" * 9000}, {"name": "x", "args": 10 ** 4000}):
        sent += [("", {**INCIDENT, "action": action}), (f"/{pid}/edit", {"action": action})]
    for depth in (600, 900):
        sent.append((f"/{pid}/edit", b'{"action": ' + b"[" * depth + b"]" * depth + b"}"))
    for path, body in sent:
        api("POST", f"/ops-api/proposals{path}", body, "bob")
    lines = audit().splitlines()
    assert len(lines) == 1 + len(sent)  # one for each step, the refused ones too
    assert max(map(len, lines)) <= tools.AUDIT_MAX_BYTES
    records = api("GET", "/ops-api/audit?limit=200", who="carol")[1]["records"]
    assert len(records) == len(lines)
    for record in records:
        for name, value in record.items():
            assert value is None or type(value) is TYPES[name], (name, str(value)[:80])
        assert record["proposal"] is None or len(record["proposal"]) <= 64
        assert record["action"] in (None, CANCEL)  # never what somebody tried: that is in attempted


# HTTP limits

def post(*lines, body=b"", path="/ops-api/proposals"):
    return "\r\n".join([f"POST {path} HTTP/1.1", "Host: x", f"Authorization: Bearer {ALICE}", *lines, "", ""]).encode() + body


def test_the_longest_texts_fit_into_a_body(api):
    longest = {name: "\U0001f600" * limit for name, limit in service.TEXT_LIMITS.items()}  # 12 bytes each as JSON
    for body in (json.dumps(longest).encode(), json.dumps(longest, ensure_ascii=False).encode()):
        status, answer, _ = api("POST", "/ops-api/proposals", body)
        assert status == 201 and answer["given"] == {k: longest[k] for k in ("title", "summary")}


def test_a_large_body_is_refused_before_it_is_read(api):
    for size in (service.MAX_BODY + 1, 10 ** 15):
        start_at = time.monotonic()
        answer = api.raw(post(f"Content-Length: {size}"))  # no body follows, and the answer does not wait for one
        assert answer.startswith(b"HTTP/1.0 413 ") and b'"body_too_large"' in answer
        assert time.monotonic() - start_at < 3
    body = json.dumps({**INCIDENT, "summary": "x" * 4000}).encode()
    assert api("POST", "/ops-api/proposals", body.ljust(service.MAX_BODY))[0] == 201  # exactly at the limit


def test_an_early_refusal_reaches_a_client_that_still_sends(api):
    body = b"x" * 1_000_000
    assert api("POST", "/ops-api/proposals", body)[1]["error"] == "body_too_large"
    assert api("POST", "/ops-api/proposals", body, who=None)[1]["error"] == "unauthorized"


@pytest.mark.parametrize("lines", [
    [], ["Content-Length: 2", "Content-Length: 2"], ["Content-Length: 2, 2"], ["Content-Length: -1"],
    ["Content-Length: +2"], ["Content-Length: 0x2"], ["Content-Length: 2.0"], ["Content-Length: ²"],
    ["Transfer-Encoding: chunked"], ["Content-Length: 2", "Transfer-Encoding: chunked"],
    ["Content-Length: 2", "transfer-encoding: identity"], ["Content-Length: 99"],
    ["no colon here", "Content-Length: 2"],
])
def test_the_body_length_must_be_clear(api, lines, monkeypatch):
    monkeypatch.setattr(service, "READ_SECONDS", 0.3)
    answer = api.raw(post(*lines, body=b"{}", path="/ops-api/proposals/P1/execute"))
    assert answer.startswith(b"HTTP/1.0 400 ") and b"invalid_request" in answer


def test_a_get_with_a_body_and_broken_http_are_refused(api):
    get = "GET /ops-api/health HTTP/1.1\r\n"
    for data in (get + "Content-Length: 2\r\n\r\n{}", get + "Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
                 "GET /ops-api/health HTTP/9.9.9\r\n\r\n", "nonsense\r\n\r\n", "GET / x y z\r\n\r\n",
                 get + "no colon here\r\n\r\n", "GET /ops-api/health HTTP/2.0\r\n\r\n", "POST /ops-api/health\r\n\r\n",
                 "\x16\x03\x01\x02\x00\x01\r\n\r\n"):  # the last one: the start of TLS
        answer = api.raw(data.encode())
        assert answer.startswith(b"HTTP/1.0 400 ") and b"invalid_request" in answer, data


@pytest.mark.parametrize("line, status", [
    ("GET /ops-api/health HTTP/0.9", 200), ("GET /ops-api/proposals HTTP/0.9", 401), ("POST /ops-api/proposals HTTP/0.9", 401),
    ("DELETE /ops-api/health HTTP/0.9", 405), ("GET /ops-api/health x HTTP/0.9", 400), ("GET HTTP/0.9", 401),
    ("POST HTTP/0.9", 400), ("HTTP/0.9", 400),
])
def test_a_request_line_that_ends_in_http_0_9_gets_a_status_line(api, line, status):
    assert api.raw(f"{line}\r\n\r\n".encode()).startswith(b"HTTP/1.0 %d " % status)


def test_only_one_request_for_each_connection(api):
    one = f"GET /ops-api/health HTTP/1.1\r\nConnection: keep-alive\r\n\r\n"
    assert api.raw((one * 2).encode()).count(b"HTTP/1.0 200") == 1


def test_a_slow_client_loses_its_connection(api, monkeypatch):
    monkeypatch.setattr(service, "READ_SECONDS", 0.4)
    with socket.create_connection(api.address, timeout=5) as s:
        begin = time.monotonic()
        with pytest.raises(OSError):  # one byte at a time does not extend the time
            while time.monotonic() - begin < 4:
                s.sendall(b"G")
                time.sleep(0.05)
        assert time.monotonic() - begin < 2
    assert api.raw(b"GET /ops-api/health HTTP/1.1\r\n") == b""  # the headers never end


def test_an_endless_header_loses_its_connection(api, monkeypatch):
    monkeypatch.setattr(service, "MAX_REQUEST", 4096)
    line = b"X-Fill: " + b"x" * 1000 + b"\r\n"
    try:
        assert api.raw(b"GET /ops-api/health HTTP/1.1\r\n" + line * 50) == b""
    except ConnectionError:
        pass  # the service closed while the client still sent


def test_connections_are_limited(core, audit):
    server = start(core)
    api = Client(server)
    held = [socket.create_connection(api.address, timeout=5) for _ in range(31)]
    time.sleep(0.3)
    assert api("GET", "/ops-api/health", who=None)[0] == 200  # connection 32
    time.sleep(0.3)
    held.append(socket.create_connection(api.address, timeout=5))
    time.sleep(0.3)
    assert api("GET", "/ops-api/health", who=None)[:2] == (
        503, {"error": "busy", "message": "too many open connections; try again"})
    for s in held:
        s.close()
    time.sleep(0.3)
    assert api("GET", "/ops-api/health", who=None)[0] == 200  # the places are free again
    server.shutdown()
    server.server_close()


def test_what_a_stranger_does_gives_one_log_line_a_minute(core, audit, monkeypatch, caplog):
    server = start(core)
    api = Client(server)

    def wrong_token():
        assert api("GET", "/ops-api/proposals", who=None, headers={"Authorization": "Bearer " + "x" * 40})[0] == 401

    def reset():
        with socket.create_connection(server.server_address) as s:
            s.sendall(b"GET /")
            while server._slots._value == service.MAX_CONNECTIONS:
                time.sleep(0.01)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))  # so the close is a reset
        while server._slots._value < service.MAX_CONNECTIONS:
            time.sleep(0.01)

    for step in (wrong_token, reset, wrong_token, reset, reset):
        step()
    assert api("GET", "/ops-api/proposals", who=None)[0] == 401  # no token at all is not a wrong one
    time.sleep(0.1)  # the server loop runs several times
    assert caplog.messages == []
    monkeypatch.setattr(service, "LOG_SECONDS", 0)  # the minute is over
    end = time.monotonic() + 5
    while not caplog.messages and time.monotonic() < end:
        time.sleep(0.01)
    monkeypatch.undo()
    line = "since the last such line: 2 wrong token(s), 3 connection(s) that ended with ConnectionResetError"
    assert caplog.messages == [line]
    wrong_token()
    server.shutdown()
    server.server_close()  # what a stop still holds
    assert caplog.messages == [line, "since the last such line: 1 wrong token(s)"]


def test_a_fault_gives_no_detail_and_the_service_goes_on(api, monkeypatch, caplog):
    def broken():
        raise RuntimeError("secret detail")
    monkeypatch.setattr(api.queue, "list", broken)
    status, answer, headers = api("GET", "/ops-api/proposals")
    assert status == 500 and "secret" not in str(answer) + caplog.text and "RuntimeError at test_service.py" in caplog.text
    assert headers["Cache-Control"] == "no-store" and headers["Server"] == "lob-ops"
    assert api("GET", "/ops-api/health")[0] == 200


def test_the_examples_of_the_contract(core, audit):
    """Every request in docs/ops-api.md, in order, gives the answer that follows it."""
    server = start(core, f"alice:{ALICE}:2,bob:{BOB}:9,carol:{CAROL}")
    api = Client(server)
    text = (Path(__file__).resolve().parents[2] / "docs" / "ops-api.md").read_text(encoding="utf-8")
    examples = re.findall(r"```request(?: as (\w+))?\n(.*?)```\n+```response\n(.*?)```", text, re.S)
    assert len(examples) >= 10 and len(examples) == text.count("```request")
    for who, request, response in examples:
        first, _, body = request.partition("\n")
        method, path = first.split()
        status, answer, _ = api(method, path, body.encode() if body.strip() else None, who or None)
        line, _, expected = response.partition("\n")
        assert (status, answer) == (int(line.split()[0]), json.loads(expected)), first
    server.shutdown()
    server.server_close()
