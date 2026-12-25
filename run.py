#!/usr/bin/env python3
"""Builds and runs the core, the approval service and the pages on this machine, without Docker, until Ctrl-C.

    python3 run.py

The data and the settings: README.md, "Build and test".
"""
import http.client
import os
import re
import secrets
import shutil
import signal
import socket
import subprocess
import sys
import time
from contextlib import suppress
from pathlib import Path

ROOT = Path(__file__).resolve().parent
FRONTEND = ROOT / "frontend"
TOOLS = {"cmake": "brew install cmake, or apt install cmake", "node": "https://nodejs.org", "npm": "it comes with node"}
LISTEN = {"core": ("LOB_LISTEN", "127.0.0.1:8080"),
          "approval service": ("LOB_OPS_LISTEN", "127.0.0.1:8000"),
          "page server": ("LOB_PAGES_LISTEN", "127.0.0.1:5173")}
ACCOUNTS = {"alice": 2, "bob": 1}  # the core does not let an account trade with itself
STOP_SECONDS = 60  # longer than the approval service waits for the answer to an open cancel

signals = []  # the ones that arrived
parts = {}  # name: process, in the order of the start


def say(text):
    with suppress(OSError):  # the terminal can be gone, and the parts must stop all the same
        print(text, flush=True)


def launch(command, env, cwd=ROOT):
    """In a session of its own: Ctrl-C then reaches only this program, which stops the parts in their order."""
    return subprocess.Popen(command, env=env, cwd=cwd, stdin=subprocess.DEVNULL, start_new_session=True)


def stop(process):
    """The whole group, because a build step has children. SIGKILL is for what is still there."""
    for number, seconds in ((signal.SIGTERM, STOP_SECONDS), (signal.SIGKILL, None)):
        with suppress(OSError):  # no process is left
            os.killpg(process.pid, number)
        with suppress(subprocess.TimeoutExpired):
            process.wait(seconds)


def wait(done):
    """Returns when done() is true. A signal, or a part that ends by itself, ends this program."""
    while True:
        finished = done()  # before the look at the parts: an answer counts only while they are alive
        if signals:
            sys.exit(0)
        for name, process in parts.items():
            if process.poll() is not None:
                sys.exit(f"The {name} ended by itself with code {process.returncode}.")
        if finished:
            return
        time.sleep(0.1)


def build(command, env, cwd=ROOT):
    step = launch(command, env, cwd)
    try:
        wait(lambda: step.poll() is not None)
    finally:
        stop(step)
    if step.returncode:
        sys.exit(f"{' '.join(command)} ended with code {step.returncode}.")


def answers(address, path):
    connection = http.client.HTTPConnection(*address, timeout=2)
    try:
        connection.request("GET", path)
        return connection.getresponse().status == 200
    except (OSError, http.client.HTTPException):
        return False
    finally:
        connection.close()


def in_use(address):
    try:
        socket.create_connection(address, timeout=1).close()
    except OSError:
        return False
    return True


def main(lob_core=None):
    """With lob_core, the path of a built one: no build and no pages. This is for test_stack.py in ctest."""
    for number in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        signal.signal(number, lambda number, frame: signals.append(number))
    names = [name for name in LISTEN if name != "page server" or not lob_core]
    env = {name: value for name, value in os.environ.items() if name not in ("LDFLAGS", "CPPFLAGS")}

    problems = [] if sys.version_info >= (3, 11) else ["Python 3.11 or later is needed: brew install python, or https://python.org"]
    if not lob_core:
        problems += [f"{tool} is missing: {how}" for tool, how in TOOLS.items() if not shutil.which(tool)]
    address = {}
    for name in names:
        variable, default = LISTEN[name]
        env[variable] = env.get(variable) or default
        match = re.fullmatch(r"(.+):([1-9][0-9]{0,4})", env[variable])
        if not match or int(match[2]) > 65535:
            problems.append(f"{variable} must be host:port, with a port from 1 to 65535")
            continue
        address[name] = match[1], int(match[2])
        if in_use(address[name]):
            problems.append(f"The {name} needs {env[variable]}, and another program listens there ({variable})")
    if problems:
        sys.exit("\n".join(problems))

    env["LOB_CORE_URL"] = "http://" + env["LOB_LISTEN"]
    env["PYTHONPATH"] = str(ROOT / "ops")
    for variable, file in (("LOB_OPS_DB", "queue.sqlite3"), ("LOB_OPS_AUDIT_LOG", "audit.log")):
        if not env.get(variable):
            (ROOT / "ops-data").mkdir(mode=0o700, exist_ok=True)
            env[variable] = str(ROOT / "ops-data" / file)
    tokens = {name: secrets.token_hex(32) for name in ACCOUNTS}

    if not lob_core:
        build(["cmake", "-S", "core", "-B", "core/build"], env)  # a Release build, if nobody chose another type
        build(["cmake", "--build", "core/build", "--target", "lob_core", "--parallel", "4"], env)
        installed = FRONTEND / "node_modules/.package-lock.json"  # npm writes it last
        if not installed.exists() or installed.stat().st_mtime < (FRONTEND / "package-lock.json").stat().st_mtime:
            build(["npm", "ci"], env, FRONTEND)
        build(["npm", "run", "build"], env, FRONTEND)

    def start(name, path, command, cwd=ROOT, **more):
        say(f"Starting the {name}")
        parts[name] = launch(command, {**env, **more}, cwd)
        wait(lambda: answers(address[name], path))
        say(f"The {name} runs on {env[LISTEN[name][0]]}, process {parts[name].pid}")

    try:
        start("core", "/health", [lob_core or "core/build/lob_core"])
        start("approval service", "/ops-api/health", [sys.executable, "-m", "lob_ops.service"],
              LOB_OPS_TOKENS=",".join(f"{name}:{token}:{ACCOUNTS[name]}" for name, token in tokens.items()))
        if not lob_core:
            host, port = address["page server"]
            start("page server", "/", ["node", "node_modules/vite/bin/vite.js", "preview", "--host", host,
                                 "--port", str(port), "--strictPort"], FRONTEND)
            shown = "127.0.0.1" if host == "0.0.0.0" else host  # the core refuses /ws/ and a replay from the page of 0.0.0.0
            say(f"\nOpen http://{shown}:{port}/ and stop with Ctrl-C.")
        say("The tokens for /trade and /ops are new at each start:")
        for name, token in tokens.items():
            say(f"  {name} (account {ACCOUNTS[name]}) {token}")
        wait(lambda: False)
    finally:
        for name, process in reversed(parts.items()):
            say(f"Stopping the {name}")
            stop(process)


if __name__ == "__main__":
    main()
