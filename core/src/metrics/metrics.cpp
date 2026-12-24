#include "metrics/metrics.hpp"
#include <utility>
namespace lob::metrics {
namespace {
constexpr auto kRelaxed = std::memory_order_relaxed;
constexpr std::int64_t kNsPerSecond = 1'000'000'000;

void line(std::string& out, std::string_view metric, std::uint64_t value) {
  out.append(metric).append(" ").append(std::to_string(value)).append("\n");
}
void head(std::string& out, std::string_view metric, std::string_view type, std::string_view help) {
  out.append("# HELP ").append(metric).append(" ").append(help).append("\n");
  out.append("# TYPE ").append(metric).append(" ").append(type).append("\n");
}
std::uint64_t seconds(std::int64_t ns) { return ns > 0 ? static_cast<std::uint64_t>(ns / kNsPerSecond) : 0; }
}  // namespace

std::string_view name(RejectReason reason) noexcept {
  switch (reason) {
    case RejectReason::InvalidTick: return "InvalidTick";
    case RejectReason::InvalidQuantity: return "InvalidQuantity";
    case RejectReason::InvalidInstrument: return "InvalidInstrument";
    case RejectReason::DuplicateClientOrderId: return "DuplicateClientOrderId";
    case RejectReason::UnknownOrder: return "UnknownOrder";
    case RejectReason::AlreadyTerminal: return "AlreadyTerminal";
    case RejectReason::RiskLimit: return "RiskLimit";
    case RejectReason::PriceCollar: return "PriceCollar";
    case RejectReason::SelfTradePrevention: return "SelfTradePrevention";
    case RejectReason::MarketHalted: return "MarketHalted";
    case RejectReason::Overload: return "Overload";
    case RejectReason::SequenceError: return "SequenceError";
    case RejectReason::InvalidState: return "InvalidState";
    case RejectReason::UnsupportedTimeInForce: return "UnsupportedTimeInForce";
  }
  return "";  // 0: no reason
}

std::string_view name(engine::ReportKind kind) noexcept {
  switch (kind) {
    case engine::ReportKind::Accepted: return "accepted";
    case engine::ReportKind::Rejected: return "rejected";
    case engine::ReportKind::Fill: return "fill";
    case engine::ReportKind::Cancelled: return "cancelled";
    case engine::ReportKind::Amended: return "amended";
    case engine::ReportKind::Expired: return "expired";
  }
  return "";
}

void Metrics::on_report(const engine::ExecutionReport& r, std::int64_t now_ns) noexcept {
  const auto kind = static_cast<std::size_t>(r.kind);
  if (kind < kKinds) reports_[kind].fetch_add(1, kRelaxed);
  const auto reason = static_cast<std::size_t>(r.reason);
  if (r.kind == engine::ReportKind::Rejected && reason > 0 && reason < kReasons)
    core_rejects_[reason].fetch_add(1, kRelaxed);
  // Only the matching thread writes these two, so load-then-store is enough.
  if (r.sequence > last_sequence_.load(kRelaxed)) last_sequence_.store(r.sequence, kRelaxed);
  last_report_ns_.store(now_ns, kRelaxed);
}

void Metrics::on_gateway_reject(RejectReason reason, std::int64_t now_ns) noexcept {
  const auto i = static_cast<std::size_t>(reason);
  if (i > 0 && i < kReasons) gateway_rejects_[i].fetch_add(1, kRelaxed);
  if (reason == RejectReason::Overload) last_overload_ns_.store(now_ns, kRelaxed);
}

std::uint64_t Metrics::overloads() const noexcept {
  return gateway_rejects_[static_cast<std::size_t>(RejectReason::Overload)].load(kRelaxed);
}

std::string Metrics::render(std::size_t ring_depth, std::size_t ring_capacity,
                            std::int64_t now_ns) const {
  std::string out;
  out.reserve(4096);
  head(out, "lob_reports_total", "counter", "Execution reports sent after the log commit, by kind.");
  for (std::size_t k = 0; k < kKinds; ++k)
    line(out, "lob_reports_total{kind=\"" +
                  std::string(name(static_cast<engine::ReportKind>(k))) + "\"}",
         reports_[k].load(kRelaxed));
  head(out, "lob_trades_total", "counter", "Trades matched (each sends two fill reports).");
  line(out, "lob_trades_total",
       reports_[static_cast<std::size_t>(engine::ReportKind::Fill)].load(kRelaxed) / 2);
  head(out, "lob_rejects_total", "counter",
       "Rejected requests by reason. source=core: logged with a sequence (risk, collar, halt). "
       "source=gateway: refused before the ring, without a sequence; Overload is a full ring.");
  for (const auto& [source, counts] : {std::pair{"core", &core_rejects_},
                                       std::pair{"gateway", &gateway_rejects_}})
    for (std::size_t r = 1; r < kReasons; ++r)
      line(out, std::string("lob_rejects_total{source=\"") + source + "\",reason=\"" +
                    std::string(name(static_cast<RejectReason>(r))) + "\"}",
           (*counts)[r].load(kRelaxed));
  head(out, "lob_ring_depth", "gauge", "Commands waiting in the gateway-to-core ring.");
  line(out, "lob_ring_depth", ring_depth);
  head(out, "lob_ring_capacity", "gauge", "Ring slots; a full ring rejects with Overload.");
  line(out, "lob_ring_capacity", ring_capacity);
  head(out, "lob_last_sequence", "gauge", "Highest command sequence reported.");
  line(out, "lob_last_sequence", last_sequence_.load(kRelaxed));
  head(out, "lob_last_report_timestamp_seconds", "gauge",
       "Wall time of the last report, or of the start before any.");
  line(out, "lob_last_report_timestamp_seconds", seconds(last_report_ns_.load(kRelaxed)));
  head(out, "lob_last_overload_timestamp_seconds", "gauge",
       "Wall time of the last Overload reject; 0 if none.");
  line(out, "lob_last_overload_timestamp_seconds", seconds(last_overload_ns_.load(kRelaxed)));
  head(out, "lob_metrics_timestamp_seconds", "gauge", "Wall time of this snapshot.");
  line(out, "lob_metrics_timestamp_seconds", seconds(now_ns));
  return out;
}
}  // namespace lob::metrics
