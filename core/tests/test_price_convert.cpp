#include <stdexcept>
#include "check.hpp"
#include "gateway/price_convert.hpp"
using lob::TickSize;
using lob::gateway::PriceError;
using lob::gateway::to_decimal;
using lob::gateway::to_ticks;
namespace {
constexpr TickSize kPenny{1, 2};   // 0.01
constexpr TickSize kNickel{5, 2};  // 0.05
bool ok(const lob::gateway::PriceResult& r, lob::PriceTicks ticks) {
  return r.error == PriceError::None && r.ticks == ticks;
}
bool fails(const lob::gateway::PriceResult& r, PriceError e) { return r.error == e; }
}  // namespace
int main() {
  // Clause 3: GBP 355.06 at tick 0.01 = 35506 ticks, both directions.
  CHECK(ok(to_ticks("355.06", kPenny), 35506));
  CHECK(to_decimal(35506, kPenny) == "355.06");
  CHECK(ok(to_ticks("355.060", kPenny), 35506));  // trailing zero is still on tick
  CHECK(ok(to_ticks("355", kPenny), 35500));
  CHECK(ok(to_ticks("355.05", kNickel), 7101));
  CHECK(to_decimal(7101, kNickel) == "355.05");
  CHECK(ok(to_ticks("-0.05", kPenny), -5));
  CHECK(to_decimal(-5, kPenny) == "-0.05");
  CHECK(ok(to_ticks("42", TickSize{1, 0}), 42));
  CHECK(to_decimal(42, TickSize{1, 0}) == "42");

  // Clause 2: off-tick prices are rejected, never rounded.
  CHECK(fails(to_ticks("100.005", kPenny), PriceError::OffTick));  // half tick (design 01)
  CHECK(fails(to_ticks("355.07", kNickel), PriceError::OffTick));
  CHECK(fails(to_ticks("355.061", kPenny), PriceError::OffTick));

  // Malformed text and out-of-range values are rejected with their own reason.
  for (const char* bad : {"", "-", "abc", "1.2.3", "1e5", " 355.06", "355.06 ", ".5", "5.", "+1", "--1"}) {
    CHECK(fails(to_ticks(bad, kPenny), PriceError::Malformed));
  }
  CHECK(fails(to_ticks("99999999999999999999", kPenny), PriceError::OutOfRange));

  // An invalid tick size is a config error, not a silent default (D4).
  bool threw = false;
  try {
    to_ticks("1", TickSize{0, 2});
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
  return 0;
}
