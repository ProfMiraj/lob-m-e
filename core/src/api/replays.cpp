// Replays of the running core's log (T17). How the two hashes come from the same record, and what
// the pause of the matching thread costs: design-doc/02 7.3.
#include "api/replays.hpp"
#include <algorithm>
#include <exception>
#include <utility>
#include <vector>
#include "api/json.hpp"
#include "gateway/gateway.hpp"
#include "lob/state_hash.hpp"
#include "log/replay.hpp"
#include "metrics/log.hpp"
namespace lob::api {
namespace {
using Clock = std::chrono::steady_clock;

std::int64_t us(Clock::duration d) {
  return std::chrono::duration_cast<std::chrono::microseconds>(d).count();
}
// `what` is for the log only: it can name a file (contract: Errors, rule 3).
[[noreturn]] void fail(const std::string& why, std::string_view what) {
  logjson::write("error", "replay_failed", {{"what", what}});
  throw Error(500, "replay_failed", why);
}

// The state after the log's records 1 to `last`, through the matching code. Its trades are checked
// record by record and not kept: a long log would fill the memory with them.
std::uint64_t replayed_hash(const std::filesystem::path& log, std::uint64_t last,
                            const std::atomic<bool>& stopping) {
  snapshot::State state;
  const auto apply = [&](const eventlog::Record& r) {
    if (stopping) throw Error(503, "stopping", "the core stops; the replay has no result");
    try {
      state.apply(r);
    } catch (const std::runtime_error& e) {
      fail("record " + std::to_string(r.number) + " of the log does not agree with the matching code",
           e.what());
    }
  };
  eventlog::Scan scan{};
  try {
    scan = eventlog::scan(log, apply, last);
  } catch (const Error&) {
    throw;
  } catch (const std::runtime_error& e) {
    fail("the event log cannot be read", e.what());
  }
  if (scan.records != last || !state.between_commands()) {
    const std::string why = "the event log is damaged after record " + std::to_string(scan.records);
    fail(why, why);
  }
  return state_hash(state.book, state.risk, state.last_id, {});
}
}  // namespace

Replays::Replays(std::filesystem::path log, std::string symbol, Live live, ReplayPace pace)
    : log_(std::move(log)), symbol_(std::move(symbol)), live_(std::move(live)), pace_(pace) {}

std::string Replays::run() {
  const auto begin = Clock::now();
  std::uint64_t number = 0;
  {
    const std::lock_guard lock(mu_);
    if (running_)
      throw Error(409, "replay_running", "a replay runs already; GET /replay shows it when it ends");
    if (begin < next_)
      throw Error(429, "rate_limited",
                  "the next replay can start in " +
                      std::to_string(std::chrono::ceil<std::chrono::seconds>(next_ - begin).count()) +
                      " s");
    running_ = true;
    number = ++count_;
  }
  // On each way out of here, also without memory for the result or for a log line: the next replay
  // must be able to start.
  struct Ended {
    Replays& r;
    Clock::time_point begin;
    ~Ended() {
      const auto now = Clock::now();
      const std::lock_guard lock(r.mu_);
      r.running_ = false;
      r.next_ = now + std::max<Clock::duration>(r.pace_.rest, r.pace_.times * (now - begin));
    }
  };
  const Ended ended{*this, begin};
  Object out;
  out.num("run", number).str("symbol", symbol_).str("started_at", logjson::utc(gateway::now_ns()));
  std::optional<Error> failed;
  try {
    if (stopping_) throw Error(503, "stopping", "the core stops; no replay started");
    // From the matching thread, between two batches: what it hashes is the state after `record`, and
    // the log on disk has every record up to it. Records that come later do not matter.
    const auto live = live_();
    if (!live) fail("the matching thread gave no hash in time", "no live hash");
    const std::uint64_t replayed = replayed_hash(log_, live->record, stopping_);
    const std::string a = replay::hex(live->hash), b = replay::hex(replayed);
    if (a != b)
      logjson::write("error", "replay_mismatch",
                     {{"records", static_cast<std::int64_t>(live->record)},
                      {"last_sequence", static_cast<std::int64_t>(live->sequence)},
                      {"live_hash", a},
                      {"replay_hash", b}});
    out.num("records", live->record)
        .num("last_sequence", live->sequence)
        .str("live_hash", a)
        .str("replay_hash", b)
        .raw("match", a == b ? "true" : "false")
        .num("pause_us", us(live->took));
  } catch (const Error& e) {
    failed = e;
  } catch (const std::exception& e) {  // such as no memory left
    logjson::write("error", "replay_failed", {{"what", e.what()}});
    failed.emplace(500, "replay_failed", "a fault in the core");
  }
  if (failed)
    out.raw("match", "false").str("error", failed->code).str("message", failed->what());
  const std::string run = out.num("duration_us", us(Clock::now() - begin)).done();
  {
    const std::lock_guard lock(mu_);
    runs_.push_front(run);
    if (runs_.size() > kReplaysKept) runs_.pop_back();
  }
  if (failed) throw *failed;
  return run;
}

std::string Replays::list() const {
  const std::lock_guard lock(mu_);
  return array({runs_.begin(), runs_.end()});
}
}  // namespace lob::api
