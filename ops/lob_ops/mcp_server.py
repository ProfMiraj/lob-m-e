"""Minimal MCP server over stdio for the T30 read tools (JSON-RPC 2.0, one message per line).

Implements initialize, ping, tools/list and tools/call: enough for an MCP client
to list and call the allowlisted tools. No SDK dependency. Every tools/call goes
through tools.call(), so it is allowlisted and audited like a direct call.

    LOB_CORE_URL=http://core:8080 python -m lob_ops.mcp_server
"""
from __future__ import annotations

import json
import os
import sys
from typing import IO, Any

from lob_ops import strict_json, tools

PROTOCOL_VERSION = "2025-06-18"


def _schema(tool: str) -> dict:
    props = {k: {"description": v} for k, v in tools.SCHEMAS[tool].items()}
    required = [k for k, v in tools.SCHEMAS[tool].items() if "required" in v]
    return {"type": "object", "properties": props, "required": required, "additionalProperties": False}


def handle(msg: Any, backend: tools.Backend, actor: str) -> dict | None:
    if not isinstance(msg, dict):
        return {"jsonrpc": "2.0", "id": None, "error": {"code": -32600, "message": "invalid request"}}
    mid, method, params = msg.get("id"), msg.get("method"), msg.get("params")
    params = params if isinstance(params, dict) else {}
    if mid is None:  # notification, e.g. notifications/initialized
        return None
    if method == "initialize":
        result: Any = {"protocolVersion": params.get("protocolVersion", PROTOCOL_VERSION),
                       "capabilities": {"tools": {}},
                       "serverInfo": {"name": "lob-ops-read-tools", "version": "0.1.0"}}
    elif method == "ping":
        result = {}
    elif method == "tools/list":
        result = {"tools": [{"name": t, "description": (tools.TOOLS[t].__doc__ or t).strip(),
                             "inputSchema": _schema(t)} for t in tools.ALLOWED_TOOLS]}
    elif method == "tools/call":
        try:
            out = tools.call(backend, params.get("name"), params.get("arguments"), actor)
            result = {"content": [{"type": "text", "text": json.dumps(out, default=str)}], "isError": False}
        except Exception as e:  # reported to the client as a tool error, already audited
            result = {"content": [{"type": "text", "text": f"{type(e).__name__}: {e}"}], "isError": True}
    else:
        return {"jsonrpc": "2.0", "id": mid, "error": {"code": -32601, "message": f"unknown method {method}"}}
    return {"jsonrpc": "2.0", "id": mid, "result": result}


def serve(backend: tools.Backend, inp: IO[str], out: IO[str], actor: str = "mcp-client") -> None:
    for line in inp:
        if not line.strip():
            continue
        try:
            msg = strict_json.loads(line)
        except ValueError:
            reply: dict | None = {"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": "parse error"}}
        else:
            reply = handle(msg, backend, actor)
        if reply is not None:
            out.write(json.dumps(reply) + "\n")
            out.flush()


if __name__ == "__main__":
    os.umask(0o077)  # the audit log is for the owner only
    serve(tools.HttpBackend(os.environ.get("LOB_CORE_URL", "http://core:8080")), sys.stdin, sys.stdout,
          os.environ.get("LOB_OPS_ACTOR", "mcp-client"))
