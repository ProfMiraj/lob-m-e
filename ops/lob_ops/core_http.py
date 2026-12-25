"""One HTTP request to the core: no redirect, no proxy setting, no retry, and one deadline for the whole answer.

http.client, because urllib does the first two by itself.
"""
from __future__ import annotations

import http.client
import io
import re
import socket
import sys
import time
import urllib.parse
from typing import Any

from lob_ops import strict_json

MAX_DEPTH = 20  # levels in one answer; a real one has only a few
_BLANK_OR_CONTROL = re.compile(r"[\s\x00-\x1f\x7f-\x9f]")


class DeadlineReader(io.RawIOBase):
    """The bytes that arrive on a socket, with one deadline and one size for all of them.

    The timeout of a socket counts for each read, so a peer that sends a byte now and then would never lose it.
    """

    def __init__(self, file: io.BufferedReader, sock: socket.socket, seconds: float, size: int = sys.maxsize):
        self._raw, self._sock = file.detach(), sock
        self._end, self._left = time.monotonic() + seconds, size

    def readable(self) -> bool:
        return True

    def readinto(self, buffer: Any) -> int:
        seconds = self._end - time.monotonic()
        if seconds <= 0 or self._left <= 0:
            raise TimeoutError
        self._sock.settimeout(seconds)
        n = self._raw.readinto(memoryview(buffer)[:self._left])
        self._left -= n
        return n

    def close(self) -> None:
        self._raw.close()
        super().close()


class _Answer(http.client.HTTPResponse):
    def __init__(self, sock: socket.socket, *args: Any, **kwargs: Any):
        super().__init__(sock, *args, **kwargs)
        self.fp = io.BufferedReader(DeadlineReader(self.fp, sock, sock.gettimeout()))


class TooLarge(http.client.HTTPException):
    pass


def check_url(url: str) -> None:
    """Stops the start, not the first request. The error does not show the value: it can hold a password."""
    try:
        parts = urllib.parse.urlsplit(url)
        # encode: a connection does this first, and it raises UnicodeError, a ValueError, for a host such as a..b.
        good = parts.scheme in ("http", "https") and (parts.hostname or "").encode("idna") and parts.port != 0
        # In the value itself: urlsplit removes a tab and a line end. One line end after it can come from a file.
        good = good and not _BLANK_OR_CONTROL.search(url.lstrip().rstrip("\r\n"))
    except ValueError:
        good = False
    if not good:
        raise ValueError("the core URL must be http(s)://host[:port]")


def parse(body: bytes) -> Any:
    """The JSON of an answer. Raises ValueError. Python can read a deeper one, but not copy it into the queue."""
    value = strict_json.loads(body)
    level = [value]
    for _ in range(MAX_DEPTH):
        level = [c for v in level if isinstance(v, (dict, list)) for c in (v.values() if isinstance(v, dict) else v)]
    if level:
        raise ValueError("nested too deep")
    return value


def connect(base_url: str, seconds: float) -> http.client.HTTPConnection:
    """Raises OSError, and then nothing was sent. seconds: for the connection, and again for the answer."""
    url = urllib.parse.urlsplit(base_url)
    kind = http.client.HTTPSConnection if url.scheme == "https" else http.client.HTTPConnection
    conn = kind(url.hostname, url.port or kind.default_port, timeout=seconds)
    conn.response_class = _Answer
    try:
        conn.connect()
    except BaseException:
        conn.close()
        raise
    return conn


def send(conn: http.client.HTTPConnection, method: str, base_url: str, path: str, max_bytes: int,
         body: bytes | None = None) -> tuple[int, bytes]:
    """The status and the body of the answer. Raises OSError or HTTPException, and then the core may have the request."""
    try:
        conn.request(method, urllib.parse.urlsplit(base_url).path.rstrip("/") + path, body)
        resp = conn.getresponse()
        answer = resp.read(max_bytes + 1)
    finally:
        conn.close()
    if len(answer) > max_bytes:
        raise TooLarge(f"the answer is over {max_bytes} bytes")
    return resp.status, answer


def ask(method: str, base_url: str, path: str, seconds: float, max_bytes: int) -> tuple[int, bytes]:
    """Both steps, for a caller that does not need to know which one failed."""
    return send(connect(base_url, seconds), method, base_url, path, max_bytes)
