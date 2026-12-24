#pragma once
// Live metrics of one instrument's core (T28, design-doc/02 section 9), rendered as Prometheus
// text. Counters are relaxed atomics bumped by the engine's report sink (after the log commit)
// and by the API edge; nothing here runs inside lob::submit or the book.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include "engine/engine.hpp"
namespace lob::metrics {
std::string_view name(RejectReason reason) noexcept;
std::string_view name(engine::ReportKind kind) noexcept;

class Metrics {
 public:
  // start_ns: wall-clock start, the "last report" time until the first report.
  explicit Metrics(std::int64_t start_ns) : last_report_ns_{start_ns} {}
  // Matching thread, from the engine's report sink. now_ns: wall clock.
  void on_report(const engine::ExecutionReport& r, std::int64_t now_ns) noexcept;
  // API edge (T17), when the gateway refuses a request: no sequence, never logged. Overload
  // (ring full) is one of these.
  void on_gateway_reject(RejectReason reason, std::int64_t now_ns) noexcept;
  std::uint64_t overloads() const noexcept;
  std::uint64_t last_sequence() const noexcept {
    return last_sequence_.load(std::memory_order_relaxed);
  }
  // Any thread. Prometheus text format 0.0.4; every reason is listed, at 0 until it happens.
  std::string render(std::size_t ring_depth, std::size_t ring_capacity, std::int64_t now_ns) const;

  static constexpr std::size_t kReasons =
      static_cast<std::size_t>(RejectReason::UnsupportedTimeInForce) + 1;
  static constexpr std::size_t kKinds = static_cast<std::size_t>(engine::ReportKind::Expired) + 1;

 private:
  using Counter = std::atomic<std::uint64_t>;
  std::array<Counter, kKinds> reports_{};
  std::array<Counter, kReasons> core_rejects_{};
  std::array<Counter, kReasons> gateway_rejects_{};
  Counter last_sequence_{0};
  std::atomic<std::int64_t> last_report_ns_;
  std::atomic<std::int64_t> last_overload_ns_{0};
};
}  // namespace lob::metrics
