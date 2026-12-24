// T04 acceptance: the matching loop (lob::match). Scenario tests, with the invariant checker (T07)
// and the T04 checks run after every command. T20: every scenario runs on Book A and on Book B.
#include <cstdio>
#include <variant>
#include <vector>
#include "books.hpp"
#include "check.hpp"
#include "lob/invariants.hpp"
#include "lob/matching.hpp"
using namespace lob;
// The checker runs after every command here: without the switch it would check nothing.
static_assert(kInvariants, "core test targets build with LOB_INVARIANTS=1");
namespace {
constexpr auto kBuy = Side::Buy;
constexpr auto kSell = Side::Sell;
constexpr auto kLimit = OrderType::Limit;
constexpr auto kMarket = OrderType::Market;
constexpr auto kGtc = TimeInForce::GoodTillCancelled;
constexpr auto kIoc = TimeInForce::ImmediateOrCancel;

struct Fill {
  OrderId resting;
  PriceTicks price;
  Quantity quantity;
  bool operator==(const Fill&) const = default;
};
std::vector<Fill> fills(const std::vector<Event>& es) {
  std::vector<Fill> out;
  for (const Event& e : es)
    if (const auto* t = std::get_if<Trade>(&e)) out.push_back({t->resting_id, t->price, t->quantity});
  return out;
}
const OrderCancelled* cancelled(const std::vector<Event>& es) {
  return std::get_if<OrderCancelled>(&es.back());
}

// Each order is its own account (account = sequence), so STP (T06) never stops a fill here.
// Submits commands in sequence order (order id = sequence, so ids follow arrival) and checks,
// after each one: the general invariants (lob/invariants.hpp, T07), then every T04 clause on this
// command's events.
template <class B>
struct Venue {
  B book = test::make_book<B>();
  InvariantChecker invariants;
  Sequence seq = 0;

  std::vector<Event> submit(Side s, OrderType t, TimeInForce tif, PriceTicks p, Quantity q) {
    const NewOrder c{++seq, 1000 + static_cast<TimestampNs>(seq), seq, seq, s, t, tif, p, q};
    std::vector<Event> out;
    match(book, c, seq, out);
    const char* broken = invariants.check(book, c.sequence, out);
    if (broken) std::fprintf(stderr, "invariant broken: %s\n", broken);
    CHECK(!broken);
    check(c, out);
    return out;
  }

  void check(const NewOrder& c, const std::vector<Event>& out) {
    const OrderId id = c.sequence;
    const bool buy = c.side == kBuy;
    CHECK(std::holds_alternative<OrderAccepted>(out.front()));
    // Ties the checker's conservation (traded + cancelled + resting) to the command's quantity.
    CHECK(std::get<OrderAccepted>(out.front()).order.quantity == c.quantity);
    const Trade* last = nullptr;
    Quantity filled = 0;
    for (const Event& e : out) {
      if (const auto* t = std::get_if<Trade>(&e)) {
        // Price-time: at the resting price, within the limit, best level first, FIFO within a
        // level, and each resting order filled out before the next one is touched.
        CHECK(t->aggressor_id == id && t->aggressor_side == c.side);
        CHECK(c.type == kMarket || (buy ? t->price <= c.price : t->price >= c.price));
        if (last) {
          CHECK(last->resting_remaining == 0);
          CHECK(buy ? last->price <= t->price : last->price >= t->price);
          CHECK(last->price != t->price || last->resting_id < t->resting_id);
        }
        filled += t->quantity;
        last = t;
      } else if (const auto* x = std::get_if<OrderCancelled>(&e)) {
        CHECK(&e == &out.back() && x->order_id == id);
        CHECK(c.type == kMarket || c.tif != kGtc);  // only a market or IOC remainder is cancelled
      }
    }
    // A partly filled resting order stays at the front of its level.
    const Side other = buy ? kSell : kBuy;
    if (last && last->resting_remaining > 0) CHECK(book.orders(other).front().id == last->resting_id);
    // A remainder is left only when nothing on the other side crosses; a market one never rests.
    if (filled < c.quantity) {
      const auto p = book.best(other);
      CHECK(!p || (c.type == kLimit && (buy ? *p > c.price : *p < c.price)));
    }
    if (c.type == kMarket) CHECK(!book.find(id));
  }
};

// Clause 1, price-time priority, and the resting price: a buy sweeping several ask levels.
template <class B>
void price_time_priority() {
  Venue<B> v;
  v.submit(kSell, kLimit, kGtc, 101, 2);  // id 1
  v.submit(kSell, kLimit, kGtc, 102, 4);  // id 2
  v.submit(kSell, kLimit, kGtc, 101, 3);  // id 3: same price as id 1, later
  v.submit(kSell, kLimit, kGtc, 100, 1);  // id 4: best price, latest
  // id 5: limit 102 for 8 trades at each resting price, never at 102 for the cheaper lots.
  auto es = v.submit(kBuy, kLimit, kGtc, 102, 8);
  CHECK(fills(es) == (std::vector<Fill>{{4, 100, 1}, {1, 101, 2}, {3, 101, 3}, {2, 102, 2}}));
  CHECK(es.size() == 5 && !v.book.find(5));
  CHECK(v.book.depth(kSell, 5) == (std::vector<LevelView>{{102, 2, 1}}) && !v.book.best(kBuy));

  // A limit that does not reach the best ask trades nothing and rests (GTC).
  es = v.submit(kBuy, kLimit, kGtc, 101, 5);  // id 6
  CHECK(es.size() == 1 && v.book.find(6) && v.book.best(kBuy) == 101);

  // The sell side: bids at the same price fill in arrival order.
  v.submit(kBuy, kLimit, kGtc, 101, 2);  // id 7, behind id 6
  es = v.submit(kSell, kLimit, kGtc, 100, 6);  // id 8
  CHECK(fills(es) == (std::vector<Fill>{{6, 101, 5}, {7, 101, 1}}));
  CHECK(v.book.orders(kBuy).front().id == 7 && v.book.find(7)->remaining == 1);
}

// Clause 2, no over-fill and quantity conserved, through partial fills: a GTC remainder rests,
// an IOC remainder is cancelled, and a filled resting order leaves the book.
template <class B>
void partial_fills_conserve_quantity() {
  Venue<B> v;
  v.submit(kSell, kLimit, kGtc, 100, 3);           // id 1
  auto es = v.submit(kBuy, kLimit, kGtc, 101, 5);  // id 2: 3 fill, 2 rest at 101
  CHECK(fills(es) == (std::vector<Fill>{{1, 100, 3}}) && !v.book.find(1));
  const Order* rest = v.book.find(2);
  CHECK(rest && rest->price == 101 && rest->quantity == 5 && rest->remaining == 2);
  CHECK(rest->state == OrderState::PartiallyFilled);

  es = v.submit(kSell, kLimit, kIoc, 101, 5);  // id 3: 2 fill, 3 cancelled, nothing rests
  CHECK(fills(es) == (std::vector<Fill>{{2, 101, 2}}));
  CHECK(cancelled(es) && cancelled(es)->remaining == 3);
  CHECK(v.book.size() == 0);

  es = v.submit(kBuy, kLimit, kIoc, 99, 4);  // id 4: nothing to cross, all cancelled
  CHECK(es.size() == 2 && cancelled(es) && cancelled(es)->remaining == 4 && v.book.size() == 0);
}

// Clause 3: a market order's remainder is cancelled, whatever its time in force; it never rests.
template <class B>
void market_remainder_never_rests() {
  Venue<B> v;
  auto es = v.submit(kBuy, kMarket, kGtc, 0, 10);  // id 1: empty book
  CHECK(es.size() == 2 && cancelled(es) && cancelled(es)->remaining == 10 && v.book.size() == 0);

  v.submit(kSell, kLimit, kGtc, 100, 2);      // id 2
  v.submit(kSell, kLimit, kGtc, 105, 3);      // id 3
  es = v.submit(kBuy, kMarket, kGtc, 0, 10);  // id 4: the price field is ignored
  CHECK(fills(es) == (std::vector<Fill>{{2, 100, 2}, {3, 105, 3}}));
  CHECK(cancelled(es) && cancelled(es)->remaining == 5 && v.book.size() == 0);

  v.submit(kBuy, kLimit, kGtc, 90, 4);        // id 5
  es = v.submit(kSell, kMarket, kIoc, 0, 3);  // id 6: filled in full, nothing to cancel
  CHECK(fills(es) == (std::vector<Fill>{{5, 90, 3}}) && !cancelled(es));
  CHECK(v.book.find(5)->remaining == 1 && !v.book.find(6));
}
template <class B>
void all_scenarios() {
  price_time_priority<B>();
  partial_fills_conserve_quantity<B>();
  market_remainder_never_rests<B>();
}
}  // namespace

int main() {
  all_scenarios<MapBook>();
  all_scenarios<ArrayBook>();
  return 0;
}
