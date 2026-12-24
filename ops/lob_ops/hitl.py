"""HITL incident drafting and approval queue, ops half (T32).

A drafter turns an incident trigger into a proposal with evidence: retrieval
citations (T31) and events fetched through the audited read tools (T30). A
human approves, rejects or edits it. Only an approved proposal executes, once,
and only as the same command any client would send through the gateway, so
the backend's validation and risk checks decide the result: there is no
override flag anywhere on this path. Every step is audited with actor,
proposal, approval and result. Edge only, never in the matching path.

shortcut: the queue lives in memory, so pending proposals are lost on restart
(the audit log keeps the trail); persist it when the /ops-api service lands.
"""
from __future__ import annotations

import copy
import hashlib
import itertools
import json
import time
from dataclasses import dataclass, field
from typing import Any, Protocol

from lob_ops import retrieval, tools

# Actions a proposal may carry, with their argument names. None = incident note, nothing to execute.
ACTIONS = {"cancel_order": ("order_id", "account")}
MACHINE_ACTORS = frozenset({"llm", "drafter", "system", "mcp-client", "unknown"})
APPROVAL_TTL = 15 * 60  # seconds an approval stays good for; past it, execute voids the proposal: draft it again
MAX_ARG = 1 << 62  # integer args are ids: 0..2^62, as the T30 tools take them


class Gateway(Protocol):
    """The normal client path into the core (T14/T17). Same checks as any client: no override."""

    def submit(self, command: dict) -> dict: ...


class Drafter(Protocol):
    """Writes title and summary from the trigger and its evidence. An LLM drafter plugs in here."""

    def write(self, trigger: dict, evidence: dict) -> tuple[str, str]: ...


class TemplateDrafter:
    """Deterministic drafter: no model, so the flow works with the LLM layer absent."""

    def write(self, trigger: dict, evidence: dict) -> tuple[str, str]:
        cites = "; ".join(evidence["citations"]) or "none"
        note = " Retrieval below gate: verify by hand." if evidence["low_confidence"] else ""
        return (trigger["title"], f"{trigger['summary']} Evidence: {len(evidence['events'])} event(s); "
                                  f"docs: {cites}.{note}")


class HitlError(Exception):
    pass


@dataclass
class Proposal:
    id: str
    proposer: str
    title: str
    summary: str
    action: dict | None
    evidence: dict
    state: str = "drafted"  # drafted -> approved | rejected; approved -> executed | void
    approver: str | None = None
    result: dict | None = None
    editors: list = field(default_factory=list)  # humans who changed the action; they cannot approve it

    def digest(self) -> str:
        """What an approver passes to decide: binds the decision to the action they read."""
        return _digest(self.action)


def _digest(action: dict | None) -> str:
    return hashlib.sha256(json.dumps(action, sort_keys=True).encode()).hexdigest()


def _who(actor: Any) -> str:
    """Actor names compare without case or outer spaces ("LLM " is "llm"); a non-name is a machine."""
    return actor.strip().casefold() if isinstance(actor, str) and actor.strip() else "unknown"


def _check_action(action: Any) -> None:
    if action is None:
        return
    if not isinstance(action, dict) or set(action) != {"name", "args"}:
        raise HitlError("an action is an object with exactly name and args")
    name, args = action["name"], action["args"]
    if not isinstance(name, str) or name not in ACTIONS:
        raise HitlError(f"action {name!r} is not allowlisted")
    if (not isinstance(args, dict) or set(args) != set(ACTIONS[name])
            or not all(isinstance(v, int) and not isinstance(v, bool) and 0 <= v <= MAX_ARG for v in args.values())):
        raise HitlError(f"{name} needs integer args {ACTIONS[name]} in 0..2^62")


class Queue:
    def __init__(self, backend: tools.Backend, gateway: Gateway, index: retrieval.Index | None = None,
                 drafter: Drafter | None = None):
        self.backend, self.gateway = backend, gateway
        self.index, self.drafter = index, drafter or TemplateDrafter()
        self.proposals: dict[str, Proposal] = {}
        # Approval binds to the action as approved: pid -> (frozen action, digest, approved at). Single use.
        self._approved: dict[str, tuple[dict | None, str, float]] = {}
        self._ids = itertools.count(1)

    def _audit(self, event: str, actor: str, p: Proposal | None, pid: Any = None, **extra: Any) -> None:
        tools._audit({"kind": "hitl", "event": event, "actor": actor, "proposal": p.id if p else pid,
                      "action": p.action if p else None, "approver": p.approver if p else None,
                      "state": p.state if p else None, **extra})

    def _commit(self, event: str, actor: str, p: Proposal, changes: dict, outcome: str = "ok", **extra: Any) -> None:
        """Audit first, then keep the change: if the audit line cannot be written, nothing changed."""
        old = {k: getattr(p, k) for k in changes}
        for k, v in changes.items():
            setattr(p, k, v)
        try:
            self._audit(event, actor, p, outcome=outcome, **extra)
        except BaseException:
            for k, v in old.items():
                setattr(p, k, v)
            raise

    def _get(self, pid: str, actor: str, event: str) -> Proposal:
        if not isinstance(pid, str) or pid not in self.proposals:
            self._audit(event, actor, None, pid, outcome="denied", error="unknown proposal")
            raise HitlError("unknown proposal")
        return self.proposals[pid]

    def _deny(self, event: str, actor: str, p: Proposal, why: str, **extra: Any) -> None:
        self._audit(event, actor, p, outcome="denied", error=why, **extra)
        raise HitlError(why)

    def draft(self, trigger: dict, proposer: str = "drafter") -> Proposal:
        """trigger: title, summary, optional query (docs), order_id (events), action."""
        proposer = _who(proposer)
        action = copy.deepcopy(trigger.get("action"))  # checked here; the drafter never holds it
        try:
            _check_action(action)
        except HitlError as e:
            self._audit("drafted", proposer, None, outcome="denied", error=str(e), action=action)
            raise
        evidence: dict = {"citations": [], "low_confidence": True, "events": []}
        if self.index and trigger.get("query"):
            res = self.index.search(trigger["query"])
            evidence.update(citations=[h.citation for h in res.hits[:3]], low_confidence=res.low_confidence)
        if trigger.get("order_id") is not None:
            evidence["events"] = tools.call(self.backend, "search_events",
                                            {"order_id": trigger["order_id"]}, actor=proposer)
        title, summary = self.drafter.write(copy.deepcopy(trigger), copy.deepcopy(evidence))
        p = Proposal(f"P{next(self._ids)}", proposer, title, summary, action, evidence)
        self._audit("drafted", proposer, p, outcome="ok", citations=evidence["citations"], digest=_digest(action))
        self.proposals[p.id] = p
        return p

    def edit(self, pid: str, actor: str, action: dict | None) -> Proposal:
        actor = _who(actor)
        p = self._get(pid, actor, "edited")
        if actor in MACHINE_ACTORS:
            self._deny("edited", actor, p, "an edit needs a human")
        if p.state != "drafted":
            self._deny("edited", actor, p, f"cannot edit a {p.state} proposal")
        action = copy.deepcopy(action)
        try:
            _check_action(action)
        except HitlError as e:
            self._deny("edited", actor, p, str(e), attempted=action)
        self._commit("edited", actor, p, {"action": action, "editors": p.editors + [actor]}, digest=_digest(action))
        return p

    def decide(self, pid: str, approver: str, approve: bool, digest: str) -> Proposal:
        """digest: Proposal.digest() as the approver read it; a proposal changed since then is refused."""
        approver = _who(approver)
        event = "approved" if approve else "rejected"
        p = self._get(pid, approver, event)
        if p.state != "drafted":
            self._deny(event, approver, p, f"proposal is already {p.state}")
        if approver in MACHINE_ACTORS:
            self._deny(event, approver, p, "a decision needs a human")
        if approve and (approver == p.proposer or approver in p.editors):
            self._deny(event, approver, p, "approval needs a human who neither proposed nor edited it")
        if digest != p.digest():
            self._deny(event, approver, p, "the proposal changed since it was read; read it again", seen=digest)
        self._commit(event, approver, p, {"state": event, "approver": approver}, digest=digest)
        if approve:
            self._approved[p.id] = (copy.deepcopy(p.action), digest, time.monotonic())
        return p

    def execute(self, pid: str, actor: str) -> dict:
        actor = _who(actor)
        p = self._get(pid, actor, "executed")
        held = self._approved.get(p.id)
        if p.state != "approved" or held is None:
            self._deny("executed", actor, p, f"only an approved proposal executes; this one is {p.state}")
        action, digest, at = held
        why = None
        if p.digest() != digest:
            why = "the action changed after approval; it needs a new review"
        elif time.monotonic() - at > APPROVAL_TTL:
            why = "the approval expired; draft it again"
        else:
            try:
                _check_action(action)  # again at the point of use
            except HitlError as e:
                why = str(e)
        if why:  # void it, so it does not sit approved and unrunnable: a new draft gets a new review
            self._commit("executed", actor, p, {"state": "void"}, outcome="denied", error=why)
            del self._approved[p.id]
            raise HitlError(why)
        self._audit("executing", actor, p, outcome="ok", digest=digest)  # before submit: no line, no command
        del self._approved[p.id]  # single use: no replay
        if action is None:
            result = {"status": "noted"}
        else:
            cmd = {"type": action["name"], **action["args"]}  # the approved action, exactly as a client sends it
            try:
                result = self.gateway.submit(cmd)
            except Exception as e:
                result = {"status": "error", "error": f"{type(e).__name__}: {e}"}
        p.state, p.result = "executed", result
        self._audit("executed", actor, p, outcome="ok", result=result)
        return result
