"""The container files of the ops service, read as text: no test builds an image."""
import inspect
import re
from fnmatch import fnmatch
from pathlib import Path

from lob_ops import drafter, service, tools

OPS = Path(__file__).resolve().parents[1]


def compose_service(name):
    text = (OPS.parent / "deploy/docker-compose.yml").read_text()
    return re.search(rf"^  {name}:\n((?:    .*\n)+)", text, re.M)[1]


def test_the_ops_container_has_no_capability_and_waits_for_the_longest_request():
    ops = compose_service("ops")
    assert '    cap_drop: ["ALL"]\n' in ops
    grace = int(re.search(r"^    stop_grace_period: (\d+)s\b", ops, re.M)[1])
    core = inspect.signature(tools.HttpBackend).parameters["timeout"].default
    # A proposal: read it, connect to the core and read the events, ask the model, write headers and body, close.
    assert grace > service.READ_SECONDS + 2 * core + drafter.TIMEOUT + 2 * service.WRITE_SECONDS + 1


def test_the_base_image_is_pinned():
    first = (OPS / "Dockerfile").read_text().splitlines()[0]
    assert re.fullmatch(r"FROM python:3\.12\.\d+-slim-\w+@sha256:[0-9a-f]{64}", first)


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
