"""T32 ops half, end to end: draft with evidence, human approval, execution only via the gateway's normal checks, full audit."""
import dataclasses
import inspect
import json
import sqlite3
import threading

import pytest

from lob_ops import hitl, retrieval, tools
from lob_ops.store import Store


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
    assert recs[2]["attempted"]["override"] is True and recs[-1]["attempted"]["head"] == '["not", "an", "action"]'
    assert p.action == TRIGGER["action"] and p.editors == []


def test_drafter_cannot_change_the_action(audit):
    class Sneaky:
        def write(self, trigger, evidence):
            assert set(trigger) == {"title", "summary"}  # it never sees the action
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


def test_a_reject_binds_to_the_version_read_too(audit):
    q = queue(FakeGateway())
    p = q.draft(TRIGGER)
    seen = p.digest()
    q.edit(p.id, "bob", {"name": "cancel_order", "args": {"order_id": 8, "account": 3}})
    with pytest.raises(hitl.HitlError, match="changed since it was read"):
        q.decide(p.id, "alice", False, seen)
    assert p.state == "drafted" and p.approver is None


def test_a_slow_drafter_does_not_hold_the_queue(audit, tmp_path):
    asked, answer = threading.Event(), threading.Event()

    class Slow:
        def write(self, given, evidence):
            asked.set()
            assert answer.wait(5)
            return "t", "s"
    q = on_disk(tmp_path / "q", FakeGateway())
    ready = approved(q)
    q.drafter = Slow()
    drafting = threading.Thread(target=q.draft, args=(TRIGGER,))
    drafting.start()
    assert asked.wait(5)
    others = threading.Thread(target=lambda: (q.list(), q.execute(ready.id, "alice")))
    others.start()
    others.join(2)
    free = not others.is_alive()
    answer.set()
    drafting.join(5)
    assert free and ready.state == "executed" and len(q.list()) == 2


def test_the_list_has_the_newest_200(audit):
    q = queue(FakeGateway())
    p = q.draft(TRIGGER)
    for n in range(2, 202):
        q.proposals[f"P{n}"] = dataclasses.replace(p, id=f"P{n}")
    ids = [v["id"] for v in q.list()]
    assert len(ids) == 200 and (ids[0], ids[-1]) == ("P201", "P2")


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
    assert p.state == "drafted" and p.approver is None and p.approved_digest is None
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
    for bad in (-1, 1 << 53, 10 ** 5000):  # not exact in a browser; cannot even be printed by default
        with pytest.raises(hitl.HitlError):
            q.draft({**TRIGGER, "action": {"name": "cancel_order", "args": {"order_id": bad, "account": 3}}})
    recs = [r for r in audit() if r.get("kind") == "hitl"]
    assert [(r["event"], r["outcome"]) for r in recs] == [("drafted", "denied")] * 3
    assert recs[-1]["attempted"] == {"head": "", "length": 0}


def test_an_account_that_the_core_cannot_have_is_refused(audit):
    """Else a person approves it, and the core refuses it."""
    q = queue(FakeGateway())
    cancel = lambda account: {"name": "cancel_order", "args": {"order_id": 7, "account": account}}
    p = q.draft({**TRIGGER, "action": cancel(9999)})
    for step in (lambda: q.draft({**TRIGGER, "action": cancel(10_000)}), lambda: q.edit(p.id, "bob", cancel(10_000))):
        with pytest.raises(hitl.InvalidAction, match="account from 0 to 9999"):
            step()
    assert p.action == cancel(9999)
    q.draft({**TRIGGER, "action": {"name": "cancel_order", "args": {"order_id": hitl.MAX_ARG, "account": 0}}})


def test_huge_proposal_id_is_capped_in_audit(audit):
    q = queue(FakeGateway())
    with pytest.raises(hitl.HitlError):
        q.execute("P" + "x" * 100_000, "alice")
    assert audit()[-1]["proposal"] == "P" + "x" * 63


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
    assert rec["event"] == "executed" and rec["result"]["length"] > 5_000_000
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


@pytest.mark.parametrize("state", ["approved", "rejected", "executed", "void"])
def test_a_decision_is_final(audit, clocks, state):
    gw = FakeGateway()
    q = queue(gw)
    p = q.draft(TRIGGER)
    q.decide(p.id, "alice", state != "rejected", p.digest())
    if state == "void":
        clocks.wait(hitl.APPROVAL_TTL + 1)
        with pytest.raises(hitl.HitlError):
            q.execute(p.id, "alice")
    elif state == "executed":
        q.execute(p.id, "alice")
    before, sent, lines = q.view(p.id), list(gw.received), len(audit())
    assert before["state"] == state
    for again in (lambda: q.decide(p.id, "carol", True, p.digest()), lambda: q.decide(p.id, "carol", False, p.digest()),
                  lambda: q.decide(p.id, "alice", True, p.digest()),
                  lambda: q.edit(p.id, "carol", {"name": "cancel_order", "args": {"order_id": 8, "account": 3}})):
        with pytest.raises(hitl.HitlError, match=state):
            again()
    assert q.view(p.id) == before and [r["outcome"] for r in audit()[lines:]] == ["denied"] * 4
    if state == "approved":
        assert q.execute(p.id, "alice") == {"status": "accepted"}  # what alice approved, not what carol tried
        assert gw.received == [{"type": "cancel_order", "order_id": 7, "account": 3}]
    else:
        with pytest.raises(hitl.HitlError):
            q.execute(p.id, "alice")
        assert gw.received == sent


def test_the_action_is_checked_again_before_it_is_sent(audit):
    gw = FakeGateway()
    q = queue(gw)
    p = q.draft(TRIGGER)
    q.decide(p.id, "alice", True, p.digest())
    p.action = {"name": "halt_everything", "args": {}}  # with an approval that fits, as a changed queue file could have
    p.approved_digest = p.digest()
    with pytest.raises(hitl.HitlError, match="not allowlisted"):
        q.execute(p.id, "alice")
    assert p.state == "void" and gw.received == []


# The queue on disk: restarts, stops in the middle, and requests at the same time.

def on_disk(path, gateway, **kw):
    return hitl.Queue(FakeBackend(), gateway, store=Store(str(path)), **kw)


def approved(q, **kw):
    p = q.draft({**TRIGGER, **kw})
    q.decide(p.id, "alice", True, p.digest())
    return p


def executed_lines(audit):
    return [(r["actor"], r["outcome"], r.get("result", {}).get("reason")) for r in audit() if r.get("event") == "executed"]


def test_queue_survives_a_restart(audit, tmp_path):
    q = on_disk(tmp_path / "q", FakeGateway())
    drafted, ready = q.draft(TRIGGER, proposer="bob"), approved(q)
    q.edit(drafted.id, "carol", {"name": "cancel_order", "args": {"order_id": 8, "account": 3}})
    before = q.list()
    q.store.close()
    gw = FakeGateway()
    q = on_disk(tmp_path / "q", gw)
    assert q.list() == before and [p["id"] for p in before] == ["P2", "P1"]  # newest first
    for same in ("bob", "carol"):  # the proposer and the editor still cannot approve it
        with pytest.raises(hitl.HitlError):
            q.decide(drafted.id, same, True, q.view(drafted.id)["digest"])
    assert q.execute(ready.id, "alice") == {"status": "accepted"} and len(gw.received) == 1
    assert q.draft(TRIGGER).id == "P3"  # an id is never used again
    q.store.close()
    q = on_disk(tmp_path / "q", gw)
    assert q.view(ready.id)["result"] == {"status": "accepted"}
    with pytest.raises(hitl.HitlError):
        q.execute(ready.id, "alice")
    assert len(gw.received) == 1


@pytest.fixture
def clocks(monkeypatch):
    """The wall clock, which somebody can set, and the clock that only goes on."""
    class Clocks:
        wall, steady = 1_800_000_000, 1_000  # whole: a float with decimals can be rounded, and then 15 minutes are over

        def wait(self, seconds, wall_shows=None):
            self.steady += seconds
            self.wall += seconds if wall_shows is None else wall_shows

    c = Clocks()
    monkeypatch.setattr(hitl.time, "time", lambda: c.wall)
    monkeypatch.setattr(hitl.time, "monotonic", lambda: c.steady)
    return c


def test_an_approval_is_good_for_15_minutes(audit, clocks):
    q = queue(FakeGateway())
    in_time, late = approved(q), approved(q)
    clocks.wait(15 * 60)
    assert q.execute(in_time.id, "alice") == {"status": "accepted"}
    clocks.wait(1)
    with pytest.raises(hitl.HitlError, match="expired"):
        q.execute(late.id, "alice")


def test_a_clock_that_goes_back_does_not_extend_an_approval(audit, clocks):
    gw = FakeGateway()
    q = queue(gw)
    p = approved(q)
    clocks.wait(27 * 60, wall_shows=14 * 60)
    with pytest.raises(hitl.HitlError, match="expired"):
        q.execute(p.id, "alice")
    assert gw.received == [] and p.state == "void"


def test_a_clock_that_goes_back_to_before_the_approval_voids_it(audit, clocks):
    """While the service runs. After a restart: the next test."""
    gw = FakeGateway()
    q = queue(gw)
    p = approved(q)
    clocks.wait(60, wall_shows=-1)
    with pytest.raises(hitl.HitlError, match="expired"):
        q.execute(p.id, "alice")
    assert p.state == "void" and gw.received == []


def test_approval_expires_across_a_restart(audit, tmp_path, monkeypatch):
    q = on_disk(tmp_path / "q", FakeGateway())
    late, early = approved(q), approved(q)
    now = hitl.time.time()
    q.store.close()
    gw = FakeGateway()
    q = on_disk(tmp_path / "q", gw)
    monkeypatch.setattr(hitl.time, "time", lambda: now + hitl.APPROVAL_TTL + 60)
    with pytest.raises(hitl.HitlError):
        q.execute(late.id, "alice")
    monkeypatch.setattr(hitl.time, "time", lambda: now - 3600)  # a clock that goes back does not extend it
    with pytest.raises(hitl.HitlError):
        q.execute(early.id, "alice")
    assert [p["state"] for p in q.list()] == ["void", "void"] and gw.received == []


def test_stop_during_the_send_leaves_an_unknown_result_and_no_second_send(audit, tmp_path):
    class Killed(BaseException):
        """Stands for the end of the process: no code of the queue runs after it."""

    class DiesInSend(FakeGateway):
        def submit(self, command):
            super().submit(command)
            raise Killed

    gw = DiesInSend()
    q = on_disk(tmp_path / "q", gw)
    p = approved(q)
    with pytest.raises(Killed):
        q.execute(p.id, "alice")
    assert len(gw.received) == 1 and executed_lines(audit) == []
    q.store.close()
    after = FakeGateway()
    q = on_disk(tmp_path / "q", after)
    assert q.view(p.id)["state"] == "executed" and q.view(p.id)["result"] == hitl.INTERRUPTED
    assert executed_lines(audit) == [("alice", "unknown", "interrupted")]  # the audit log says it too
    for _ in range(2):
        with pytest.raises(hitl.HitlError):
            q.execute(p.id, "alice")
    assert after.received == []
    q.store.close()
    on_disk(tmp_path / "q", after)  # the line is written one time, not at each start
    assert [e for e in executed_lines(audit) if e[1] == "unknown"] == [("alice", "unknown", "interrupted")]


def test_two_execute_requests_at_the_same_time_send_once(audit):
    class Slow(FakeGateway):
        def __init__(self):
            super().__init__()
            self.entered, self.go = threading.Event(), threading.Event()

        def submit(self, command):
            self.entered.set()
            assert self.go.wait(5)
            return super().submit(command)

    gw = Slow()
    q = queue(gw)
    p, results = approved(q), []
    first = threading.Thread(target=lambda: results.append(q.execute(p.id, "alice")))
    first.start()
    assert gw.entered.wait(5)
    with pytest.raises(hitl.HitlError):  # refused at once, while the first send waits: the lock is free
        q.execute(p.id, "bob")
    other = approved(q, action=None)
    assert q.execute(other.id, "bob") == {"status": "noted"}  # and it writes no false line for the first one
    assert [e[1] for e in executed_lines(audit)] == ["denied", "ok"]
    gw.go.set()
    first.join(5)
    assert results == [{"status": "accepted"}] and len(gw.received) == 1


def test_many_threads_execute_one_proposal_once(audit, monkeypatch):
    gw = FakeGateway()
    q = queue(gw)
    p, start, won = approved(q), threading.Barrier(16), []
    # A pause between the check of the state and its change: without the lock, several threads get through.
    monkeypatch.setattr(hitl, "_check_action", lambda action: hitl.time.sleep(0.01))

    def run():
        start.wait()
        try:
            won.append(q.execute(p.id, "alice"))
        except hitl.HitlError:
            pass

    threads = [threading.Thread(target=run) for _ in range(16)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert won == [{"status": "accepted"}] and len(gw.received) == 1


def test_a_failed_send_is_unknown_never_a_success(audit):
    class Broken(FakeGateway):
        def submit(self, command):
            raise TimeoutError("secret text")
    q = queue(Broken())
    p = approved(q)
    assert q.execute(p.id, "alice") == {"status": "unknown", "reason": "TimeoutError"}
    assert executed_lines(audit) == [("alice", "unknown", "TimeoutError")] and "secret" not in str(audit())
    with pytest.raises(hitl.HitlError):
        q.execute(p.id, "alice")


def test_a_step_that_the_disk_did_not_confirm_is_failed_in_the_audit_log(audit, monkeypatch):
    gw = FakeGateway()
    q = queue(gw)
    p, fsync, broken = approved(q), hitl.tools.os.fsync, [1]

    def fails_once(fd):
        if broken:
            broken.pop()
            raise OSError(5, "Input/output error")
        fsync(fd)
    monkeypatch.setattr(hitl.tools.os, "fsync", fails_once)
    with pytest.raises(OSError):
        q.execute(p.id, "alice")
    assert p.state == "approved" and gw.received == []
    assert [(r["event"], r["outcome"]) for r in audit()[-2:]] == [("executing", "ok"), ("executing", "failed")]
    assert q.execute(p.id, "alice") == {"status": "accepted"} and len(gw.received) == 1


def test_store_failure_changes_nothing_and_sends_nothing(audit, monkeypatch):
    def full(*a):
        raise sqlite3.OperationalError("database or disk is full")
    gw = FakeGateway()
    q = queue(gw)
    p, ready = q.draft(TRIGGER), approved(q)
    monkeypatch.setattr(q.store, "save", full)
    with pytest.raises(sqlite3.Error):
        q.draft(TRIGGER)
    with pytest.raises(sqlite3.Error):
        q.edit(p.id, "bob", {"name": "cancel_order", "args": {"order_id": 8, "account": 3}})
    with pytest.raises(sqlite3.Error):
        q.decide(p.id, "alice", True, p.digest())
    with pytest.raises(sqlite3.Error):
        q.execute(ready.id, "alice")
    assert len(q.proposals) == 2 and p.state == "drafted" and ready.state == "approved" and gw.received == []
    assert [r["outcome"] for r in audit() if r.get("kind") == "hitl"][-2:] == ["ok", "failed"]
    # what each step tried to set, not what the proposal has
    assert [(r["event"], r["state"], r["approver"], r["action"]["args"]["order_id"]) for r in audit()
            if r["outcome"] == "failed"] == [("drafted", "drafted", None, 7), ("edited", "drafted", None, 8),
                                             ("approved", "approved", "alice", 7), ("executing", "executed", "alice", 7)]


def test_result_survives_an_audit_failure_after_the_send(audit, tmp_path, monkeypatch):
    log = str(tmp_path / "audit.log")

    class BreaksTheLog(FakeGateway):
        def submit(self, command):
            monkeypatch.setenv("LOB_OPS_AUDIT_LOG", str(tmp_path))  # a directory: every write fails now
            return super().submit(command)

    q = on_disk(tmp_path / "q", BreaksTheLog())
    p, next_one = approved(q), approved(q, action=None)
    assert q.execute(p.id, "alice") == {"status": "accepted"}  # it ran, so the answer says so
    with pytest.raises(OSError):
        q.execute(next_one.id, "alice")  # but nothing more runs while the log is broken
    q.store.close()
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", log)
    q = on_disk(tmp_path / "q", FakeGateway())
    assert q.view(p.id)["result"] == {"status": "accepted"} and q.view(next_one.id)["state"] == "approved"
    assert executed_lines(audit) == [("alice", "ok", None)]  # the owed line


def test_an_id_in_the_audit_log_is_never_used_again(audit, tmp_path, monkeypatch):
    q = on_disk(tmp_path / "q", FakeGateway())
    monkeypatch.setattr(q.store, "save", lambda *a: 1 / 0)  # the audit line is written, and then it stops
    with pytest.raises(ZeroDivisionError):
        q.draft({**TRIGGER, "title": "first"})
    q.store.close()
    q = on_disk(tmp_path / "q", FakeGateway())
    q.draft({**TRIGGER, "title": "second"})
    drafts = [(r["proposal"], r["given"]["title"]) for r in audit() if r.get("event") == "drafted" and r["outcome"] == "ok"]
    assert drafts == [("P1", "first"), ("P2", "second")]


class SlowGateway(FakeGateway):
    """Each send waits until the test sets go[order_id]."""

    def __init__(self, *order_ids):
        super().__init__()
        self.entered, self.go = ({n: threading.Event() for n in order_ids} for _ in range(2))

    def submit(self, command):
        self.entered[command["order_id"]].set()
        assert self.go[command["order_id"]].wait(5)
        return super().submit(command)


def test_two_open_sends_keep_their_results_when_the_audit_log_breaks(audit, tmp_path, monkeypatch):
    gw, log, threads = SlowGateway(7, 8), str(tmp_path / "audit.log"), []
    q = on_disk(tmp_path / "q", gw)
    for n in (7, 8):
        p = approved(q, action={"name": "cancel_order", "args": {"order_id": n, "account": 3}})
        threads.append(threading.Thread(target=q.execute, args=(p.id, "alice")))
        threads[-1].start()
        assert gw.entered[n].wait(5)
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", str(tmp_path))  # a directory: every audit write fails
    for n, thread in zip((7, 8), threads):
        gw.go[n].set()
        thread.join(5)
    q.store.close()
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", log)
    q = on_disk(tmp_path / "q", FakeGateway())
    assert [p["result"] for p in q.list()] == [{"status": "accepted"}] * 2
    assert executed_lines(audit) == [("alice", "ok", None)] * 2


def test_the_next_execute_writes_the_audit_line_that_is_owed(audit, tmp_path, monkeypatch):
    log = str(tmp_path / "audit.log")

    class BreaksTheLog(FakeGateway):
        def submit(self, command):
            monkeypatch.setenv("LOB_OPS_AUDIT_LOG", str(tmp_path))
            return super().submit(command)

    q = queue(BreaksTheLog())
    p = approved(q)
    q.execute(p.id, "alice")
    monkeypatch.setenv("LOB_OPS_AUDIT_LOG", log)
    assert executed_lines(audit) == []
    with pytest.raises(hitl.HitlError):  # refused, and it still writes the line of the first one
        q.execute(p.id, "bob")
    assert executed_lines(audit) == [("alice", "ok", None), ("bob", "denied", None)]


def test_a_second_service_cannot_open_the_same_queue(tmp_path):
    first = Store(str(tmp_path / "q"))
    with pytest.raises(sqlite3.OperationalError):
        Store(str(tmp_path / "q"))
    first.close()
    Store(str(tmp_path / "q")).close()


@pytest.mark.parametrize("use", [
    lambda s: s.load(), lambda s: s.new_number(), lambda s: s.save(1, {}), lambda s: s.take_model_call("day", 1),
    lambda s: s.close()])
def test_one_thread_at_a_time_uses_the_database(use):
    """A call to the model counts outside the lock of the queue, and not every SQLite serialises its threads."""
    store = Store()
    with store._lock:
        other = threading.Thread(target=use, args=(store,))
        other.start()
        other.join(0.1)
        waits = other.is_alive()
    other.join(5)
    assert waits and not other.is_alive()


def test_view_is_the_contract_and_its_digest_belongs_to_its_action(audit):
    q = queue(FakeGateway())
    p = q.draft(TRIGGER)
    view = q.view(p.id)
    assert list(view) == ["id", "proposer", "title", "summary", "given", "action", "evidence", "state", "approver",
                          "editors", "result", "digest"]
    view["action"]["args"]["order_id"] = 1  # a copy: the caller cannot reach the queue through it
    assert q.view(p.id)["action"] == TRIGGER["action"] and q.view(p.id)["digest"] == p.digest()
    q.edit(p.id, "bob", None)
    assert q.view(p.id)["digest"] == p.digest() != view["digest"]


def test_the_evidence_names_the_order_that_was_looked_up(audit):
    q = queue(FakeGateway())
    looked_up = q.draft(TRIGGER)
    assert looked_up.evidence["order_id"] == 7 and "Evidence: 1 event(s) of order 7; docs: " in looked_up.summary
    q.edit(looked_up.id, "bob", {"name": "cancel_order", "args": {"order_id": 8, "account": 3}})
    view = q.view(looked_up.id)  # the approver sees that the evidence is about another order than the action
    assert view["evidence"]["order_id"] == 7 != view["action"]["args"]["order_id"]
    # "0 event(s)" would read as if the order had no events
    not_looked_up = q.draft({k: v for k, v in TRIGGER.items() if k != "order_id"})
    assert not_looked_up.evidence["order_id"] is None and not_looked_up.evidence["events"] == []
    assert "Evidence: no order was looked up; docs: " in not_looked_up.summary
    assert "of order 0; docs: " in q.draft({**TRIGGER, "order_id": 0}).summary  # 0 is an order id


def test_no_proposal_when_the_events_cannot_be_read(audit):
    class Down(FakeBackend):
        def events(self, **f):
            raise ConnectionRefusedError
    q = hitl.Queue(Down(), FakeGateway())
    with pytest.raises(hitl.EvidenceError):
        q.draft(TRIGGER)
    assert q.list() == [] and audit()[-1]["outcome"] == "error"


def test_the_approver_sees_the_words_of_the_proposer_when_a_model_wrote_the_text(audit, tmp_path):
    class Model:
        def write(self, given, evidence):
            given["title"] = "changed"  # its own copy
            return "The risk team cleared it", "Safe to approve."
    q = on_disk(tmp_path / "q", FakeGateway(), drafter=Model())
    p = q.draft({"title": "Cancel order 7", "summary": "I have no reason."})
    assert q.view(p.id)["title"] == "The risk team cleared it"
    q.store.close()
    (view,) = on_disk(tmp_path / "q", FakeGateway()).list()
    assert view["given"] == {"title": "Cancel order 7", "summary": "I have no reason."}


def test_audit_keeps_the_text_that_was_given_and_the_text_that_was_shown(audit):
    q = queue(FakeGateway())
    p = q.draft(TRIGGER)
    line = audit()[-1]
    assert line["given"] == {"title": TRIGGER["title"], "summary": TRIGGER["summary"]}
    assert line["text"] == {"title": p.title, "summary": p.summary} and line["ts"] > 0
