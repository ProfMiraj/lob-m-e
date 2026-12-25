"""MCP read-only investigation tools (T30). Allowlisted, audited, no book mutation.

Tools call a read-only Backend. The Backend interface has no write method, and
HttpBackend can only send GET, so no tool has a path to mutate book or risk
state. Every call, including denied and failed ones, is appended to the audit
log before the result is returned; if the audit write fails, the call fails.
Tools are plain functions: call() works without any LLM or MCP client. Edge
only, never in the matching path.
"""
from __future__ import annotations

import json
import os
import threading
import time
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any, Callable, Protocol

ALLOWED_TOOLS = ("get_book", "explain_reject", "search_events", "replay_status", "benchmark_summary")

# Mirrors lob::RejectReason (core/include/lob/model.hpp). A test checks that every C++ reason has an entry.
REJECT_EXPLANATIONS = {
    "InvalidTick": "Price is not a whole multiple of the instrument's tick size; rejected before the book.",
    "InvalidQuantity": "Quantity is zero, negative or not a whole multiple of the lot size.",
    "InvalidInstrument": "The symbol is not a configured instrument.",
    "DuplicateClientOrderId": "The account already used this client order ID; the gateway rejects repeats.",
    "UnknownOrder": "Cancel or amend named an order ID the engine never issued.",
    "AlreadyTerminal": "Cancel or amend targeted an order that is already filled, cancelled, rejected or expired.",
    "RiskLimit": "The order would breach a position, notional or rate limit; checked before any book change.",
    "PriceCollar": "The price is outside the instrument's allowed band (fat-finger check).",
    "SelfTradePrevention": "The order would trade with the same account's resting order; STP cancel-newest rejects the incoming order.",
    "MarketHalted": "The instrument is halted; new orders and amends are refused, cancels still go through.",
    "Overload": "The gateway's ring to the matching thread was full; the order never reached the core.",
    "SequenceError": "The command's sequence was out of order for the core.",
    "InvalidState": "The operation is not allowed from the order's current state.",
    "UnsupportedTimeInForce": "The time-in-force is not supported (FOK is not built); rejected before matching.",
}
# The core API writes PriceCollar as price_collar; both forms find the entry.
_BY_CODE = {name.lower(): text for name, text in REJECT_EXPLANATIONS.items()}


class Backend(Protocol):
    """Read-only view of the core. Add no write method here: T30 promises none exists."""

    def book(self, symbol: str, depth: int) -> dict: ...
    def events(self, **filters: Any) -> list[dict]: ...
    def replay_status(self) -> dict: ...
    def benchmark_summary(self) -> dict: ...


MAX_REPLY_BYTES = 4 * 1024 * 1024  # of one core answer


class HttpBackend:
    """Backend over the core API (docs/api.md). GET only. Talks to the core directly, so the paths have no /api."""

    def __init__(self, base_url: str, timeout: float = 2.0):
        if urllib.parse.urlsplit(base_url).scheme not in ("http", "https"):
            raise ValueError(f"core URL must be http(s): {base_url!r}")
        self.base_url, self.timeout = base_url.rstrip("/"), timeout

    def _get(self, path: str, params: dict | None = None) -> Any:
        q = {k: v for k, v in (params or {}).items() if v is not None}
        url = f"{self.base_url}{path}" + (f"?{urllib.parse.urlencode(q)}" if q else "")
        req = urllib.request.Request(url, method="GET")
        with urllib.request.urlopen(req, timeout=self.timeout) as resp:
            body = resp.read(MAX_REPLY_BYTES + 1)
        if len(body) > MAX_REPLY_BYTES:
            raise ValueError(f"the core's answer to {path} is over {MAX_REPLY_BYTES} bytes")
        return json.loads(body.decode("utf-8"))

    def book(self, symbol: str, depth: int) -> dict:
        return self._get(f"/book/{urllib.parse.quote(symbol, safe='')}", {"depth": depth})

    def events(self, **filters: Any) -> list[dict]:
        return self._get("/events", filters)["events"]

    def replay_status(self) -> dict:
        return self._get("/replay")

    def benchmark_summary(self) -> dict:
        return self._get("/benchmarks")


class ToolError(Exception):
    pass


def _int(args: dict, name: str, default: int | None = None, lo: int = 0, hi: int = 1 << 62) -> int | None:
    v = args.get(name, default)
    if v is None:
        return None
    if isinstance(v, bool) or not isinstance(v, int) or not lo <= v <= hi:
        raise ToolError(f"{name} must be an integer in [{lo}, {hi}]")
    return v


def _str(args: dict, name: str, required: bool = False) -> str | None:
    v = args.get(name)
    if v is None and not required:
        return None
    if not isinstance(v, str) or not v or len(v) > 64:
        raise ToolError(f"{name} must be a non-empty string of at most 64 characters")
    return v


def get_book(be: Backend, args: dict) -> dict:
    """Current depth of one instrument's book (read-only)."""
    return be.book(_str(args, "symbol", True), _int(args, "depth", 10, 1, 100))


def search_events(be: Backend, args: dict) -> list[dict]:
    """Events from the log filtered by order, account, type or sequence range (read-only)."""
    return be.events(
        order_id=_int(args, "order_id"), account=_int(args, "account"), type=_str(args, "type"),
        from_seq=_int(args, "from_seq"), to_seq=_int(args, "to_seq"),
        limit=_int(args, "limit", 100, 1, 1000),
    )


def explain_reject(be: Backend, args: dict) -> dict:
    """Why an order was rejected: its reason code and a plain explanation."""
    order_id = _int(args, "order_id")
    reason = _str(args, "reason")
    if (order_id is None) == (reason is None):
        raise ToolError("give exactly one of order_id or reason")
    if order_id is not None:
        rejects = be.events(order_id=order_id, type="OrderRejected", limit=10)
        if not rejects:
            return {"order_id": order_id, "rejected": False}
        reason = rejects[-1].get("reason")
    return {"order_id": order_id, "rejected": True, "reason": reason,
            "explanation": _BY_CODE.get(str(reason).replace("_", "").lower(),
                                        "Unknown reason code; check core/include/lob/model.hpp.")}


def replay_status(be: Backend, args: dict) -> dict:
    """Replay runs since the core started, newest first, and whether each hash matched the live hash."""
    return be.replay_status()


def benchmark_summary(be: Backend, args: dict) -> dict:
    """Published benchmark results, with hardware and method."""
    return be.benchmark_summary()


TOOLS: dict[str, Callable[[Backend, dict], Any]] = {
    "get_book": get_book, "explain_reject": explain_reject, "search_events": search_events,
    "replay_status": replay_status, "benchmark_summary": benchmark_summary,
}
assert tuple(TOOLS) == ALLOWED_TOOLS

SCHEMAS = {
    "get_book": {"symbol": "string, required", "depth": "integer 1-100, default 10"},
    "explain_reject": {"order_id": "integer", "reason": "string reject reason name; give exactly one"},
    "search_events": {"order_id": "integer", "account": "integer", "type": "event type name",
                      "from_seq": "integer", "to_seq": "integer", "limit": "integer 1-1000, default 100"},
    "replay_status": {},
    "benchmark_summary": {},
}


def audit_path() -> Path:
    return Path(os.environ.get("LOB_OPS_AUDIT_LOG", "ops-audit.log"))


AUDIT_MAX_BYTES = 16 * 1024  # one audit line; caps how fast a looping client can fill the ops volume
# Fields a caller or backend controls, so they can be large. Over the cap, only the ones
# over FIELD_MAX_BYTES are replaced: a short tool name stays queryable as-is.
_BULKY = ("tool", "actor", "approver", "proposal", "args", "error", "action", "attempted", "result", "citations",
          "given", "text")
FIELD_MAX_BYTES = 1024


def _printable(v: Any) -> Any:
    try:
        json.dumps(v, default=str)
        return v
    except ValueError:  # e.g. an int too long to print (Python 3.11+ caps int to str at 4300 digits)
        return {"unprintable": type(v).__name__}


def _audit(record: dict) -> None:
    try:
        line = json.dumps(record, sort_keys=True, default=str)
    except ValueError:  # keep the line, drop only the value that cannot be printed
        record = {k: _printable(v) for k, v in record.items()}
        line = json.dumps(record, sort_keys=True, default=str)
    if len(line) > AUDIT_MAX_BYTES:
        record = dict(record)
        for k in _BULKY:
            v = json.dumps(record[k], default=str) if k in record else ""
            if len(v) > FIELD_MAX_BYTES:
                record[k] = {"truncated_bytes": len(v), "head": v[:512]}
        line = json.dumps(record, sort_keys=True, default=str)
    if len(line) > AUDIT_MAX_BYTES:  # still over: keep the short fields only
        small = {k: v for k, v in record.items() if len(json.dumps(v, default=str)) <= 64}
        line = json.dumps({**small, "truncated_bytes": len(line)}, sort_keys=True, default=str)
    _append((line + "\n").encode())


_AUDIT_LOCK = threading.Lock()


def _append(data: bytes) -> None:
    """One write call for each line, so two threads, or the service and the MCP server, never mix their lines."""
    with _AUDIT_LOCK, audit_path().open("a+b", buffering=0) as f:
        if f.seek(0, os.SEEK_END) > 0:
            f.seek(-1, os.SEEK_END)
            if f.read(1) != b"\n":  # a crash cut the last line: do not join this one to it
                data = b"\n" + data
        if f.write(data) != len(data):
            raise OSError("the audit line was not written completely")
        os.fsync(f.fileno())


def read_audit(limit: int) -> list[dict]:
    """The last `limit` records, newest first. Reads only the end of the file."""
    try:
        with audit_path().open("rb") as f:
            start = max(0, f.seek(0, os.SEEK_END) - limit * (AUDIT_MAX_BYTES + 1) - 1)
            f.seek(start)
            lines = f.read().split(b"\n")
    except FileNotFoundError:
        return []
    if start:
        lines = lines[1:]  # the window starts inside this line
    return [_record(line) for line in reversed([x for x in lines if x][-limit:])]


def _record(line: bytes) -> dict:
    try:
        return json.loads(line)
    except ValueError:  # a line that a crash cut: show it, a gap in the log must be visible
        return {"unreadable": line[:200].decode("utf-8", "replace")}


def call(backend: Backend, tool: str, args: dict | None = None, actor: str = "unknown") -> Any:
    """Run one allowlisted tool and audit it. Raises ToolError for denied or invalid calls."""
    args = {} if args is None else args
    rec = {"ts": time.time(), "actor": actor, "tool": tool, "args": args}
    if not isinstance(tool, str) or tool not in TOOLS:
        _audit({**rec, "outcome": "denied"})
        raise ToolError(f"tool {tool!r} is not allowlisted")
    if not isinstance(args, dict):
        _audit({**rec, "outcome": "invalid"})
        raise ToolError(f"arguments for {tool} must be an object")
    if set(args) - set(SCHEMAS[tool]):
        _audit({**rec, "outcome": "invalid"})
        raise ToolError(f"unexpected arguments for {tool}: {sorted(map(str, set(args) - set(SCHEMAS[tool])))}")
    try:
        result = TOOLS[tool](backend, args)
    except ToolError as e:
        _audit({**rec, "outcome": "invalid", "error": str(e)})
        raise
    except Exception as e:
        _audit({**rec, "outcome": "error", "error": f"{type(e).__name__}: {e}"})
        raise
    _audit({**rec, "outcome": "ok", "result_bytes": len(json.dumps(result, default=str))})
    return result
