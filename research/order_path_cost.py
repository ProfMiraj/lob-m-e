"""The cost of the way through the ops service: the same order and the same cancel, by turns direct to the core and through it (T39).

    python3 research/order_path_cost.py core/build/lob_core docs/benchmarks/<date>-order-path.json [--runs 5] [--pairs 1000]

Each run starts a new core and a new service on free ports, with an empty log. It measures two times: while a person has no
other open order, and while each person has 900. The owner check reads all open orders of the person before each cancel, so the
cost of a cancel grows with them. Never give one of the two numbers alone.

A time starts before the connection and ends when the whole answer is there. On both ways, each request has a new connection,
because the service closes its connection after each answer. The limits stay on, so the commands go out one after the other, at
most 40 a second, for three people. A command that is refused ends the script, and then it writes no file.
"""
import argparse
import itertools
import json
import os
import platform
import re
import statistics
import subprocess
import sys
import tempfile
import time
from datetime import datetime, timezone
from pathlib import Path

from page_load import percentile

ROOT = Path(__file__).resolve().parents[1]
sys.path.append(str(ROOT))
from test_attacks import Parts, ask

WAYS = "direct", "service"
PEOPLE = {"ann": 1, "ben": 2, "cat": 3}
OTHERS = 0, 900
WARM_UP = 30  # pairs before each measurement that do not count
PAUSE = 1 / 40  # seconds between two commands: the core takes 50 in one second, and the service 10 of each person
NUMBERS = "p50_ns", "p90_ns", "p99_ns", "max_ns"


class Sender:
    def __init__(self, parts):
        self.parts, self.client_ids, self.next = parts, itertools.count(1), 0

    def __call__(self, way, who, command, order_id=None):
        """The nanoseconds until the answer is there, and the id of the order."""
        account, direct = self.parts.accounts[who], way == "direct"
        if command == "new order":  # a buy at a low price, so it rests
            call = "POST", "/orders", {"symbol": "DEMO", "client_id": next(self.client_ids), "side": "buy", "type": "limit",
                                       "tif": "gtc", "price": "1.00", "quantity": 1} | ({"account": account} if direct else {})
        else:
            call = "DELETE", f"/orders/{order_id}?symbol=DEMO" + (f"&account={account}" if direct else ""), None
        method, path, body = call
        call = (self.parts.core, method, path, body) if direct else (
            self.parts.service, method, "/api" + path, body, self.parts.tokens[who])
        time.sleep(max(0, self.next - time.monotonic()))
        self.next = time.monotonic() + PAUSE
        start = time.perf_counter_ns()
        status, answer = ask(*call)
        took = time.perf_counter_ns() - start
        kinds = [report["kind"] for report in answer.get("reports", [])]
        wanted = "accepted" if command == "new order" else "cancelled"
        assert (status, kinds) == (200, [wanted]), f"{command}, {way}: not one report {wanted}, but {status} {answer}"
        return took, answer["reports"][0]["order_id"]


def measure(send, pairs):
    """The times of each command and way. In a pair, one way sends an order and cancels it, then the other way does the same.

    So at each cancel, this order and the others of the person rest, and no more. The way that goes first changes each time.
    """
    times = {command: {way: [] for way in WAYS} for command in ("new order", "cancel")}
    for n, who in zip(range(pairs), itertools.cycle(PEOPLE)):
        for way in WAYS[::-1] if n % 2 else WAYS:
            took, order_id = send(way, who, "new order")
            times["new order"][way].append(took)
            times["cancel"][way].append(send(way, who, "cancel", order_id)[0])
    return times


def summary(times):
    """Of one command: the numbers of each way, and of the difference pair by pair."""
    times = {**times, "difference": [service - direct for direct, service in zip(times["direct"], times["service"], strict=True)]}
    return {way: {"count": len(values), **{f"p{p}_ns": percentile(values, p) for p in (50, 90, 99)}, "max_ns": max(values)}
            for way, values in times.items()}


def one_run(lob_core, pairs):
    run = {"started_at": datetime.now(timezone.utc).isoformat(timespec="seconds"), "load_average": os.getloadavg(), "results": []}
    with tempfile.TemporaryDirectory() as data, Parts(lob_core, data, PEOPLE) as parts:
        parts.start("core")
        parts.start("service")
        send, resting = Sender(parts), 0
        for others in OTHERS:
            for _, who in itertools.product(range(others - resting), PEOPLE):
                send("direct", who, "new order")
            resting = others
            measure(send, WARM_UP)
            times = measure(send, pairs)
            for who, account in PEOPLE.items():
                assert len(ask(parts.core, "GET", f"/orders?account={account}")[1]["orders"]) == others, who
            run["results"] += [{"other_open_orders": others, "command": command, **summary(times[command])} for command in times]
    return run


def method(lob_core, runs, pairs):
    def output(*command):
        return subprocess.run(command, cwd=ROOT, capture_output=True, text=True, check=True).stdout.strip()

    cache = (Path(lob_core).resolve().parent / "CMakeCache.txt").read_text()
    compiler, build_type = (re.search(rf"^{name}:\w+=(.*)$", cache, re.M)[1] for name in ("CMAKE_CXX_COMPILER", "CMAKE_BUILD_TYPE"))
    return {"runs": runs, "pairs": pairs, "warm_up_pairs": WARM_UP, "people": len(PEOPLE), "most_commands_per_s": round(1 / PAUSE),
            "connection": "a new one for each request, on both ways",
            "cpu": output("sysctl", "-n", "machdep.cpu.brand_string") if sys.platform == "darwin" else platform.machine(),
            "cores": os.cpu_count(), "os": platform.platform(), "python": platform.python_version(),
            "compiler": output(compiler, "--version").splitlines()[0], "build_type": build_type,
            "git_sha": output("git", "rev-parse", "HEAD"), "changed_files": bool(output("git", "status", "--porcelain"))}


def table(runs):
    """In milliseconds. Of more than one run: the median of the runs, then the lowest and the highest one."""
    lines = ["| Other open orders | Command | Way | Count | p50 (ms) | p90 (ms) | p99 (ms) | max (ms) |", "|---|---|---|---|---|---|---|---|"]
    for same in zip(*(run["results"] for run in runs)):
        for way in (*WAYS, "difference"):
            cells = []
            for name in NUMBERS:
                values = sorted(result[way][name] / 1e6 for result in same)
                spread = f" ({values[0]:.2f} to {values[-1]:.2f})" if len(values) > 1 else ""
                cells.append(f"{statistics.median(values):.2f}{spread}")
            lines.append(f"| {same[0]['other_open_orders']} | {same[0]['command']} | {way} | {same[0][way]['count']} | {' | '.join(cells)} |")
    return "\n".join(lines)


def main(lob_core, file, runs, pairs):
    result = {"schema": "order-path/1", "method": method(lob_core, runs, pairs), "runs": []}
    for number in range(1, runs + 1):
        result["runs"].append(one_run(lob_core, pairs))
        print(f"Run {number}\n\n{table(result['runs'][-1:])}\n", flush=True)
    print(f"All {runs} runs\n\n{table(result['runs'])}")
    Path(file).write_text(json.dumps(result, indent=1) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("lob_core")
    parser.add_argument("file", help="the result, as JSON")
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--pairs", type=int, default=1000)
    main(**vars(parser.parse_args()))
