#pragma once
// Live metrics of one instrument's core (T28, design-doc/02 section 10), rendered as Prometheus
// text. Counters are relaxed atomics bumped by the engine's report sink (after the log commit)
// and by the API edge; the engine publishes the rest itself (engine::Stats). Nothing here runs
// inside lob::submit or the book.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include "engine/engine.hpp"
namespace lob::metrics {
std::string_view name(RejectReason reason) noexcept;
std::string_view name(engine::ReportKind kind) noexcept;
using Label = std::pair<std::string_view, std::string_view>;
// Appends one sample line; label values are escaped as the text format asks.
void sample(std::string& out, std::string_view metric, std::initializer_list<Label> labels,
            std::string_view value);

class Metrics {
 public:
  // Matching thread, from the engine's report sink.
  void on_report(const engine::ExecutionReport& r) noexcept;
  // API edge, when the gateway refuses a request: no sequence, never logged. Overload
  // (ring full) is one of these. now_ns: wall clock.
  void on_gateway_reject(RejectReason reason, std::int64_t now_ns) noexcept;
  // API edge, when its limit on order commands refuses one: the gateway never saw it.
  void on_rate_limited() noexcept;
  std::uint64_t overloads() const noexcept;
  // Any thread. Prometheus text format 0.0.4; every reason is listed, at 0 until it happens.
  std::string render(std::size_t ring_depth, std::size_t ring_capacity, const engine::Stats& stats,
                     std::int64_t now_ns) const;

  static constexpr std::size_t kReasons =
      static_cast<std::size_t>(RejectReason::UnsupportedTimeInForce) + 1;
  static constexpr std::size_t kKinds = static_cast<std::size_t>(engine::ReportKind::Expired) + 1;

 private:
  using Counter = std::atomic<std::uint64_t>;
  std::array<Counter, kKinds> reports_{};
  std::array<Counter, kReasons> core_rejects_{};
  std::array<Counter, kReasons> gateway_rejects_{};
  Counter rate_limited_{0};
  std::atomic<std::int64_t> last_overload_ns_{0};
  const std::int64_t start_ns_ = gateway::now_ns();
};
}  // namespace lob::metrics
