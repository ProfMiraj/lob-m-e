// T11 acceptance: replay and determinism proof (core/src/log/replay.hpp, lob/state_hash.hpp, the
// lob_replay CLI). "Clause N" is issue #11's Nth acceptance criterion. Logs and snapshots live in
// one temp directory, removed at exit (also after a failed CHECK); the clause 2 report stays in
// the build directory as the artefact.
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <span>
#include <string>
#include <vector>
#include "check.hpp"
#include "lob/market_data.hpp"
#include "lob/state_hash.hpp"
#include "log/replay.hpp"
#include "seeded_workload.hpp"
using namespace lob;
using namespace lob::test;
namespace fs = std::filesystem;
namespace {
constexpr std::uint64_t kSeeds = 10;
constexpr std::uint64_t kCommands = 1000;

struct TempDir {
  fs::path path = fs::temp_directory_path() / ("lob-replay-" + std::to_string(::getpid()));
  TempDir() {
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
} tmp;

// One seeded run: its log, a snapshot taken mid-run, and the live state's hash and position.
struct Run {
  fs::path log, snap;
  std::uint64_t live;  // state_hash of the live state and every trade it emitted
  std::uint64_t record;
  Sequence sequence;
  std::vector<Trade> trades;
};
Run workload(std::uint64_t seed) {
  const std::string name = (tmp.path / ("seed" + std::to_string(seed))).string();
  Run r{name + ".log", name + ".snap", 0, 0, 0, {}};
  fs::remove(r.log);  // a run of the same seed again starts a new log
  Engine e(r.log, seed);
  const std::uint64_t at = 1 + e.pick(kCommands - 1);  // commands before the snapshot: 1..999
  for (std::uint64_t i = 0; i < kCommands; ++i) {
    if (i == at) {
      e.log.commit();
      snapshot::write(r.snap, e.s, e.log, seed);
    }
    e.step();
  }
  e.log.commit();
  r.live = state_hash(e.s.book, e.s.risk, e.s.last_id, std::span<const Trade>(e.trades));
  r.record = e.s.record;
  r.sequence = e.s.sequence;
  r.trades = e.trades;
  return r;
}

std::string hex(std::uint64_t h) {
  char b[17];
  std::snprintf(b, sizeof b, "%016" PRIx64, h);
  return b;
}

// Clause 1: on 10 seeded runs of 1000 commands, the hash of the replayed state equals the live
// hash, replaying from record 1 and from a mid-run snapshot; and the seeds give 10 hashes. A replay
// keeps the last trades only, however long the log is.
void replay_hash_equals_live_hash() {
  std::set<std::uint64_t> hashes;
  std::size_t most = 0;
  for (std::uint64_t seed = 1; seed <= kSeeds; ++seed) {
    const Run r = workload(seed);
    const replay::Result full = replay::run(r.log);
    CHECK(full.start == 0 && full.records == r.record && full.state.record == r.record &&
          full.state.sequence == r.sequence && full.first_sequence == 1 &&
          full.last_sequence == r.sequence);
    CHECK(replay::hash(full) == r.live);
    const replay::Result mid = replay::run(r.log, r.snap);
    CHECK(mid.start > 0 && mid.start < r.record && mid.state.record == r.record);
    CHECK(replay::hash(mid) == r.live);
    CHECK(full.trades.count() == r.trades.size() && mid.last_trades == full.last_trades);
    CHECK(full.last_trades.size() == std::min(r.trades.size(), md::kTapeLength));
    CHECK(std::equal(full.last_trades.rbegin(), full.last_trades.rend(), r.trades.rbegin()));
    hashes.insert(r.live);
    most = std::max(most, r.trades.size());
  }
  CHECK(hashes.size() == kSeeds);
  CHECK(most > md::kTapeLength);  // so some trades were dropped
}

// Clause 1, the hash is not trivially constant: one lot more on one resting order (each side),
// on one trade, or on one account's position, one more on last_id or a live order's remaining,
// or the halt flag changes it; undoing the change restores it.
void hash_covers_every_part() {
  Run r = workload(kSeeds + 1);
  replay::Result x = replay::run(r.log);
  const auto changed = [&] {
    return state_hash(x.state.book, x.state.risk, x.state.last_id,
                      std::span<const Trade>(r.trades)) != r.live;
  };
  CHECK(!changed());
  MapBook& book = x.state.book;
  for (Side side : {kBuy, kSell}) {
    const auto orders = book.orders(side);
    CHECK(!orders.empty());
    // The last order in priority is last at its level: off and back on keeps its place.
    const auto resize = [&](Quantity d) {
      Order o = *book.remove(orders.back().id);
      o.quantity += d;
      o.remaining += d;
      CHECK(book.add(o));
    };
    resize(1);
    CHECK(changed());
    resize(-1);
    CHECK(!changed());
  }
  CHECK(!r.trades.empty() && !x.state.risk.accounts.empty() && !x.state.risk.live.empty());
  const auto bump = [&](auto& v) {
    ++v;
    CHECK(changed());
    --v;
    CHECK(!changed());
  };
  bump(r.trades.back().quantity);
  bump(x.state.risk.accounts.begin()->second.position);
  bump(x.state.risk.live.begin()->second.remaining);
  bump(x.state.last_id);
  x.state.risk.halted = true;
  CHECK(changed());
}

// The hash is defined on values, not memory layout: these states hash to the numbers an
// independent FNV-1a 64 over the documented byte form gives, on every platform and compiler
// (local arm64 clang, CI x86-64 gcc). Recompute them only if that byte form changes.
void hash_is_platform_independent() {
  CHECK(state_hash(MapBook{}, RiskState{}, 0, {}) == 0xc9001c477b01692c);
  MapBook book;
  CHECK(book.add({7, 70, 3, kSell, OrderType::Limit, kGtc, 101, 5, 4, 6, kT0,
                  OrderState::PartiallyFilled}));
  RiskState risk;
  risk.accounts[3] = {-1, 0, 4, 1'800'000'000, 1};
  risk.accounts[2] = {1, 0, 0, 1'800'000'000, 1};
  risk.live.emplace(7, RiskState::Live{3, kSell, 4});
  const Trade t{{2, 9, kT0 + 1}, 8, 7, kBuy, 101, 1, 0, 4};
  CHECK(state_hash(book, risk, 8, std::span<const Trade>(&t, 1)) == 0x3ad4a437e6c1b02d);
}

std::string quoted(const fs::path& p) { return "'" + p.string() + "'"; }
int run(const std::string& args) {
  const int status = std::system((quoted(LOB_REPLAY_EXE) + " " + args).c_str());
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
std::string text(const fs::path& f) {
  std::ifstream in(f);
  return {std::istreambuf_iterator<char>(in), {}};
}
bool has(const std::string& json, const std::string& line) {
  return json.find("\n  " + line) != std::string::npos;
}

// Clause 2: lob_replay writes the replay report: JSON with the record count, first and last
// sequence, replay hash, live hash, match, duration and git SHA. The report of a full replay of
// seed 1 against its live hash stays in the build directory (LOB_REPLAY_REPORT).
void replay_report_generated() {
  const Run r = workload(1);
  const fs::path report = LOB_REPLAY_REPORT;
  fs::remove(report);
  CHECK(run(quoted(r.log) + " --live-hash " + hex(r.live) + " --report " + quoted(report)) == 0);
  const std::string json = text(report);
  CHECK(json.starts_with("{\n") && json.ends_with("\n}\n"));
  for (const char* key : {"log", "snapshot", "start_record", "records", "first_sequence",
                          "last_sequence", "trades", "replay_hash", "live_hash", "match",
                          "duration_us", "git_sha"})
    CHECK(has(json, '"' + std::string(key) + "\": "));
  CHECK(has(json, "\"log\": \"" + r.log.string() + "\","));
  CHECK(has(json, "\"snapshot\": null,") && has(json, "\"start_record\": 0,"));
  CHECK(has(json, "\"records\": " + std::to_string(r.record) + ","));
  CHECK(has(json, "\"first_sequence\": 1,"));
  CHECK(has(json, "\"last_sequence\": " + std::to_string(r.sequence) + ","));
  CHECK(has(json, "\"replay_hash\": \"" + hex(r.live) + "\","));
  CHECK(has(json, "\"live_hash\": \"" + hex(r.live) + "\","));
  CHECK(has(json, "\"match\": true,"));

  // From the snapshot: the same hash, start_record past 0.
  const fs::path snap_report = tmp.path / "snap.json";
  CHECK(run(quoted(r.log) + " --snapshot " + quoted(r.snap) + " --live-hash " + hex(r.live) +
            " --report " + quoted(snap_report)) == 0);
  const std::string snap = text(snap_report);
  CHECK(has(snap, "\"snapshot\": \"" + r.snap.string() + "\","));
  CHECK(!has(snap, "\"start_record\": 0,") && has(snap, "\"match\": true,"));

  // Another live hash: match false, exit 1, the report still written.
  const fs::path bad = tmp.path / "mismatch.json";
  CHECK(run(quoted(r.log) + " --live-hash " + hex(r.live ^ 1) + " --report " + quoted(bad)) == 1);
  CHECK(has(text(bad), "\"match\": false,"));
  // No live hash: nothing to match.
  const fs::path none = tmp.path / "none.json";
  CHECK(run(quoted(r.log) + " --report " + quoted(none)) == 0);
  CHECK(has(text(none), "\"live_hash\": null,") && has(text(none), "\"match\": null,"));
  // Usage errors and a log that cannot be replayed: exit 2, no report.
  const fs::path err = tmp.path / "err.json";
  CHECK(run("--report " + quoted(err)) == 2);
  CHECK(run(quoted(r.log) + " --live-hash xyz --report " + quoted(err)) == 2);
  CHECK(run(quoted(tmp.path / "missing.log") + " --report " + quoted(err)) == 2);
  CHECK(!fs::exists(err));
}
}  // namespace

int main() {
  replay_hash_equals_live_hash();
  hash_covers_every_part();
  hash_is_platform_independent();
  replay_report_generated();
  return 0;
}
