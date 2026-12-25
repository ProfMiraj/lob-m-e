// T07 property test: seeded random command streams through the core's command path (lob::submit:
// risk checks, then match, cancel or amend, with STP) and the invariant checker
// (lob/invariants.hpp) after every command. T20: each seed runs on Book A, then on Book B (its band
// the instrument's), and both runs must give the same counts.
// Usage: test_property [commands [seed...]]. The ctest run is the default: 3000 commands for each
// of seeds 1, 2, 3. CI's property-long job runs 100000 commands per seed. A broken invariant
// prints its seed and command index and exits 1; `test_property <commands> <seed>` replays it.
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <utility>
#include <vector>
#include "books.hpp"
#include "check.hpp"
#include "lob/invariants.hpp"
#include "lob/risk.hpp"
#include "stream.hpp"
using namespace lob;
// The checker is this test's oracle: without the switch it would check nothing and still pass.
static_assert(kInvariants, "core test targets build with LOB_INVARIANTS=1");
namespace {
constexpr std::int64_t kNoLimit = std::numeric_limits<std::int64_t>::max();

struct Stats {
  std::uint64_t events = 0, trades = 0, stp = 0, rejects = 0;
  std::size_t resting = 0;
  bool operator==(const Stats&) const = default;
};

// The command mix is stream.hpp's (shared with the differential test, T08).
template <class B>
Stats run(std::uint64_t seed, std::uint64_t commands) {
  const Instrument ins{"TEST", {1, 2}, 1, {90, 110}, {kNoLimit, kNoLimit, kNoLimit, kNoLimit}};
  B book = test::make_book<B>(ins.band);
  RiskState risk;
  InvariantChecker invariants;
  test::Stream stream(seed);
  Stats st;
  for (Sequence seq = 1; seq <= commands; ++seq) {
    std::vector<Event> out;
    std::visit([&](const auto& c) { submit(book, risk, ins, c, stream.last_id(), out); },
               stream.next(seq, book));
    if (const char* broken = invariants.check(book, seq, out)) {
      std::fprintf(stderr, "FAILED %s seed %" PRIu64 " command %" PRIu64 ": %s\n",
                   test::book_name<B>(), seed, seq, broken);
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
    const Stats& st = stats.emplace_back(run<MapBook>(seed, commands));
    const Stats b = run<ArrayBook>(seed, commands);
    for (const auto& [book, x] : {std::pair{test::book_name<MapBook>(), st},
                                  std::pair{test::book_name<ArrayBook>(), b}})
      std::printf("seed %" PRIu64 " %s: %" PRIu64 " commands, %" PRIu64 " events, %" PRIu64
                  " trades, %" PRIu64 " STP cancels, %" PRIu64 " rejects, %zu resting: "
                  "invariants held after every command\n",
                  seed, book, commands, x.events, x.trades, x.stp, x.rejects, x.resting);
    CHECK(b == st);  // the same stream on either book: the same counts
  }
  // A seed replays: the same seed gives the same run.
  CHECK(run<MapBook>(seeds.front(), commands) == stats.front());
  return 0;
}
