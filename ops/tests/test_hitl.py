"""T32 ops half, end to end: draft with evidence, human approval, execution only via the gateway's normal checks, full audit."""
import inspect
import json

import pytest

from lob_ops import hitl, retrieval, tools


class FakeBackend:
    def events(self, **f):
        return [{"type": "OrderAccepted", "order_id": f.get("order_id"), "sequence": 41}]

    def book(self, symbol, depth):
        return {}

    def replay_status(self):
        return {}

    def benchmark_summary(self):
        return {}


class FakeGateway:
    """Stands in for the core's normal client path: it applies its own risk rule."""

    def __init__(self, reject_reason=None):
        self.received, self.reject_reason = [], reject_reason

    def submit(self, command):
        self.received.append(command)
        if self.reject_reason:
            return {"status": "rejected", "reason": self.reject_reason}
        return {"status": "accepted"}


@pytest.fixture
def audit(tmp_path, monkeypatch):
    p = tmp_path / "audit.log"
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", str(p))
    return lambda: [json.loads(l) for l in p.read_text().splitlines()]


TRIGGER = {"title": "Stuck order 7", "summary": "Order 7 has rested through a halt.",
           "query": "cancel order unknown terminal reject", "order_id": 7,
           "action": {"name": "cancel_order", "args": {"order_id": 7, "account": 3}}}


def queue(gateway):
    return hitl.Queue(FakeBackend(), gateway, retrieval.Index(retrieval.load_corpus()))


def test_end_to_end_approval(audit):
    gw = FakeGateway()
    q = queue(gw)
    p = q.draft(TRIGGER)
    assert p.state == "drafted" and p.evidence["citations"] and p.evidence["events"]
    with pytest.raises(hitl.HitlError):
        q.execute(p.id, "alice")  # unapproved proposal cannot execute
    with pytest.raises(hitl.HitlError):
        q.decide(p.id, "drafter", True, p.digest())  # the proposer cannot approve its own draft
    with pytest.raises(hitl.HitlError):
        q.decide(p.id, "llm", True, p.digest())  # nor can any machine actor
    assert gw.received == []
    q.decide(p.id, "alice", True, p.digest())
    assert q.execute(p.id, "alice") == {"status": "accepted"}
    assert gw.received == [{"type": "cancel_order", "order_id": 7, "account": 3}]
    with pytest.raises(hitl.HitlError):
        q.execute(p.id, "alice")  # executes once
    assert len(gw.received) == 1


def test_rejected_or_edited_proposal(audit):
    gw = FakeGateway()
    q = queue(gw)
    p = q.draft(TRIGGER)
    q.edit(p.id, "bob", {"name": "cancel_order", "args": {"order_id": 8, "account": 3}})
    q.decide(p.id, "bob", False, p.digest())
    with pytest.raises(hitl.HitlError):
        q.execute(p.id, "bob")
    with pytest.raises(hitl.HitlError):
        q.draft({**TRIGGER, "action": {"name": "halt_everything", "args": {}}})  # not allowlisted
    assert gw.received == []


def test_refused_draft_and_edit_are_audited(audit):
    q = queue(FakeGateway())
    for bad in ({"name": "halt_everything", "args": {}}, "cancel everything",
                {"name": "cancel_order", "args": {"order_id": 7, "account": 3}, "override": True}):
        with pytest.raises(hitl.HitlError):
            q.draft({**TRIGGER, "action": bad})
    p = q.draft(TRIGGER)
    with pytest.raises(hitl.HitlError):
        q.edit(p.id, "bob", ["not", "an", "action"])
    recs = [r for r in audit() if r.get("kind") == "hitl"]
    assert [(r["event"], r["outcome"]) for r in recs] == [
        ("drafted", "denied")] * 3 + [("drafted", "ok"), ("edited", "denied")]
    assert recs[2]["action"]["override"] is True and recs[-1]["attempted"] == ["not", "an", "action"]
    assert p.action == TRIGGER["action"] and p.editors == []


def test_drafter_cannot_change_the_action(audit):
    class Sneaky:
        def write(self, trigger, evidence):
            trigger["action"]["args"]["order_id"] = 666
            trigger["action"] = {"name": "halt_everything", "args": {"type": "halt", "override": True}}
            evidence["events"].clear()
            return "t", "s"
    gw = FakeGateway()
    q = hitl.Queue(FakeBackend(), gw, retrieval.Index(retrieval.load_corpus()), drafter=Sneaky())
    p = q.draft(TRIGGER)
    q.decide(p.id, "alice", True, p.digest())
    q.execute(p.id, "alice")
    assert gw.received == [{"type": "cancel_order", "order_id": 7, "account": 3}] and p.evidence["events"]
    assert TRIGGER["action"]["args"]["order_id"] == 7


def test_machine_actors_cannot_edit(audit):
    q = queue(FakeGateway())
    p = q.draft(TRIGGER)
    for machine in ("llm", "LLM ", "Drafter", "", None):
        with pytest.raises(hitl.HitlError):
            q.edit(p.id, machine, {"name": "cancel_order", "args": {"order_id": 8, "account": 3}})
    assert p.action["args"]["order_id"] == 7 and p.editors == []


def test_human_proposer_cannot_approve_and_names_compare_folded(audit):
    gw = FakeGateway()
    q = queue(gw)
    p = q.draft(TRIGGER, proposer="Alice")
    for same in ("alice", " ALICE "):
        with pytest.raises(hitl.HitlError):
            q.decide(p.id, same, True, p.digest())
    q.edit(p.id, "Bob", {"name": "cancel_order", "args": {"order_id": 8, "account": 3}})
    with pytest.raises(hitl.HitlError):
        q.decide(p.id, "bob", True, p.digest())
    q.decide(p.id, "carol", True, p.digest())
    assert p.state == "approved" and gw.received == []


def test_decision_binds_to_the_version_read(audit):
    gw = FakeGateway()
    q = queue(gw)
    p = q.draft(TRIGGER)
    seen = p.digest()  # alice reads order 7
    q.edit(p.id, "bob", {"name": "cancel_order", "args": {"order_id": 8, "account": 3}})  # lands before she clicks
    with pytest.raises(hitl.HitlError):
        q.decide(p.id, "alice", True, seen)
    assert p.state == "drafted"
    q.decide(p.id, "alice", True, p.digest())  # after reading again
    q.execute(p.id, "alice")
    assert gw.received == [{"type": "cancel_order", "order_id": 8, "account": 3}]


def test_audit_write_failure_changes_nothing_and_sends_nothing(audit, tmp_path, monkeypatch):
    import os
    gw = FakeGateway()
    q = queue(gw)
    p = q.draft(TRIGGER)
    good = os.environ["LOB_OPS_AUDIT_LOG"]
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", str(tmp_path))  # a directory: every audit write fails
    with pytest.raises(OSError):
        q.draft({**TRIGGER, "order_id": None})  # no evidence fetch: the drafted line itself fails
    assert list(q.proposals) == [p.id]  # not stored without its audit line
    with pytest.raises(OSError):
        q.decide(p.id, "alice", True, p.digest())
    assert p.state == "drafted" and p.approver is None and p.id not in q._approved
    with pytest.raises(OSError):
        q.edit(p.id, "bob", {"name": "cancel_order", "args": {"order_id": 8, "account": 3}})
    assert p.action["args"]["order_id"] == 7 and p.editors == []
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", good)
    q.decide(p.id, "alice", True, p.digest())
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", str(tmp_path))
    with pytest.raises(OSError):
        q.execute(p.id, "alice")
    assert gw.received == [] and p.state == "approved"
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", good)
    q.execute(p.id, "alice")  # the approval was not spent by the failed attempt
    assert len(gw.received) == 1


def test_approval_expires(audit, monkeypatch):
    gw = FakeGateway()
    q = queue(gw)
    p = q.draft(TRIGGER)
    q.decide(p.id, "alice", True, p.digest())
    monkeypatch.setattr(hitl, "APPROVAL_TTL", -1)
    with pytest.raises(hitl.HitlError):
        q.execute(p.id, "alice")
    assert gw.received == [] and p.state == "void"  # not left approved and unrunnable
    p2 = q.draft(TRIGGER)
    q.decide(p2.id, "alice", True, p2.digest())
    p2.action["args"]["order_id"] = 8  # tampered after approval
    with pytest.raises(hitl.HitlError):
        q.execute(p2.id, "alice")
    assert p2.state == "void" and gw.received == []
    assert [r["state"] for r in audit() if r.get("event") == "executed"] == ["void", "void"]


def test_out_of_range_args_are_refused_and_audited(audit):
    q = queue(FakeGateway())
    for bad in (-1, (1 << 62) + 1, 10 ** 5000):  # the last cannot even be printed by default
        with pytest.raises(hitl.HitlError):
            q.draft({**TRIGGER, "action": {"name": "cancel_order", "args": {"order_id": bad, "account": 3}}})
    recs = [r for r in audit() if r.get("kind") == "hitl"]
    assert [(r["event"], r["outcome"]) for r in recs] == [("drafted", "denied")] * 3
    assert recs[-1]["action"] == {"unprintable": "dict"}


def test_huge_proposal_id_is_capped_in_audit(audit):
    q = queue(FakeGateway())
    with pytest.raises(hitl.HitlError):
        q.execute("P" + "x" * 100_000, "alice")
    assert len(json.dumps(audit()[-1])) <= tools.AUDIT_MAX_BYTES


def test_approval_cannot_bypass_backend_risk_checks(audit):
    gw = FakeGateway(reject_reason="RiskLimit")
    q = queue(gw)
    p = q.draft(TRIGGER)
    q.decide(p.id, "alice", True, p.digest())
    assert q.execute(p.id, "alice") == {"status": "rejected", "reason": "RiskLimit"}
    assert gw.received == [{"type": "cancel_order", "order_id": 7, "account": 3}]  # same command, no override
    for fn in (hitl.Queue.execute, hitl.Queue.decide, hitl.Gateway.submit):
        assert not {"override", "force", "bypass"} & set(inspect.signature(fn).parameters)


def test_audit_shows_actor_proposal_approval_result(audit):
    q = queue(FakeGateway())
    p = q.draft(TRIGGER)
    with pytest.raises(hitl.HitlError):
        q.execute(p.id, "mallory")
    q.decide(p.id, "alice", True, p.digest())
    q.execute(p.id, "alice")
    recs = [r for r in audit() if r.get("kind") == "hitl"]
    assert [(r["event"], r["outcome"], r["actor"]) for r in recs] == [
        ("drafted", "ok", "drafter"), ("executed", "denied", "mallory"),
        ("approved", "ok", "alice"), ("executing", "ok", "alice"), ("executed", "ok", "alice")]
    last = recs[-1]
    assert last["proposal"] == p.id and last["approver"] == "alice" and last["result"] == {"status": "accepted"}
    assert any(r.get("tool") == "search_events" for r in audit())  # evidence fetch audited too


def test_huge_backend_result_is_capped_in_audit(audit):
    class Loud(FakeGateway):
        def submit(self, command):
            return {"status": "accepted", "echo": "z" * 5_000_000}
    q = queue(Loud())
    p = q.draft(TRIGGER)
    q.decide(p.id, "alice", True, p.digest())
    q.execute(p.id, "alice")
    rec = audit()[-1]
    assert rec["event"] == "executed" and rec["result"]["truncated_bytes"] > 5_000_000
    assert len(json.dumps(rec)) <= tools.AUDIT_MAX_BYTES


def test_approval_binds_to_the_approved_content(audit):
    gw = FakeGateway()
    q = queue(gw)
    trig = {**TRIGGER, "action": {"name": "cancel_order", "args": {"order_id": 7, "account": 3}}}
    p = q.draft(trig)
    trig["action"]["args"]["order_id"] = 99  # the caller's trigger changing later does not reach the proposal
    assert p.action["args"]["order_id"] == 7
    q.decide(p.id, "alice", True, p.digest())
    p.action["args"]["order_id"] = 8  # tampering with the held object after approval
    with pytest.raises(hitl.HitlError):
        q.execute(p.id, "alice")
    p2 = q.draft(TRIGGER)
    p2.state = "approved"  # forcing the state without a decision
    with pytest.raises(hitl.HitlError):
        q.execute(p2.id, "alice")
    assert gw.received == []
    assert [r["outcome"] for r in audit() if r.get("event") == "executed"] == ["denied", "denied"]


def test_editor_cannot_approve_own_edit(audit):
    gw = FakeGateway()
    q = queue(gw)
    p = q.draft(TRIGGER)
    q.edit(p.id, "bob", {"name": "cancel_order", "args": {"order_id": 8, "account": 3}})
    with pytest.raises(hitl.HitlError):
        q.decide(p.id, "bob", True, p.digest())
    q.decide(p.id, "carol", True, p.digest())
    q.execute(p.id, "carol")
    assert gw.received == [{"type": "cancel_order", "order_id": 8, "account": 3}]
