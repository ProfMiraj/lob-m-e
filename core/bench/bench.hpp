#pragma once
// T18 benchmark harness (design-doc/01 8): a seeded workload generator, then core latency
// (lob::submit on the book) and end-to-end latency (gateway push to the execution report released
// after the log commit, through the real Engine), each with its own percentiles and throughput.
// The book is Book A in lob_bench and Book B in lob_bench_b, fixed at compile time (engine.hpp).
// Separate from live metrics (design-doc/02): it runs its own book, ring, engine and log.
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "lob/model.hpp"
namespace lob::bench {
// A named order-flow mix, in percent. Amends are the rest: 100 - new_pct - cancel_pct.
struct Mix {
  std::string_view name;
  int new_pct;     // of commands: new orders
  int cancel_pct;  // of commands: cancels
  int cross_pct;   // of new orders: priced through the far side (they trade if it has depth)
  int market_pct;  // of new orders: market IOC
};
inline constexpr std::array<Mix, 3> kMixes{{
    {"balanced", 50, 30, 30, 5},
    {"aggressive", 70, 20, 70, 20},  // crossing-heavy
    {"cancel-heavy", 35, 60, 10, 2},
}};
// The generator's fixed shape, recorded with every result.
inline constexpr PriceTicks kMid = 10'000;  // 100.00 at tick 0.01
inline constexpr PriceTicks kLevels = 20;   // prices kMid +- 1..kLevels
inline constexpr AccountId kAccounts = 8;   // few accounts, so STP cuts in
inline constexpr std::uint64_t kWindow = 256;  // cancels and amends pick among the newest 256
inline constexpr Quantity kMaxLots = 10;       // order and amend quantity 1..kMaxLots
Instrument instrument();                       // "BENCH": tick 0.01, wide band, no risk limits
const Mix* find_mix(std::string_view name);    // nullptr if unknown

// The command stream: a pure function of (mix, seed, n). Sequences are 1..n, ingress time 0
// (the gateway stamps its own). Order ids are those the core issues: 1, 2, 3... per NewOrder.
std::vector<Command> generate(const Mix& mix, std::uint64_t seed, std::size_t n);
// FNV-1a over every field of every command (not the bytes: a variant has padding).
std::uint64_t stream_hash(std::span<const Command> commands);

// Exact percentiles, nearest rank over the sorted samples.
struct Percentiles {
  std::int64_t p50, p90, p99, p99_9, max;
};
Percentiles percentiles(std::vector<std::int64_t> samples);

struct Config {
  std::string mix{"balanced"};
  std::uint64_t seed{1};
  std::size_t commands{100'000};
  int warmup{1};  // repetitions run first and discarded
  int reps{5};    // measured repetitions
  std::uint64_t rate{0};  // offered commands/s, end-to-end path; 0 = as fast as the ring takes
  std::filesystem::path log_dir;  // empty: eventlog::default_dir()
};
// Identical in every repetition, core and end-to-end, or run() throws.
struct Counts {
  std::uint64_t events, trades, rejects, reports;
  bool operator==(const Counts&) const = default;
};
struct Rep {
  std::vector<std::int64_t> latency_ns;  // one per command
  std::int64_t elapsed_ns;
};
struct Result {
  Config config;
  Mix mix;
  std::uint64_t stream_hash;
  Counts counts;
  std::vector<Rep> core, end_to_end;  // measured repetitions only
  std::string started_utc;
  std::int64_t clock_resolution_ns;  // smallest step seen between two steady_clock reads
};
// Throws std::invalid_argument for an unknown mix or zero commands or reps, std::runtime_error
// if a repetition's counts differ from the first's or a command gets no report.
Result run(const Config& config);
std::string to_json(const Result& result);  // method, counts, core, end_to_end
std::string summary(const Result& result);  // a few lines for a person
}  // namespace lob::bench
