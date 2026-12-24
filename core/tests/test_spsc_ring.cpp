// T13 acceptance tests for lob::SpscRing. Plain values only: the ring is generic.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "lob/spsc_ring.hpp"

// assert() is compiled out in the default Release build, so check explicitly.
#define CHECK(c)                                                       \
  do {                                                                 \
    if (!(c)) {                                                        \
      std::fprintf(stderr, "%s:%d CHECK(%s)\n", __FILE__, __LINE__, #c); \
      std::abort();                                                    \
    }                                                                  \
  } while (0)

namespace {

// Two words so a torn or unpublished slot shows up as seq/check mismatch.
struct Item {
  std::uint64_t seq;
  std::uint64_t check;
};
constexpr std::uint64_t kMix = 0x9E3779B97F4A7C15ULL;

// Clause 1: FIFO order under producer/consumer threads.
void fifo_order_across_threads() {
  constexpr std::uint64_t kCount = 200'000;
  lob::SpscRing<Item, 8> ring;  // small, so it wraps and fills many times
  std::uint64_t full_signals = 0;

  std::thread producer([&] {
    for (std::uint64_t i = 0; i < kCount;) {
      if (ring.try_push(Item{i, i ^ kMix})) {
        ++i;
      } else {
        ++full_signals;
        std::this_thread::yield();
      }
    }
  });

  std::uint64_t expected = 0;
  while (expected < kCount) {
    if (auto item = ring.try_pop()) {
      CHECK(item->seq == expected);
      CHECK(item->check == (expected ^ kMix));
      ++expected;
    } else {
      std::this_thread::yield();
    }
  }
  producer.join();
  CHECK(!ring.try_pop());
  std::printf("fifo: %llu items in order, %llu full signals seen by producer\n",
              static_cast<unsigned long long>(kCount),
              static_cast<unsigned long long>(full_signals));
}

// Clause 2: a full ring signals overload and never drops or overwrites silently.
void full_ring_signals_overload() {
  lob::SpscRing<std::uint64_t, 4> ring;
  static_assert(decltype(ring)::capacity() == 4);

  CHECK(!ring.try_pop());  // empty is signalled too
  for (std::uint64_t i = 0; i < 4; ++i) CHECK(ring.try_push(i));
  CHECK(!ring.try_push(99));  // full: rejected, caller is told
  CHECK(!ring.try_push(100));

  CHECK(ring.try_pop() == std::uint64_t{0});  // rejected values did not overwrite the oldest
  CHECK(ring.try_push(4));      // one slot freed, one push accepted
  CHECK(!ring.try_push(101));

  for (std::uint64_t i = 1; i <= 4; ++i) CHECK(ring.try_pop() == i);
  CHECK(!ring.try_pop());  // nothing extra: every accepted value came out once
  std::printf("overload: full ring rejected pushes, no value lost or overwritten\n");
}

}  // namespace

int main() {
  full_ring_signals_overload();
  fifo_order_across_threads();
  return 0;
}
