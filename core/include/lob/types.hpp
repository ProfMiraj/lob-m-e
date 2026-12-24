#pragma once
// Core value types (T01). Integer ticks only: no floating point in book/matching
// (design D1). Conversion happens at gateway/display edges (core/src/gateway).
#include <cstdint>
#include <string>
#include <string_view>
namespace lob {
inline constexpr std::string_view kVersion = "0.1.0-scaffold";
using PriceTicks = std::int64_t;  // count of minimum price steps
using Quantity = std::int64_t;    // integer lots
using OrderId = std::uint64_t;    // engine-assigned
using ClientOrderId = std::uint64_t;
using AccountId = std::uint64_t;
using Sequence = std::uint64_t;
enum class Side { Buy, Sell };
constexpr Side opposite(Side s) { return s == Side::Buy ? Side::Sell : Side::Buy; }
enum class OrderType { Limit, Market };
enum class TimeInForce { GoodTillCancelled, ImmediateOrCancel, FillOrKill };
enum class StpMode { CancelNewest };  // locked: incoming order cancelled, resting stays
// Tick size as an exact decimal: units * 10^-scale, so 0.01 = {1, 2} and 0.05 = {5, 2}.
// Value-initialised {0, 0} is invalid on purpose: conversion rejects it.
struct TickSize {
  std::int64_t units;
  std::int32_t scale;
};
struct PriceBand {
  PriceTicks min_ticks;
  PriceTicks max_ticks;
};
// Enforced by risk checks (T06). Notional is price ticks x lots.
struct RiskLimits {
  Quantity max_order_quantity;
  Quantity max_position;
  std::int64_t max_notional;
  std::int64_t max_orders_per_second;
};
struct Instrument {
  std::string symbol;
  TickSize tick{};
  Quantity lot_size{1};  // units per lot
  PriceBand band{};
  RiskLimits limits{};
  StpMode stp{StpMode::CancelNewest};
};
}  // namespace lob
