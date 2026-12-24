// T04 acceptance: the matching loop (lob::match over Book A). Scenario tests, with the T04
// invariant checks run after every command; T07 builds the general checker and random streams.
#include <map>
#include <variant>
#include <vector>
#include "check.hpp"
#include "lob/matching.hpp"
using namespace lob;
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
// after each one: every clause on this command's events, and the book against all trades so far.
struct Venue {
  MapBook book;
  Sequence seq = 0;
  std::map<OrderId, Quantity> quantity, filled;

  std::vector<Event> submit(Side s, OrderType t, TimeInForce tif, PriceTicks p, Quantity q) {
    const NewOrder c{++seq, 1000 + static_cast<TimestampNs>(seq), seq, seq, s, t, tif, p, q};
    std::vector<Event> out;
    match(book, c, seq, out);
    quantity[seq] = q;
    check(c, out);
    return out;
  }

  void check(const NewOrder& c, const std::vector<Event>& out) {
    const OrderId id = c.sequence;
    const bool buy = c.side == kBuy;
    CHECK(std::holds_alternative<OrderAccepted>(out.front()));
    const Trade* last = nullptr;
    Quantity cancelled_lots = 0;
    for (const Event& e : out) {
      CHECK(std::visit([](const auto& x) { return x.header.sequence; }, e) == c.sequence);
      if (const auto* t = std::get_if<Trade>(&e)) {
        // Price-time: at the resting price, within the limit, best level first, FIFO within a
        // level, and each resting order filled out before the next one is touched.
        CHECK(t->aggressor_id == id && t->aggressor_side == c.side && t->quantity > 0);
        CHECK(c.type == kMarket || (buy ? t->price <= c.price : t->price >= c.price));
        if (last) {
          CHECK(last->resting_remaining == 0);
          CHECK(buy ? last->price <= t->price : last->price >= t->price);
          CHECK(last->price != t->price || last->resting_id < t->resting_id);
        }
        // No over-fill; every lot traded is counted on both orders.
        filled[id] += t->quantity;
        filled[t->resting_id] += t->quantity;
        CHECK(t->aggressor_remaining == quantity[id] - filled[id]);
        CHECK(t->resting_remaining == quantity[t->resting_id] - filled[t->resting_id]);
        CHECK(t->aggressor_remaining >= 0 && t->resting_remaining >= 0);
        last = t;
      } else if (const auto* x = std::get_if<OrderCancelled>(&e)) {
        CHECK(&e == &out.back() && x->order_id == id);
        CHECK(c.type == kMarket || c.tif != kGtc);  // only a market or IOC remainder is cancelled
        cancelled_lots = x->remaining;
      }
    }
    // A partly filled resting order stays at the front of its level.
    const Side other = buy ? kSell : kBuy;
    if (last && last->resting_remaining > 0) CHECK(book.orders(other).front().id == last->resting_id);
    // Quantity conserved: traded + cancelled + resting = the order's quantity.
    const Order* rest = book.find(id);
    CHECK(filled[id] + cancelled_lots + (rest ? rest->remaining : 0) == c.quantity);
    // A remainder is left only when nothing on the other side crosses; a market one never rests.
    if (filled[id] < c.quantity) {
      const auto p = book.best(other);
      CHECK(!p || (c.type == kLimit && (buy ? *p > c.price : *p < c.price)));
    }
    if (c.type == kMarket) CHECK(!rest);
    // The book: uncrossed, and each resting order's remaining is its quantity less its trades.
    const auto bid = book.best(kBuy), ask = book.best(kSell);
    CHECK(!bid || !ask || *bid < *ask);
    for (Side s : {kBuy, kSell})
      for (const Order& o : book.orders(s)) CHECK(o.remaining == quantity[o.id] - filled[o.id]);
  }
};

// Clause 1, price-time priority, and the resting price: a buy sweeping several ask levels.
void price_time_priority() {
  Venue v;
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
void partial_fills_conserve_quantity() {
  Venue v;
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
void market_remainder_never_rests() {
  Venue v;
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
}  // namespace

int main() {
  price_time_priority();
  partial_fills_conserve_quantity();
  market_remainder_never_rests();
  return 0;
}
