#!/usr/bin/env python3
"""A part of the order path is killed or stands still while people send orders through the real Python service to a real core.

    python3 test_failures.py <lob_core> [seed]

After each failure, the event log has each order as often as its answer says, and never two times. The seed gives the same
moments and the same orders again, but not the same speed of the machine. Exit code 77: skipped, because Python is too old.
"""
import http.client
import itertools
import random
import signal
import sys
import tempfile
import threading
import time
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager

from test_attacks import Parts, ask, wait_for
from test_stack import Feed

CROWD = {"ann": 1, "ben": 2, "cat": 3, "dan": 4, "eve": 5, "fay": 6, "gus": 7, "hal": 8}
STILL = {"ivy": 11, "jon": 12, "kim": 13}  # no other test uses their accounts, so their positions are known
PAUSES = 0.2, 0.3  # seconds between two orders of one person: at most 5 a second, and at most 40 of the whole crowd
STUCK = 0.6  # longer than a pause: when the core stands still for this time, each person waits for an answer
KILLS = 20
SLACK = 1.0  # for the machine, on top of the time limits of docs/ops-api.md
READ, NEW, CANCEL = 2.0, 6.0, 8.0


class Market(Parts):
    """People who send orders, and a ledger: for each order, how many times the event log may have it."""

    def __init__(self, lob_core, folder, seed):
        super().__init__(lob_core, folder, CROWD | STILL)
        self.random = random.Random(seed)
        self.choices = {who: random.Random(f"{seed} {who}") for who in self.accounts}
        self.client_ids = itertools.count(1)
        self.ledger = {who: {} for who in self.accounts}
        self.sent = []  # who, order, status: of the crowd, since the last start of orders_flow
        self.threads = []  # the ones of orders_flow
        self.leaves = threading.Event()  # an order goes out now

    def order(self, who, side=None, price=None, quantity=None):
        """Around one price, so many of them trade at once."""
        choice = self.choices[who]
        return {"symbol": "DEMO", "client_id": next(self.client_ids), "side": side or choice.choice(("buy", "sell")),
                "type": "limit", "tif": "gtc", "price": price or f"{choice.randint(99, 101)}.00",
                "quantity": quantity or choice.randint(1, 5)}

    def send(self, who, order, again=False):
        """The status, or None without an answer. again: this person sent the same order before."""
        ledger, client_id = self.ledger[who], order["client_id"]
        ledger[client_id] = {0, 1} if again else {0}
        try:
            status, answer = ask(self.service, "POST", "/api/orders", order, self.tokens[who])
        except (OSError, http.client.HTTPException):
            status, answer = None, {}
        taken_before = again and answer.get("error") == "duplicate_client_order_id"
        assert taken_before or status in (200, 503, 504, None), (status, answer)
        if status == 200 or taken_before:
            ledger[client_id] = {1}
        elif status != 503:
            ledger[client_id] = {0, 1}
        return status

    def in_the_log(self, who):
        """client_id: how many times the event log of the core has this order."""
        status, answer = ask(self.core, "GET", f"/events?account={self.accounts[who]}&type=OrderAccepted&limit=1000")
        assert status == 200 and not answer["more"] and answer["oldest_record"] <= 1, "this is not the whole log"
        return Counter(event["client_id"] for event in answer["events"])

    def check(self):
        for who, ledger in self.ledger.items():
            log = self.in_the_log(who)
            wrong = {client_id: (log[client_id], times) for client_id, times in ledger.items() if log[client_id] not in times}
            assert not wrong, f"{who}: client_id: (times in the event log, what the answer allows): {wrong}"
            assert log.keys() <= ledger.keys(), f"{who}: the event log has an order that nobody sent"

    @contextmanager
    def orders_flow(self, people):
        """The people send orders, each one in a thread, until the end of the `with`."""
        self.sent, stop = [], threading.Event()

        def trade(who):
            while not stop.is_set():
                order = self.order(who)
                self.leaves.set()
                self.sent.append((who, order, self.send(who, order)))
                time.sleep(self.choices[who].uniform(*PAUSES))

        with ThreadPoolExecutor(len(people)) as pool:
            self.threads = [pool.submit(trade, who) for who in people]
            try:
                self.wait_for_orders(people)
                yield
            finally:
                stop.set()
        self.look_at_threads()

    def look_at_threads(self):
        for thread in self.threads:
            if thread.done():
                thread.result()  # raises what went wrong there

    def wait_for_orders(self, people):
        """Until each one got a new 200."""
        start = len(self.sent)

        def all_have_one():
            self.look_at_threads()
            return {who for who, _, status in self.sent[start:] if status == 200} >= set(people)
        wait_for(all_have_one, "a good answer for each person")


def core_stands_still(market):
    """5 seconds, and then it goes on. ivy waits until it goes on, and kim sends her order again at once."""
    def position(who):
        return ask(market.service, "GET", "/api/position", token=market.tokens[who])

    def cancel(order_id):
        return ask(market.service, "DELETE", f"/api/orders/{order_id}?symbol=DEMO", token=market.tokens["jon"])

    def timed(limit, action, *args):
        start = time.monotonic()
        result = action(*args)
        seconds = time.monotonic() - start
        assert seconds < limit + SLACK, f"{seconds:.1f} seconds for an answer, and the limit is {limit}"
        return result

    def kim_sends(order):
        status = timed(NEW, market.send, "kim", order)
        assert status == 504, f"{status} for an order to a core that stands still"
        while status == 504:
            status = timed(NEW, market.send, "kim", order, True)

    assert market.send("jon", market.order("jon", "sell", "200.00", 10)) == 200
    offer = ask(market.core, "GET", f"/orders?account={STILL['jon']}")[1]["orders"][0]
    ivys, kims = (market.order(who, "buy", "200.00", 3) for who in ("ivy", "kim"))  # each one trades at once
    with ThreadPoolExecutor(4) as pool:
        try:
            market.signal("core", signal.SIGSTOP)
            threads = [pool.submit(timed, *call) for call in (
                (NEW, market.send, "ivy", ivys), (READ, position, "ivy"), (CANCEL, cancel, offer["order_id"]))]
            threads.append(pool.submit(kim_sends, kims))
            time.sleep(5)
        finally:  # also after Ctrl-C: kim sends her order until the core gives an answer
            market.signal("core", signal.SIGCONT)
        order, read, cancelled, _ = (thread.result() for thread in threads)
    assert order == 504, f"{order} for an order to a core that stands still"
    assert (read[0], read[1]["error"]) == (cancelled[0], cancelled[1]["error"]) == (503, "core_unavailable"), (read, cancelled)

    wait_for(lambda: market.in_the_log("ivy")[ivys["client_id"]], "the order that got a 504")
    assert position("ivy") == (200, {"account": STILL["ivy"], "position": 3})
    assert ask(market.service, "GET", "/api/orders", token=market.tokens["ivy"])[1]["orders"] == []  # it traded at once
    assert market.send("ivy", ivys, again=True) == 400, "the core took an order two times"
    assert [position(who)[1]["position"] for who in STILL] == [3, -6, 3]
    assert ask(market.core, "GET", f"/orders?account={STILL['jon']}")[1]["orders"] == [offer | {"remaining": 4}]
    assert cancel(offer["order_id"])[0] == 200, "the cancel with a 503 did something"
    market.check()
    print("ok: the core stands still for 5 seconds: each answer comes in its time limit, and each order trades one time")


def service_is_killed_before_the_answer(market):
    """An order that trades at once gets to the core, and its sender gets no answer. The same order again changes nothing."""
    def position(who):
        return ask(market.core, "GET", f"/position?account={STILL[who]}")[1]["position"]

    assert market.send("jon", market.order("jon", "sell", "200.00", 3)) == 200
    order, before = market.order("ivy", "buy", "200.00", 3), {who: position(who) for who in STILL}
    with ThreadPoolExecutor(1) as pool:
        try:
            market.signal("core", signal.SIGSTOP)
            thread = pool.submit(market.send, "ivy", order)
            time.sleep(STUCK)
            market.kill("service")
        finally:
            market.signal("core", signal.SIGCONT)
        assert thread.result() is None, "an answer from a service that is dead"
    wait_for(lambda: market.in_the_log("ivy")[order["client_id"]], "the order that got no answer")
    after = before | {"ivy": before["ivy"] + 3, "jon": before["jon"] - 3}
    assert {who: position(who) for who in STILL} == after
    market.start("service")
    assert market.send("ivy", order, again=True) == 400, "the core took an order two times"
    assert {who: position(who) for who in STILL} == after
    market.check()
    print("ok: the service is killed before its answer: the order traded, and the same order again changes no position")


def service_is_killed(market):
    """While two people send orders. In the last rounds the core stands still at the kill, so an order is on its way."""
    people, met = ("ann", "ben"), 0
    feed = Feed(("127.0.0.1", market.core), "http://127.0.0.1:5173")
    for number in range(1, 11):
        with market.orders_flow(people):
            time.sleep(market.random.uniform(0, 0.8))
            if number > 3:
                market.signal("core", signal.SIGSTOP)
                time.sleep(STUCK)
            market.kill("service")
            market.signal("core", signal.SIGCONT)
            # Another client, at the core itself: a price that nobody else uses.
            price = f"{number}.00"
            status, _ = ask(market.core, "POST", "/orders", {
                "symbol": "DEMO", "account": 99, "client_id": number, "side": "buy", "type": "limit", "tif": "gtc",
                "price": price, "quantity": 7})
            assert status == 200
            feed.shows(price, 7)
            assert {"price": price, "quantity": 7} in ask(market.core, "GET", "/book/DEMO?depth=1000")[1]["bids"]
            market.start("service")
            market.wait_for_orders(people)
        unclear = [(who, order) for who, order, status in market.sent if status in (None, 504)]
        met += [market.send(who, order, again=True) for who, order in unclear].count(400)
        market.check()
        assert all(times == {1} for who in people for times in market.ledger[who].values())
        if number > 3 and met:
            break
    else:
        raise AssertionError("no kill met an order that was on its way to the core")
    orders = sum(len(market.ledger[who]) for who in people)
    print(f"ok: the service is killed {number} times: the book and /ws/ go on, and then the orders. The event log has each of the "
          f"{orders} orders one time. {met} of them got there without an answer")


def core_is_killed(market):
    """At random moments, always just after an order left. Then also while it stands still, so that an order is on its way."""
    answers, taken_without_answer = Counter(), 0
    for number in range(1, KILLS + 6):
        with market.orders_flow(CROWD):
            time.sleep(market.random.uniform(0, 0.8))
            if number > KILLS:
                market.signal("core", signal.SIGSTOP)
                time.sleep(STUCK)
            else:
                market.leaves.clear()
                assert market.leaves.wait(20)
                time.sleep(market.random.uniform(0, 0.005))
            market.kill("core")
        for who in CROWD:
            assert market.send(who, market.order(who)) == 503
        market.start("core")
        market.check()
        unclear = [(who, order) for who, order, status in market.sent if status == 504]
        for who, order in unclear:
            taken = market.in_the_log(who)[order["client_id"]]
            assert market.send(who, order, again=True) == (400 if taken else 200)
            taken_without_answer += taken
        # A kill rarely comes between the log and the answer. For the core, this is the same: an order that it has comes again.
        who, order = market.random.choice([(who, order) for who, order, status in market.sent if status == 200])
        assert market.send(who, order, again=True) == 400, "after its start, the core takes an order again that it has in its log"
        market.check()
        answers += Counter(status for _, _, status in market.sent) + Counter({503: len(CROWD)})
        if number > KILLS and unclear:
            break
    else:
        raise AssertionError("no kill met an order that was on its way to the core")
    market.kill("core")
    market.start("core")
    market.check()  # also the orders that went out again are on the disk
    print(f"ok: the core is killed {number} times. In the event log: each of the {answers[200]} orders with a 200 one time, none of "
          f"the {answers[503]} with a 503, and {taken_without_answer} of the {answers[504]} with a 504. After the same order again, "
          "each of these one time")


if __name__ == "__main__":
    if sys.version_info < (3, 11):
        print("skipped: Python 3.11 or later is needed")
        sys.exit(77)
    seed = sys.argv[2] if len(sys.argv) > 2 else str(random.randrange(10 ** 6))
    print(f"seed {seed}", flush=True)
    with tempfile.TemporaryDirectory() as data, Market(sys.argv[1], data, seed) as market:
        market.start("core")
        market.start("service")
        core_stands_still(market)
        service_is_killed_before_the_answer(market)
        service_is_killed(market)
        core_is_killed(market)
    print("PASS")
