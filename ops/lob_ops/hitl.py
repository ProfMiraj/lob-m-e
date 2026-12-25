"""HITL incident drafting and approval queue, ops half (T32).

A drafter turns an incident trigger into a proposal with evidence: retrieval
citations (T31) and events fetched through the audited read tools (T30). A
human approves, rejects or edits it. Only an approved proposal executes, once,
and only as the same command any client would send through the gateway, so
the core decides the result: there is no override flag anywhere on this path.
For a cancel, the one action, the core checks that the order still rests and
belongs to the account in the action; its risk limits are for new orders and
amends. Every step is audited with actor, proposal, approval and result. Edge
only, never in the matching path.

The proposals are in a Store, so they survive a restart. An action is sent at
most one time. Before the send, the proposal is stored as executed with an
unknown result, and the real result replaces that after the send. So a stop at
any point leaves either an approval that was not used, or "the result is not
known". Nothing sends an action again: a person must propose it again.
"""
from __future__ import annotations

import copy
import hashlib
import itertools
import json
import logging
import threading
import time
from dataclasses import asdict, dataclass, field
from typing import Any, Protocol

from lob_ops import retrieval, tools
from lob_ops.store import Store

log = logging.getLogger("lob_ops")

MAX_ARG = (1 << 53) - 1  # integer args are ids: the core's bound, and exact in the browser that shows them
# Actions a proposal may carry, with the largest value of each argument (docs/api.md). None = incident note, nothing
# to execute.
ACTIONS = {"cancel_order": {"order_id": MAX_ARG, "account": 9999}}
MACHINE_ACTORS = frozenset({"llm", "drafter", "system", "mcp-client", "unknown"})
APPROVAL_TTL = 15 * 60  # seconds an approval stays good for; past it, execute voids the proposal: draft it again
LIST_LIMIT = 200  # shortcut: list() gives the newest 200 only, add paging when a queue grows past that
# Stored before the send, so this is what a restart finds if the service stopped during it.
INTERRUPTED = {"status": "unknown", "reason": "interrupted",
               "message": "The service stopped before it recorded the core's answer. "
                          "Check the order before you propose the action again."}


class Gateway(Protocol):
    """The normal client path into the core (T14/T17). Same checks as any client: no override.

    The result has a status: accepted, rejected (with the core's reason) or unknown.
    """

    def submit(self, command: dict) -> dict: ...


class Drafter(Protocol):
    """Writes title and summary from the given ones and the evidence. It never gets the action."""

    def write(self, trigger: dict, evidence: dict) -> tuple[str, str]: ...


class TemplateDrafter:
    """Deterministic drafter: no model, so the flow works with the LLM layer absent."""

    def write(self, trigger: dict, evidence: dict) -> tuple[str, str]:
        cites = "; ".join(evidence["citations"]) or "none"
        note = " Retrieval below gate: verify by hand." if evidence["low_confidence"] else ""
        order, n = evidence["order_id"], len(evidence["events"])
        events = "no order was looked up" if order is None else f"{n} event(s) of order {order}"
        if order is not None and n in (0, tools.EVENT_LIMIT):  # the log can hold more: 0 is not "no such order"
            events += f" in the core's memory (at most the newest {tools.EVENT_LIMIT})"
        return trigger["title"], f"{trigger['summary']} Evidence: {events}; docs: {cites}.{note}"


class HitlError(Exception):
    """A refused step."""


class UnknownProposal(HitlError):
    pass


class InvalidAction(HitlError):
    pass


class EvidenceError(HitlError):
    pass


VIEW = ("id", "proposer", "title", "summary", "given", "action", "evidence", "state", "approver", "editors", "result")


@dataclass
class Proposal:
    id: str
    proposer: str
    title: str
    summary: str
    given: dict  # title and summary as the proposer wrote them; a drafter can change the two above
    action: dict | None
    evidence: dict
    state: str = "drafted"  # drafted -> approved | rejected; approved -> executed | void
    approver: str | None = None
    result: dict | None = None
    editors: list = field(default_factory=list)  # humans who changed the action; they cannot approve it
    approved_digest: str | None = None  # the approval binds to the action as approved
    approved_at: float | None = None  # wall clock, because an approval can outlive the process
    executor: str | None = None
    unlogged: bool = False  # the audit line with the result is not written yet

    def digest(self) -> str:
        """What an approver passes to decide: binds the decision to the action they read."""
        return _digest(self.action)

    def view(self) -> dict:
        """The proposal as docs/ops-api.md gives it."""
        return copy.deepcopy({k: getattr(self, k) for k in VIEW}) | {"digest": self.digest()}


def _digest(action: dict | None) -> str:
    return hashlib.sha256(json.dumps(action, sort_keys=True).encode()).hexdigest()


def _who(actor: Any) -> str:
    """Actor names compare without case or outer spaces ("LLM " is "llm"); a non-name is a machine."""
    return actor.strip().casefold() if isinstance(actor, str) and actor.strip() else "unknown"


def _check_action(action: Any) -> None:
    if action is None:
        return
    if not isinstance(action, dict) or set(action) != {"name", "args"}:
        raise InvalidAction("an action is an object with exactly name and args")
    name, args = action["name"], action["args"]
    if not isinstance(name, str) or name not in ACTIONS:
        raise InvalidAction(f"the action is not allowlisted; allowed: {', '.join(ACTIONS)}")
    limits = ACTIONS[name]
    if (not isinstance(args, dict) or set(args) != set(limits)
            or not all(isinstance(v, int) and not isinstance(v, bool) and 0 <= v <= limits[k] for k, v in args.items())):
        raise InvalidAction(f"{name} needs exactly these integers: "
                            + ", ".join(f"{k} from 0 to {limit}" for k, limit in limits.items()))


class Queue:
    """Safe to use from several threads. The lock is not held during a call to the core or to a drafter."""

    def __init__(self, backend: tools.Backend, gateway: Gateway, index: retrieval.Index | None = None,
                 drafter: Drafter | None = None, store: Store | None = None):
        self.backend, self.gateway = backend, gateway
        self.index, self.drafter = index, drafter or TemplateDrafter()
        self.store = store or Store()
        self._lock = threading.Lock()
        self._sending: set[str] = set()  # sent by this process, no answer yet
        self._approved: dict[str, float] = {}  # when this process approved it, on a clock that nobody can set back
        self.proposals: dict[str, Proposal] = {}
        for body in self.store.load():
            self.proposals[body["id"]] = Proposal(**body)
        self._log_results()

    def _audit(self, event: str, actor: str, p: Proposal | None, pid: Any = None, **extra: Any) -> None:
        tools._audit({"ts": time.time(), "kind": "hitl", "event": event, "actor": actor,
                      "proposal": p.id if p else pid, "action": p.action if p else None,
                      "approver": p.approver if p else None, "state": p.state if p else None, **extra})

    def _save(self, p: Proposal) -> None:
        self.store.save(_number(p.id), asdict(p))

    def _record(self, event: str, actor: str, p: Proposal, **extra: Any) -> None:
        """The audit line first, then the store. If one of them fails, a second line says that the step failed."""
        try:
            self._audit(event, actor, p, **extra)
            self._save(p)
        except Exception as e:  # also after an audit error: the line can be there, only not confirmed by the disk
            self._audit(event, actor, p, outcome="failed", error=f"not recorded: {type(e).__name__}")
            raise

    def _commit(self, event: str, actor: str, p: Proposal, changes: dict, outcome: str = "ok", **extra: Any) -> None:
        """If the audit line or the store cannot be written, nothing changed."""
        old = {k: getattr(p, k) for k in changes}
        for k, v in changes.items():
            setattr(p, k, v)
        try:
            self._record(event, actor, p, outcome=outcome, **extra)
        except BaseException:
            for k, v in old.items():
                setattr(p, k, v)
            raise

    def _log_results(self) -> None:
        """Store each result and write its audit line, for the sends that still owe one.

        At a start, that is a send that the stop interrupted.
        """
        owed = [p for p in self.proposals.values() if p.unlogged and p.id not in self._sending]
        for p in owed:  # every result first: a failed audit write must not lose one
            self._save(p)
        for p in owed:
            self._audit("executed", p.executor, p, result=p.result,
                        outcome="unknown" if p.result["status"] == "unknown" else "ok")
            p.unlogged = False
            self._save(p)

    def _get(self, pid: str, actor: str, event: str) -> Proposal:
        if not isinstance(pid, str) or pid not in self.proposals:
            self._audit(event, actor, None, pid[:64] if isinstance(pid, str) else None, outcome="denied",
                        error="unknown proposal")
            raise UnknownProposal("unknown proposal")
        return self.proposals[pid]

    def _deny(self, event: str, actor: str, p: Proposal, why: str, **extra: Any) -> None:
        self._audit(event, actor, p, outcome="denied", error=why, **extra)
        raise HitlError(why)

    def view(self, pid: str) -> dict:
        """One proposal, read under the lock: its digest always belongs to the action next to it."""
        with self._lock:
            return self.proposals[pid].view()

    def list(self) -> list[dict]:
        """The newest proposals first."""
        with self._lock:
            return [p.view() for p in itertools.islice(reversed(self.proposals.values()), LIST_LIMIT)]

    def draft(self, trigger: dict, proposer: str = "drafter") -> Proposal:
        """trigger: title, summary, optional query (docs), order_id (events), action."""
        proposer = _who(proposer)
        action = trigger.get("action")  # checked here; the drafter never gets it
        try:
            _check_action(action)
        except InvalidAction as e:
            self._audit("drafted", proposer, None, outcome="denied", error=str(e), attempted=action)
            raise
        action = copy.deepcopy(action)  # after the check: a copy of a value that is nested deep can fail
        evidence: dict = {"citations": [], "low_confidence": True, "order_id": trigger.get("order_id"), "events": []}
        if self.index and trigger.get("query"):
            res = self.index.search(trigger["query"])
            evidence.update(citations=[h.citation for h in res.hits[:3]], low_confidence=res.low_confidence)
        if trigger.get("order_id") is not None:
            try:
                evidence["events"] = tools.call(self.backend, "search_events",
                                                {"order_id": trigger["order_id"]}, actor=proposer)
            except tools.AuditError:
                raise
            except Exception as e:  # never a proposal that looks as if the order had no events
                raise EvidenceError("the events of the order could not be read, so nothing was proposed") from e
        given = {"title": trigger["title"], "summary": trigger["summary"]}
        title, summary = self.drafter.write(dict(given), copy.deepcopy(evidence))
        with self._lock:
            p = Proposal(f"P{self.store.new_number()}", proposer, title, summary, given, action, evidence)
            self._record("drafted", proposer, p, outcome="ok", citations=evidence["citations"], given=given,
                         text={"title": title, "summary": summary}, digest=_digest(action))
            self.proposals[p.id] = p
        return p

    def edit(self, pid: str, actor: str, action: dict | None) -> Proposal:
        actor = _who(actor)
        with self._lock:
            p = self._get(pid, actor, "edited")
            if actor in MACHINE_ACTORS:
                self._deny("edited", actor, p, "an edit needs a human")
            if p.state != "drafted":
                self._deny("edited", actor, p, f"cannot edit a {p.state} proposal")
            try:
                _check_action(action)
            except InvalidAction as e:
                self._audit("edited", actor, p, outcome="denied", error=str(e), attempted=action)
                raise
            self._commit("edited", actor, p, {"action": copy.deepcopy(action), "editors": p.editors + [actor]},
                         digest=_digest(action))
            return p

    def decide(self, pid: str, approver: str, approve: bool, digest: str) -> Proposal:
        """digest: Proposal.digest() as the approver read it; a proposal changed since then is refused."""
        approver = _who(approver)
        event = "approved" if approve else "rejected"
        with self._lock:
            p = self._get(pid, approver, event)
            if p.state != "drafted":
                self._deny(event, approver, p, f"proposal is already {p.state}")
            if approver in MACHINE_ACTORS:
                self._deny(event, approver, p, "a decision needs a human")
            if approve and (approver == p.proposer or approver in p.editors):
                self._deny(event, approver, p, "approval needs a human who neither proposed nor edited it")
            if digest != p.digest():
                self._deny(event, approver, p, "the proposal changed since it was read; read it again", seen=digest)
            changes = {"state": event, "approver": approver}
            if approve:
                changes |= {"approved_digest": digest, "approved_at": time.time()}
            self._commit(event, approver, p, changes, digest=digest)
            self._approved[pid] = time.monotonic()
            return p

    def execute(self, pid: str, actor: str) -> dict:
        actor = _who(actor)
        with self._lock:
            self._log_results()
            p = self._get(pid, actor, "executed")
            if p.state != "approved" or p.approved_digest is None:
                self._deny("executed", actor, p, f"only an approved proposal executes; this one is {p.state}")
            why, age = None, time.time() - p.approved_at
            here = time.monotonic() - self._approved.get(pid, time.monotonic())  # 0 if approved before a restart
            if p.digest() != p.approved_digest:
                why = "the action changed after approval; it needs a new review"
            elif age < 0 or max(age, here) > APPROVAL_TTL:  # below 0: the clock went back
                why = "the approval expired; draft it again"
            else:
                try:
                    _check_action(p.action)  # again at the point of use
                except InvalidAction as e:
                    why = str(e)
            if why:  # void it, so it does not sit approved and unrunnable: a new draft gets a new review
                self._commit("executed", actor, p, {"state": "void"}, outcome="denied", error=why)
                raise HitlError(why)
            # Audited and stored before the send: no line, no command. It also uses the approval up.
            self._commit("executing", actor, p, {"state": "executed", "executor": actor, "unlogged": True,
                                                 "result": dict(INTERRUPTED)}, digest=p.approved_digest)
            action = copy.deepcopy(p.action)
            self._sending.add(p.id)
        if action is None:
            result = {"status": "noted"}
        else:
            cmd = {"type": action["name"], **action["args"]}  # the approved action, exactly as a client sends it
            try:
                result = self.gateway.submit(cmd)
            except Exception as e:
                result = {"status": "unknown", "reason": type(e).__name__}
        with self._lock:
            p.result = result
            self._sending.discard(p.id)
            try:
                self._log_results()
            except Exception as e:  # it is sent already, so the caller gets the result; the next execute or start logs it
                log.error("%s: the result is not in the audit log yet: %s", p.id, type(e).__name__)
        return result


def _number(pid: str) -> int:
    return int(pid[1:])
