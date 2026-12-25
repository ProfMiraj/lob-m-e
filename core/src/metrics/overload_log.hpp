#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include "engine/engine.hpp"
#include "metrics/log.hpp"
#include "metrics/metrics.hpp"
namespace lob::metrics {
// Looks once a second, and a last time when it is destroyed, and logs overload as it starts and
// clears. Overload starts with an Overload reject. It clears after a second without one in which
// the ring is not full: clients that wait for room send nothing new, but the core has not caught up.
class OverloadLog {
 public:
  OverloadLog(const Metrics& m, const gateway::CommandRing& ring, const engine::Stats& stats)
      : m_(m), ring_(ring), stats_(stats), overloads_(m.overloads()), thread_([this] { run(); }) {}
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
    bool overloaded = false, last = false;
    std::unique_lock<std::mutex> lock(mu_);
    while (!last) {
      last = cv_.wait_for(lock, std::chrono::seconds(1), [this] { return stop_; });
      const std::uint64_t seen = m_.overloads();
      const bool full = ring_.size() >= ring_.capacity();
      if ((seen > overloads_ || (overloaded && full)) != overloaded) {
        overloaded = !overloaded;
        logjson::write(overloaded ? "warn" : "info", overloaded ? "overload" : "overload_cleared",
                       {{"overload_rejects", static_cast<std::int64_t>(seen)},
                        {"ring_depth", static_cast<std::int64_t>(ring_.size())},
                        {"last_sequence", static_cast<std::int64_t>(stats_.last_sequence)}});
      }
      overloads_ = seen;
    }
  }

  const Metrics& m_;
  const gateway::CommandRing& ring_;
  const engine::Stats& stats_;
  std::uint64_t overloads_;  // at the last look; the first one is in the constructor
  std::mutex mu_;
  std::condition_variable cv_;
  bool stop_ = false;
  std::thread thread_;  // last: starts after every member it reads
};
}  // namespace lob::metrics
