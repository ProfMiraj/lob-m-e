"""T39: order_path_cost.py compares the same command on both ways, pair by pair, and a refused one ends the run.

The core and the service are a stand-in with a clock of its own: every time here is made up. Never quote it as a result.
"""
import json
import random
from types import SimpleNamespace

import pytest

import order_path_cost as cost

PARTS = SimpleNamespace(core="core", service="service", accounts=cost.PEOPLE, tokens={who: f"token of {who}" for who in cost.PEOPLE})
CORE_MS, SERVICE_MS = 2, 7


class Fake:
    """Stands for ask() and for the clock."""

    def __init__(self):
        self.now, self.calls, self.answers, self.order_id = 0.0, [], {}, 0

    def ask(self, port, method, path, body=None, token=None):
        self.calls.append(SimpleNamespace(at=self.now, port=port, method=method, path=path, body=body, token=token))
        self.now += (CORE_MS if port == "core" else SERVICE_MS) / 1000
        self.order_id += method == "POST"
        kind = "accepted" if method == "POST" else "cancelled"
        return self.answers.get(len(self.calls), (200, {"reports": [{"kind": kind, "order_id": self.order_id}]}))

    def monotonic(self):
        return self.now

    def perf_counter_ns(self):
        return round(self.now * 1e9)

    def sleep(self, seconds):
        self.now += seconds


@pytest.fixture
def fake(monkeypatch):
    fake = Fake()
    monkeypatch.setattr(cost, "ask", fake.ask)
    monkeypatch.setattr(cost, "time", fake)
    return fake


def test_a_pair_is_the_same_order_and_its_cancel_on_both_ways(fake):
    times = cost.measure(cost.Sender(PARTS), 6)
    assert times == {command: {"direct": [CORE_MS * 10**6] * 6, "service": [SERVICE_MS * 10**6] * 6} for command in ("new order", "cancel")}
    client_ids, first_ways = set(), []
    for n in range(6):
        pair, who = fake.calls[4 * n:4 * n + 4], list(cost.PEOPLE)[n % len(cost.PEOPLE)]
        first_ways.append(pair[0].port)
        assert [call.port for call in pair] == [pair[0].port] * 2 + [{"core": "service", "service": "core"}[pair[0].port]] * 2
        orders = {}
        for number, (new, cancel) in enumerate((pair[:2], pair[2:]), 2 * n + 1):
            direct = new.port == "core"
            assert (new.method, new.path) == ("POST", "/orders" if direct else "/api/orders")
            assert new.token == cancel.token == (None if direct else f"token of {who}")
            assert cancel.method == "DELETE" and cancel.path == (  # the order that was just sent
                f"/orders/{number}?symbol=DEMO&account={cost.PEOPLE[who]}" if direct else f"/api/orders/{number}?symbol=DEMO")
            assert new.body.get("account") == (cost.PEOPLE[who] if direct else None)
            client_ids.add(new.body["client_id"])
            orders[new.port] = {name: value for name, value in new.body.items() if name not in ("account", "client_id")}
        assert orders["core"] == orders["service"]
    assert first_ways == ["core", "service"] * 3 and len(client_ids) == 12


def test_the_commands_stay_under_both_limits(fake):
    send = cost.Sender(PARTS)
    cost.measure(send, 60)
    starts = {None: [call.at for call in fake.calls]}
    for who, token in PARTS.tokens.items():
        starts[who] = [call.at for call in fake.calls if call.token == token]
    for who, times in starts.items():  # 50 in one second for the core, 10 for each person in the service
        most = max(sum(first <= at < first + 1 for at in times) for first in times)
        assert most < (50 if who is None else 10), (who, most)


def test_the_difference_is_pair_by_pair():
    direct, service = [1, 2, 3, 4], [10, 2, 30, 5]
    result = cost.summary({"direct": direct, "service": service})
    assert result == {
        "direct": {"count": 4, "p50_ns": 2, "p90_ns": 4, "p99_ns": 4, "max_ns": 4},
        "service": {"count": 4, "p50_ns": 5, "p90_ns": 30, "p99_ns": 30, "max_ns": 30},
        "difference": {"count": 4, "p50_ns": 1, "p90_ns": 27, "p99_ns": 27, "max_ns": 27}}  # of 9, 0, 27, 1. And 1 is not 5 - 2
    with pytest.raises(ValueError):
        cost.summary({"direct": direct, "service": service[:3]})


def test_the_percentiles_are_the_nearest_rank():
    values = list(range(1, 201))
    random.Random(1).shuffle(values)
    result = cost.summary({"direct": values, "service": values})["direct"]
    assert result == {"count": 200, "p50_ns": 100, "p90_ns": 180, "p99_ns": 198, "max_ns": 200}


@pytest.mark.parametrize("answer", [
    (429, {"error": "rate_limited"}), (504, {"error": "result_unknown"}), (404, {"error": "unknown_order"}),
    (200, {"reports": [{"kind": "accepted", "order_id": 1}, {"kind": "fill", "order_id": 1}]}), (200, {"reports": []})])
@pytest.mark.parametrize("number", [1, 4, 23, 24])
def test_a_refused_command_ends_the_run(fake, number, answer):
    fake.answers[number] = answer
    with pytest.raises(AssertionError, match="not one"):
        cost.measure(cost.Sender(PARTS), 6)
    assert len(fake.calls) == number  # nothing goes out after it


def test_without_all_runs_there_is_no_file(monkeypatch, tmp_path, capsys):
    results = [{"other_open_orders": 0, "command": "cancel",
                **cost.summary({"direct": [1_000_000, 2_000_000], "service": [3_000_000, 5_000_000]})}]
    runs = iter([{"results": results}, {"results": results}, AssertionError("refused")])

    def one_run(*_):
        run = next(runs)
        if isinstance(run, Exception):
            raise run
        return run
    monkeypatch.setattr(cost, "one_run", one_run)
    monkeypatch.setattr(cost, "method", lambda *_: {"git_sha": "made up"})
    file = tmp_path / "result.json"
    cost.main("lob_core", file, runs=2, pairs=2)
    assert json.loads(file.read_text())["runs"] == [{"results": results}] * 2
    assert "| 0 | cancel | difference | 2 | 2.00 (2.00 to 2.00) |" in capsys.readouterr().out
    file.unlink()
    with pytest.raises(AssertionError):
        cost.main("lob_core", file, runs=1, pairs=2)
    assert not file.exists()
