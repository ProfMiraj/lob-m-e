"""MCP read-only investigation tools (T30). Allowlisted, audited, no book mutation.

Tools call a read-only Backend. The Backend interface has no write method, and
HttpBackend can only send GET, so no tool has a path to mutate book or risk
state. Every call, including denied and failed ones, is appended to the audit
log before the result is returned; if the audit write fails, the call fails.
Tools are plain functions: call() works without any LLM or MCP client. Edge
only, never in the matching path.
"""
from __future__ import annotations

import os
import threading
import time
import urllib.parse
from pathlib import Path
from typing import Any, Callable, Protocol

from lob_ops import strict_json
from lob_ops.core_http import ask, check_url, parse

ALLOWED_TOOLS = ("get_book", "explain_reject", "search_events", "replay_status", "benchmark_summary")

# Mirrors lob::RejectReason (core/include/lob/model.hpp). A test checks that every C++ reason has an entry.
REJECT_EXPLANATIONS = {
    "InvalidTick": "Price is not a whole multiple of the instrument's tick size; rejected before the book.",
    "InvalidQuantity": "Quantity is zero or negative, or an amend sets a total at or below the lots already filled.",
    "InvalidInstrument": "The symbol is not a configured instrument.",
    "DuplicateClientOrderId": "The account already used this client order ID; the gateway rejects repeats.",
    "UnknownOrder": "Cancel or amend named an order ID the engine never issued, or a resting order of another account.",
    "AlreadyTerminal": "Cancel or amend targeted an order that is already filled, cancelled, rejected or expired.",
    "RiskLimit": "The order would breach an order size, position, notional or rate limit; checked before any book change.",
    "PriceCollar": "The price is outside the instrument's allowed band (fat-finger check).",
    "SelfTradePrevention": "The order would trade with the same account's resting order; STP cancel-newest cancels the rest of the incoming order.",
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
        check_url(base_url)
        self.base_url, self.timeout = base_url, timeout

    def _get(self, path: str, params: dict | None = None) -> Any:
        q = {k: v for k, v in (params or {}).items() if v is not None}
        status, body = ask("GET", self.base_url, path + (f"?{urllib.parse.urlencode(q)}" if q else ""), self.timeout,
                           MAX_REPLY_BYTES)
        if status != 200:
            raise ValueError(f"the core answered {path} with status {status}")
        return parse(body)

    def book(self, symbol: str, depth: int) -> dict:
        return self._get(f"/book/{urllib.parse.quote(symbol, safe='')}", {"depth": depth})

    def events(self, **filters: Any) -> list[dict]:
        events = self._get("/events", filters)["events"]
        if not isinstance(events, list):
            raise ValueError("the core gave no list of events")
        return events

    def replay_status(self) -> dict:
        return self._get("/replay")

    def benchmark_summary(self) -> dict:
        return self._get("/benchmarks")


class ToolError(Exception):
    pass


class AuditError(OSError):
    """The audit log cannot be written. A caller must not take it for a fault of the core."""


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


EVENT_LIMIT = 100  # the newest ones, if the caller gives no limit


def search_events(be: Backend, args: dict) -> list[dict]:
    """Events from the log filtered by order, account, type or sequence range (read-only)."""
    return be.events(
        order_id=_int(args, "order_id"), account=_int(args, "account"), type=_str(args, "type"),
        from_seq=_int(args, "from_seq"), to_seq=_int(args, "to_seq"),
        limit=_int(args, "limit", EVENT_LIMIT, 1, 1000),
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
FIELD_MAX_BYTES = 1024  # of one field, in a line that is over the cap
# Each field keeps one type, so that a reader can show every record (docs/ops-api.md). These fields can hold a value
# as somebody sent it.
_TYPES = {"tool": str, "actor": str, "args": dict, "attempted": dict, "result": dict}


def _field(name: str, value: Any, max_bytes: int) -> Any:
    """The value, or its start in the same type: if it is too long, has another type or has no JSON text."""
    if value is None:
        return None
    try:
        text = strict_json.dumps(value)
    except ValueError:  # NaN, an integer of 5000 digits, or nested too deep
        text = ""
    kind = _TYPES.get(name, type(value))
    if isinstance(value, kind) and 0 < len(text) <= max_bytes:
        return value
    if kind is str:
        text = value if isinstance(value, str) else text
        return text if len(text) <= 80 else f"{text[:80]}... ({len(text)} characters)"
    return [text[:512]] if kind is list else {"head": text[:512], "length": len(text)}


def _audit(record: dict) -> None:
    line = strict_json.dumps({k: _field(k, v, AUDIT_MAX_BYTES) for k, v in record.items()})
    if len(line) > AUDIT_MAX_BYTES:  # a short field stays as it is
        line = strict_json.dumps({k: _field(k, v, FIELD_MAX_BYTES) for k, v in record.items()})
    try:
        _append((line + "\n").encode())
    except OSError as e:
        raise AuditError(*e.args) from e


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
            f.seek(max(0, f.seek(0, os.SEEK_END) - limit * (AUDIT_MAX_BYTES + 1)))  # the last lines always fit in this
            lines = f.read().split(b"\n")
    except FileNotFoundError:
        return []
    return [_record(line) for line in reversed([x for x in lines if x][-limit:])]


def _record(line: bytes) -> dict:
    try:
        return strict_json.loads(line)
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
        size = len(strict_json.dumps(result))
    except ToolError as e:
        _audit({**rec, "outcome": "invalid", "error": str(e)})
        raise
    except Exception as e:
        _audit({**rec, "outcome": "error", "error": f"{type(e).__name__}: {e}"})
        raise
    _audit({**rec, "outcome": "ok", "result_bytes": size})
    return result
