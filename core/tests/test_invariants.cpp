// T07: the invariant checker (lob/invariants.hpp) catches each broken invariant. Each case builds
// a bad state on purpose (orders put on the book directly, or events that do not match the book)
// and expects the checker to name the invariant it breaks. Built with LOB_INVARIANTS=1 (CMake).
#include <string_view>
#include <vector>
#include "check.hpp"
#include "lob/invariants.hpp"
using namespace lob;
namespace {
static_assert(kInvariants, "core test targets build with LOB_INVARIANTS=1");

Order live(OrderId id, Side s, PriceTicks p, Quantity q) {
  const NewOrder c{id, 0, id, id, s, OrderType::Limit, TimeInForce::GoodTillCancelled, p, q};
  Order o = to_order(c, id);
  o.state = OrderState::Accepted;
  return o;
}
Event accepted(const Order& o, Sequence seq) {
  return OrderAccepted{{kEventSchemaVersion, seq, 0}, o};
}
bool broke(const char* got, std::string_view name) { return got && std::string_view(got) == name; }

// A book whose depth reports a level total one lot too high.
struct BadDepth : MapBook {
  std::vector<LevelView> depth(Side s, std::size_t n) const {
    auto d = MapBook::depth(s, n);
    if (!d.empty()) ++d.front().quantity;
    return d;
  }
};
// A book whose order index has lost every order.
struct BadIndex : MapBook {
  const Order* find(OrderId) const { return nullptr; }
};

void catches_each_invariant() {
  {  // A good state passes; then a sell resting below the best bid crosses the book.
    MapBook b;
    InvariantChecker c;
    const Order bid = live(1, Side::Buy, 101, 5), ask = live(2, Side::Sell, 100, 5);
    CHECK(b.add(bid) && !c.check(b, 1, {accepted(bid, 1)}));
    CHECK(b.add(ask) && broke(c.check(b, 2, {accepted(ask, 2)}), "uncrossed book"));
  }
  {  // Order 2 arrived after order 1 at the same price, but the book has it first.
    MapBook b;
    InvariantChecker c;
    const Order o1 = live(1, Side::Buy, 100, 5), o2 = live(2, Side::Buy, 100, 5);
    CHECK(b.add(o2) && b.add(o1));
    CHECK(broke(c.check(b, 1, {accepted(o1, 1), accepted(o2, 1)}), "FIFO within a level"));
  }
  {  // The book rests 4 lots of a 5-lot order that no event filled or cancelled.
    MapBook b;
    InvariantChecker c;
    Order o = live(1, Side::Buy, 100, 5);
    const Event e = accepted(o, 1);
    o.remaining = 4;
    CHECK(b.add(o));
    CHECK(broke(c.check(b, 1, {e}), "conservation: traded + cancelled + resting = quantity"));
  }
  {  // An accepted GTC order with no trade or cancel is missing from the book.
    MapBook b;
    InvariantChecker c;
    CHECK(broke(c.check(b, 1, {accepted(live(1, Side::Buy, 100, 5), 1)}),
                "conservation: traded + cancelled + resting = quantity"));
  }
  {  // The book holds an order no event accepted.
    MapBook b;
    InvariantChecker c;
    const Order o1 = live(1, Side::Buy, 100, 5);
    CHECK(b.add(o1) && b.add(live(9, Side::Buy, 99, 5)));
    CHECK(broke(c.check(b, 1, {accepted(o1, 1)}), "index: book, order index and events agree"));
  }
  {  // The order index cannot find a resting order.
    BadIndex b;
    InvariantChecker c;
    const Order o = live(1, Side::Buy, 100, 5);
    CHECK(b.add(o));
    CHECK(broke(c.check(b, 1, {accepted(o, 1)}), "index: book, order index and events agree"));
  }
  {  // A level total that is not the sum of its orders' remaining.
    BadDepth b;
    InvariantChecker c;
    const Order o = live(1, Side::Buy, 100, 5);
    CHECK(b.add(o) && broke(c.check(b, 1, {accepted(o, 1)}), "levels: totals and price order"));
  }
  {  // An event that does not carry its command's sequence; a command with no event.
    MapBook b;
    InvariantChecker c;
    const Order o = live(1, Side::Buy, 100, 5);
    const char* events = "events: one command, one sequence, at least one event";
    CHECK(b.add(o) && broke(c.check(b, 2, {accepted(o, 1)}), events));
    CHECK(broke(InvariantChecker{}.check(MapBook{}, 1, {}), events));
  }
}
}  // namespace

int main() {
  catches_each_invariant();
  return 0;
}
