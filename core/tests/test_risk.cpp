// T06 acceptance: pre-trade risk checks (lob::submit, lob::RiskState) and STP cancel-newest
// (lob::match). "Clause N" is issue #6's Nth acceptance criterion. T20: every scenario runs on
// Book A and on Book B (its band the instrument's).
#include <cstdint>
#include <limits>
#include <variant>
#include <vector>
#include "books.hpp"
#include "check.hpp"
#include "lob/risk.hpp"
using namespace lob;
namespace {
using R = RejectReason;
constexpr auto kBuy = Side::Buy;
constexpr auto kSell = Side::Sell;
constexpr auto kLimit = OrderType::Limit;
constexpr auto kMarket = OrderType::Market;
constexpr auto kGtc = TimeInForce::GoodTillCancelled;
constexpr auto kIoc = TimeInForce::ImmediateOrCancel;
constexpr auto kFok = TimeInForce::FillOrKill;
constexpr std::int64_t kNoLimit = std::numeric_limits<std::int64_t>::max();
constexpr TimestampNs kSecond = 1'000'000'000;
constexpr TimestampNs kT0 = 1'800'000'000 * kSecond;  // the start of a second

// One instrument (band 90..110, no limits unless a test sets them). Each command takes the next
// sequence, and its order id is that sequence; every event it causes carries that sequence.
template <class B>
struct Core {
  Instrument ins{"TEST", {1, 2}, 1, {90, 110}, {kNoLimit, kNoLimit, kNoLimit, kNoLimit}};
  B book = test::make_book<B>(ins.band);
  RiskState risk;
  Sequence seq = 0;

  template <class C>
  std::vector<Event> run(const C& c) {
    std::vector<Event> out;
    lob::submit(book, risk, ins, c, seq, out);  // new order id, or the last id issued: seq
    CHECK(!out.empty());
    for (const Event& e : out)
      CHECK(std::visit([](const auto& x) { return x.header.sequence; }, e) == c.sequence);
    return out;
  }
  std::vector<Event> submit(AccountId a, Side s, OrderType t, TimeInForce tif, PriceTicks p,
                            Quantity q, TimestampNs at = kT0) {
    ++seq;
    return run(NewOrder{seq, at, seq, a, s, t, tif, p, q});
  }
  // From the owner of the order, which must rest.
  std::vector<Event> amend(OrderId id, PriceTicks p, Quantity q) {
    return amend(book.find(id)->account, id, p, q);
  }
  std::vector<Event> amend(AccountId a, OrderId id, PriceTicks p, Quantity q) {
    ++seq;
    return run(AmendOrder{seq, kT0, a, id, p, q});
  }
  std::vector<Event> cancel(OrderId id) {
    ++seq;
    return run(CancelOrder{seq, kT0, book.find(id)->account, id});
  }
  // Every field of every resting order in priority order, every level total, all risk state.
  struct State {
    std::vector<Order> bids, asks;
    std::vector<LevelView> bid_levels, ask_levels;
    RiskState risk;
    bool operator==(const State&) const = default;
  };
  State state() const {
    return {book.orders(kBuy), book.orders(kSell), book.depth(kBuy, 1000),
            book.depth(kSell, 1000), risk};
  }
  // Clauses 1 and 3: one OrderRejected event with reason `why`, and nothing else changed.
  bool rejected(R why, const std::vector<Event>& es, const State& before) const {
    const auto* r = es.size() == 1 ? std::get_if<OrderRejected>(&es[0]) : nullptr;
    return r && r->reason == why && state() == before;
  }
  bool rejected(R why, AccountId a, Side s, OrderType t, TimeInForce tif, PriceTicks p,
                Quantity q, TimestampNs at = kT0) {
    const State before = state();
    return rejected(why, submit(a, s, t, tif, p, q, at), before);
  }
  bool amend_rejected(R why, OrderId id, PriceTicks p, Quantity q) {
    const State before = state();
    return rejected(why, amend(id, p, q), before);
  }
  bool accepted(AccountId a, Side s, OrderType t, TimeInForce tif, PriceTicks p, Quantity q,
                TimestampNs at = kT0) {
    return std::holds_alternative<OrderAccepted>(submit(a, s, t, tif, p, q, at)[0]);
  }
};

bool stp_cancelled(const Event& e, OrderId id, Quantity remaining) {
  const auto* x = std::get_if<OrderCancelled>(&e);
  return x && x->order_id == id && x->remaining == remaining &&
         x->reason == R::SelfTradePrevention;
}

// Clauses 1 and 3: every check runs before any mutation. Each rejected buy would otherwise have
// traded with the resting ask or rested, yet the book and the risk state stay as they were.
template <class B>
void rejects_change_nothing() {
  Core<B> c;
  c.ins.limits = {10, 15, 1000, kNoLimit};
  c.submit(2, kSell, kLimit, kGtc, 100, 5);  // id 1: the ask a rejected buy would trade with
  c.submit(2, kBuy, kLimit, kGtc, 95, 8);    // id 2: account 2 has 8 lots open to buy
  c.risk.halted = true;
  CHECK(c.rejected(R::MarketHalted, 1, kBuy, kLimit, kGtc, 100, 1));
  c.risk.halted = false;
  CHECK(c.rejected(R::InvalidQuantity, 1, kBuy, kLimit, kGtc, 100, 0));
  CHECK(c.rejected(R::UnsupportedTimeInForce, 1, kBuy, kLimit, kFok, 100, 1));  // FOK not built
  CHECK(c.rejected(R::PriceCollar, 1, kBuy, kLimit, kGtc, 111, 1));  // band 90..110
  CHECK(c.rejected(R::PriceCollar, 1, kSell, kLimit, kGtc, 89, 1));
  CHECK(c.rejected(R::RiskLimit, 1, kBuy, kLimit, kGtc, 100, 11));  // order quantity > 10
  CHECK(c.rejected(R::RiskLimit, 1, kBuy, kLimit, kGtc, 101, 10));  // notional 1010 > 1000
  CHECK(c.rejected(R::RiskLimit, 1, kBuy, kMarket, kIoc, 0, 10));   // market: 10 x band top 110
  CHECK(c.rejected(R::RiskLimit, 2, kBuy, kLimit, kGtc, 90, 8));    // position: 8 open + 8 > 15
  // A limit of 0 means zero, not "no limit": each one alone rejects every order (fail closed).
  for (auto f : {&RiskLimits::max_order_quantity, &RiskLimits::max_position,
                 &RiskLimits::max_notional, &RiskLimits::max_orders_per_second}) {
    c.ins.limits = {kNoLimit, kNoLimit, kNoLimit, kNoLimit};
    c.ins.limits.*f = 0;
    CHECK(c.rejected(R::RiskLimit, 1, kBuy, kLimit, kGtc, 100, 1));
  }
}

// Clause 3, boundaries: the band and each limit are inclusive.
template <class B>
void orders_at_the_limits_pass() {
  Core<B> c;
  c.ins.limits = {10, 15, 1000, kNoLimit};
  CHECK(c.accepted(1, kBuy, kLimit, kGtc, 90, 1));    // band bottom
  CHECK(c.accepted(1, kSell, kLimit, kGtc, 110, 1));  // band top
  CHECK(c.accepted(2, kBuy, kLimit, kGtc, 100, 10));  // quantity 10, notional 1000
  CHECK(c.accepted(2, kBuy, kLimit, kGtc, 95, 5));    // position: 10 open + 5 = 15
  CHECK(c.accepted(3, kSell, kMarket, kIoc, 0, 9));   // market notional 9 x 110 = 990
}

// Clause 3, rate: accepted orders per account per second of gateway ingress time.
template <class B>
void rate_limit_per_second() {
  Core<B> c;
  c.ins.limits.max_orders_per_second = 2;
  CHECK(c.accepted(1, kBuy, kLimit, kGtc, 95, 1, kT0));
  CHECK(c.accepted(1, kBuy, kLimit, kGtc, 95, 1, kT0 + 1));
  CHECK(c.rejected(R::RiskLimit, 1, kBuy, kLimit, kGtc, 95, 1, kT0 + kSecond - 1));
  CHECK(c.accepted(2, kBuy, kLimit, kGtc, 95, 1, kT0 + kSecond - 1));  // another account
  CHECK(c.accepted(1, kBuy, kLimit, kGtc, 95, 1, kT0 + kSecond));      // the next second
}

// Clause 3, position: the limit bounds the worst case, position plus every open order on that
// side, so no later fill can breach it. A fill moves lots from open to position.
template <class B>
void position_counts_open_orders() {
  Core<B> c;
  c.ins.limits.max_position = 10;
  CHECK(c.accepted(1, kBuy, kLimit, kGtc, 95, 6));                // id 1 rests
  CHECK(c.rejected(R::RiskLimit, 1, kBuy, kLimit, kGtc, 95, 5));  // 6 + 5 > 10, position 0
  CHECK(c.accepted(1, kBuy, kLimit, kGtc, 94, 4));                // id 3: 6 + 4 = 10
  CHECK(c.accepted(2, kSell, kMarket, kIoc, 0, 7));               // fills 6 at 95, 1 at 94
  const AccountRisk& a = c.risk.accounts.at(1);
  const AccountRisk& b = c.risk.accounts.at(2);
  CHECK(a.position == 7 && a.open_buy == 3 && a.open_sell == 0);
  CHECK(b.position == -7 && b.open_buy == 0 && b.open_sell == 0);
  CHECK(c.risk.live.size() == 1 && c.risk.live.at(3).remaining == 3);  // ids 1, 4 filled out
  CHECK(c.rejected(R::RiskLimit, 1, kBuy, kLimit, kGtc, 90, 1));    // 7 + 3 open + 1 > 10
  CHECK(c.rejected(R::RiskLimit, 2, kSell, kLimit, kGtc, 100, 4));  // short 7 + 4 > 10
  CHECK(c.accepted(1, kSell, kLimit, kGtc, 100, 10));               // id 7; long 7: may sell 17
  // An amend (T05) gets the same checks on its new values; the position, only the lots added.
  CHECK(c.amend_rejected(R::RiskLimit, 3, 94, 5));  // id 3: 4 -> 5 adds 1: 7 + 3 + 1 > 10
  CHECK(c.amend_rejected(R::PriceCollar, 3, 89, 4));
  c.risk.halted = true;
  CHECK(c.amend_rejected(R::MarketHalted, 3, 94, 3));
  c.risk.halted = false;
  CHECK(std::holds_alternative<OrderAmended>(c.amend(3, 94, 3)[0]));  // remaining 3 -> 2
  CHECK(a.open_buy == 2);
  CHECK(std::holds_alternative<OrderCancelled>(c.cancel(3)[0]));
  CHECK(a.open_buy == 0 && a.position == 7 && a.open_sell == 10);
  c.risk.apply(OrderExpired{{}, 7, 10});  // nothing emits it yet (T05 has no expiry path)
  CHECK(a.open_sell == 0);
}

// Clause 2 and the partial self-cross cases (design-doc/01 6). Cancel-newest: when the next fill
// would trade an account with itself, the incoming order's remainder is cancelled (reason
// SelfTradePrevention) and the resting order stays as it was. Fills before it stand; orders
// behind the own order are never reached. Any time in force, either side.
template <class B>
void stp_cancel_newest() {
  Core<B> c;
  c.submit(1, kSell, kLimit, kGtc, 100, 3);  // id 1: account 1's own ask
  c.submit(2, kSell, kLimit, kGtc, 100, 4);  // id 2: behind it at the same price
  const auto asks = c.book.orders(kSell);
  // Whole self-cross: the own order is first in priority, so nothing trades.
  auto es = c.submit(1, kBuy, kLimit, kGtc, 101, 5);  // id 3
  CHECK(es.size() == 2 && std::holds_alternative<OrderAccepted>(es[0]));
  CHECK(stp_cancelled(es[1], 3, 5) && c.book.orders(kSell) == asks && !c.book.best(kBuy));
  es = c.submit(1, kBuy, kMarket, kIoc, 0, 5);  // id 4
  CHECK(es.size() == 2 && stp_cancelled(es[1], 4, 5) && c.book.orders(kSell) == asks);
  // Partial self-cross: a better ask of account 2 fills first, then the remainder stops at the
  // own order; id 2 behind it at 100 is not reached.
  c.submit(2, kSell, kLimit, kGtc, 99, 2);       // id 5
  es = c.submit(1, kBuy, kLimit, kGtc, 101, 6);  // id 6
  const auto* t = es.size() == 3 ? std::get_if<Trade>(&es[1]) : nullptr;
  CHECK(t && t->resting_id == 5 && t->price == 99 && t->quantity == 2);
  CHECK(stp_cancelled(es[2], 6, 4) && c.book.orders(kSell) == asks && !c.book.find(6));
  // No STP: filled by others before the own order is reached, or the own order does not cross.
  c.submit(2, kSell, kLimit, kGtc, 99, 2);       // id 7
  es = c.submit(1, kBuy, kLimit, kGtc, 101, 2);  // id 8: fills id 7 in full
  CHECK(es.size() == 2 && std::holds_alternative<Trade>(es[1]));
  c.submit(2, kSell, kLimit, kGtc, 99, 2);       // id 9
  es = c.submit(1, kBuy, kLimit, kIoc, 99, 3);   // id 10: own ask at 100 does not cross 99
  const auto* x = es.size() == 3 ? std::get_if<OrderCancelled>(&es[2]) : nullptr;
  CHECK(x && x->remaining == 1 && x->reason == R{});  // an IOC remainder, no STP reason
  // The sell side: account 2's own bid stops account 2's sell.
  c.submit(2, kBuy, kLimit, kGtc, 98, 1);        // id 11
  es = c.submit(2, kSell, kLimit, kGtc, 98, 1);  // id 12
  CHECK(es.size() == 2 && stp_cancelled(es[1], 12, 1) && c.book.find(11));
  CHECK(c.book.orders(kSell) == asks);
  // An amend that crosses trades as the aggressor (T05): it stops at its own account's ask too.
  c.submit(1, kBuy, kLimit, kGtc, 97, 2);  // id 13
  es = c.amend(13, 100, 2);
  CHECK(es.size() == 2 && std::holds_alternative<OrderAmended>(es[0]));
  CHECK(stp_cancelled(es[1], 13, 2) && !c.book.find(13) && c.book.orders(kSell) == asks);
}
// T40: an amend of an order of another account is UnknownOrder, also when a risk check would refuse
// it. The event has no field of the order. The owner gets the reason of the risk check.
template <class B>
void amend_of_another_account_comes_before_the_risk_checks() {
  Core<B> c;
  c.ins.limits = {10, 15, 1000, kNoLimit};
  CHECK(c.accepted(2, kBuy, kLimit, kGtc, 95, 8));  // id 1
  CHECK(c.accepted(2, kBuy, kLimit, kGtc, 95, 7));  // id 2: 15 lots open, the limit
  const auto both = [&](R why, PriceTicks p, Quantity q) {
    const auto before = c.state();
    const std::vector<Event> es = c.amend(3, 1, p, q);
    const std::vector<Event> want{
        OrderRejected{{kEventSchemaVersion, c.seq, kT0}, 1, 0, 3, R::UnknownOrder}};
    CHECK(es == want && c.state() == before);
    CHECK(c.amend_rejected(why, 1, p, q));
  };
  both(R::InvalidQuantity, 95, 0);
  both(R::PriceCollar, 89, 8);
  both(R::RiskLimit, 95, 11);   // order quantity > 10
  both(R::RiskLimit, 101, 10);  // notional 1010 > 1000
  both(R::RiskLimit, 95, 9);    // position: 15 open + 1 > 15
  c.risk.halted = true;
  both(R::MarketHalted, 95, 7);
}
template <class B>
void all_scenarios() {
  rejects_change_nothing<B>();
  orders_at_the_limits_pass<B>();
  rate_limit_per_second<B>();
  position_counts_open_orders<B>();
  amend_of_another_account_comes_before_the_risk_checks<B>();
  stp_cancel_newest<B>();
}
}  // namespace

int main() {
  all_scenarios<MapBook>();
  all_scenarios<ArrayBook>();
  return 0;
}
