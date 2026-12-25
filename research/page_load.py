"""20 people with an open trade page and one person who sends 10 orders a second, all through the ops service (T39).

    LOB_OPS_TOKENS=<the setting of the ops service> python3 research/page_load.py https://localhost [--seconds 60] [--stay FILE]

The address is the one of Caddy, of the page server or of the ops service itself. The first person of the setting sends the
orders. The next 20 read their open orders every 2 seconds, as /trade does. With fewer people, some have more than one page.
Each order is `ioc` at the lowest price, so it expires at once and no order stays.

Exit code 1 if a bound of #86 does not hold: no 503 `busy`, no connection without an answer, and each read takes less than 3
seconds. Any other error counts too, but not a 429: the limit is 10 commands in any second, so one that is early gets it.
In deploy/docker-compose.ci.yml this file runs alone in the image of the ops service, so it imports nothing of the repo.
"""
import argparse
import http.client
import json
import os
import re
import signal
import ssl
import sys
import time
import urllib.parse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

PAGES = 20
READ_EVERY = 2.0
ORDERS_A_SECOND = 10
MAX_READ_SECONDS = 3.0  # then the page says that its orders are not current
MAX_OPEN = 64  # requests at the same time: more than the 32 places of the service


def people(setting):
    """The tokens of name:token or name:token:account, in their order."""
    tokens = re.findall(r"[^:,\s]+:([^:,\s]+)", setting)
    if len(tokens) < 2:
        sys.exit("LOB_OPS_TOKENS must have two people or more")
    return tokens


def percentile(values, percent):
    """Nearest rank, as in lob_bench."""
    return sorted(values)[-(-len(values) * percent // 100) - 1]


def load(address, tokens, seconds):
    """Sends all requests and prints the numbers. True if the bounds hold."""
    url = urllib.parse.urlsplit(address)
    context = ssl.create_default_context() if url.scheme == "https" else None
    if context and url.hostname == "localhost":  # Caddy signs this certificate with an authority of its own
        context.check_hostname, context.verify_mode = False, ssl.CERT_NONE
    writer, *readers = tokens
    first_id = time.time_ns() // 10**6  # so a second run on the same log has new ones

    def request(due, method, token, body=None):
        """The seconds since the request was due, and what came back. Each one has a connection of its own."""
        connection = (http.client.HTTPSConnection(url.hostname, url.port, timeout=10, context=context) if context else
                      http.client.HTTPConnection(url.hostname, url.port, timeout=10))
        try:
            connection.request(method, "/api/orders", body, {"Authorization": f"Bearer {token}"})
            answer = connection.getresponse()
            code = re.search(rb'"error": ?"(\w+)"', answer.read())
            what = f"{answer.status} {code[1].decode()}" if code else str(answer.status)
        except (OSError, http.client.HTTPException):
            what = "no answer"
        finally:
            connection.close()
        return time.monotonic() - due, what

    def order(n):
        return json.dumps({"symbol": "DEMO", "client_id": first_id + n, "side": "buy", "type": "limit", "tif": "ioc",
                           "price": "0.01", "quantity": 1})

    plan = [(n * READ_EVERY / PAGES, "GET", readers[n % PAGES % len(readers)])
            for n in range(int(seconds * PAGES / READ_EVERY))]
    plan += [(n / ORDERS_A_SECOND, "POST", writer, order(n)) for n in range(int(seconds * ORDERS_A_SECOND))]
    sent = {"GET": [], "POST": []}
    start = time.monotonic()
    with ThreadPoolExecutor(MAX_OPEN) as pool:
        for at, method, *rest in sorted(plan, key=lambda step: step[0]):
            time.sleep(max(0, start + at - time.monotonic()))
            sent[method].append(pool.submit(request, start + at, method, *rest))

    lines, problems = [], []
    for name, method, good in ("reads", "GET", {"200"}), ("orders", "POST", {"200", "429 rate_limited"}):
        times, answers = zip(*(future.result() for future in sent[method]))
        counts = Counter(answers)
        p50, p90, p99 = (percentile(times, percent) * 1000 for percent in (50, 90, 99))
        lines.append(f"  {name}: {', '.join(f'{n} x {what}' for what, n in counts.most_common())}; "
                     f"p50 {p50:.1f} ms, p90 {p90:.1f} ms, p99 {p99:.1f} ms, max {max(times) * 1000:.1f} ms")
        problems += [f"{name}: {n} x {what}" for what, n in counts.items() if what not in good]
        if name == "reads" and max(times) >= MAX_READ_SECONDS:
            problems.append(f"a read took {max(times):.1f} seconds")
        if name == "orders" and not problems and "200" not in counts:
            problems.append("no order got a 200")
    print(f"load: {seconds} seconds to {address}: {PAGES} pages of {min(PAGES, len(readers))} people, each with a read every "
          f"{READ_EVERY:.0f} seconds, and 1 person with {ORDERS_A_SECOND} orders a second", *lines,
          f"  bounds: {'NOT HELD: ' + '; '.join(problems) if problems else 'held'}", sep="\n", flush=True)
    return not problems


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("address")
    parser.add_argument("--seconds", type=int, default=60)
    parser.add_argument("--stay", type=Path, metavar="FILE", help="when the bounds hold: write this file, and run on")
    options = parser.parse_args()
    if not load(options.address, people(os.environ.get("LOB_OPS_TOKENS", "")), options.seconds):
        sys.exit(1)
    if options.stay:
        options.stay.touch()
        signal.pause()
