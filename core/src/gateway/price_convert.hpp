#pragma once
// Edge-only price conversion (design D1): decimal text <-> integer ticks.
// Kept out of core/include on purpose. Integer parsing only, no binary float.
#include <string>
#include <string_view>
#include "lob/types.hpp"
namespace lob::gateway {
enum class PriceError { None, Malformed, OffTick, OutOfRange };
struct PriceResult {
  PriceTicks ticks{0};
  PriceError error{PriceError::None};
};
// Throws std::invalid_argument unless units > 0 and 0 <= scale <= 18.
void check_tick(TickSize tick);
// "355.06" at tick {1, 2} gives 35506. Off-tick prices are rejected, never rounded.
// Accepts [-]digits[.digits] only. Throws std::invalid_argument for an invalid tick.
PriceResult to_ticks(std::string_view text, TickSize tick);
// 35506 at tick {1, 2} gives "355.06". Throws std::overflow_error past the int range.
std::string to_decimal(PriceTicks ticks, TickSize tick);
}  // namespace lob::gateway
