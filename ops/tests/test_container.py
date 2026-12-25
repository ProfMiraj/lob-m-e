"""The container files of the ops service, read as text: no test builds an image."""
from fnmatch import fnmatch
from pathlib import Path

OPS = Path(__file__).resolve().parents[1]


def in_image(path):
    """The rule of .dockerignore: the last pattern that matches the path, or a folder above it, decides."""
    parts, keep = path.split("/"), True
    for line in (OPS / ".dockerignore").read_text().splitlines():
        if not line or line.startswith("#"):
            continue
        pattern = line.removeprefix("!")
        if pattern.startswith("**/"):
            match = any(fnmatch(part, pattern[3:]) for part in parts)
        else:
            match = fnmatch(parts[0], pattern)
        if match:
            keep = line.startswith("!")
    return keep


def test_no_local_file_goes_into_the_image():
    for path in ("ops-audit.log", "queue.sqlite3", "queue.sqlite3-journal", ".env", ".env.local", "notes.txt", ".venv/bin/python",
                 "lob_ops/.env", "lob_ops/debug.log", "lob_ops/eval/q.sqlite3", "lob_ops/__pycache__/service.pyc"):
        assert not in_image(path), path
    for path in ("lob_ops/service.py", "lob_ops/eval/retrieval_queries.json", "tests/test_service.py", "pyproject.toml",
                 "requirements-kafka.txt", "requirements-llm.txt"):
        assert (OPS / path).is_file() and in_image(path), path
