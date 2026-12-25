// T28: rejects by reason, ring depth and latency are visible in the metrics text, the text is valid
// Prometheus, and it is right after a recovery (T12). Log lines are JSON.
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>
#include "check.hpp"
#include "engine/engine.hpp"
#include "lob/spsc_ring.hpp"
#include "log/recovery.hpp"
#include "metrics/histogram.hpp"
#include "metrics/log.hpp"
#include "metrics/metrics.hpp"
#include "metrics/overload_log.hpp"
#include "prom_text.hpp"
// The disk of this test: the event log's calls link to this fsync, not to the C library's. So a test
// can look at the engine during a log commit.
std::function<void()> during_fsync;
extern "C" int fsync(int) {
  if (during_fsync) during_fsync();
  return 0;
}
namespace {
namespace fs = std::filesystem;
namespace prom = lob::test::prom;
using lob::RejectReason;
using lob::engine::ExecutionReport;
using lob::engine::ReportKind;
using lob::metrics::Histogram;
constexpr std::int64_t kSec = 1'000'000'000;
constexpr std::int64_t kMs = 1'000'000;
constexpr std::int64_t kNoLimit = std::numeric_limits<std::int64_t>::max();
const std::string kReceiptToReport = "lob_receipt_to_report_seconds";
const std::string kLogCommit = "lob_log_commit_seconds";

struct TempDir {
  fs::path path = fs::temp_directory_path() / ("lob-metrics-" + std::to_string(::getpid()));
  TempDir() {
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
} tmp;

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
lob::Instrument vod() {
  return {"VOD", {1, 2}, 1, {1, 1'000'000}, {kNoLimit, kNoLimit, kNoLimit, kNoLimit}};
}
// Buys are account 1's, sells account 2's.
lob::NewOrder order(lob::Sequence seq, lob::TimestampNs ingress, lob::Side side,
                    lob::PriceTicks price) {
  return {seq, ingress, seq, side == lob::Side::Buy ? 1u : 2u, side, lob::OrderType::Limit,
          lob::TimeInForce::GoodTillCancelled, price, 5};
}

void every_reason_listed_before_it_happens() {
  const lob::metrics::Metrics m;
  const lob::engine::Stats stats;
  const std::string t = m.render(0, 4096, stats, 6 * kSec);
  for (std::size_t r = 1; r < lob::metrics::Metrics::kReasons; ++r) {
    const auto reason = static_cast<RejectReason>(r);
    CHECK(!lob::metrics::name(reason).empty());
    CHECK(has(t, rejects("core", reason) + " 0"));
    CHECK(has(t, rejects("gateway", reason) + " 0"));
  }
  CHECK(has(t, "lob_batch_receipt_timestamp_seconds 0"));
  CHECK(has(t, "lob_last_overload_timestamp_seconds 0"));
  CHECK(has(t, "# TYPE lob_rejects_total counter"));
  CHECK(has(t, "# TYPE lob_rate_limited_total counter\nlob_rate_limited_total 0"));
}

void rejects_by_reason_and_ring_depth_visible() {
  lob::metrics::Metrics m;
  m.on_report(report(ReportKind::Accepted, 1));
  m.on_report(report(ReportKind::Rejected, 2, RejectReason::RiskLimit));
  m.on_report(report(ReportKind::Fill, 3));  // one trade: two fills
  m.on_report(report(ReportKind::Fill, 3));
  // An STP cancel carries a reason but is not a reject.
  m.on_report(report(ReportKind::Cancelled, 4, RejectReason::SelfTradePrevention));
  lob::engine::Stats stats;
  m.on_gateway_reject(RejectReason::InvalidTick, 9 * kSec);  // not an Overload
  CHECK(has(m.render(0, 4096, stats, 0), "lob_last_overload_timestamp_seconds 0"));
  m.on_gateway_reject(RejectReason::Overload, 9 * kSec);
  m.on_rate_limited();  // not a reject of the gateway
  m.on_rate_limited();
  stats.last_sequence = 4;
  stats.resting_orders = 2;
  stats.batch_receipt_ns = 8 * kSec;
  const std::string t = m.render(17, 4096, stats, 10 * kSec);
  CHECK(has(t, rejects("core", RejectReason::RiskLimit) + " 1"));
  CHECK(has(t, rejects("core", RejectReason::SelfTradePrevention) + " 0"));
  CHECK(has(t, rejects("gateway", RejectReason::Overload) + " 1"));
  CHECK(has(t, rejects("gateway", RejectReason::InvalidTick) + " 1"));
  CHECK(has(t, rejects("core", RejectReason::Overload) + " 0"));
  CHECK(has(t, "lob_rate_limited_total 2"));
  CHECK(has(t, "lob_reports_total{kind=\"accepted\"} 1"));
  CHECK(has(t, "lob_reports_total{kind=\"fill\"} 2"));
  CHECK(has(t, "lob_reports_total{kind=\"cancelled\"} 1"));
  CHECK(has(t, "lob_trades_total 1"));
  CHECK(has(t, "lob_ring_depth 17"));
  CHECK(has(t, "lob_ring_capacity 4096"));
  CHECK(has(t, "lob_last_sequence 4"));
  CHECK(has(t, "lob_resting_orders 2"));
  CHECK(has(t, "lob_batch_receipt_timestamp_seconds 8"));
  CHECK(has(t, "lob_last_overload_timestamp_seconds 9"));
  CHECK(has(t, "lob_metrics_timestamp_seconds 10"));
  CHECK(m.overloads() == 1);
}

// Overload end to end through the real gateway and ring: the caller counts the reject, as the
// API edge does (overload_and_timeout in test_api.cpp).
void overload_from_a_full_ring_is_visible() {
  auto ring = std::make_unique<lob::gateway::CommandRing>();  // nothing consumes it
  lob::gateway::Gateway gw(vod(), *ring);
  lob::metrics::Metrics m;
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
  const std::string t = m.render(ring->size(), ring->capacity(), {}, 10 * kSec);
  CHECK(has(t, rejects("gateway", RejectReason::Overload) + " 3"));
  CHECK(has(t, "lob_ring_depth 4096"));
  CHECK(has(t, "lob_ring_capacity 4096"));
  CHECK(has(t, "lob_last_overload_timestamp_seconds 9"));
}

// The log of lob_core during an overload. Its order limit, 50 a second, cannot fill the ring over HTTP
// (design-doc/02 7.2), so this fills the ring through the gateway, and nothing consumes it.
void overload_is_logged_until_the_ring_has_room() {
  const fs::path file = tmp.path / "stdout";
  std::fflush(stdout);
  const int saved = ::dup(STDOUT_FILENO);
  const int to = ::open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  CHECK(saved >= 0 && to >= 0 && ::dup2(to, STDOUT_FILENO) == STDOUT_FILENO);
  // The log lines so far, without their time and level.
  const auto lines = [&file] {
    std::ifstream in(file);
    std::vector<std::string> out;
    for (std::string l; std::getline(in, l);) out.push_back(l.substr(l.find("\"event\"")));
    return out;
  };
  const auto await = [&lines](std::size_t n) {
    for (int i = 0; i < 600 && lines().size() < n; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(lines().size() == n);
  };
  auto ring = std::make_unique<lob::gateway::CommandRing>();
  lob::gateway::Gateway gw(vod(), *ring);
  lob::metrics::Metrics m;
  lob::engine::Stats stats;
  stats.last_sequence = 7;
  lob::ClientOrderId id = 0;
  const auto reject = [&] {  // the next command that finds a full ring
    for (;;)
      if (const auto r = gw.submit({"VOD", 8, ++id, lob::Side::Buy, lob::OrderType::Limit,
                                    lob::TimeInForce::GoodTillCancelled, "1.00", 10})) {
        CHECK(*r == RejectReason::Overload);
        return m.on_gateway_reject(*r, 9 * kSec);
      }
  };
  {
    const lob::metrics::OverloadLog log(m, *ring, stats);
    reject();
    await(1);
    CHECK(lines()[0] ==
          R"("event":"overload","overload_rejects":1,"ring_depth":4096,"last_sequence":7})");
    // Two more looks: nobody sends anything new, but the ring is still full.
    std::this_thread::sleep_for(std::chrono::milliseconds(2500));
    CHECK(lines().size() == 1);
    CHECK(ring->try_pop());
    await(2);
    CHECK(lines()[1] ==
          R"("event":"overload_cleared","overload_rejects":1,"ring_depth":4095,"last_sequence":7})");
    reject();
  }  // stopped at once: the last look has the second overload
  await(3);
  CHECK(lines()[2] ==
        R"("event":"overload","overload_rejects":2,"ring_depth":4096,"last_sequence":7})");
  std::fflush(stdout);
  CHECK(::dup2(saved, STDOUT_FILENO) == STDOUT_FILENO && ::close(saved) == 0 && ::close(to) == 0);
}

// The counters and the latencies are from this time on. After a restart it is another one, which is how
// a page knows that the numbers begin again.
void the_start_of_the_counts_is_visible() {
  const auto seconds = [] { return static_cast<double>(lob::gateway::now_ns() / kSec); };
  const double before = seconds();
  const lob::metrics::Metrics m;
  const double after = seconds();
  for (const std::int64_t now : {lob::gateway::now_ns(), lob::gateway::now_ns() + 100 * kSec}) {
    const double start =
        prom::value(prom::parse(m.render(0, 4096, {}, now)), "lob_start_timestamp_seconds");
    CHECK(start >= before && start <= after);
  }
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

// The bound that the HELP text and the design document state: a quantile is never below the exact
// nearest-rank one and at most 1/32 above it, for a value of any size.
bool within_bound(std::uint64_t got, std::uint64_t exact) {
  return got >= exact && got - exact <= exact / 32;
}
void quantiles_stay_within_the_stated_bound() {
  const std::uint64_t one = 1, top = std::numeric_limits<std::int64_t>::max();
  for (int bit = 0; bit < 63; ++bit)
    for (const std::uint64_t v : {(one << bit) - 1, one << bit, (one << bit) + 1, top >> bit}) {
      Histogram h;
      h.record(static_cast<std::int64_t>(v));
      const auto s = h.summary();
      CHECK(s.count == 1 && s.sum_ns == v);
      for (const std::uint64_t q : s.quantile_ns) CHECK(within_bound(q, v));
    }
  std::mt19937_64 rng(28);
  for (const std::size_t n : {1, 2, 99, 100, 101, 999, 1000, 1001, 20'000}) {
    Histogram h;
    std::vector<std::uint64_t> all;
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < n; ++i) {
      all.push_back((rng() >> 24) >> rng() % 40);  // every size, up to 2^40 ns: 18 minutes
      sum += all.back();
      h.record(static_cast<std::int64_t>(all.back()));
    }
    std::sort(all.begin(), all.end());
    const auto s = h.summary();
    CHECK(s.count == n && s.sum_ns == sum);
    for (std::size_t i = 0; i < Histogram::kQuantiles.size(); ++i)
      CHECK(within_bound(s.quantile_ns[i],
                         all[(n * Histogram::kQuantiles[i].permille + 999) / 1000 - 1]));
  }
  Histogram back;  // the wall clock was set back between the two reads
  back.record(-5);
  CHECK(back.summary().count == 1 && back.summary().sum_ns == 0);
}

// One value for each command, from its own receipt stamp, though its batch has one commit and one
// clock read after it. The value ends before the consumer gets the report. The commit has one value
// for each batch.
void latency_is_per_command_and_commit_is_per_batch() {
  auto ring = std::make_unique<lob::gateway::CommandRing>();
  constexpr std::int64_t kCommands = 100;  // two batches: 64 and 36
  const std::int64_t start = lob::gateway::now_ns();
  // Command i was received (101 - i) * 10 ms before the start.
  const auto received = [&](std::int64_t i) { return start - (kCommands + 1 - i) * 10 * kMs; };
  for (std::int64_t i = 1; i <= kCommands; ++i)
    CHECK(ring->try_push(order(static_cast<lob::Sequence>(i), received(i), lob::Side::Buy, 100)));
  std::uint64_t seen = 0;  // by the consumer: receipt to the arrival of the report
  lob::engine::Engine eng(vod(), *ring, tmp.path / "latency.log", [&](const ExecutionReport& r) {
    seen += static_cast<std::uint64_t>(lob::gateway::now_ns() -
                                       received(static_cast<std::int64_t>(r.sequence)));
  });
  eng.stop();
  const std::int64_t took = lob::gateway::now_ns() - start;

  const auto s = eng.stats().receipt_to_report.summary();
  CHECK(s.count == kCommands);
  // Of the 50th, the 99th and, two times, the 100th command in age.
  const std::int64_t rank_ms[] = {500, 990, 1000, 1000};
  for (std::size_t i = 0; i < s.quantile_ns.size(); ++i) {
    const auto q = static_cast<std::int64_t>(s.quantile_ns[i]);
    const std::int64_t most = rank_ms[i] * kMs + took;
    CHECK(q >= rank_ms[i] * kMs && q <= most + most / 32);
  }
  CHECK(s.sum_ns >= 50'500 * kMs && s.sum_ns <= seen);

  const auto c = eng.stats().log_commit.summary();
  CHECK(c.count == 2);
  CHECK(c.sum_ns > 0 && c.sum_ns <= static_cast<std::uint64_t>(took));
}

// The disk hangs: two commands are out of the ring and have no report. The metrics show since when
// the oldest one waits, which is how health.py sees a stuck core. The latency holds the time of the
// commit.
void a_commit_that_hangs_is_visible_and_in_the_latency() {
  auto ring = std::make_unique<lob::gateway::CommandRing>();
  const lob::metrics::Metrics m;
  std::atomic<const lob::engine::Stats*> stats{nullptr};
  const auto test_thread = std::this_thread::get_id();
  const std::int64_t received = lob::gateway::now_ns() - 20 * kSec, second = received + 5 * kSec;
  // In the ring before the engine starts, so they are one batch.
  CHECK(ring->try_push(order(1, received, lob::Side::Buy, 100)));
  CHECK(ring->try_push(order(2, second, lob::Side::Buy, 100)));
  std::string during;
  std::int64_t synced = 0;
  during_fsync = [&] {
    if (std::this_thread::get_id() == test_thread) return;  // the start of the log
    while (!stats) std::this_thread::yield();
    during = m.render(ring->size(), ring->capacity(), *stats.load(), lob::gateway::now_ns());
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    synced = lob::gateway::now_ns();
  };
  lob::engine::Engine eng(vod(), *ring, tmp.path / "hang.log", [](const ExecutionReport&) {});
  stats = &eng.stats();
  eng.stop();
  during_fsync = {};
  const auto t = prom::parse(during);
  CHECK(prom::value(t, "lob_ring_depth") == 0 && prom::value(t, "lob_last_sequence") == 0);
  CHECK(prom::value(t, "lob_batch_receipt_timestamp_seconds") ==
        static_cast<double>(received / kSec));
  CHECK(eng.stats().batch_receipt_ns == 0);  // no batch is in work now
  CHECK(eng.stats().receipt_to_report.summary().sum_ns >=
        static_cast<std::uint64_t>(synced - received + synced - second));
  CHECK(eng.stats().log_commit.summary().sum_ns >= 20 * kMs);
}

// The EventSink call lets the API answer a client. By then the metrics hold the client's command.
void metrics_hold_a_command_before_its_answer() {
  auto ring = std::make_unique<lob::gateway::CommandRing>();
  lob::metrics::Metrics m;
  const lob::engine::Stats* stats = nullptr;  // set before the first command
  int batches = 0;
  lob::engine::Engine eng(
      vod(), *ring, tmp.path / "answer.log", [&](const ExecutionReport& r) { m.on_report(r); },
      [&](const std::vector<lob::Event>& events) {
        const auto last = static_cast<double>(
            std::visit([](const auto& e) { return e.header.sequence; }, events.back()));
        const auto t = prom::parse(m.render(0, 4096, *stats, 1));
        CHECK(prom::value(t, "lob_last_sequence") == last);
        CHECK(prom::value(t, "lob_resting_orders") == last);
        CHECK(prom::value(t, "lob_reports_total", {{"kind", "accepted"}}) == last);
        CHECK(prom::value(t, kReceiptToReport, {}, "_count") == last);
        CHECK(prom::value(t, kLogCommit, {}, "_count") == ++batches);
        CHECK(stats->batch_receipt_ns != 0);  // the batch is in work until its sinks are done
      });
  stats = &eng.stats();
  for (lob::Sequence i = 1; i <= 3; ++i)
    CHECK(ring->try_push(order(i, lob::gateway::now_ns(), lob::Side::Buy, 100)));
  eng.stop();
  CHECK(batches > 0 && eng.stats().last_sequence == 3);
}

// A restart takes up the sequence and the book from the log. Every counter starts again at zero.
void metrics_are_right_after_a_recovery() {
  const fs::path log = tmp.path / "recovery.log", snap = tmp.path / "recovery.snap";
  auto ring = std::make_unique<lob::gateway::CommandRing>();
  {
    for (lob::Sequence i = 1; i <= 4; ++i)
      CHECK(ring->try_push(order(i, 0, lob::Side::Sell, 100 + static_cast<lob::PriceTicks>(i))));
    CHECK(ring->try_push(order(5, 0, lob::Side::Buy, 101)));  // fills the first sell
    CHECK(ring->try_push(lob::CancelOrder{6, 0, 2, 99}));     // no such order
    lob::metrics::Metrics m;
    lob::engine::Engine eng(vod(), *ring, log, [&](const ExecutionReport& r) { m.on_report(r); });
    eng.stop();
    const auto t = prom::parse(m.render(0, 4096, eng.stats(), 1));
    CHECK(prom::value(t, "lob_last_sequence") == 6 && prom::value(t, "lob_resting_orders") == 3);
    CHECK(prom::value(t, "lob_trades_total") == 1);
    CHECK(prom::value(t, "lob_rejects_total",
                      {{"source", "core"}, {"reason", "UnknownOrder"}}) == 1);
  }

  auto rec = lob::recovery::recover(log, snap);
  const auto resting = static_cast<double>(rec.state.book.size());
  lob::metrics::Metrics m;
  lob::engine::Engine eng(vod(), *ring, log, [&](const ExecutionReport& r) { m.on_report(r); },
                          {}, std::move(rec.state), snap);
  const std::int64_t now = lob::gateway::now_ns();
  auto t = prom::parse(m.render(ring->size(), ring->capacity(), eng.stats(), now));
  CHECK(rec.last_sequence == 6 && prom::value(t, "lob_last_sequence") == 6);
  CHECK(resting == 3 && prom::value(t, "lob_resting_orders") == 3);
  CHECK(prom::value(t, "lob_batch_receipt_timestamp_seconds") == 0);  // or it would be stale
  CHECK(prom::value(t, "lob_last_overload_timestamp_seconds") == 0);
  for (const char* metric : {"lob_reports_total", "lob_trades_total", "lob_rejects_total"})
    for (const auto& s : t.at(metric).samples) CHECK(s.value == 0);
  for (const auto& metric : {kReceiptToReport, kLogCommit}) {
    CHECK(prom::value(t, metric, {}, "_count") == 0 && prom::value(t, metric, {}, "_sum") == 0);
    CHECK(std::isnan(prom::value(t, metric, {{"quantile", "0.5"}})));
  }

  // The first command after it: a cancel of an order that rested before the restart.
  CHECK(ring->try_push(lob::CancelOrder{7, now, 2, 2}));
  eng.stop();
  t = prom::parse(m.render(0, 4096, eng.stats(), now));
  CHECK(prom::value(t, "lob_last_sequence") == 7 && prom::value(t, "lob_resting_orders") == 2);
  CHECK(prom::value(t, "lob_reports_total", {{"kind", "cancelled"}}) == 1);
  CHECK(prom::value(t, kReceiptToReport, {}, "_count") == 1);
}

// Scrapes while the matching thread runs: every text is valid, and no counter goes down. Each fsync,
// of a log commit or of the snapshot write, happens while the batch shows its receipt time.
void scrape_under_load_is_valid() {
  auto ring = std::make_unique<lob::gateway::CommandRing>();
  lob::gateway::Gateway gw(vod(), *ring);
  lob::metrics::Metrics m;
  const lob::engine::Stats* stats = nullptr;  // set before the first command
  during_fsync = [&] {
    if (stats) CHECK(stats->batch_receipt_ns != 0);
  };
  const fs::path snap = tmp.path / "load.snap";
  lob::engine::Engine eng(vod(), *ring, tmp.path / "load.log",
                          [&](const ExecutionReport& r) { m.on_report(r); }, {}, {}, snap);
  stats = &eng.stats();
  constexpr std::uint64_t kCommands = 7'000;  // 10'500 log records: one snapshot, at 10'000
  std::uint64_t refused = 0;
  std::atomic<bool> done{false};
  std::thread producer([&] {
    for (lob::ClientOrderId id = 1; id <= kCommands; ++id) {
      const lob::Side side = id % 2 ? lob::Side::Buy : lob::Side::Sell;
      const lob::gateway::NewOrderRequest req{"VOD", id % 2 + 1, id, side, lob::OrderType::Limit,
                                              lob::TimeInForce::GoodTillCancelled, "1.00", 1};
      while (const auto why = gw.submit(req)) {
        m.on_gateway_reject(*why, kSec);
        ++refused;
        std::this_thread::yield();
      }
    }
    done = true;
  });
  const auto scrape = [&] {
    return prom::parse(m.render(ring->size(), ring->capacity(), eng.stats(), kSec));
  };
  prom::Text last = scrape();
  while (!done) {
    prom::Text t = scrape();
    for (const auto& [name, metric] : t)
      for (std::size_t i = 0; i < metric.samples.size(); ++i) {
        const auto& s = metric.samples[i];
        if (metric.type == "counter" || s.name == name + "_count" || s.name == name + "_sum")
          CHECK(s.value >= last.at(name).samples[i].value);
      }
    last = std::move(t);
  }
  producer.join();
  eng.stop();
  during_fsync = {};
  CHECK(fs::exists(snap));
  const prom::Text t = scrape();
  CHECK(prom::value(t, "lob_last_sequence") == kCommands);
  CHECK(prom::value(t, "lob_resting_orders") == 0);
  CHECK(prom::value(t, "lob_trades_total") == kCommands / 2);
  CHECK(prom::value(t, kReceiptToReport, {}, "_count") == kCommands);
  CHECK(prom::value(t, kLogCommit, {}, "_count") >= kCommands / 64.0);
  CHECK(prom::value(t, "lob_rejects_total", {{"source", "gateway"}, {"reason", "Overload"}}) ==
        static_cast<double>(refused));
}

void text_is_valid_prometheus() {
  const lob::metrics::Metrics m;
  lob::engine::Stats stats;
  auto t = prom::parse(m.render(0, 4096, stats, 0));
  CHECK(t.size() == 14);
  CHECK(t.at(kReceiptToReport).type == "summary" && t.at(kLogCommit).type == "summary");
  CHECK(std::isnan(prom::value(t, kLogCommit, {{"quantile", "0.999"}})));  // no value yet
  // The HELP text says what the numbers are and how far off they can be.
  for (const auto& metric : {kReceiptToReport, kLogCommit}) {
    CHECK(t.at(metric).help.find("Wall clock") != std::string::npos);
    CHECK(t.at(metric).help.find("1/32") != std::string::npos);
  }

  for (int i = 0; i < 1000; ++i) stats.receipt_to_report.record(50);
  stats.receipt_to_report.record(2 * kSec);
  stats.log_commit.record(1'234'567'890'123);
  const std::string text = m.render(0, 4096, stats, 0);
  CHECK(has(text, kReceiptToReport + "{quantile=\"0.5\"} 0.000000050"));
  CHECK(has(text, kReceiptToReport + "{quantile=\"0.99\"} 0.000000050"));
  CHECK(has(text, kReceiptToReport + "{quantile=\"0.999\"} 0.000000050"));
  CHECK(has(text, kReceiptToReport + "_sum 2.000050000"));
  CHECK(has(text, kReceiptToReport + "_count 1001"));
  CHECK(has(text, kLogCommit + "_sum 1234.567890123"));
  t = prom::parse(text);
  const double most = prom::value(t, kReceiptToReport, {{"quantile", "1"}});  // the one slow value
  CHECK(most >= 2 && most <= 2 + 2 / 32.0);
  CHECK(prom::value(t, kLogCommit, {{"quantile", "0.5"}}) >= 1234.567890123);
}

void label_values_are_escaped() {
  const std::string hostile = "a\\b\"c\nd,e}=\\n";
  std::string text = "# HELP m help\n# TYPE m gauge\n";
  lob::metrics::sample(text, "m", {{"x", hostile}, {"y", ""}}, "1");
  CHECK(has(text, R"(m{x="a\\b\"c\nd,e}=\\n",y=""} 1)"));
  CHECK(prom::value(prom::parse(text), "m", {{"x", hostile}, {"y", ""}}) == 1);
}

// The parser proves something only if it refuses bad text.
void the_parser_refuses_bad_text() {
  const std::string h = "# HELP a_total x\n# TYPE a_total counter\n", ok = h + "a_total 1\n";
  const std::string s = "# HELP s x\n# TYPE s summary\n", sum = "s_sum 1\ns_count 1\n";
  const std::string q = "s{quantile=\"0.5\"} 1\n";
  CHECK(prom::parse(ok).at("a_total").samples.size() == 1);
  CHECK(prom::parse(s + q + sum).at("s").samples.size() == 3);
  CHECK(prom::parse("# HELP g a\\\\b\\nc\n# TYPE g gauge\ng -1.5e3\n").at("g").help == "a\\b\nc");
  const std::vector<std::string> refused = {
      // Lines and their order.
      "", "\n", h + "a_total 1", h + "\na_total 1\n", h, "a_total 1\n" + h,
      "# TYPE a_total counter\na_total 1\n", "# HELP a_total x\na_total 1\n", ok + h,
      ok + "a_total 2\n", ok + "b 1\n", ok + "# TYPE a_total counter\n", ok + "# a comment\n",
      "# HELP a_total\n# TYPE a_total counter\na_total 1\n",
      "# HELP a_total x\\y\n# TYPE a_total counter\na_total 1\n",
      "# HELP a x\n# TYPE b gauge\na 1\n", "# HELP a x\n# TYPE a histogram\na 1\n",
      // Values.
      h + "a_total -1\n", h + "a_total NaN\n", h + "a_total 1 1700000000\n", h + "a_total  1\n",
      h + "a_total 0x10\n", h + "a_total 1s\n", h + "a_total one\n", h + "a_total\n",
      "# HELP a x\n# TYPE a counter\na 1\n",
      // Labels.
      h + "a_total{} 1\n", h + "a_total{x=1} 1\n", h + "a_total{x=\"1\" 1\n",
      h + "a_total{x=\"1\",} 1\n", h + "a_total{x=\"a\\tb\"} 1\n", h + "a_total{x=\"a\nb\"} 1\n",
      h + "a_total{x=\"a\"b\"} 1\n", h + "a_total{0=\"1\"} 1\n", h + "a_total{x:y=\"1\"} 1\n",
      h + "a_total{x=\"1\",x=\"2\"} 1\n",
      // Summaries.
      s + q, s + q + "s_sum 1\n", s + "s 1\n" + sum, s + "s{quantile=\"2\"} 1\n" + sum,
      s + "s{quantile=\"0.9\"} 1\n" + q + sum, s + "s{quantile=\"0.5\"} NaN\n" + sum,
      s + q + "s{quantile=\"0.9\"} 0.5\n" + sum};
  CHECK(refused.size() == 43);  // the number in design-doc/02 10
  for (const std::string& text : refused) {
    bool threw = false;
    try {
      (void)prom::parse(text);
    } catch (const std::runtime_error&) {
      threw = true;
    }
    if (!threw) std::fprintf(stderr, "accepted:\n%s", text.c_str());
    CHECK(threw);
  }
}

void log_lines_are_json_with_escaped_values() {
  const std::int64_t t = 1'767'225'600 * kSec + 123'000'000;  // 2026-01-01T00:00:00.123Z
  CHECK(lob::logjson::line(t, "info", "started", {{"symbol", "DE\"M\\O\n\x01"}, {"last_sequence", 42}}) ==
        R"({"ts":"2026-01-01T00:00:00.123Z","level":"info","event":"started","symbol":"DE\"M\\O\n\u0001","last_sequence":42})");
}
}  // namespace

int main() {
  every_reason_listed_before_it_happens();
  rejects_by_reason_and_ring_depth_visible();
  overload_from_a_full_ring_is_visible();
  overload_is_logged_until_the_ring_has_room();
  the_start_of_the_counts_is_visible();
  ring_depth_counts_waiting_commands();
  quantiles_stay_within_the_stated_bound();
  latency_is_per_command_and_commit_is_per_batch();
  a_commit_that_hangs_is_visible_and_in_the_latency();
  metrics_hold_a_command_before_its_answer();
  metrics_are_right_after_a_recovery();
  scrape_under_load_is_valid();
  the_parser_refuses_bad_text();
  text_is_valid_prometheus();
  label_values_are_escaped();
  log_lines_are_json_with_escaped_values();
  return 0;
}
