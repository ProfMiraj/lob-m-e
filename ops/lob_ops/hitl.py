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
from dataclasses import dataclass, field
from typing import Any, Protocol

from lob_ops import retrieval, tools

# Actions a proposal may carry, with their argument names. None = incident note, nothing to execute.
ACTIONS = {"cancel_order": ("order_id", "account")}
MACHINE_ACTORS = frozenset({"llm", "drafter", "system", "mcp-client", "unknown"})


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
    state: str = "drafted"  # drafted -> approved | rejected; approved -> executed
    approver: str | None = None
    result: dict | None = None
    editors: list = field(default_factory=list)  # humans who changed the action; they cannot approve it


def _digest(action: dict | None) -> str:
    return hashlib.sha256(json.dumps(action, sort_keys=True).encode()).hexdigest()[:16]


def _check_action(action: dict | None) -> None:
    if action is None:
        return
    name = action.get("name")
    if name not in ACTIONS:
        raise HitlError(f"action {name!r} is not allowlisted")
    args = action.get("args") or {}
    if set(args) != set(ACTIONS[name]) or not all(isinstance(v, int) and not isinstance(v, bool) for v in args.values()):
        raise HitlError(f"{name} needs integer args {ACTIONS[name]}")


class Queue:
    def __init__(self, backend: tools.Backend, gateway: Gateway, index: retrieval.Index | None = None,
                 drafter: Drafter | None = None):
        self.backend, self.gateway = backend, gateway
        self.index, self.drafter = index, drafter or TemplateDrafter()
        self.proposals: dict[str, Proposal] = {}
        # Approval binds to the action as approved: pid -> (approver, frozen action, digest). Single use.
        self._approved: dict[str, tuple[str, dict | None, str]] = {}
        self._ids = itertools.count(1)

    def _audit(self, event: str, actor: str, p: Proposal | None, pid: str | None = None, **extra: Any) -> None:
        tools._audit({"kind": "hitl", "event": event, "actor": actor, "proposal": p.id if p else pid,
                      "action": p.action if p else None, "approver": p.approver if p else None,
                      "state": p.state if p else None, **extra})

    def _get(self, pid: str, actor: str, event: str) -> Proposal:
        if pid not in self.proposals:
            self._audit(event, actor, None, pid, outcome="denied", error="unknown proposal")
            raise HitlError(f"unknown proposal {pid}")
        return self.proposals[pid]

    def _deny(self, event: str, actor: str, p: Proposal, why: str) -> None:
        self._audit(event, actor, p, outcome="denied", error=why)
        raise HitlError(why)

    def draft(self, trigger: dict, proposer: str = "drafter") -> Proposal:
        """trigger: title, summary, optional query (docs), order_id (events), action."""
        _check_action(trigger.get("action"))
        evidence: dict = {"citations": [], "low_confidence": True, "events": []}
        if self.index and trigger.get("query"):
            res = self.index.search(trigger["query"])
            evidence.update(citations=[h.citation for h in res.hits[:3]], low_confidence=res.low_confidence)
        if trigger.get("order_id") is not None:
            evidence["events"] = tools.call(self.backend, "search_events",
                                            {"order_id": trigger["order_id"]}, actor=proposer)
        title, summary = self.drafter.write(trigger, evidence)
        p = Proposal(f"P{next(self._ids)}", proposer, title, summary, copy.deepcopy(trigger.get("action")), evidence)
        self.proposals[p.id] = p
        self._audit("drafted", proposer, p, outcome="ok", citations=evidence["citations"])
        return p

    def edit(self, pid: str, actor: str, action: dict | None) -> Proposal:
        p = self._get(pid, actor, "edited")
        if p.state != "drafted":
            self._deny("edited", actor, p, f"cannot edit a {p.state} proposal")
        _check_action(action)
        p.action = copy.deepcopy(action)
        p.editors.append(actor)
        self._audit("edited", actor, p, outcome="ok", digest=_digest(p.action))
        return p

    def decide(self, pid: str, approver: str, approve: bool) -> Proposal:
        event = "approved" if approve else "rejected"
        p = self._get(pid, approver, event)
        if p.state != "drafted":
            self._deny(event, approver, p, f"proposal is already {p.state}")
        if approver in MACHINE_ACTORS:
            self._deny(event, approver, p, "a decision needs a human")
        if approve and (approver == p.proposer or approver in p.editors):
            self._deny(event, approver, p, "approval needs a human who neither proposed nor edited it")
        p.state, p.approver = event, approver
        if approve:
            self._approved[p.id] = (approver, copy.deepcopy(p.action), _digest(p.action))
        self._audit(event, approver, p, outcome="ok", digest=_digest(p.action))
        return p

    def execute(self, pid: str, actor: str) -> dict:
        p = self._get(pid, actor, "executed")
        if p.state != "approved" or p.id not in self._approved:
            self._deny("executed", actor, p, f"only an approved proposal executes; this one is {p.state}")
        approver, action, digest = self._approved.pop(p.id)  # single use: no replay
        if _digest(p.action) != digest:
            self._deny("executed", actor, p, "the action changed after approval; it needs a new review")
        if action is None:
            p.result = {"status": "noted"}
        else:
            cmd = {"type": action["name"], **action["args"]}  # the approved action, exactly as a client sends it
            try:
                p.result = self.gateway.submit(cmd)
            except Exception as e:
                p.result = {"status": "error", "error": f"{type(e).__name__}: {e}"}
        p.state = "executed"
        self._audit("executed", actor, p, outcome="ok", result=p.result)
        return p.result
