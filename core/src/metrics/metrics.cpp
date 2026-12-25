#include "metrics/metrics.hpp"
#include <utility>
namespace lob::metrics {
namespace {
constexpr auto kRelaxed = std::memory_order_relaxed;
constexpr std::uint64_t kNsPerSecond = 1'000'000'000;

void sample(std::string& out, std::string_view metric, std::initializer_list<Label> labels,
            std::uint64_t value) {
  metrics::sample(out, metric, labels, std::to_string(value));
}
void head(std::string& out, std::string_view metric, std::string_view type, std::string_view help) {
  out.append("# HELP ").append(metric).append(" ").append(help).append("\n");
  out.append("# TYPE ").append(metric).append(" ").append(type).append("\n");
}
std::uint64_t seconds(std::int64_t ns) { return ns > 0 ? static_cast<std::uint64_t>(ns) / kNsPerSecond : 0; }
// Seconds with all nine decimals: no digit of the nanoseconds is lost.
std::string decimal_seconds(std::uint64_t ns) {
  std::string fraction = std::to_string(ns % kNsPerSecond);
  fraction.insert(0, 9 - fraction.size(), '0');
  return std::to_string(ns / kNsPerSecond) + "." + fraction;
}
void latency(std::string& out, const std::string& metric, std::string_view help, const Histogram& h) {
  head(out, metric, "summary",
       std::string(help) + " Wall clock, so a clock step makes some values wrong. Quantiles are "
       "over all values since the start, and quantile 1 is the maximum: never below the true "
       "one, at most 1/32 above it.");
  const Histogram::Summary s = h.summary();
  for (std::size_t q = 0; q < s.quantile_ns.size(); ++q)
    metrics::sample(out, metric, {{"quantile", Histogram::kQuantiles[q].label}},
                    s.count ? decimal_seconds(s.quantile_ns[q]) : "NaN");
  metrics::sample(out, metric + "_sum", {}, decimal_seconds(s.sum_ns));
  sample(out, metric + "_count", {}, s.count);
}
}  // namespace

void sample(std::string& out, std::string_view metric, std::initializer_list<Label> labels,
            std::string_view value) {
  out += metric;
  char separator = '{';
  for (const auto& [key, text] : labels) {
    out += separator;
    separator = ',';
    out.append(key).append("=\"");
    for (const char c : text) {
      if (c == '\\' || c == '"') out += '\\';
      if (c == '\n')
        out += "\\n";
      else
        out += c;
    }
    out += '"';
  }
  if (labels.size() > 0) out += '}';
  out.append(" ").append(value).append("\n");
}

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

void Metrics::on_report(const engine::ExecutionReport& r) noexcept {
  const auto kind = static_cast<std::size_t>(r.kind);
  if (kind < kKinds) reports_[kind].fetch_add(1, kRelaxed);
  const auto reason = static_cast<std::size_t>(r.reason);
  if (r.kind == engine::ReportKind::Rejected && reason > 0 && reason < kReasons)
    core_rejects_[reason].fetch_add(1, kRelaxed);
}

void Metrics::on_gateway_reject(RejectReason reason, std::int64_t now_ns) noexcept {
  const auto i = static_cast<std::size_t>(reason);
  if (i > 0 && i < kReasons) gateway_rejects_[i].fetch_add(1, kRelaxed);
  if (reason == RejectReason::Overload) last_overload_ns_.store(now_ns, kRelaxed);
}

void Metrics::on_rate_limited() noexcept { rate_limited_.fetch_add(1, kRelaxed); }

std::uint64_t Metrics::overloads() const noexcept {
  return gateway_rejects_[static_cast<std::size_t>(RejectReason::Overload)].load(kRelaxed);
}

std::string Metrics::render(std::size_t ring_depth, std::size_t ring_capacity,
                            const engine::Stats& stats, std::int64_t now_ns) const {
  std::string out;
  out.reserve(8192);
  head(out, "lob_reports_total", "counter", "Execution reports sent after the log commit, by kind.");
  for (std::size_t k = 0; k < kKinds; ++k)
    sample(out, "lob_reports_total", {{"kind", name(static_cast<engine::ReportKind>(k))}},
           reports_[k].load(kRelaxed));
  head(out, "lob_trades_total", "counter", "Trades matched (each sends two fill reports).");
  sample(out, "lob_trades_total", {},
         reports_[static_cast<std::size_t>(engine::ReportKind::Fill)].load(kRelaxed) / 2);
  head(out, "lob_rejects_total", "counter",
       "Rejected requests by reason. source=core: logged with a sequence (risk, collar, halt). "
       "source=gateway: refused before the ring, without a sequence; Overload is a full ring.");
  for (const auto& [source, counts] : {std::pair{"core", &core_rejects_},
                                       std::pair{"gateway", &gateway_rejects_}})
    for (std::size_t r = 1; r < kReasons; ++r)
      sample(out, "lob_rejects_total",
             {{"source", source}, {"reason", name(static_cast<RejectReason>(r))}},
             (*counts)[r].load(kRelaxed));
  head(out, "lob_rate_limited_total", "counter",
       "Order commands over the API's limit per second. Refused before the gateway: no sequence, "
       "and not in lob_rejects_total.");
  sample(out, "lob_rate_limited_total", {}, rate_limited_.load(kRelaxed));
  head(out, "lob_ring_depth", "gauge", "Commands waiting in the gateway-to-core ring.");
  sample(out, "lob_ring_depth", {}, ring_depth);
  head(out, "lob_ring_capacity", "gauge", "Ring slots; a full ring rejects with Overload.");
  sample(out, "lob_ring_capacity", {}, ring_capacity);
  latency(out, "lob_receipt_to_report_seconds",
          "One value per command: from its receipt stamp in the gateway to the end of the log commit "
          "that releases its reports. Not in it: the transport, the parsing and the wait for the "
          "gateway's lock before that stamp, the work of the report consumer, and requests that the "
          "gateway refuses.",
          stats.receipt_to_report);
  latency(out, "lob_log_commit_seconds",
          "One value per batch of commands: the write and fsync of the event log.", stats.log_commit);
  head(out, "lob_last_sequence", "gauge",
       "Sequence of the last command reported; after a restart, of the last one in the event log.");
  sample(out, "lob_last_sequence", {}, stats.last_sequence.load(kRelaxed));
  head(out, "lob_resting_orders", "gauge", "Orders in the book, recovered ones included.");
  sample(out, "lob_resting_orders", {}, stats.resting_orders.load(kRelaxed));
  head(out, "lob_batch_receipt_timestamp_seconds", "gauge",
       "Receipt time of the oldest command of the batch in work; 0 if no batch is in work. An old "
       "time means that the matching thread is stuck, for example in the log commit, or that far "
       "behind: the time since the receipt includes the wait in the ring.");
  sample(out, "lob_batch_receipt_timestamp_seconds", {},
         seconds(stats.batch_receipt_ns.load(kRelaxed)));
  head(out, "lob_last_overload_timestamp_seconds", "gauge",
       "Wall time of the last Overload reject; 0 if none.");
  sample(out, "lob_last_overload_timestamp_seconds", {}, seconds(last_overload_ns_.load(kRelaxed)));
  head(out, "lob_start_timestamp_seconds", "gauge",
       "Wall time when this process began to count: a restart sets the counters and the latencies "
       "to zero.");
  sample(out, "lob_start_timestamp_seconds", {}, seconds(start_ns_));
  head(out, "lob_metrics_timestamp_seconds", "gauge", "Wall time of this snapshot.");
  sample(out, "lob_metrics_timestamp_seconds", {}, seconds(now_ns));
  return out;
}
}  // namespace lob::metrics
