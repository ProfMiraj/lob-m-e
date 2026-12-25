#pragma once
// Latency histogram (T28). One thread records, any thread reads. Its size is fixed, so record()
// allocates nothing and takes no lock: two relaxed stores.
// Values are nanoseconds. Below 64 each value has its own bucket. Above, each power of two is cut
// into 32 equal buckets, so a bucket is at most 1/32 of its lowest value wide.
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string_view>
namespace lob::metrics {
class Histogram {
 public:
  struct Quantile {
    std::string_view label;
    std::uint64_t permille;
  };
  // Quantile 1 is the maximum.
  static constexpr std::array<Quantile, 4> kQuantiles{
      {{"0.5", 500}, {"0.99", 990}, {"0.999", 999}, {"1", 1000}}};
  // Of every value since the start. quantile_ns[i] belongs to kQuantiles[i]: the top of the bucket
  // that holds the nearest-rank value, so never below that value and at most 1/32 above it.
  struct Summary {
    std::uint64_t count{0};
    std::uint64_t sum_ns{0};
    std::array<std::uint64_t, kQuantiles.size()> quantile_ns{};  // 0 while count is 0
  };

  // A negative value counts as 0: the wall clock was set back between the two reads.
  void record(std::int64_t ns) noexcept {
    const std::uint64_t v = ns > 0 ? static_cast<std::uint64_t>(ns) : 0;
    add(buckets_[index(v)], 1);
    add(sum_, v);
  }

  Summary summary() const noexcept {
    std::array<std::uint64_t, kBuckets> seen;  // one read of each: count and quantiles must agree
    Summary out;
    out.sum_ns = sum_.load(std::memory_order_relaxed);
    for (std::size_t i = 0; i < kBuckets; ++i)
      out.count += seen[i] = buckets_[i].load(std::memory_order_relaxed);
    if (out.count == 0) return out;
    std::size_t i = 0;
    std::uint64_t below = seen[0];  // values in buckets 0..i
    for (std::size_t q = 0; q < kQuantiles.size(); ++q) {
      const std::uint64_t rank = (out.count * kQuantiles[q].permille + 999) / 1000;
      while (below < rank) below += seen[++i];
      out.quantile_ns[q] = top(i);
    }
    return out;
  }

 private:
  using Cell = std::atomic<std::uint64_t>;
  static_assert(Cell::is_always_lock_free);
  static constexpr std::uint64_t kSteps = 32;           // buckets in each power of two
  static constexpr std::size_t kBuckets = 59 * kSteps;  // index(2^63 - 1) is the last one

  static constexpr std::size_t index(std::uint64_t v) noexcept {
    const int shift = v < 2 * kSteps ? 0 : std::bit_width(v) - std::bit_width(kSteps);
    return static_cast<std::size_t>(shift) * kSteps + static_cast<std::size_t>(v >> shift);
  }
  // The highest value of bucket i.
  static constexpr std::uint64_t top(std::size_t i) noexcept {
    if (i < 2 * kSteps) return i;
    const std::size_t shift = i / kSteps - 1;
    return ((i - shift * kSteps + 1) << shift) - 1;
  }

  // Only one thread writes, so a load and a store do what fetch_add would, without its cost.
  static void add(Cell& c, std::uint64_t n) noexcept {
    c.store(c.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
  }

  std::array<Cell, kBuckets> buckets_{};
  Cell sum_{0};
};
}  // namespace lob::metrics
