#include "gateway/price_convert.hpp"
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
namespace lob::gateway {
namespace {
void check_tick(TickSize tick) {
  // scale <= 18 keeps every on-scale digit inside int64.
  if (tick.units <= 0 || tick.scale < 0 || tick.scale > 18) {
    throw std::invalid_argument("invalid tick size");
  }
}
bool all_digits(std::string_view s) {
  for (const char c : s) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}
}  // namespace

PriceResult to_ticks(std::string_view text, TickSize tick) {
  check_tick(tick);
  const bool negative = !text.empty() && text.front() == '-';
  if (negative) text.remove_prefix(1);
  const auto dot = text.find('.');
  const std::string_view whole = text.substr(0, dot);
  const std::string_view frac = dot == std::string_view::npos ? std::string_view{} : text.substr(dot + 1);
  if (whole.empty() || !all_digits(whole) || !all_digits(frac) ||
      (dot != std::string_view::npos && frac.empty())) {
    return {0, PriceError::Malformed};
  }
  const auto scale = static_cast<std::size_t>(tick.scale);
  // A non-zero digit finer than the tick's scale is off tick.
  for (std::size_t i = scale; i < frac.size(); ++i) {
    if (frac[i] != '0') return {0, PriceError::OffTick};
  }
  // value counts 10^-scale units: whole digits, then exactly `scale` fraction digits.
  std::int64_t value = 0;
  const auto push = [&value](int digit) {
    if (value > (std::numeric_limits<std::int64_t>::max() - digit) / 10) return false;
    value = value * 10 + digit;
    return true;
  };
  for (const char c : whole) {
    if (!push(c - '0')) return {0, PriceError::OutOfRange};
  }
  for (std::size_t i = 0; i < scale; ++i) {
    if (!push(i < frac.size() ? frac[i] - '0' : 0)) return {0, PriceError::OutOfRange};
  }
  if (value % tick.units != 0) return {0, PriceError::OffTick};
  const PriceTicks ticks = value / tick.units;
  return {negative ? -ticks : ticks, PriceError::None};
}

std::string to_decimal(PriceTicks ticks, TickSize tick) {
  check_tick(tick);
  // Unsigned magnitude, so the most negative int64 does not overflow on negation.
  const std::uint64_t magnitude =
      ticks < 0 ? 0 - static_cast<std::uint64_t>(ticks) : static_cast<std::uint64_t>(ticks);
  const auto units = static_cast<std::uint64_t>(tick.units);
  if (magnitude > std::numeric_limits<std::uint64_t>::max() / units) {
    throw std::overflow_error("price out of range");
  }
  std::string digits = std::to_string(magnitude * units);
  const auto scale = static_cast<std::size_t>(tick.scale);
  if (scale > 0) {
    if (digits.size() <= scale) digits.insert(0, scale + 1 - digits.size(), '0');
    digits.insert(digits.size() - scale, 1, '.');
  }
  return ticks < 0 ? "-" + digits : digits;
}
}  // namespace lob::gateway
