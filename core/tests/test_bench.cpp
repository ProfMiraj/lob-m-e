// T18 acceptance: the benchmark harness (core/bench) at a tiny N. No latency value is checked:
// only that the method is recorded, the two latency sections are separate, and a run reproduces.
// CMake builds this file twice (T21): test_bench on Book A, test_bench_b on Book B, where main()
// runs the T21 checks only.
#include <unistd.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include "bench/bench.hpp"
#include "check.hpp"
#include "engine/engine.hpp"
using namespace lob;
namespace fs = std::filesystem;
namespace {
#ifdef LOB_BOOK_B
constexpr bool kBookB = true;
#else
constexpr bool kBookB = false;
#endif
// Only Book A's engine takes a recovered state and a snapshot file (T12). With Book B, which has no
// snapshots, such a call does not compile (engine.hpp).
static_assert(std::is_constructible_v<engine::Engine, Instrument, gateway::CommandRing&, fs::path,
                                      engine::ReportSink, engine::EventSink, engine::State,
                                      fs::path> == !kBookB);
struct TempDir {
  fs::path path = fs::temp_directory_path() / ("lob-bench-" + std::to_string(::getpid()));
  TempDir() {
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
} tmp;

bench::Config tiny(std::string mix = "balanced", std::uint64_t seed = 7) {
  return {mix, seed, 2000, 1, 2, 0, tmp.path};
}
// The text of a JSON object's body: from `"name": {` to its closing brace (no nested objects).
std::string object(const std::string& json, std::string_view name) {
  const auto at = json.find("\"" + std::string(name) + "\": {");
  CHECK(at != std::string::npos);
  return json.substr(at, json.find('}', at) - at);
}
// The integer after `"key": ` in text.
std::int64_t number(const std::string& text, std::string_view key) {
  const auto at = text.find("\"" + std::string(key) + "\": ");
  CHECK(at != std::string::npos);
  return std::strtoll(text.c_str() + at + key.size() + 4, nullptr, 10);
}

// Nearest rank: of 1..1000, p50 is 500, p99.9 is 999. One sample is every percentile.
void percentiles_are_exact() {
  std::vector<std::int64_t> v;
  for (std::int64_t i = 1000; i >= 1; --i) v.push_back(i);
  const auto p = bench::percentiles(v);
  CHECK(p.p50 == 500 && p.p90 == 900 && p.p99 == 990 && p.p99_9 == 999 && p.max == 1000);
  const auto one = bench::percentiles({42});
  CHECK(one.p50 == 42 && one.p99_9 == 42 && one.max == 42);
}

// Clause 1: the method is recorded with every result. Each field is in the JSON's method object
// and is not empty; the person's summary names the seed, mix and commit too.
void method_recorded_with_every_result() {
  const auto r = bench::run(tiny());
  const std::string json = bench::to_json(r);
  const std::string method = object(json, "method");
  for (const char* key :
       {"book", "mix", "seed", "commands", "warmup", "reps", "rate_cmds_per_s", "new_pct",
        "cancel_pct", "amend_pct", "cross_pct", "market_pct", "price_levels", "accounts", "symbols",
        "stream_hash", "clock", "clock_resolution_ns", "percentiles", "cpu", "cores", "os",
        "compiler", "build_type", "flags", "git_sha", "invariants", "log_fsync", "log_dir",
        "pinning", "started_utc"}) {
    const auto at = method.find("\"" + std::string(key) + "\": ");
    if (at == std::string::npos) std::fprintf(stderr, "method field missing: %s\n", key);
    CHECK(at != std::string::npos);
    const std::string_view value = std::string_view(method).substr(at + std::strlen(key) + 4);
    if (value.starts_with("\"\"") || value.starts_with("null"))
      std::fprintf(stderr, "method field empty: %s\n", key);
    CHECK(!value.starts_with("\"\"") && !value.starts_with("null"));
  }
  CHECK(number(method, "seed") == 7 && number(method, "commands") == 2000);
  CHECK(number(method, "warmup") == 1 && number(method, "reps") == 2);
  const std::string text = bench::summary(r);
  CHECK(text.find("seed 7") != std::string::npos);
  CHECK(text.find("mix balanced") != std::string::npos);
  CHECK(text.find("git ") != std::string::npos);
}

// Clause 2: core and end-to-end are two sections, each with its own definition, samples,
// percentiles, throughput and one entry per repetition; never one blended figure.
void core_and_end_to_end_reported_separately() {
  const auto r = bench::run(tiny());
  CHECK(r.core.size() == 2 && r.end_to_end.size() == 2);
  for (const auto& reps : {r.core, r.end_to_end})
    for (const auto& rep : reps) CHECK(rep.latency_ns.size() == 2000 && rep.elapsed_ns > 0);
  const std::string json = bench::to_json(r);
  const auto core_at = json.find("\"core\": {");
  const auto e2e_at = json.find("\"end_to_end\": {");
  CHECK(core_at != std::string::npos && e2e_at != std::string::npos && core_at != e2e_at);
  for (const auto at : {core_at, e2e_at}) {
    const std::string s = json.substr(at, (at == core_at ? e2e_at : json.size()) - at);
    CHECK(s.find("\"definition\": \"") != std::string::npos);
    CHECK(number(s, "samples") == 4000);  // 2 reps x 2000 commands
    const auto p50 = number(s, "p50_ns"), p90 = number(s, "p90_ns"), p99 = number(s, "p99_ns");
    const auto p999 = number(s, "p99_9_ns"), max = number(s, "max_ns");
    CHECK(0 <= p50 && p50 <= p90 && p90 <= p99 && p99 <= p999 && p999 <= max);
    CHECK(number(s, "throughput_cmds_per_s") > 0);
    const auto per_rep = s.find("\"per_rep\": [");
    CHECK(per_rep != std::string::npos);
    std::size_t entries = 0;
    for (auto i = s.find("{\"p50_ns\"", per_rep); i != std::string::npos;
         i = s.find("{\"p50_ns\"", i + 1))
      ++entries;
    CHECK(entries == 2);
  }
}

// Clause 3: seed + mix + N give the same command stream (hash) and the same counts, run after
// run; latencies differ and are not compared. Another seed or mix gives another stream.
void reproducible_from_seed_and_command() {
  const auto a = bench::run(tiny());
  const auto b = bench::run(tiny());
  CHECK(a.stream_hash == b.stream_hash);
  CHECK(a.counts == b.counts);
  CHECK(a.counts.trades > 0 && a.counts.rejects > 0);
  CHECK(a.counts.reports == a.counts.events + a.counts.trades);  // a trade reports to both sides
  const auto ja = bench::to_json(a), jb = bench::to_json(b);
  CHECK(object(ja, "counts") == object(jb, "counts"));
  const auto mix = bench::find_mix("balanced");
  CHECK(mix != nullptr);
  CHECK(bench::stream_hash(bench::generate(*mix, 7, 2000)) == a.stream_hash);
  CHECK(bench::stream_hash(bench::generate(*mix, 8, 2000)) != a.stream_hash);
  CHECK(bench::stream_hash(bench::generate(*bench::find_mix("cancel-heavy"), 7, 2000)) !=
        a.stream_hash);
  for (const auto& m : bench::kMixes) {  // every mix runs and reproduces
    const auto x = bench::run(tiny(std::string(m.name)));
    CHECK(bench::run(tiny(std::string(m.name))).counts == x.counts);
  }
}

// T21 clause 1: for each mix, both books take the same stream and give the same counts. The
// values are pinned, so test_bench and test_bench_b compare with the same ones. Book A gave them
// before the harness could run Book B. A result names its book in the method, the core definition
// and the summary. One repetition: run() itself checks end-to-end against core.
void both_books_give_the_pinned_stream_and_counts() {
  const std::string book = kBookB ? "Book B ArrayBook" : "Book A MapBook";
  struct Pinned {
    std::string_view mix;
    std::uint64_t stream_hash;
    bench::Counts counts;  // events, trades, rejects, reports
  };
  constexpr std::array<Pinned, bench::kMixes.size()> kPinned{{
      {"balanced", 0xcc7e52f8e3d9c3bd, {2506, 437, 492, 2943}},
      {"aggressive", 0x2cf03f0c681ee7f9, {3223, 1005, 539, 4228}},
      {"cancel-heavy", 0xf3a15075ff9b4961, {2061, 46, 62, 2107}},
  }};
  for (const auto& p : kPinned) {
    const auto r = bench::run({std::string(p.mix), 7, 2000, 0, 1, 0, tmp.path});
    CHECK(r.stream_hash == p.stream_hash);
    CHECK(r.counts == p.counts);
    const std::string json = bench::to_json(r);
    CHECK(object(json, "method").find("\"book\": \"" + book + "\"") != std::string::npos);
    CHECK(json.find("match, " + book + ")") != std::string::npos);
    CHECK(bench::summary(r).find(book) != std::string::npos);
  }
}

void bad_config_is_refused() {
  for (const auto& c : {tiny("no-such-mix"), bench::Config{"balanced", 1, 0, 0, 1, 0, tmp.path},
                        bench::Config{"balanced", 1, 10, 0, 0, 0, tmp.path}}) {
    bool threw = false;
    try {
      bench::run(c);
    } catch (const std::invalid_argument&) {
      threw = true;
    }
    CHECK(threw);
  }
}
}  // namespace

int main() {
  both_books_give_the_pinned_stream_and_counts();
  std::puts("bench: each mix gives the stream and counts pinned for both books");
  // The rest tests the harness, the same code for both books. Book B has a level per tick of the
  // wide "BENCH" band, 2 million in all, and under ASan each new book takes seconds.
  if (kBookB) return 0;
  percentiles_are_exact();
  method_recorded_with_every_result();
  core_and_end_to_end_reported_separately();
  reproducible_from_seed_and_command();
  bad_config_is_refused();
  std::puts("bench: method recorded, core and end-to-end separate, runs reproduce");
  return 0;
}
