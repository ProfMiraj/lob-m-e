#pragma once
// Deterministic state hash (T11): one instrument book's core state and its trades, so a replay
// can be compared with the live run. Defined on values, never memory layout or padding: every
// field is widened to 64 bits (two's complement; an enum as its underlying value, a bool as 0 or
// 1) and fed to FNV-1a 64 least significant byte first. So equal states hash equal on every
// platform and compiler. Not a cryptographic hash: it detects divergence, not tampering.
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <span>
#include <type_traits>
#include "lob/risk.hpp"
namespace lob {
class Fnv1a64 {
 public:
  template <class T>
  void operator()(T x) {
    static_assert(std::is_integral_v<T> || std::is_enum_v<T>);
    std::uint64_t v;
    if constexpr (std::is_enum_v<T>)
      v = static_cast<std::uint64_t>(static_cast<std::underlying_type_t<T>>(x));
    else
      v = static_cast<std::uint64_t>(x);
    for (int i = 0; i < 8; ++i, v >>= 8) {
      h_ ^= v & 0xff;
      h_ *= 0x100000001b3;
    }
  }
  std::uint64_t value() const { return h_; }

 private:
  std::uint64_t h_{0xcbf29ce484222325};
};

// A run's trades, for state_hash: how many, and a hash of its own over them in order (header, then
// every field). So a replay of a long log can add them one after another and keep none.
class TradeHash {
 public:
  TradeHash(std::span<const Trade> trades = {}) {
    for (const Trade& t : trades) add(t);
  }
  void add(const Trade& t) {
    // A field added to Trade or EventHeader must be added here.
    static_assert(sizeof(Trade) == 80 && sizeof(EventHeader) == 24);
    ++count_;
    h_(t.header.schema_version);
    h_(t.header.sequence);
    h_(t.header.ingress_ns);
    h_(t.aggressor_id);
    h_(t.resting_id);
    h_(t.aggressor_side);
    h_(t.price);
    h_(t.quantity);
    h_(t.aggressor_remaining);
    h_(t.resting_remaining);
  }
  std::uint64_t count() const { return count_; }
  std::uint64_t value() const { return h_.value(); }

 private:
  std::uint64_t count_{0};
  Fnv1a64 h_;
};

// Hashes, in order: per side (bids, then asks) the levels best first (price, total, count) and
// the resting orders in priority order (order_fields); the halt flag; the accounts by id
// (account_fields); the risk state's live orders by id (account, side, remaining); last_id; the
// number of trades and their own hash (TradeHash). Each list is preceded by its length.
template <OrderBook B>
std::uint64_t state_hash(const B& book, const RiskState& risk, OrderId last_id,
                         const TradeHash& trades) {
  Fnv1a64 h;
  for (Side s : {Side::Buy, Side::Sell}) {
    const auto levels = book.depth(s, std::numeric_limits<std::size_t>::max());
    h(levels.size());
    for (const LevelView& l : levels) {
      h(l.price);
      h(l.quantity);
      h(l.count);
    }
    const auto orders = book.orders(s);
    h(orders.size());
    for (const Order& o : orders) order_fields(o, h);
  }
  h(risk.halted);
  // The risk maps are unordered: sorted by id so iteration order never reaches the hash.
  const std::map<AccountId, AccountRisk> accounts(risk.accounts.begin(), risk.accounts.end());
  h(accounts.size());
  for (const auto& [id, a] : accounts) {
    h(id);
    account_fields(a, h);
  }
  const std::map<OrderId, RiskState::Live> live(risk.live.begin(), risk.live.end());
  h(live.size());
  for (const auto& [id, l] : live) {
    h(id);
    h(l.account);
    h(l.side);
    h(l.remaining);
  }
  h(last_id);
  h(trades.count());
  h(trades.value());
  return h.value();
}
}  // namespace lob
