"""The limit on order commands for each person: 10 in any second. No test waits: the clock moves when a test says so."""
import os
import threading

import pytest
from test_orders import AMEND, COMMANDS, NEW, READS, together, with_an_order_each
from test_service import Client, audit, core  # audit and core are fixtures

from lob_ops import service

LIMITED = (429, {"error": "rate_limited",
                 "message": "more than 10 order commands in one second; nothing was sent; send it again a second later"})


class Clock:
    now = 1000.0

    def monotonic(self):
        return self.now


@pytest.fixture
def clock(monkeypatch):
    clock = Clock()
    monkeypatch.setattr(service, "time", clock)  # only for service.py: the connections keep the real clock
    return clock


@pytest.fixture
def api(core, audit, clock):
    server = with_an_order_each(core)
    yield Client(server)
    server.shutdown()
    server.server_close()


def passes(api, who="alice", command=COMMANDS[0]):
    """Sends one command. False: the limit refused it."""
    answer = api(*command, who=who)[:2]
    assert answer == LIMITED or answer[1].get("error") != "rate_limited"
    return answer != LIMITED


def use_up(api, who="alice"):
    assert [passes(api, who) for _ in range(11)] == [True] * 10 + [False]


@pytest.mark.parametrize("command", COMMANDS, ids=lambda command: command[0])
def test_the_11th_command_in_less_than_a_second_is_refused_and_the_core_gets_nothing(api, core, clock, command):
    assert all(passes(api, command=COMMANDS[n % 3]) for n in range(10))  # all three kinds count together
    clock.now += 0.999
    core.requests.clear()
    assert api(*command)[:2] == LIMITED and core.requests == []  # also not the read of the owner check
    clock.now += 0.001
    assert passes(api, command=command) and core.requests != []


def test_never_more_than_10_in_less_than_a_second(api, clock):
    """A window with a fixed start would let 2 pass at 1.0."""
    start, passed = clock.now, []
    for at, sent, pass_now in ((0, 1, 1), (0.75, 10, 9), (1, 2, 1), (1.5, 1, 0), (1.75, 10, 9), (2, 2, 1), (3, 11, 10)):
        clock.now = start + at
        assert [passes(api) for _ in range(sent)] == [True] * pass_now + [False] * (sent - pass_now), at
        passed += [at] * pass_now
    assert all(later - first >= 1 for first, later in zip(passed, passed[10:]))


def test_two_people_do_not_count_for_each_other(api):
    use_up(api, "alice")
    use_up(api, "bob")
    assert not passes(api, "alice")


def test_what_the_limit_does_not_count(api, core, clock):
    path = "/api/orders"
    not_counted = [
        *[(200, *read) for read in READS], (200, "GET", "/ops-api/me", None), (200, "GET", "/ops-api/proposals", None),
        (201, "POST", "/ops-api/proposals", {"title": "t", "summary": "s"}), (409, "POST", "/ops-api/proposals/P1/execute", None),
        (400, "POST", path, {**NEW, "account": 2}), (400, "POST", path, b"{"), (400, "POST", path, {"side": []}),
        (400, "POST", f"{path}?x=1", NEW), (400, "PATCH", f"{path}/2", {**AMEND, "account": 2}), (400, "PATCH", f"{path}/x", AMEND),
        (400, "DELETE", f"{path}/x?symbol=DEMO", None), (400, "DELETE", f"{path}/2", None),
        (400, "DELETE", f"{path}/2?symbol=DEMO&account=2", None), (400, "DELETE", f"{path}/2?symbol=DEMO", b"{}"),
        (413, "POST", path, b" " * 4097), (413, "PATCH", f"{path}/2", b" " * 4097), (405, "PUT", path, NEW),
        (404, "POST", f"{path}/2/x", NEW)]
    for status, *request in not_counted:
        assert api(*request)[0] == status, request
    for command in COMMANDS:
        assert api(*command, who=None)[0] == api(*command, who=None, headers={"Authorization": "Bearer " + "x" * 40})[0] == 401
    for _ in range(11):
        assert api(*COMMANDS[0], who="carol")[1]["error"] == "no_account"
    assert core.commands == []
    use_up(api)
    clock.now += 0.5
    assert not any(passes(api) for _ in range(10))  # and a command that the limit refuses
    for status, *request in not_counted:
        assert api(*request)[0] == status, request  # nor does the limit refuse these
    clock.now += 0.5
    use_up(api)


@pytest.mark.parametrize("command, prepare, status", [
    (("DELETE", "/api/orders/3?symbol=DEMO", None), lambda core: None, 404),  # an order of bob
    (("PATCH", "/api/orders/99", AMEND), lambda core: setattr(core, "most", 0), 409),
    (COMMANDS[0], lambda core: setattr(core, "fault", (422, b'{"error": "risk_limit"}')), 422),
    (COMMANDS[0], lambda core: setattr(core, "fault", (429, b'{"error": "rate_limited", "message": "of the core"}')), 429),
    (COMMANDS[0], lambda core: setattr(core, "fault", "drop"), 504),
    (COMMANDS[0], lambda core: core.close(), 503),
], ids=["unknown_order", "owner_unknown", "risk_limit", "rate_limited of the core", "result_unknown", "core_unavailable"])
def test_each_command_that_passes_counts_whatever_its_answer_is(api, core, command, prepare, status):
    prepare(core)
    assert [api(*command)[0] for _ in range(10)] == [status] * 10
    assert api(*command)[:2] == LIMITED


def test_a_command_counts_before_the_core_answers(api, core):
    """Else a slow core opens the limit."""
    real, meanwhile = core.answer, []

    def slow(*request):
        core.answer = real
        meanwhile.extend(passes(api) for _ in range(10))
        return real(*request)
    core.answer = slow
    assert passes(api) and meanwhile == [True] * 9 + [False]


def test_an_approved_cancel_does_not_count_for_anybody(api, core):
    def cancel_with_approval(order_id, account):
        p = api.propose("alice", action={"name": "cancel_order", "args": {"order_id": order_id, "account": account}})
        assert api("POST", f"/ops-api/proposals/{p['id']}/decision", {"approve": True, "digest": p["digest"]}, "bob")[0] == 200
        assert api("POST", f"/ops-api/proposals/{p['id']}/execute")[1]["result"]["status"] == "accepted"
    cancel_with_approval(1, 3)
    use_up(api, "alice")
    use_up(api, "bob")
    cancel_with_approval(2, 2)  # and the limit does not refuse it
    assert len(core.cancels) == 2


def test_of_40_commands_at_the_same_moment_exactly_10_pass(api, core):
    """The service has 32 places, so some of them can get a 503 busy."""
    answers = together([lambda: api("DELETE", "/api/orders/2?symbol=DEMO")[:2]] * 40)
    refused = [answer for answer in answers if answer == LIMITED or (answer[0], answer[1].get("error")) == (503, "busy")]
    checks = [request for request in core.requests if request[0] == "GET"]
    assert len(answers) - len(refused) == len(checks) == 10


def test_two_threads_cannot_take_the_same_place(api, clock):
    """Each request has a thread. Here, all of them are at the limit together, and each comparison lets the others run."""
    class GivesWay(float):
        def __sub__(self, other):
            for _ in range(20):
                os.sched_yield()
            return float(self) - other
    use_up(api)
    clock.now = GivesWay(clock.now + 1)
    gate = threading.Barrier(40)
    assert sum(together([lambda: gate.wait(5) >= 0 and api.server.take_command("alice")] * 40)) == 10
