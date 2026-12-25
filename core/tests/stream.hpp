#pragma once
// The seeded command stream of the property test (T07) and the differential test (T08).
// Order ids are issued densely from 1, one per NewOrder (a rejected one too); command i has
// sequence i and ingress time 1000 + i * step_ns. Four accounts trade, so STP cuts in often. Buys
// are priced 89..102 and sells 98..111, so the book builds depth and the two overlap and cross; 89
// and 111 are one tick outside the band (90..110) and are rejected PriceCollar. Of new orders, 1 in
// 8 is a market order and 1 in 8 is FOK (rejected UnsupportedTimeInForce). Cancel and amend pick a
// resting order 4 times in 5, with its account. Otherwise they pick any account and any id from 0
// to one past the last issued: unknown, already terminal, or now and then a resting order, mostly
// of another account (T40). Half the amends keep the price.
// The stream uses only the raw output of std::mt19937_64, never a std:: distribution (those differ
// between standard libraries), so it depends only on the seed and the code.
#include <cstdint>
#include <random>
#include "lob/book.hpp"
namespace lob::test {
class Stream {
 public:
  explicit Stream(std::uint64_t seed, TimestampNs step_ns = 1) : rng_(seed), step_ns_(step_ns) {}
  // The last id issued: after next() returns a NewOrder, the id that order gets.
  OrderId last_id() const { return last_id_; }
  // Command `seq`. Cancel and amend targets are picked from `book`, the core's book so far.
  template <OrderBook B>
  Command next(Sequence seq, const B& book) {
    const TimestampNs at = 1000 + static_cast<TimestampNs>(seq) * step_ns_;
    // Braced lists below evaluate left to right, so the draw order is fixed.
    if (const auto kind = pick(4); kind < 2) {
      const Side side = pick(2) ? Side::Buy : Side::Sell;
      const auto t = pick(8);
      ++last_id_;
      return NewOrder{seq, at, seq, 1 + pick(4), side,
                      pick(8) ? OrderType::Limit : OrderType::Market,
                      t == 0 ? TimeInForce::FillOrKill
                      : t == 1 ? TimeInForce::ImmediateOrCancel
                               : TimeInForce::GoodTillCancelled,
                      price(side), static_cast<Quantity>(1 + pick(10))};
    } else {
      Order o{};  // the target
      o.id = pick(last_id_ + 2);
      o.account = 1 + pick(4);
      o.side = pick(2) ? Side::Buy : Side::Sell;
      if (pick(5)) {
        const auto resting = book.orders(o.side);
        if (!resting.empty()) o = resting[pick(resting.size())];
      }
      if (kind == 2) return CancelOrder{seq, at, o.account, o.id};
      return AmendOrder{seq, at, o.account, o.id, pick(2) ? o.price : price(o.side),
                        static_cast<Quantity>(1 + pick(12))};
    }
  }

 private:
  std::uint64_t pick(std::uint64_t n) { return rng_() % n; }
  PriceTicks price(Side s) { return static_cast<PriceTicks>((s == Side::Buy ? 89 : 98) + pick(14)); }
  std::mt19937_64 rng_;  // its output is fixed by the standard; distributions are not
  TimestampNs step_ns_;
  OrderId last_id_ = 0;
};
}  // namespace lob::test
