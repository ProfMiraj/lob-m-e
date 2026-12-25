"""T39: page_load.py sends the load of the ticket, prints its numbers, and fails when a bound does not hold.

The server is a stand-in, so no number here says something about the real parts.
"""
import http.server
import json
import subprocess
import sys
import threading
import time

import pytest

import page_load

PEOPLE = [f"token-{n:02}-of-a-person-in-this-test" for n in range(22)]
SETTING = ", ".join(f"p{n}:{token}:{n}" for n, token in enumerate(PEOPLE[:-1])) + f",\n p21:{PEOPLE[-1]}"
OK = 200, {"orders": []}


@pytest.fixture
def site():
    """What it answers: site.answer(method, how many came before with this method). None closes the connection."""
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
            with server.lock:
                before = sum(method == self.command for method, *_ in server.seen)
                server.seen.append((self.command, self.path, self.headers["Authorization"], json.loads(body or "null")))
            answer = server.answer(self.command, before)
            if answer:
                self.send_response(answer[0])
                self.end_headers()
                self.wfile.write(json.dumps(answer[1]).encode())
        do_POST = do_GET

        def log_message(self, *_):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.lock, server.seen, server.answer = threading.Lock(), [], lambda method, before: OK
    server.url = f"http://127.0.0.1:{server.server_port}"
    threading.Thread(target=server.serve_forever, args=(0.01,), daemon=True).start()
    yield server
    server.shutdown()
    server.server_close()


def script(site, *more):
    return subprocess.Popen([sys.executable, page_load.__file__, site.url, "--seconds", "1", *more], text=True,
                            env={"LOB_OPS_TOKENS": SETTING}, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


def test_the_first_person_sends_orders_and_the_next_20_read(site, capsys):
    assert page_load.load(site.url, page_load.people(SETTING), 2)
    reads = [(path, token) for method, path, token, _ in site.seen if method == "GET"]
    assert sorted(reads) == [("/api/orders", f"Bearer {token}") for token in PEOPLE[1:21]]  # not the last one: nobody uses it
    orders = [(path, token, body) for method, path, token, body in site.seen if method == "POST"]
    assert len(orders) == 20 and {(path, token) for path, token, _ in orders} == {("/api/orders", f"Bearer {PEOPLE[0]}")}
    assert all("account" not in body and body["tif"] == "ioc" for *_, body in orders)  # it expires, so no order stays
    page_load.load(site.url, page_load.people(SETTING), 1)
    ids = [body["client_id"] for method, *_, body in site.seen if method == "POST"]
    assert len(set(ids)) == 30, "a second run on the same log has an id of the first one"
    text = capsys.readouterr().out
    assert text.startswith("load: ") and "reads: 20 x 200;" in text and "orders: 20 x 200;" in text and "bounds: held" in text
    assert "token-" not in text


def test_a_429_is_counted_and_is_no_failure(site, capsys):
    site.answer = lambda method, before: (429, {"error": "rate_limited"}) if (method, before) == ("POST", 3) else OK
    assert page_load.load(site.url, PEOPLE, 0.5)
    assert "orders: 4 x 200, 1 x 429 rate_limited;" in capsys.readouterr().out


@pytest.mark.parametrize("answer, reason", [
    (lambda method, before: (503, {"error": "busy"}) if (method, before) == ("GET", 3) else OK, "reads: 1 x 503 busy"),
    (lambda method, before: (503, {"error": "busy"}) if (method, before) == ("POST", 3) else OK, "orders: 1 x 503 busy"),
    (lambda method, before: None if (method, before) == ("GET", 3) else OK, "reads: 1 x no answer"),
    (lambda method, before: None if (method, before) == ("POST", 3) else OK, "orders: 1 x no answer"),
    (lambda method, before: time.sleep(0.4 * ((method, before) == ("GET", 3))) or OK, "a read took 0.4 seconds"),
    (lambda method, before: OK if method == "GET" else (429, {"error": "rate_limited"}), "no order got a 200"),
    (lambda method, before: OK if method == "GET" else (502, {}), "orders: 5 x 502"),
])
def test_a_bound_that_does_not_hold(site, capsys, monkeypatch, answer, reason):
    monkeypatch.setattr(page_load, "MAX_READ_SECONDS", 0.3)
    site.answer = answer
    assert not page_load.load(site.url, PEOPLE, 0.5)
    assert f"bounds: NOT HELD: {reason}\n" in capsys.readouterr().out


def test_a_late_request_counts_from_the_moment_when_it_was_due(site, monkeypatch):
    """Else a client that is too slow hides that the answers are late."""
    monkeypatch.setattr(page_load, "MAX_READ_SECONDS", 0.3)
    monkeypatch.setattr(page_load, "MAX_OPEN", 1)
    site.answer = lambda method, before: time.sleep(0.1) or OK
    assert not page_load.load(site.url, PEOPLE, 1)


def test_the_script_stays_when_the_bounds_hold_and_ends_with_1_when_not(site, tmp_path):
    held = tmp_path / "held"
    process = script(site, "--stay", str(held))
    try:
        end = time.monotonic() + 20
        while not held.exists():
            assert process.poll() is None and time.monotonic() < end
            time.sleep(0.02)
        time.sleep(0.2)
        assert process.poll() is None
    finally:
        process.terminate()
    assert process.communicate()[0].startswith("load: ")
    held.unlink()
    site.answer = lambda method, before: (503, {"error": "busy"})
    process = script(site, "--stay", str(held))
    text = process.communicate(timeout=20)[0]
    assert process.returncode == 1 and text.startswith("load: ") and "NOT HELD" in text and not held.exists()


def test_one_person_is_not_enough():
    with pytest.raises(SystemExit, match="LOB_OPS_TOKENS"):
        page_load.people(f"alice:{PEOPLE[0]}:2")
