"""JSON that every reader accepts. Python's json also reads and writes NaN and Infinity, and a browser refuses them.

Both functions raise only ValueError, also for a value that is nested too deep.
"""
from __future__ import annotations

import json
import math
from typing import Any


def loads(data: bytes | str) -> Any:
    """Refuses NaN, Infinity, a number that would become Infinity (1e999), and a field that appears two times."""
    def fields(pairs: list) -> dict:
        if len(dict(pairs)) != len(pairs):
            raise ValueError("a field appears two times")
        return dict(pairs)

    def number(text: str) -> float:
        if not math.isfinite(float(text)):
            raise ValueError("a number is too large")
        return float(text)

    def constant(name: str) -> None:
        raise ValueError(f"{name} is not JSON")

    try:
        return json.loads(data.decode("utf-8") if isinstance(data, bytes) else data, object_pairs_hook=fields,
                          parse_float=number, parse_constant=constant)
    except RecursionError:
        raise ValueError("nested too deep") from None


def dumps(value: Any) -> str:
    try:
        return json.dumps(value, sort_keys=True, default=str, allow_nan=False)
    except RecursionError:
        raise ValueError("nested too deep") from None
