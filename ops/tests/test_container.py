"""The container files of the ops service, and the Caddyfile in front of it, read as text: no test builds an image."""
import inspect
import json
import re
import subprocess
import sys
from fnmatch import fnmatch
from pathlib import Path

import pytest

from lob_ops import drafter, orders, service, tools

OPS = Path(__file__).resolve().parents[1]


def compose_service(name, file="docker-compose.yml"):
    text = (OPS.parent / "deploy" / file).read_text()
    return re.search(rf"^  {name}:\n((?:    .*\n)+)", text, re.M)[1]


LOCAL = {"driver": "local"}  # keeps at most 100 MB of each container


@pytest.mark.parametrize("logging, code", [
    (LOCAL, 0),
    (None, 1),  # Docker's own default: no limit
    ({"driver": "json-file"}, 1),
    ({"driver": "json-file", "options": {"max-size": "20m", "max-file": "5"}}, 1),
    (LOCAL | {"options": {"max-size": "900g"}}, 1),
    (LOCAL | {"options": {"max-file": "100000"}}, 1)])
def test_check_caps_refuses_a_log_without_a_size_limit(logging, code):
    limits = {"deploy": {"resources": {"limits": {"cpus": 0.1, "memory": "1048576"}}}}
    services = {"good": limits | {"logging": LOCAL}, "other": limits | ({"logging": logging} if logging else {})}
    done = subprocess.run([sys.executable, OPS.parent / "deploy/check_caps.py"], input=json.dumps({"services": services}),
                          capture_output=True, text=True)
    assert done.returncode == code, done.stdout + done.stderr
    assert re.findall(r"^(\w+) +LOG WITHOUT A LIMIT", done.stdout, re.M) == ["other"] * code


@pytest.mark.parametrize("file, names", [
    ("docker-compose.yml", ["core", "frontend", "ops", "caddy", "kafka", "kafka-publisher"]), ("docker-compose.ci.yml", ["load"])])
def test_each_service_has_a_size_limit_for_its_log(file, names):
    for name in names:
        assert "    logging: { driver: local }\n" in compose_service(name, file), name


def test_nginx_writes_no_access_line():
    text = (OPS.parent / "frontend/nginx.conf").read_text()
    assert re.findall(r"^ *(access_log|error_log)\b ?([^;]*);", text, re.M) == [("access_log", "off")]  # the error log stays


def test_nginx_shares_a_network_only_with_caddy():
    """The effect needs Docker: the health check of `frontend` in deploy/docker-compose.ci.yml."""
    networks = {}
    for name in ("core", "frontend", "ops", "caddy", "kafka", "kafka-publisher"):
        line = re.search(r"^    networks: \[(.+)\]", compose_service(name), re.M)
        networks[name] = line[1].split(", ") if line else ["default"]
    assert networks["frontend"] == ["pages"] and networks["caddy"] == ["default", "pages"]
    assert [name for name in networks if "pages" in networks[name]] == ["frontend", "caddy"]
    assert "\nnetworks:\n  pages:\n    internal: true" in (OPS.parent / "deploy/docker-compose.yml").read_text()
    # Only CI starts nginx after the core: its check would also pass while the core is not up.
    assert "      core: { condition: service_healthy }\n" in compose_service("frontend", "docker-compose.ci.yml")
    assert "depends_on" not in compose_service("frontend")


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


def block(lines):
    """A block of a Caddyfile as {line: the block that it opens, or None}, without comments."""
    found = {}
    for line in lines:
        line = line.partition("#")[0].strip()
        if line == "}":
            break
        if line:
            found[line.removesuffix(" {")] = block(lines) if line.endswith(" {") else None
    return found


def test_caddy_sends_orders_to_the_ops_service_and_a_fixed_list_to_the_core():
    """The effect of these lines needs a running Caddy: the health check in deploy/docker-compose.ci.yml."""
    site = block(iter((OPS.parent / "deploy/Caddyfile").read_text().splitlines()))["{$LOB_DOMAIN:localhost}"]
    assert site["handle /api/*"] == {
        "@orders path /api/orders /api/orders/* /api/position": None,
        "handle @orders": {"reverse_proxy ops:8000": {f"request_buffers {orders.MAX_BODY // 1024}KiB": None}},
        "handle": {
            "uri strip_prefix /api": None,  # and only then the comparison
            "@core path /health /book/* /trades /metrics /benchmarks /replay": None,
            "handle @core": {"reverse_proxy core:8080": {"request_buffers 4KiB": None,
                                                         "transport http": {"keepalive 30s": None}}},
            "handle": {"respond 404": None}}}
    assert site["handle /ops-api/*"] == {
        "reverse_proxy ops:8000": {f"request_buffers {service.MAX_BODY // 1024}KiB": None}}
    # The path that Caddy compared, and not the one that the visitor sent.
    assert site["handle /ws/*"] == {"rewrite * /ws/": None, "reverse_proxy core:8080": None}
    # Caddy sorts the blocks of one level, so a second one for /api/ could take a path from the first.
    assert [line for line in site if line.startswith("handle")] == ["handle /api/*", "handle /ws/*", "handle /ops-api/*", "handle"]


def test_caddy_sends_three_headers_and_ci_looks_for_them():
    site = block(iter((OPS.parent / "deploy/Caddyfile").read_text().splitlines()))["{$LOB_DOMAIN:localhost}"]
    policy = ("default-src 'self'; connect-src 'self' wss://{$LOB_DOMAIN:localhost}; frame-ancestors 'none'; base-uri 'none'; "
              "form-action 'self'")
    assert site["header"] == {f'Content-Security-Policy "{policy}"': None, "Referrer-Policy no-referrer": None,
                              ">X-Content-Type-Options nosniff": None}  # >: the core and the ops service send it too
    ci = compose_service("caddy", "docker-compose.ci.yml")
    for line in ("Content-Security-Policy: " + policy.replace("{$LOB_DOMAIN:localhost}", "localhost"),
                 "Referrer-Policy: no-referrer", "X-Content-Type-Options: nosniff"):
        assert line in ci, line
    assert "refused 400 /orders/1%2F..%2F..%2Fws%2F\n" in ci
    assert ci.rstrip().endswith('&&\n          test -z "$$bad"')  # a wrong status or header only sets bad


def test_the_load_of_the_ci_containers(tmp_path):
    """What it proves needs Docker, so only CI runs it. This compares its lines with each other and with the script."""
    ci = "docker-compose.ci.yml"
    load = compose_service("load", ci)
    setting = re.search(r"LOB_OPS_TOKENS: &people >-\n((?: {8}\S.*\n)+)", compose_service("ops", ci))[1]
    accounts = {name: account for name, (_, account) in service.parse_tokens(" ".join(setting.split())).items()}
    assert "LOB_OPS_TOKENS: *people\n" in load
    # The script takes the first person as the writer and the next 20 as the readers. The health check of Caddy has the last one.
    assert len(accounts) == 22 and list(accounts.items())[-1] == ("ci", 9999)
    file = re.search(r'"--stay", "(/tmp/[^"]+)"\]\n', load)[1]
    assert f'test: ["CMD", "test", "-f", "{file}"]\n' in load and 'tmpfs: ["/tmp"]\n' in load
    assert int(re.search(r"start_period: (\d+)s", load)[1]) > 60 and "--seconds" not in load  # 60 is the default of the script
    cpus = {(name, file): float(re.search(r'cpus: "([\d.]+)"', compose_service(name, file))[1])
            for name, file in (("core", "docker-compose.yml"), ("core", ci), ("load", ci))}
    assert cpus["core", ci] + cpus["load", ci] == cpus["core", "docker-compose.yml"]  # so check_caps.py finds the same sum
    # In the container the script is alone, without the repo.
    alone = tmp_path / "page_load.py"
    alone.write_text((OPS.parent / "research/page_load.py").read_text())
    subprocess.run([sys.executable, "-I", alone, "--help"], check=True, capture_output=True)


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
