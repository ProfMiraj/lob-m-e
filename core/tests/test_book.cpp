// T03 acceptance: best bid/ask and depth, FIFO order, order index. T20: run on Book A and Book B.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <random>
#include <vector>
#include "books.hpp"
#include "check.hpp"
using namespace lob;
namespace {
Order resting(OrderId id, Side side, PriceTicks price, Quantity qty) {
  Order o = to_order({id, 0, id, 1, side, OrderType::Limit, TimeInForce::GoodTillCancelled, price,
                      qty},
                     id);
  o.state = OrderState::Accepted;
  return o;
}
std::vector<OrderId> ids(const std::vector<Order>& os) {
  std::vector<OrderId> out;
  for (const Order& o : os) out.push_back(o.id);
  return out;
}

// Clause 3: every order the book holds is in the index with the same contents, and nothing else is.
template <class B>
void check_index(const B& b) {
  std::size_t n = 0;
  for (Side s : {Side::Buy, Side::Sell}) {
    for (const Order& o : b.orders(s)) {
      const Order* found = b.find(o.id);
      CHECK(found && *found == o);
      ++n;
    }
  }
  CHECK(b.size() == n);
}

// Clause 1, a hand case: best bid/ask and depth of a small known book.
template <class B>
void best_and_depth_known_book() {
  B b = test::make_book<B>();
  CHECK(!b.best(Side::Buy) && !b.best(Side::Sell) && b.depth(Side::Buy, 5).empty());
  CHECK(b.add(resting(1, Side::Buy, 100, 5)));
  CHECK(b.add(resting(2, Side::Buy, 101, 3)));
  CHECK(b.add(resting(3, Side::Buy, 100, 7)));
  CHECK(b.add(resting(4, Side::Buy, 99, 1)));
  CHECK(b.add(resting(5, Side::Sell, 103, 4)));
  CHECK(b.add(resting(6, Side::Sell, 102, 2)));
  CHECK(b.best(Side::Buy) == 101 && b.best(Side::Sell) == 102);
  CHECK(b.depth(Side::Buy, 5) == (std::vector<LevelView>{{101, 3, 1}, {100, 12, 2}, {99, 1, 1}}));
  CHECK(b.depth(Side::Buy, 2) == (std::vector<LevelView>{{101, 3, 1}, {100, 12, 2}}));
  CHECK(b.depth(Side::Sell, 5) == (std::vector<LevelView>{{102, 2, 1}, {103, 4, 1}}));
  check_index(b);

  // Emptying the best level moves best to the next level; a partial removal keeps the level.
  const auto removed = b.remove(2);
  CHECK(removed && removed->id == 2 && removed->remaining == 3);
  CHECK(b.best(Side::Buy) == 100);
  CHECK(b.remove(1) && b.depth(Side::Buy, 1) == (std::vector<LevelView>{{100, 7, 1}}));
  CHECK(b.remove(6) && b.best(Side::Sell) == 103);
  CHECK(!b.find(1) && !b.find(2) && !b.find(6));
  check_index(b);

  // Refused operations change nothing: unknown id, duplicate id, nothing remaining, not live.
  const auto before = b.orders(Side::Buy);
  // depth too: orders() would not show an empty level left behind by a refused add.
  const auto bids = b.depth(Side::Buy, 10), asks = b.depth(Side::Sell, 10);
  CHECK(!b.remove(2));
  CHECK(!b.add(resting(3, Side::Buy, 98, 1)));
  Order empty = resting(7, Side::Buy, 98, 1);
  empty.remaining = 0;
  CHECK(!b.add(empty));
  Order received = resting(8, Side::Buy, 98, 1);
  received.state = OrderState::Received;
  CHECK(!b.add(received));
  CHECK(b.orders(Side::Buy) == before && b.size() == 3);
  CHECK(b.depth(Side::Buy, 10) == bids && b.depth(Side::Sell, 10) == asks);
  check_index(b);
}

// Clause 2: FIFO within a level, across adds and a removal from the middle.
template <class B>
void fifo_preserved() {
  B b = test::make_book<B>();
  for (OrderId id : {10, 11, 12, 13}) CHECK(b.add(resting(id, Side::Sell, 200, 1)));
  CHECK(b.add(resting(20, Side::Sell, 199, 1)));  // a better level is listed first
  CHECK(b.remove(11));
  CHECK(b.add(resting(14, Side::Sell, 200, 1)));
  CHECK(b.add(resting(11, Side::Sell, 200, 1)));  // back again: goes to the back
  CHECK(ids(b.orders(Side::Sell)) == (std::vector<OrderId>{20, 10, 12, 13, 14, 11}));
  check_index(b);
}

// The book's own refusals that lob::match and lob::amend_order never reach, since they look at the
// book first. Each gives its event and changes nothing. Then depth's n on the sell side.
template <class B>
void refused_fill_and_amend() {
  B b = test::make_book<B>();
  const EventHeader h{kEventSchemaVersion, 5, 6};
  const auto refused = [&](OrderId id, ClientOrderId client, AccountId account, RejectReason why) {
    return Event{OrderRejected{h, id, client, account, why}};
  };
  CHECK(b.add(resting(1, Side::Sell, 100, 5)) && b.add(resting(2, Side::Sell, 101, 2)));
  const auto orders = b.orders(Side::Sell);
  const auto levels = b.depth(Side::Sell, 5);
  Order sell = resting(8, Side::Sell, 100, 1), dead = resting(9, Side::Buy, 100, 1);
  dead.state = OrderState::Received;
  CHECK(b.fill(sell, h) == refused(8, 8, 1, RejectReason::InvalidState));  // no bids
  CHECK(b.fill(dead, h) == refused(9, 9, 1, RejectReason::InvalidState));
  CHECK(b.amend(7, 100, 1, h) == refused(7, 0, 0, RejectReason::UnknownOrder));
  CHECK(b.orders(Side::Sell) == orders && b.depth(Side::Sell, 5) == levels && b.size() == 2);
  CHECK(b.depth(Side::Sell, 1) == (std::vector<LevelView>{{100, 5, 1}}));
}

// All three clauses on seeded random add/remove streams, checked after every operation against
// a reference model: arrival-ordered resting orders, stable-sorted by price priority.
std::vector<Order> expected_orders(const std::vector<Order>& ref, Side s) {
  std::vector<Order> out;
  std::copy_if(ref.begin(), ref.end(), std::back_inserter(out),
               [s](const Order& o) { return o.side == s; });
  std::stable_sort(out.begin(), out.end(), [s](const Order& a, const Order& b) {
    return s == Side::Buy ? a.price > b.price : a.price < b.price;
  });
  return out;
}
std::vector<LevelView> expected_depth(const std::vector<Order>& by_priority) {
  std::vector<LevelView> out;
  for (const Order& o : by_priority) {
    if (out.empty() || out.back().price != o.price) out.push_back({o.price, 0, 0});
    out.back().quantity += o.remaining;
    ++out.back().count;
  }
  return out;
}
template <class B>
void seeded_streams() {
  for (std::uint64_t seed : {1u, 2u, 3u}) {
    std::fprintf(stderr, "%s seed %llu\n", test::book_name<B>(),
                 static_cast<unsigned long long>(seed));
    std::mt19937_64 rng(seed);  // raw draws with %: std distributions differ between libraries
    B b = test::make_book<B>();
    std::vector<Order> ref;
    OrderId next = 1;
    for (int op = 0; op < 2000; ++op) {
      if (rng() % 5 < 3 || ref.empty()) {
        const Side s = rng() % 2 ? Side::Buy : Side::Sell;
        // Bids 90..99, asks 100..109: the book holds no crossed orders (matching is T04).
        const PriceTicks p = (s == Side::Buy ? 90 : 100) + static_cast<PriceTicks>(rng() % 10);
        const Order o = resting(next++, s, p, 1 + static_cast<Quantity>(rng() % 10));
        CHECK(b.add(o));
        ref.push_back(o);
      } else {
        const OrderId id = 1 + rng() % (next - 1);  // resting or already removed
        const auto it = std::find_if(ref.begin(), ref.end(),
                                     [id](const Order& o) { return o.id == id; });
        const auto removed = b.remove(id);
        CHECK(removed.has_value() == (it != ref.end()));
        if (removed) {
          CHECK(*removed == *it);
          ref.erase(it);
        }
        CHECK(!b.find(id));
      }
      for (Side s : {Side::Buy, Side::Sell}) {
        const auto e = expected_orders(ref, s);
        const auto d = expected_depth(e);
        CHECK(b.orders(s) == e);
        CHECK(b.depth(s, d.size() + 1) == d);
        CHECK(b.best(s) == (d.empty() ? std::nullopt : std::optional{d.front().price}));
      }
      check_index(b);
      CHECK(b.size() == ref.size());
    }
  }
}
template <class B>
void all_cases() {
  best_and_depth_known_book<B>();
  fifo_preserved<B>();
  refused_fill_and_amend<B>();
  seeded_streams<B>();
}
}  // namespace

int main() {
  all_cases<MapBook>();
  all_cases<ArrayBook>();
  return 0;
}
