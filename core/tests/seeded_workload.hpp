#pragma once
// The seeded workload of the replay tests (T10 test_snapshot.cpp, T11 test_replay.cpp): one
// instrument book run as the core will run it, each command's events appended to the log.
#include <cstdint>
#include <filesystem>
#include <limits>
#include <random>
#include <set>
#include <vector>
#include "log/snapshot.hpp"
namespace lob::test {
constexpr auto kBuy = Side::Buy;
constexpr auto kSell = Side::Sell;
constexpr auto kGtc = TimeInForce::GoodTillCancelled;
constexpr std::int64_t kNoLimit = std::numeric_limits<std::int64_t>::max();
constexpr TimestampNs kT0 = 1'800'000'000'000'000'000;

// One instrument book run as the core runs it (lob::Engine, T15, without its thread): lob::submit
// on the state, each command's events appended to the log. One order id per new order, accepted
// or rejected (the reject carries it). Seeded: new orders of 3 accounts (so STP happens) of every
// type and time in force, amends, cancels, expiries, and rejects of every risk check but halt.
struct Engine {
  Instrument ins{"TEST", {1, 2}, 1, {90, 110}, {20, 40, kNoLimit, 50}};
  snapshot::State s;
  eventlog::Writer log;
  std::mt19937_64 rng;
  std::set<std::size_t> kinds;  // event kinds emitted
  std::vector<Trade> trades;    // every trade emitted, in order
  Engine(const std::filesystem::path& f, std::uint64_t seed) : log(f, "TEST"), rng(seed) {}
  std::uint64_t pick(std::uint64_t n) { return rng() % n; }

  void step() {
    const Sequence seq = s.sequence + 1;
    // 100 commands a second against a limit of 50 orders a second per account.
    const TimestampNs at = kT0 + static_cast<TimestampNs>(seq) * 10'000'000;
    // An issued id, or one far past them (UnknownOrder: it must not move last_id).
    const OrderId id = s.last_id && pick(8) ? 1 + pick(s.last_id) : s.last_id + 1000;
    const PriceTicks p = pick(20) ? 93 + static_cast<PriceTicks>(pick(15)) : 120;  // 120: collar
    const Quantity q = static_cast<Quantity>(pick(24));  // 0, and over 20, are rejected
    const Order* resting = s.book.find(id);  // a cancel and an amend come from its owner
    const AccountId owner = resting ? resting->account : 0;
    std::vector<Event> out;
    switch (pick(10)) {
      case 0:
      case 1:
        lob::submit(s.book, s.risk, ins, AmendOrder{seq, at, owner, id, p, q}, s.last_id, out);
        break;
      case 2:
        lob::submit(s.book, s.risk, ins, CancelOrder{seq, at, owner, id}, s.last_id, out);
        break;
      case 3:
        if (auto o = s.book.remove(id)) {  // an expiry: no command makes one yet
          out.push_back(expire(*o, {kEventSchemaVersion, seq, at}));
          s.risk.apply(out.back());
          break;
        }
        [[fallthrough]];
      default: {
        const Side side = pick(2) ? kBuy : kSell;
        const OrderType t = pick(8) ? OrderType::Limit : OrderType::Market;
        const TimeInForce tif = pick(12) == 0  ? TimeInForce::FillOrKill
                                : pick(4) == 0 ? TimeInForce::ImmediateOrCancel
                                               : kGtc;
        const NewOrder c{seq, at, seq, 1 + pick(3), side, t, tif, p, q};
        lob::submit(s.book, s.risk, ins, c, ++s.last_id, out);
      }
    }
    for (const Event& e : out) {
      kinds.insert(e.index());
      if (const auto* t = std::get_if<Trade>(&e)) trades.push_back(*t);
    }
    s.record = log.append(out);
    s.sequence = seq;
  }
};
}  // namespace lob::test
