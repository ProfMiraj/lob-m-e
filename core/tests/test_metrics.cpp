// T28: rejects by reason and ring depth are visible in the metrics text; log lines are JSON.
#include <cstdint>
#include <memory>
#include <string>
#include "check.hpp"
#include "lob/spsc_ring.hpp"
#include "metrics/log.hpp"
#include "metrics/metrics.hpp"
namespace {
using lob::RejectReason;
using lob::engine::ExecutionReport;
using lob::engine::ReportKind;
constexpr std::int64_t kSec = 1'000'000'000;

bool has(const std::string& text, const std::string& line) {
  return text.find("\n" + line + "\n") != std::string::npos;  // never the first line: # HELP is
}
ExecutionReport report(ReportKind kind, lob::Sequence sequence, RejectReason reason = {}) {
  ExecutionReport r{};
  r.kind = kind;
  r.sequence = sequence;
  r.reason = reason;
  return r;
}
std::string rejects(const char* source, RejectReason reason) {
  return std::string("lob_rejects_total{source=\"") + source + "\",reason=\"" +
         std::string(lob::metrics::name(reason)) + "\"}";
}

void every_reason_listed_before_it_happens() {
  const lob::metrics::Metrics m(5 * kSec);
  const std::string t = m.render(0, 4096, 6 * kSec);
  for (std::size_t r = 1; r < lob::metrics::Metrics::kReasons; ++r) {
    const auto reason = static_cast<RejectReason>(r);
    CHECK(!lob::metrics::name(reason).empty());
    CHECK(has(t, rejects("core", reason) + " 0"));
    CHECK(has(t, rejects("gateway", reason) + " 0"));
  }
  CHECK(has(t, "lob_last_report_timestamp_seconds 5"));  // the start, before any report
  CHECK(has(t, "lob_last_overload_timestamp_seconds 0"));
  CHECK(has(t, "# TYPE lob_rejects_total counter"));
}

void rejects_by_reason_and_ring_depth_visible() {
  lob::metrics::Metrics m(5 * kSec);
  m.on_report(report(ReportKind::Accepted, 1), 6 * kSec);
  m.on_report(report(ReportKind::Rejected, 2, RejectReason::RiskLimit), 7 * kSec);
  m.on_report(report(ReportKind::Fill, 3), 8 * kSec);  // one trade: two fills
  m.on_report(report(ReportKind::Fill, 3), 8 * kSec);
  // An STP cancel carries a reason but is not a reject.
  m.on_report(report(ReportKind::Cancelled, 4, RejectReason::SelfTradePrevention), 8 * kSec);
  m.on_gateway_reject(RejectReason::Overload, 9 * kSec);
  m.on_gateway_reject(RejectReason::InvalidTick, 9 * kSec);
  const std::string t = m.render(17, 4096, 10 * kSec);
  CHECK(has(t, rejects("core", RejectReason::RiskLimit) + " 1"));
  CHECK(has(t, rejects("core", RejectReason::SelfTradePrevention) + " 0"));
  CHECK(has(t, rejects("gateway", RejectReason::Overload) + " 1"));
  CHECK(has(t, rejects("gateway", RejectReason::InvalidTick) + " 1"));
  CHECK(has(t, rejects("core", RejectReason::Overload) + " 0"));
  CHECK(has(t, "lob_reports_total{kind=\"accepted\"} 1"));
  CHECK(has(t, "lob_reports_total{kind=\"fill\"} 2"));
  CHECK(has(t, "lob_reports_total{kind=\"cancelled\"} 1"));
  CHECK(has(t, "lob_trades_total 1"));
  CHECK(has(t, "lob_ring_depth 17"));
  CHECK(has(t, "lob_ring_capacity 4096"));
  CHECK(has(t, "lob_last_sequence 4"));
  CHECK(has(t, "lob_last_report_timestamp_seconds 8"));
  CHECK(has(t, "lob_last_overload_timestamp_seconds 9"));
  CHECK(has(t, "lob_metrics_timestamp_seconds 10"));
  CHECK(m.overloads() == 1 && m.last_sequence() == 4);
}

// Overload end to end through the real gateway and ring: the caller counts the reject, as the
// API edge (T17) will.
void overload_from_a_full_ring_is_visible() {
  lob::Instrument ins;
  ins.symbol = "VOD";
  ins.tick = {1, 2};  // 0.01
  auto ring = std::make_unique<lob::gateway::CommandRing>();  // nothing consumes it
  lob::gateway::Gateway gw(ins, *ring);
  lob::metrics::Metrics m(5 * kSec);
  std::uint64_t refused = 0;
  for (lob::ClientOrderId id = 1; id <= lob::gateway::CommandRing::capacity() + 3; ++id) {
    const lob::gateway::NewOrderRequest req{"VOD", 8, id, lob::Side::Buy, lob::OrderType::Limit,
                                            lob::TimeInForce::GoodTillCancelled, "1.00", 10};
    if (const auto r = gw.submit(req)) {
      CHECK(*r == RejectReason::Overload);
      m.on_gateway_reject(*r, 9 * kSec);
      ++refused;
    }
  }
  CHECK(refused == 3);
  const std::string t = m.render(ring->size(), ring->capacity(), 10 * kSec);
  CHECK(has(t, rejects("gateway", RejectReason::Overload) + " 3"));
  CHECK(has(t, "lob_ring_depth 4096"));
  CHECK(has(t, "lob_ring_capacity 4096"));
  CHECK(has(t, "lob_last_overload_timestamp_seconds 9"));
}

void ring_depth_counts_waiting_commands() {
  lob::SpscRing<int, 4> ring;
  CHECK(ring.size() == 0);
  CHECK(ring.try_push(1) && ring.try_push(2) && ring.try_push(3));
  CHECK(ring.size() == 3);
  CHECK(ring.try_pop().has_value());
  CHECK(ring.size() == 2);
  CHECK(ring.try_push(4) && ring.try_push(5) && !ring.try_push(6));
  CHECK(ring.size() == 4);
}

void log_lines_are_json_with_escaped_values() {
  const std::int64_t t = 1'767'225'600 * kSec + 123'000'000;  // 2026-01-01T00:00:00.123Z
  CHECK(lob::logjson::line(t, "info", "started", {{"symbol", "DE\"MO\n\x01"}, {"last_sequence", 42}}) ==
        R"({"ts":"2026-01-01T00:00:00.123Z","level":"info","event":"started","symbol":"DE\"MO\n\u0001","last_sequence":42})");
}
}  // namespace

int main() {
  every_reason_listed_before_it_happens();
  rejects_by_reason_and_ring_depth_visible();
  overload_from_a_full_ring_is_visible();
  ring_depth_counts_waiting_commands();
  log_lines_are_json_with_escaped_values();
  return 0;
}
