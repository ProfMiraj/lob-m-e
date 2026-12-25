// From the matching thread to the read model without a lock (T17).
#include "api/feed.hpp"
#include <utility>
namespace lob::api {
Feed::Feed(Consumer consumer)
    : consumer_(std::move(consumer)), newest_(new Node), oldest_(newest_) {
  thread_ = std::thread([this] { run(); });
}

Feed::~Feed() {
  stopping_.store(true, std::memory_order_release);
  pushes_.fetch_add(1, std::memory_order_release);
  pushes_.notify_one();
  thread_.join();
  delete oldest_;
}

void Feed::on_batch(const std::vector<Event>& events) {
  next_.events = events;
  auto* node = new Node{std::exchange(next_, {})};
  newest_->next.store(node, std::memory_order_release);
  newest_ = node;
  pushes_.fetch_add(1, std::memory_order_release);
  pushes_.notify_one();
}

// `pushes_` is read before the list: a push after that read ends the wait at once. The flag is read
// before the list too, so the last pass sees every batch.
void Feed::run() {
  for (;;) {
    const std::uint64_t seen = pushes_.load(std::memory_order_acquire);
    const bool stopping = stopping_.load(std::memory_order_acquire);
    while (Node* node = oldest_->next.load(std::memory_order_acquire)) {
      delete std::exchange(oldest_, node);
      consumer_(node->batch);
      node->batch = {};  // the node stays as the list's first until the next batch
    }
    if (stopping) return;
    pushes_.wait(seen, std::memory_order_acquire);
  }
}
}  // namespace lob::api
