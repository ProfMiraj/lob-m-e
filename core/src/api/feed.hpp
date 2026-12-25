#pragma once
// Hands the engine's committed batches from the matching thread to a consumer on a thread of its
// own (T17, design-doc/02 5), so the matching thread takes no lock that a reader can hold and never
// waits for a client or for the server.
#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>
#include "engine/engine.hpp"
namespace lob::api {
class Feed {
 public:
  struct Batch {
    std::vector<engine::ExecutionReport> reports;
    std::vector<Event> events;
  };
  // Called on the feed's thread, once for each batch, in order. It may wait; if it throws, the
  // process ends (fail-stop, as on the matching thread).
  using Consumer = std::function<void(const Batch&)>;

  explicit Feed(Consumer consumer);
  // Stop the engine first. Every batch handed over before this reaches the consumer.
  ~Feed();
  Feed(const Feed&) = delete;
  Feed& operator=(const Feed&) = delete;

  // The engine's sinks, matching thread only.
  void on_report(const engine::ExecutionReport& r) { next_.reports.push_back(r); }
  void on_batch(const std::vector<Event>& events);

 private:
  // A queue of one producer and one consumer: a linked list whose first node is already consumed.
  // shortcut: no upper bound, because the matching thread may neither wait nor drop a batch; the
  // limit on order commands (Api) keeps it short. Stop the process at a length if that changes.
  struct Node {
    Batch batch;
    std::atomic<Node*> next{nullptr};
  };
  void run();

  Consumer consumer_;
  Batch next_;    // matching thread only
  Node* newest_;  // matching thread only
  Node* oldest_;  // feed thread only
  std::atomic<std::uint64_t> pushes_{0};  // what the feed thread sleeps on
  std::atomic<bool> stopping_{false};
  std::thread thread_;
};
}  // namespace lob::api
