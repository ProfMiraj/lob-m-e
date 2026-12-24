#pragma once
// Scaffold placeholder for ticket T01. Integer ticks only: no floating point
// in book/matching (design D1). Conversion happens at gateway/display edges.
#include <cstdint>
#include <string_view>
namespace lob {
inline constexpr std::string_view kVersion = "0.1.0-scaffold";
using PriceTicks = std::int64_t;  // count of minimum price steps
using Quantity = std::int64_t;    // integer lots
using OrderId = std::uint64_t;
using Sequence = std::uint64_t;
enum class Side { Buy, Sell };
enum class OrderType { Limit, Market };
enum class TimeInForce { GoodTillCancelled, ImmediateOrCancel, FillOrKill };
struct Instrument {
  std::string_view symbol;
  PriceTicks tick_size_ticks{1};
  Quantity lot_size{1};
};
}  // namespace lob
