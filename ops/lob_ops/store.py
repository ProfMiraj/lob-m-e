"""The approval queue on disk (T32), so that a restart loses no proposal.

One SQLite file. SQLite is in the standard library, a commit is atomic and on disk
when it returns, and it can lock the file. A JSON file would need our own temporary
file, rename, fsync and lock for the same.
"""
from __future__ import annotations

import json
import sqlite3
import threading

from lob_ops import strict_json


class Store:
    def __init__(self, path: str = ":memory:"):
        self._lock = threading.Lock()
        self._db = sqlite3.connect(path, timeout=1, isolation_level=None, check_same_thread=False)
        # The lock is held until close: a second service on the same file cannot start and run an action twice.
        self._db.execute("PRAGMA locking_mode=EXCLUSIVE")
        self._db.execute("PRAGMA synchronous=EXTRA")  # SQLite's setting for a power loss; no test cuts the power
        self._db.execute("BEGIN EXCLUSIVE")
        self._db.execute("CREATE TABLE IF NOT EXISTS proposals (n INTEGER PRIMARY KEY, body TEXT NOT NULL)")
        self._db.execute("CREATE TABLE IF NOT EXISTS numbers (n INTEGER PRIMARY KEY)")
        self._db.execute("CREATE TABLE IF NOT EXISTS model_calls (day TEXT PRIMARY KEY, n INTEGER NOT NULL)")
        self._db.execute("COMMIT")

    def load(self) -> list[dict]:
        """Every proposal, oldest first."""
        with self._lock:
            return [json.loads(body) for (body,) in self._db.execute("SELECT body FROM proposals ORDER BY n")]

    def new_number(self) -> int:
        """A number for a new proposal. No other proposal gets it, also if the service stops before it stores this one."""
        with self._lock:
            return self._db.execute("INSERT INTO numbers DEFAULT VALUES").lastrowid

    def save(self, n: int, body: dict) -> None:
        with self._lock:
            self._db.execute("INSERT OR REPLACE INTO proposals VALUES (?, ?)", (n, strict_json.dumps(body)))

    def take_model_call(self, day: str, limit: int) -> bool:
        """Count one call to the model, before it is made. False: the day has no call left."""
        with self._lock:
            return limit > 0 and self._db.execute(
                "INSERT INTO model_calls VALUES (?, 1) ON CONFLICT (day) DO UPDATE SET n = n + 1 WHERE n < ?",
                (day, limit)).rowcount == 1

    def close(self) -> None:
        with self._lock:
            self._db.close()
