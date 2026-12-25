#pragma once
// POST /replay and GET /replay (T17, contract docs/api.md): replays the event log of the running
// core into an empty one and compares the two state hashes, while orders go on.
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include "engine/engine.hpp"
namespace lob::api {
inline constexpr std::size_t kReplaysKept = 20;

// How long the next replay must wait after one that took d: the longer of rest and times * d. The
// hash holds up the matching thread for a part of d, and the rest of d is work for one processor
// core. So clients together can take at most 1/20 of the time of each.
struct ReplayPace {
  std::chrono::milliseconds rest{1000};
  int times{20};
};

class Replays {
 public:
  // live: engine::Engine::live_hash of the engine that writes `log`. Tests give another one.
  using Live = std::function<std::optional<engine::LiveHash>()>;
  Replays(std::filesystem::path log, std::string symbol, Live live, ReplayPace pace = {});

  // Any thread; returns when the replay has ended. The run as JSON (contract: Replay), also when
  // the hashes differ. Throws Error: 409 and 429 if it did not start, 503 after stop(), 500 if it
  // failed.
  std::string run();
  // The last kReplaysKept runs that ended, newest first, as a JSON array.
  std::string list() const;
  // Ends the replay that runs, and lets no other one start.
  void stop() { stopping_ = true; }

 private:
  std::filesystem::path log_;
  std::string symbol_;
  Live live_;
  ReplayPace pace_;
  std::atomic<bool> stopping_{false};

  mutable std::mutex mu_;
  bool running_{false};
  std::uint64_t count_{0};
  std::chrono::steady_clock::time_point next_{};  // no replay starts before this
  std::deque<std::string> runs_;                  // newest first
};
}  // namespace lob::api
