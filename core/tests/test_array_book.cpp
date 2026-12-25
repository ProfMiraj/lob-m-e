// T20 acceptance: Book B (lob::ArrayBook) behind the same interface as Book A. Clause 1 is the
// static_assert below plus the scenario tests (test_book, test_matching, test_cancel_amend,
// test_risk), which run every scenario on both books; clause 3 is test_differential. This file is
// clause 2, the band: its lowest and highest ticks, one tick outside, and the empty-level scan
// that finds the next best price after the best level empties.
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "check.hpp"
#include "lob/array_book.hpp"
#include "lob/matching.hpp"
using namespace lob;
// Clause 1: the same interface as Book A, so lob::match, lob::submit and the checker take it as is.
static_assert(OrderBook<ArrayBook>);
static_assert(!std::is_copy_constructible_v<ArrayBook> && !std::is_copy_assignable_v<ArrayBook>);
static_assert(!std::is_default_constructible_v<ArrayBook>);  // it needs the instrument's band
namespace {
constexpr auto kBuy = Side::Buy;
constexpr auto kSell = Side::Sell;
constexpr PriceBand kBand{90, 110};

Order resting(OrderId id, Side side, PriceTicks price, Quantity qty) {
  Order o = to_order({id, 0, id, id, side, OrderType::Limit, TimeInForce::GoodTillCancelled, price,
                      qty},
                     id);
  o.state = OrderState::Accepted;
  return o;
}
struct Snapshot {
  std::vector<Order> bids, asks;
  std::vector<LevelView> bid_levels, ask_levels;
  std::size_t size;
  bool operator==(const Snapshot&) const = default;
};
Snapshot snapshot(const ArrayBook& b) {
  return {b.orders(kBuy), b.orders(kSell), b.depth(kBuy, 100), b.depth(kSell, 100), b.size()};
}

// The band's lowest and highest ticks rest on either side; one tick outside is refused and
// changes nothing.
void band_edges() {
  ArrayBook b(kBand);
  CHECK(b.add(resting(1, kBuy, 90, 1)));    // lowest tick
  CHECK(b.add(resting(2, kBuy, 110, 2)));   // highest tick
  CHECK(b.add(resting(3, kSell, 110, 3)));
  CHECK(b.add(resting(4, kSell, 90, 4)));
  CHECK(b.best(kBuy) == 110 && b.best(kSell) == 90);
  CHECK(b.front(kBuy)->id == 2 && b.front(kSell)->id == 4);
  CHECK(b.depth(kBuy, 5) == (std::vector<LevelView>{{110, 2, 1}, {90, 1, 1}}));
  CHECK(b.depth(kSell, 5) == (std::vector<LevelView>{{90, 4, 1}, {110, 3, 1}}));

  const Snapshot before = snapshot(b);
  for (const Side s : {kBuy, kSell})
    for (const PriceTicks p : {PriceTicks{89}, PriceTicks{111}}) CHECK(!b.add(resting(9, s, p, 1)));
  CHECK(!b.find(9) && snapshot(b) == before);

  // Amend: to one tick outside is rejected PriceCollar (the core's band reason) and changes
  // nothing; to the other edge it moves.
  const EventHeader h{kEventSchemaVersion, 7, 7};
  for (const PriceTicks p : {PriceTicks{89}, PriceTicks{111}}) {
    const Event e = b.amend(1, p, 1, h);
    const auto* r = std::get_if<OrderRejected>(&e);
    CHECK(r && r->order_id == 1 && r->client_id == 1 && r->account == 1 &&
          r->reason == RejectReason::PriceCollar && r->header == h);
    CHECK(snapshot(b) == before);
  }
  CHECK(std::holds_alternative<OrderAmended>(b.amend(1, 110, 1, h)));  // to the back of 110
  CHECK(b.depth(kBuy, 5) == (std::vector<LevelView>{{110, 3, 2}}) && b.front(kBuy)->id == 2);

  // Off again, both bids from 110, the asks from 110 and 90: each side empties.
  for (const OrderId id : {2, 1, 3, 4}) CHECK(b.remove(id));
  CHECK(!b.best(kBuy) && !b.best(kSell) && !b.front(kBuy) && !b.front(kSell) && b.size() == 0);
  CHECK(b.depth(kBuy, 5).empty() && b.depth(kSell, 5).empty());

  // A one-tick band: the lowest tick is the highest.
  ArrayBook one({100, 100});
  CHECK(one.add(resting(1, kBuy, 100, 1)) && one.add(resting(2, kSell, 100, 1)));
  CHECK(!one.add(resting(3, kBuy, 99, 1)) && !one.add(resting(4, kSell, 101, 1)));
  CHECK(one.best(kBuy) == 100 && one.best(kSell) == 100 && one.size() == 2);
  CHECK(one.remove(1) && one.remove(2) && !one.best(kBuy) && !one.best(kSell));

  // A band with no ticks, or too wide to index, is refused at construction.
  bool empty_refused = false, wide_refused = false;
  try {
    ArrayBook bad({110, 90});
  } catch (const std::invalid_argument&) {
    empty_refused = true;
  }
  try {
    ArrayBook bad({std::numeric_limits<PriceTicks>::min(), std::numeric_limits<PriceTicks>::max()});
  } catch (const std::invalid_argument&) {
    wide_refused = true;
  }
  CHECK(empty_refused && wide_refused);
}

// The empty-level scan: when the best level empties (here by remove or fill) and the side still
// holds orders, best moves to the next level holding orders, over the empty ones between. A side
// with no orders left has no best, without a scan. Emptying any other level leaves best as it is.
void best_after_top_level_empties() {
  ArrayBook b(kBand);
  CHECK(b.add(resting(1, kBuy, 108, 1)));
  CHECK(b.add(resting(2, kBuy, 100, 1)));
  CHECK(b.add(resting(3, kBuy, 91, 1)));
  CHECK(b.add(resting(4, kBuy, 100, 1)));
  CHECK(b.best(kBuy) == 108);
  CHECK(b.remove(3) && b.best(kBuy) == 108);  // a worse level empties: best stays
  CHECK(b.remove(1) && b.best(kBuy) == 100);  // over 107..101
  CHECK(b.remove(2) && b.best(kBuy) == 100 && b.front(kBuy)->id == 4);  // level not empty yet
  CHECK(b.remove(4) && !b.best(kBuy) && !b.front(kBuy));                // side empty: none
  CHECK(b.add(resting(5, kBuy, 95, 1)) && b.best(kBuy) == 95);         // a new best after empty

  // Through fill, the path lob::match takes: a buy sweeps asks at 101, 105 and 110.
  CHECK(b.add(resting(6, kSell, 110, 3)));
  CHECK(b.add(resting(7, kSell, 101, 2)));
  CHECK(b.add(resting(8, kSell, 105, 1)));
  std::vector<Event> out;
  match(b, {9, 9, 9, 9, kBuy, OrderType::Limit, TimeInForce::GoodTillCancelled, 110, 4}, 9, out);
  CHECK(out.size() == 4 && b.best(kSell) == 110 && b.front(kSell)->id == 6);  // 101, 105 emptied
  CHECK(b.depth(kSell, 5) == (std::vector<LevelView>{{110, 2, 1}}));
  out.clear();
  match(b, {10, 10, 10, 10, kBuy, OrderType::Market, TimeInForce::ImmediateOrCancel, 0, 5}, 10,
        out);
  CHECK(!b.best(kSell) && !b.front(kSell) && b.depth(kSell, 5).empty());  // side empty: none
  CHECK(std::holds_alternative<OrderCancelled>(out.back()));              // 3 lots unfilled
  CHECK(b.best(kBuy) == 95 && b.size() == 1);

  // Moved: the order index still points into the moved levels.
  ArrayBook moved = std::move(b);
  CHECK(moved.find(5) && moved.remove(5) && !moved.best(kBuy) && moved.size() == 0);
}

// A side that empties has no next best level, so nothing is scanned, however wide the band is. Each
// cycle empties each side by remove, by an amend that moves its only order, and by fill, with its
// best price up to a whole band away from the scan's end. A scan to that end each time would visit
// 750 billion levels and run far past this test's TIMEOUT (CMakeLists.txt). No clock is read.
void emptied_side_is_not_scanned() {
  ArrayBook b({1, 1'000'000});
  const EventHeader h{kEventSchemaVersion, 1, 1};
  for (int cycle = 0; cycle < 125'000; ++cycle) {
    for (const Side s : {kBuy, kSell}) {
      const PriceTicks better = s == kBuy ? 1'000'000 : 1;
      const PriceTicks worse = s == kBuy ? 999'999 : 2;
      const auto fill_one = [&] {
        Order taker = resting(9, opposite(s), better, 1);
        return std::holds_alternative<Trade>(b.fill(taker, h));
      };
      CHECK(b.add(resting(1, s, better, 1)) && b.best(s) == better);
      CHECK(b.add(resting(4, s, better, 1)) && !b.add(resting(4, s, better, 1)));  // two at a level
      CHECK(b.remove(4) && b.best(s) == better);
      CHECK(b.remove(1) && !b.best(s) && !b.front(s));                 // empty by remove
      CHECK(b.add(resting(2, s, worse, 1)) && b.best(s) == worse);     // full again, worse price
      CHECK(b.add(resting(3, s, better, 1)) && b.best(s) == better);
      CHECK(fill_one() && b.best(s) == worse && b.front(s)->id == 2);  // not empty: the scan
      CHECK(std::holds_alternative<OrderAmended>(b.amend(2, better, 1, h)));  // empty by amend,
      CHECK(b.best(s) == better && b.front(s)->id == 2);                      // full again, better
      CHECK(b.add(resting(5, s, better, 1)) && fill_one() && b.best(s) == better);  // two at a level
      CHECK(fill_one() && !b.best(s) && !b.front(s));                  // empty by fill
    }
  }
  CHECK(b.size() == 0);
}

// Without lob::submit's band check (PriceCollar), a GTC limit priced outside the band that Book B
// cannot rest is not lost unseen: lob::execute cancels its remainder.
void outside_band_remainder_cancelled() {
  ArrayBook b(kBand);
  std::vector<Event> out;
  match(b, {1, 1, 1, 1, kSell, OrderType::Limit, TimeInForce::GoodTillCancelled, 111, 5}, 1, out);
  const auto* x = out.size() == 2 ? std::get_if<OrderCancelled>(&out[1]) : nullptr;
  CHECK(x && x->order_id == 1 && x->remaining == 5 && b.size() == 0);
}
}  // namespace

int main() {
  band_edges();
  best_after_top_level_empties();
  emptied_side_is_not_scanned();
  outside_band_remainder_cancelled();
  return 0;
}
