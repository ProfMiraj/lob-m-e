// lob_core: recovers one instrument's state from its snapshot and event log, runs its matching
// engine until SIGINT or SIGTERM, then stops it cleanly (design-doc/02 6.2, 6.4). Requests reach
// its ring through the API edge (T17, core/src/api); until its server (T17 part 2) listens,
// nothing feeds it. Logs are JSON lines on stdout (T28). With LOB_METRICS_FILE set, a metrics
// snapshot is written there every second.
#include <pthread.h>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include "api/api.hpp"
#include "engine/engine.hpp"
#include "log/recovery.hpp"
#include "metrics/log.hpp"
#include "metrics/metrics.hpp"
namespace {
namespace fs = std::filesystem;

// Once a second, and a last time when it is destroyed: logs overload as it starts and clears, and
// writes the snapshot if it has a file (tmp file, then rename: a reader never sees half of one).
// Overload starts with an Overload reject. It clears after a second without one in which the ring
// is not full: clients that wait for room send nothing new, but the core has not caught up.
// shortcut: metrics reach ops through this file until T17 part 2 serves the API's GET /metrics.
class MetricsWriter {
 public:
  MetricsWriter(const lob::metrics::Metrics& m, const lob::gateway::CommandRing& ring,
                const lob::engine::Stats& stats, fs::path file)
      : m_(m), ring_(ring), stats_(stats), file_(std::move(file)), thread_([this] { run(); }) {}
  ~MetricsWriter() {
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
    bool overloaded = false, failing = false, last = false;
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
      if (file_.empty()) continue;
      const bool ok =
          write(m_.render(ring_.size(), ring_.capacity(), stats_, lob::gateway::now_ns()));
      if (ok == failing) {
        failing = !ok;
        lob::logjson::write(ok ? "info" : "error", ok ? "metrics_write_ok" : "metrics_write_failed",
                            {{"file", file_.string()}});
      }
    }
  }
  bool write(const std::string& text) const {
    fs::path tmp = file_;
    tmp += ".tmp";
    {
      std::ofstream out(tmp, std::ios::trunc);
      out << text;
      if (!out.flush()) return false;
    }
    std::error_code ec;
    fs::rename(tmp, file_, ec);
    return !ec;
  }

  const lob::metrics::Metrics& m_;
  const lob::gateway::CommandRing& ring_;
  const lob::engine::Stats& stats_;
  const fs::path file_;
  std::mutex mu_;
  std::condition_variable cv_;
  bool stop_ = false;
  std::thread thread_;  // last: starts after every member it reads
};
}  // namespace

int main() {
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
    auto ring = std::make_unique<lob::gateway::CommandRing>();  // slots are inline: heap
    const auto log = lob::eventlog::default_dir() / (ins.symbol + ".log");
    const auto snapshot = lob::snapshot::default_dir() / (ins.symbol + ".snap");
    // Recovery (T12) comes first: if it throws, no engine runs and no gateway opens on the ring.
    const auto start = std::chrono::steady_clock::now();
    auto recovered = lob::recovery::recover(log, snapshot);
    // The engine feeds the metrics and the API's read model: reports back to the requests, events
    // into market data. Declared before the engine, both outlive it.
    lob::metrics::Metrics metrics;
    lob::api::ReadModel model(recovered.state, recovered.last_trades);
    lob::engine::Engine engine(
        ins, *ring, log,
        [&metrics, &model](const lob::engine::ExecutionReport& r) {
          metrics.on_report(r);
          model.on_report(r);
        },
        [&model](const std::vector<lob::Event>& e) { model.on_batch(e); },
        std::move(recovered.state), snapshot);
    const auto took = std::chrono::steady_clock::now() - start;
    // The only producer; part 2 serves api.handle, and starts the gateway at last_sequence + 1.
    lob::api::Api api(ins, *ring, model, metrics, engine.stats());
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
    const char* metrics_file = std::getenv("LOB_METRICS_FILE");
    auto writer = std::make_unique<MetricsWriter>(metrics, *ring, engine.stats(),
                                                  metrics_file ? metrics_file : "");
    lob::logjson::write("info", "started",
                        {{"version", lob::kVersion},
                         {"symbol", ins.symbol},
                         {"event_log", log.string()},
                         {"metrics_file", metrics_file ? metrics_file : ""}});
    int sig = 0;
    sigwait(&stop, &sig);
    engine.stop();
    writer.reset();  // after the drain, so the last snapshot holds it
    lob::logjson::write("info", "stopped",
                        {{"signal", sig},
                         {"last_order_id", static_cast<std::int64_t>(engine.last_id())},
                         {"last_sequence", static_cast<std::int64_t>(engine.stats().last_sequence)}});
  } catch (const std::exception& e) {
    lob::logjson::write("error", "fatal", {{"what", e.what()}});
    return 1;
  }
  return 0;
}
