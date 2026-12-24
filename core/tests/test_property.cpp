// T07 property test: seeded random command streams through the core's command path (lob::submit:
// risk checks, then match, cancel or amend, with STP) over Book A, and the invariant checker
// (lob/invariants.hpp) after every command.
// Usage: test_property [commands [seed...]]. The ctest run is the default: 3000 commands for each
// of seeds 1, 2, 3. CI's property-long job runs 100000 commands per seed. A broken invariant
// prints its seed and command index and exits 1; `test_property <commands> <seed>` replays it.
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>
#include <vector>
#include "check.hpp"
#include "lob/invariants.hpp"
#include "lob/risk.hpp"
using namespace lob;
namespace {
constexpr std::int64_t kNoLimit = std::numeric_limits<std::int64_t>::max();

struct Stats {
  std::uint64_t events = 0, trades = 0, stp = 0, rejects = 0;
  std::size_t resting = 0;
  bool operator==(const Stats&) const = default;
};

// Order ids are issued densely from 1, one per NewOrder (a rejected one too); command i has
// sequence i. Four accounts trade, so STP cuts in often. Buys are priced 89..102 and sells
// 98..111, so the book builds depth and the two overlap and cross; 89 and 111 are one tick
// outside the band (90..110) and are rejected PriceCollar. Of new orders, 1 in 8 is a market
// order and 1 in 8 is FOK (rejected UnsupportedTimeInForce). Cancel and amend pick a resting
// order 4 times in 5, otherwise any id from 0 to one past the last issued (unknown or already
// terminal); half the amends keep the price.
Stats run(std::uint64_t seed, std::uint64_t commands) {
  std::mt19937_64 rng(seed);  // its output is fixed by the standard; distributions are not
  const auto pick = [&](std::uint64_t n) { return rng() % n; };
  const auto price = [&](Side s) {
    return static_cast<PriceTicks>((s == Side::Buy ? 89 : 98) + pick(14));
  };
  const Instrument ins{"TEST", {1, 2}, 1, {90, 110}, {kNoLimit, kNoLimit, kNoLimit, kNoLimit}};
  MapBook book;
  RiskState risk;
  InvariantChecker invariants;
  OrderId last_id = 0;
  Stats st;
  for (Sequence seq = 1; seq <= commands; ++seq) {
    const TimestampNs at = 1000 + static_cast<TimestampNs>(seq);
    std::vector<Event> out;
    if (const auto kind = pick(4); kind < 2) {
      const Side side = pick(2) ? Side::Buy : Side::Sell;
      const auto t = pick(8);
      const NewOrder c{seq, at, seq, 1 + pick(4), side,
                       pick(8) ? OrderType::Limit : OrderType::Market,
                       t == 0 ? TimeInForce::FillOrKill
                       : t == 1 ? TimeInForce::ImmediateOrCancel
                                : TimeInForce::GoodTillCancelled,
                       price(side), static_cast<Quantity>(1 + pick(10))};
      submit(book, risk, ins, c, ++last_id, out);
    } else {
      Order o{};  // the target
      o.id = pick(last_id + 2);
      o.account = 1 + pick(4);
      o.side = pick(2) ? Side::Buy : Side::Sell;
      if (pick(5)) {
        const auto resting = book.orders(o.side);
        if (!resting.empty()) o = resting[pick(resting.size())];
      }
      if (kind == 2)
        submit(book, risk, ins, CancelOrder{seq, at, o.account, o.id}, last_id, out);
      else
        submit(book, risk, ins,
               AmendOrder{seq, at, o.account, o.id, pick(2) ? o.price : price(o.side),
                          static_cast<Quantity>(1 + pick(12))},
               last_id, out);
    }
    if (const char* broken = invariants.check(book, seq, out)) {
      std::fprintf(stderr, "FAILED seed %" PRIu64 " command %" PRIu64 ": %s\n", seed, seq, broken);
      std::fprintf(stderr, "replay: test_property %" PRIu64 " %" PRIu64 "\n", commands, seed);
      std::exit(1);
    }
    for (const Event& e : out) {
      ++st.events;
      st.trades += std::holds_alternative<Trade>(e);
      st.rejects += std::holds_alternative<OrderRejected>(e);
      if (const auto* x = std::get_if<OrderCancelled>(&e))
        st.stp += x->reason == RejectReason::SelfTradePrevention;
    }
  }
  st.resting = book.size();
  return st;
}
}  // namespace

int main(int argc, char** argv) {
  const std::uint64_t commands = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 3000;
  std::vector<std::uint64_t> seeds{1, 2, 3};
  if (argc > 2) seeds.assign(argc - 2, 0);
  for (int i = 2; i < argc; ++i) seeds[i - 2] = std::strtoull(argv[i], nullptr, 10);
  CHECK(commands > 0);
  std::vector<Stats> stats;
  for (const std::uint64_t seed : seeds) {
    const Stats& st = stats.emplace_back(run(seed, commands));
    std::printf("seed %" PRIu64 ": %" PRIu64 " commands, %" PRIu64 " events, %" PRIu64
                " trades, %" PRIu64 " STP cancels, %" PRIu64 " rejects, %zu resting: invariants "
                "held after every command\n",
                seed, commands, st.events, st.trades, st.stp, st.rejects, st.resting);
  }
  // A seed replays: the same seed gives the same run.
  CHECK(run(seeds.front(), commands) == stats.front());
  return 0;
}
