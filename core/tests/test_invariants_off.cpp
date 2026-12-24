// T07 clause 3: the checker is off unless a target asks for it. CMake builds the tests with
// LOB_INVARIANTS=1; this file takes the define away, as lob_core and the benchmark build have it,
// and shows the checker passes a crossed book: its check is compiled to `return nullptr`.
#undef LOB_INVARIANTS
#include "check.hpp"
#include "lob/invariants.hpp"
using namespace lob;
static_assert(!kInvariants, "LOB_INVARIANTS defaults to off");

int main() {
  MapBook b;
  Order bid = to_order({1, 0, 1, 1, Side::Buy, OrderType::Limit, TimeInForce::GoodTillCancelled,
                        101, 5}, 1);
  Order ask = to_order({2, 0, 2, 2, Side::Sell, OrderType::Limit, TimeInForce::GoodTillCancelled,
                        100, 5}, 2);
  bid.state = ask.state = OrderState::Accepted;
  CHECK(b.add(bid) && b.add(ask));  // crossed, and no event accepted either order
  CHECK(InvariantChecker{}.check(b, 1, {}) == nullptr);
  return 0;
}
