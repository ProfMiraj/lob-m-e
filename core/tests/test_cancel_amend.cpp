// T05 acceptance: cancel and amend (lob::cancel_order, lob::amend_order). Scenario tests asserting
// fill sequence, with book checks after every command. T20: every scenario runs on Book A and B.
// T40: only the account of a resting order can cancel or amend it.
#include <map>
#include <variant>
#include <vector>
#include "books.hpp"
#include "check.hpp"
#include "lob/matching.hpp"
using namespace lob;
namespace {
constexpr auto kBuy = Side::Buy;
constexpr auto kSell = Side::Sell;
constexpr auto kGtc = TimeInForce::GoodTillCancelled;
constexpr auto kIoc = TimeInForce::ImmediateOrCancel;

struct Fill {
  OrderId aggressor;
  OrderId resting;
  PriceTicks price;
  Quantity quantity;
  bool operator==(const Fill&) const = default;
};
std::vector<Fill> fills(const std::vector<Event>& es) {
  std::vector<Fill> out;
  for (const Event& e : es)
    if (const auto* t = std::get_if<Trade>(&e))
      out.push_back({t->aggressor_id, t->resting_id, t->price, t->quantity});
  return out;
}
const OrderRejected* rejected(const std::vector<Event>& es) {
  return es.size() == 1 ? std::get_if<OrderRejected>(&es.front()) : nullptr;
}

// Order ids are issued densely from 1 (the engine's rule); every command takes the next sequence.
// Each order is its own account (account = sequence), so STP (T06) never stops a fill here.
template <class B>
struct Venue {
  B book = test::make_book<B>();
  Sequence seq = 0;
  OrderId last_id = 0;

  OrderId add(Side s, PriceTicks p, Quantity q, TimeInForce tif = kGtc) {
    const NewOrder c{++seq, stamp(), seq, seq, s, OrderType::Limit, tif, p, q};
    std::vector<Event> out;
    match(book, c, ++last_id, out);
    check(c.sequence, out);
    return last_id;
  }
  std::vector<Event> add_events(Side s, PriceTicks p, Quantity q) {
    const NewOrder c{++seq, stamp(), seq, seq, s, OrderType::Limit, kGtc, p, q};
    std::vector<Event> out;
    match(book, c, ++last_id, out);
    check(c.sequence, out);
    return out;
  }
  // The account of a resting order, else 1: a cancel and an amend come from the owner.
  AccountId owner(OrderId id) const {
    const Order* o = book.find(id);
    return o ? o->account : 1;
  }
  std::vector<Event> cancel(OrderId id) { return cancel(owner(id), id); }
  std::vector<Event> cancel(AccountId a, OrderId id) {
    const CancelOrder c{++seq, stamp(), a, id};
    std::vector<Event> out;
    cancel_order(book, c, last_id, out);
    check(c.sequence, out);
    return out;
  }
  std::vector<Event> amend(OrderId id, PriceTicks p, Quantity q) {
    return amend(owner(id), id, p, q);
  }
  std::vector<Event> amend(AccountId a, OrderId id, PriceTicks p, Quantity q) {
    const AmendOrder c{++seq, stamp(), a, id, p, q};
    std::vector<Event> out;
    amend_order(book, c, last_id, out);
    check(c.sequence, out);
    return out;
  }
  TimestampNs stamp() const { return 1000 + static_cast<TimestampNs>(seq); }

  // Every event carries its command's sequence; the book is uncrossed and each level's total is
  // the sum of its orders' remaining (an in-place amend must keep it right).
  void check(Sequence s, const std::vector<Event>& out) const {
    CHECK(!out.empty());
    for (const Event& e : out)
      CHECK(std::visit([](const auto& x) { return x.header.sequence; }, e) == s);
    const auto bid = book.best(kBuy), ask = book.best(kSell);
    CHECK(!bid || !ask || *bid < *ask);
    for (Side side : {kBuy, kSell}) {
      std::map<PriceTicks, Quantity> sum;
      for (const Order& o : book.orders(side)) sum[o.price] += o.remaining;
      const auto levels = book.depth(side, sum.size() + 1);
      CHECK(levels.size() == sum.size());
      for (const LevelView& l : levels) CHECK(l.quantity == sum[l.price]);
    }
  }
};

// Clause 1: a quantity decrease at the same price keeps queue position; a quantity increase or a
// price change goes to the back of the level at the (new) price. Proven by the fill order.
template <class B>
void queue_position_by_fill_order() {
  Venue<B> v;
  const OrderId a = v.add(kSell, 100, 5);  // 1
  const OrderId b = v.add(kSell, 100, 5);  // 2
  const OrderId c = v.add(kSell, 100, 5);  // 3
  const OrderId d = v.add(kSell, 100, 5);  // 4
  const OrderId e = v.add(kSell, 101, 5);  // 5

  auto es = v.amend(b, 100, 3);  // decrease: keeps its place, behind a
  const auto* am = std::get_if<OrderAmended>(&es.front());
  CHECK(es.size() == 1 && am && am->order_id == b && am->price == 100 && am->quantity == 3 &&
        am->remaining == 3);
  v.amend(a, 100, 6);  // increase: back of 100, behind d
  v.amend(c, 101, 4);  // price change (and a decrease): back of 101, behind e
  CHECK(v.book.depth(kSell, 5) == (std::vector<LevelView>{{100, 14, 3}, {101, 9, 2}}));

  const OrderId buy = v.last_id + 1;
  es = v.add_events(kBuy, 101, 23);
  CHECK(fills(es) == (std::vector<Fill>{{buy, b, 100, 3},
                                        {buy, d, 100, 5},
                                        {buy, a, 100, 6},
                                        {buy, e, 101, 5},
                                        {buy, c, 101, 4}}));
  CHECK(v.book.size() == 0);

  // A partly filled order cut to a smaller total keeps the front: remaining = new total - filled.
  const OrderId f = v.add(kBuy, 50, 10);
  const OrderId g = v.add(kBuy, 50, 4);
  v.add(kSell, 50, 4);  // fills 4 of f
  es = v.amend(f, 50, 7);
  am = std::get_if<OrderAmended>(&es.front());
  CHECK(am && am->quantity == 7 && am->remaining == 3);
  const OrderId sell = v.last_id + 1;
  es = v.add_events(kSell, 50, 5);
  CHECK(fills(es) == (std::vector<Fill>{{sell, f, 50, 3}, {sell, g, 50, 2}}));
  CHECK(v.book.find(g)->remaining == 2);
}

// Clause 2: cancel or amend of an unknown order is rejected UnknownOrder, of a terminal order
// AlreadyTerminal; the book is unchanged. A cancel of a resting order takes its remainder off.
template <class B>
void unknown_or_terminal_rejected() {
  Venue<B> v;
  const OrderId a = v.add(kSell, 100, 5);
  const OrderId b = v.add(kSell, 101, 2);
  const auto before = v.book.orders(kSell);

  for (const OrderId id : {OrderId{0}, OrderId{99}}) {
    for (const auto& es : {v.cancel(id), v.amend(id, 100, 1)}) {
      const auto* r = rejected(es);
      CHECK(r && r->order_id == id && r->account == 1 && r->reason == RejectReason::UnknownOrder);
    }
  }
  CHECK(v.book.orders(kSell) == before);

  // Resting: cancelled with its remainder; a partly filled one cancels what is left.
  v.add(kBuy, 100, 2);  // fills 2 of a
  auto es = v.cancel(a);
  const auto* x = std::get_if<OrderCancelled>(&es.front());
  CHECK(es.size() == 1 && x && x->order_id == a && x->remaining == 3 && !v.book.find(a));
  CHECK(v.book.depth(kSell, 5) == (std::vector<LevelView>{{101, 2, 1}}));

  // Terminal: cancelled (a), filled (b), IOC remainder cancelled (c).
  v.add(kBuy, 101, 2);  // fills b
  const OrderId c = v.add(kBuy, 90, 3, kIoc);
  const auto after = v.book.orders(kBuy);
  for (const OrderId id : {a, b, c}) {
    for (const auto& es2 : {v.cancel(id), v.amend(id, 95, 9)}) {
      const auto* r = rejected(es2);
      CHECK(r && r->order_id == id && r->reason == RejectReason::AlreadyTerminal);
    }
  }
  CHECK(v.book.orders(kBuy) == after && v.book.orders(kSell).empty());

  // A resting order amended to its filled quantity or below is refused and keeps its place.
  const OrderId d = v.add(kSell, 105, 5);
  const OrderId e = v.add(kSell, 105, 5);
  v.add(kBuy, 105, 2);  // fills 2 of d
  const auto resting = v.book.orders(kSell);
  es = v.amend(d, 106, 2);
  CHECK(rejected(es) && rejected(es)->reason == RejectReason::InvalidQuantity);
  CHECK(v.book.orders(kSell) == resting && resting.front().id == d && resting.back().id == e);
}

// Clause 3: an amend whose new price crosses trades at once, as the aggressor, at the resting
// prices in priority order; its remainder rests at the new price. Events: amended, then trades.
template <class B>
void amended_crossing_order_matches() {
  Venue<B> v;
  const OrderId bid = v.add(kBuy, 99, 10);
  const OrderId a = v.add(kSell, 101, 3);
  const OrderId b = v.add(kSell, 102, 4);
  const OrderId c = v.add(kSell, 102, 2);
  const OrderId d = v.add(kSell, 104, 1);

  auto es = v.amend(bid, 102, 12);
  CHECK(es.size() == 4 && std::holds_alternative<OrderAmended>(es.front()));
  CHECK(fills(es) == (std::vector<Fill>{{bid, a, 101, 3}, {bid, b, 102, 4}, {bid, c, 102, 2}}));
  const auto& last = std::get<Trade>(es.back());
  CHECK(last.aggressor_remaining == 3 && last.aggressor_side == kBuy);
  const Order* rest = v.book.find(bid);
  CHECK(rest && rest->price == 102 && rest->quantity == 12 && rest->remaining == 3);
  CHECK(rest->state == OrderState::PartiallyFilled);
  CHECK(v.book.best(kBuy) == 102 && v.book.best(kSell) == 104);

  // Filled in full by the amend: nothing rests, and a later cancel is AlreadyTerminal.
  es = v.amend(d, 102, 1);
  CHECK(fills(es) == (std::vector<Fill>{{d, bid, 102, 1}}) && !v.book.find(d));
  CHECK(v.book.find(bid)->remaining == 2 && v.book.best(kSell) == std::nullopt);
  CHECK(rejected(v.cancel(d)) && rejected(v.cancel(d))->reason == RejectReason::AlreadyTerminal);
}
// T40: a cancel or an amend of a resting order of another account changes nothing. Its one event is
// the one for an id that was never issued: the account that asked, and no field of the order. A
// finished order is AlreadyTerminal for every account.
template <class B>
void order_of_another_account_is_unknown() {
  Venue<B> v;
  const OrderId a = v.add(kSell, 100, 5);
  const OrderId bid = v.add(kBuy, 99, 5);
  v.add(kBuy, 100, 2);  // fills 2 of a
  const AccountId owner = v.owner(a), other = v.owner(bid);
  CHECK(owner != other);
  const auto asks = v.book.orders(kSell), bids = v.book.orders(kBuy);
  const auto unknown = [&](const std::vector<Event>& es, AccountId asked, OrderId id) {
    const EventHeader h{kEventSchemaVersion, v.seq, v.stamp()};
    const std::vector<Event> want{OrderRejected{h, id, 0, asked, RejectReason::UnknownOrder}};
    return es == want && v.book.orders(kSell) == asks && v.book.orders(kBuy) == bids;
  };
  for (const OrderId id : {a, OrderId{99}}) {
    CHECK(unknown(v.cancel(other, id), other, id));
    CHECK(unknown(v.cancel(0, id), 0, id));
    CHECK(unknown(v.amend(other, id, 100, 4), other, id));  // in place
    CHECK(unknown(v.amend(other, id, 99, 6), other, id));   // would trade
    CHECK(unknown(v.amend(other, id, 100, 2), other, id));  // 2 lots are filled already
  }
  // The owner still can.
  CHECK(std::holds_alternative<OrderAmended>(v.amend(owner, a, 100, 4).front()));
  CHECK(std::holds_alternative<OrderCancelled>(v.cancel(owner, a).front()) && !v.book.find(a));
  const auto left = v.book.orders(kBuy);
  for (const AccountId asked : {owner, other}) {
    for (const auto& es : {v.cancel(asked, a), v.amend(asked, a, 100, 9)}) {
      const auto* r = rejected(es);
      CHECK(r && r->order_id == a && r->account == asked && r->client_id == 0 &&
            r->reason == RejectReason::AlreadyTerminal);
    }
  }
  CHECK(v.book.orders(kBuy) == left && v.book.orders(kSell).empty());
}
template <class B>
void all_scenarios() {
  queue_position_by_fill_order<B>();
  unknown_or_terminal_rejected<B>();
  order_of_another_account_is_unknown<B>();
  amended_crossing_order_matches<B>();
}
}  // namespace

int main() {
  all_scenarios<MapBook>();
  all_scenarios<ArrayBook>();
  return 0;
}
