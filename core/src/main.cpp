// lob_core: recovers one instrument's state from its snapshot and event log, runs its matching
// engine until SIGINT or SIGTERM, then stops it cleanly (design-doc/02 6.2, 6.4). Requests reach
// its ring through the server and the API edge (T17, core/src/server and core/src/api).
//   lob_core                run. LOB_LISTEN: the address to listen on, 127.0.0.1:8080 without it.
//                           LOB_DOMAIN: the host name of the site whose pages may use it, beside
//                           localhost's.
//                           LOB_BENCHMARKS_FILE: what GET /benchmarks answers, read at the start.
//                           Logs are JSON lines on stdout (T28).
//   lob_core --probe <url>  ask a running one: exit 0 if GET <url> answers 200, else 1.
// Exit codes of a run: 0 stopped by a signal, 1 failed or refused to start, 2 wrong arguments, 3
// another process has the event log.
#include <pthread.h>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include "api/api.hpp"
#include "api/feed.hpp"
#include "engine/engine.hpp"
#include "log/recovery.hpp"
#include "metrics/log.hpp"
#include "metrics/metrics.hpp"
#include "server/http.hpp"
#include "server/server.hpp"
namespace {
// An environment variable; an empty one counts as not set.
std::string env(const char* name, const char* otherwise) {
  const char* value = std::getenv(name);
  return value && *value ? value : otherwise;
}

// Looks once a second, and a last time when it is destroyed, and logs overload as it starts and
// clears. Overload starts with an Overload reject. It clears after a second without one in which
// the ring is not full: clients that wait for room send nothing new, but the core has not caught up.
class OverloadLog {
 public:
  OverloadLog(const lob::metrics::Metrics& m, const lob::gateway::CommandRing& ring,
              const lob::engine::Stats& stats)
      : m_(m), ring_(ring), stats_(stats), thread_([this] { run(); }) {}
  ~OverloadLog() {
    {
      const std::lock_guard<std::mutex> lock(mu_);
      stop_ = true;
    }
    cv_.notify_one();
    thread_.join();
  }

 private:
  void run() {
    std::uint64_t overloads = m_.overloads();
    bool overloaded = false, last = false;
    std::unique_lock<std::mutex> lock(mu_);
    while (!last) {
      last = cv_.wait_for(lock, std::chrono::seconds(1), [this] { return stop_; });
      const std::uint64_t seen = m_.overloads();
      const bool full = ring_.size() >= ring_.capacity();
      if ((seen > overloads || (overloaded && full)) != overloaded) {
        overloaded = !overloaded;
        lob::logjson::write(overloaded ? "warn" : "info", overloaded ? "overload" : "overload_cleared",
                            {{"overload_rejects", static_cast<std::int64_t>(seen)},
                             {"ring_depth", static_cast<std::int64_t>(ring_.size())},
                             {"last_sequence", static_cast<std::int64_t>(stats_.last_sequence)}});
      }
      overloads = seen;
    }
  }

  const lob::metrics::Metrics& m_;
  const lob::gateway::CommandRing& ring_;
  const lob::engine::Stats& stats_;
  std::mutex mu_;
  std::condition_variable cv_;
  bool stop_ = false;
  std::thread thread_;  // last: starts after every member it reads
};
}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> args(argv + 1, argv + argc);
  if (args.size() == 2 && args[0] == "--probe") {
    try {
      return lob::server::probe(args[1], std::chrono::seconds(3)) ? 0 : 1;
    } catch (const std::exception& e) {
      std::cerr << "lob_core --probe: " << e.what() << std::endl;
      return 1;
    }
  }
  if (!args.empty()) {
    std::cerr << "usage: lob_core [--probe http://<IPv4 address>:<port>/<path>]" << std::endl;
    return 2;
  }
  // Blocked before any thread starts, so every thread inherits the mask and only sigwait gets them.
  sigset_t stop;
  sigemptyset(&stop);
  sigaddset(&stop, SIGINT);
  sigaddset(&stop, SIGTERM);
  pthread_sigmask(SIG_BLOCK, &stop, nullptr);
  // shortcut: one built-in instrument (tick 0.01); load instruments from config when T17 needs
  // more than one.
  const lob::Instrument ins{
      "DEMO", {1, 2}, 1, {1, 1'000'000}, {10'000, 100'000, 10'000'000'000, 1'000}};
  try {
    const std::string domain = lob::server::checked_domain(env("LOB_DOMAIN", ""));
    auto ring = std::make_unique<lob::gateway::CommandRing>();  // slots are inline: heap
    const auto log = lob::eventlog::default_dir() / (ins.symbol + ".log");
    const auto snapshot = lob::snapshot::default_dir() / (ins.symbol + ".snap");
    // Held until this process ends, so no other one cuts or appends to the log.
    const lob::eventlog::Lock lock(log);
    // Recovery (T12) comes first: if it throws, no engine runs and no gateway opens on the ring.
    const auto start = std::chrono::steady_clock::now();
    lob::api::EventTail events;
    auto recovered = lob::recovery::recover(
        log, snapshot, [&events](const lob::eventlog::Record& r) { events.add(r.event); });
    // The engine feeds the metrics, and through the feed the API's read model: reports back to the
    // requests, events into market data. Declared before the engine, all three outlive it.
    lob::metrics::Metrics metrics;
    lob::api::ReadModel model(recovered.state, recovered.last_trades, std::move(events));
    lob::api::Feed feed(
        [&model](const lob::api::Feed::Batch& b) { model.on_batch(b.events, b.reports); });
    lob::engine::Engine engine(
        ins, *ring, log,
        [&metrics, &feed](const lob::engine::ExecutionReport& r) {
          metrics.on_report(r);
          feed.on_report(r);
        },
        [&feed](const std::vector<lob::Event>& e) { feed.on_batch(e); },
        std::move(recovered.state), snapshot);
    const auto took = std::chrono::steady_clock::now() - start;
    std::string benchmarks;
    try {
      benchmarks =
          lob::api::read_benchmarks(env("LOB_BENCHMARKS_FILE", "docs/benchmarks/summary.json"));
    } catch (const std::exception& e) {  // no reason to stop trading
      lob::logjson::write("warn", "no_benchmarks", {{"what", e.what()}});
    }
    lob::api::Replays replays(log, ins.symbol, [&engine] { return engine.live_hash(); });
    // The only producer. It goes on where the log ends.
    lob::api::Api api(ins, *ring, model, metrics, engine.stats(), replays,
                      {.start = {recovered.last_sequence + 1, std::move(recovered.client_ids)},
                       .benchmarks = std::move(benchmarks)});
    lob::logjson::write(
        "info", "recovered",
        {{"records", static_cast<std::int64_t>(recovered.records)},
         {"last_sequence", static_cast<std::int64_t>(recovered.last_sequence)},
         {"snapshot_record", static_cast<std::int64_t>(recovered.snapshot_record)},
         {"cut_bytes", static_cast<std::int64_t>(recovered.cut_bytes)},
         {"recovery_us", std::chrono::duration_cast<std::chrono::microseconds>(took).count()},
         {"state_hash", recovered.state_hash}});
    if (!recovered.snapshot_refused.empty())  // the whole log was replayed instead
      lob::logjson::write("warn", "snapshot_refused", {{"what", recovered.snapshot_refused}});
    lob::logjson::write(
        "info", "started",
        {{"version", lob::kVersion}, {"symbol", ins.symbol}, {"event_log", log.string()}});
    const OverloadLog overload(metrics, *ring, engine.stats());
    const std::string address = env("LOB_LISTEN", "127.0.0.1:8080");
    int sig = 0;
    {
      const lob::server::Server server(address, api, model, ins, {}, domain);
      // With port 0 in the address, the kernel chose this one.
      lob::logjson::write("info", "listening", {{"address", address}, {"port", server.port()}});
      sigwait(&stop, &sig);
      // The server waits for the answer to each request, and a replay can take minutes.
      replays.stop();
    }
    // The server is gone: every command that it pushed is in the ring, and none comes later. The
    // other order could lose one between the two.
    engine.stop();
    lob::logjson::write("info", "stopped",
                        {{"signal", sig},
                         {"last_order_id", static_cast<std::int64_t>(engine.last_id())},
                         {"last_sequence", static_cast<std::int64_t>(engine.stats().last_sequence)}});
  } catch (const lob::eventlog::Locked& e) {
    lob::logjson::write("error", "locked", {{"what", e.what()}});
    return 3;
  } catch (const std::exception& e) {
    lob::logjson::write("error", "fatal", {{"what", e.what()}});
    return 1;
  }
  return 0;
}
