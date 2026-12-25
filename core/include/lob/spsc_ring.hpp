#pragma once
// T13: bounded single-producer single-consumer ring (design 01 section 4.3).
// One gateway thread calls try_push, one matching thread calls try_pop.
// Slots are preallocated inline; a full ring is reported to the producer,
// never dropped or overwritten (design D9: overload reject).
#include <array>
#include <atomic>
#include <cstddef>
#include <optional>
#include <type_traits>

namespace lob {

template <typename T, std::size_t Capacity>
class SpscRing {
  static_assert(Capacity > 0 && (Capacity & (Capacity - 1)) == 0,
                "Capacity must be a power of two");
  // Copying a trivially copyable slot never allocates or throws.
  static_assert(std::is_trivially_copyable_v<T>, "T must be trivially copyable");

 public:
  static constexpr std::size_t capacity() noexcept { return Capacity; }

  // Producer only. Returns false when full: the caller must reject (overload).
  [[nodiscard]] bool try_push(const T& value) noexcept {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    if (head - tail_.load(std::memory_order_acquire) == Capacity) return false;
    slots_[head & (Capacity - 1)] = value;
    head_.store(head + 1, std::memory_order_release);
    return true;
  }

  // Any thread, for metrics: commands waiting. Approximate while both sides run. Tail is read
  // first: head only grows, so head - tail never underflows; the clamp covers pops in between.
  [[nodiscard]] std::size_t size() const noexcept {
    const std::size_t tail = tail_.load(std::memory_order_acquire);
    const std::size_t head = head_.load(std::memory_order_acquire);
    return head - tail < Capacity ? head - tail : Capacity;
  }

  // Consumer only. Returns nullopt when empty.
  [[nodiscard]] std::optional<T> try_pop() noexcept {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    if (tail == head_.load(std::memory_order_acquire)) return std::nullopt;
    T value = slots_[tail & (Capacity - 1)];
    tail_.store(tail + 1, std::memory_order_release);
    return value;
  }

 private:
  // 128 B, not 64: Apple silicon reports 128 B lines (sysctl hw.cachelinesize).
  static constexpr std::size_t kLine = 128;
  // head/tail count up forever; unsigned wrap keeps head - tail exact
  // because Capacity is a power of two.
  alignas(kLine) std::atomic<std::size_t> head_{0};  // written by producer
  alignas(kLine) std::atomic<std::size_t> tail_{0};  // written by consumer
  alignas(kLine) std::array<T, Capacity> slots_{};
};

}  // namespace lob
