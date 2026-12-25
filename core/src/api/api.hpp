#pragma once
// API edge, part 1 (T17; design-doc/02 7; contract docs/api.md): every route is a function of a
// request, with no transport. Part 2 adds the HTTP/WebSocket server around Api::handle; nothing
// here opens a socket. Matching, book and risk never depend on this module (design-doc/02 2).
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include "api/json.hpp"
#include "engine/engine.hpp"
#include "lob/market_data.hpp"
#include "log/snapshot.hpp"
#include "metrics/metrics.hpp"
namespace lob::api {
inline constexpr std::size_t kMaxBody = 4096;    // bytes; a larger body is 413, never parsed
inline constexpr std::size_t kDiffBuffer = 256;  // diffs kept for WebSocket catch-up
inline constexpr std::chrono::milliseconds kReportTimeout{2000};

struct Request {
  std::string_view method;  // "GET", "POST", ...
  std::string_view path;    // "/orders/12": no query, no /api prefix
  std::string_view query;   // "depth=5": without the '?'; empty if none
  std::string_view body;
};
struct Response {
  int status;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;  // JSON; Prometheus text for GET /metrics
};

// What the API reads, derived from the engine's committed events: never the book itself.
// on_report and on_batch run on the matching thread (the engine's sinks); the rest on API
// threads. One mutex guards it all. The T16 Publisher is touched only on the matching thread
// (its contract); API threads read a copy that the matching thread updates with each diff.
class ReadModel {
 public:
  // Starts from what recovery rebuilt (T12, recovery::Recovered); the defaults are a new log's.
  // Build it before the engine takes the state.
  explicit ReadModel(const snapshot::State& s = {}, const std::vector<Trade>& last_trades = {});
  void on_report(const engine::ExecutionReport& r);
  void on_batch(const std::vector<Event>& events);

  // Before command s is pushed: keep its reports for wait(). forget(s) if the push fails.
  void expect(Sequence s);
  void forget(Sequence s);
  // The reports of command s once its batch is committed and reported; nullopt on timeout.
  // Either way s is forgotten.
  std::optional<std::vector<engine::ExecutionReport>> wait(Sequence s,
                                                           std::chrono::milliseconds timeout);
  md::Snapshot snapshot() const;
  Quantity position(AccountId a) const;  // signed lots from trades: + long, - short
  Sequence committed() const;            // the last command whose batch is reported
  Sequence market_data_sequence() const;
  // The diffs after market data sequence s, oldest first; empty if s is the latest. nullopt if s
  // is older than the buffer or ahead of it: the WebSocket client needs a snapshot.
  std::optional<std::vector<md::Diff>> diffs_after(Sequence s) const;

 private:
  mutable std::mutex mu_;
  std::condition_variable done_;
  md::Publisher publisher_;  // matching thread only
  md::Snapshot view_;        // the publisher's state, as of its last diff
  std::deque<md::Diff> diffs_;
  std::unordered_map<OrderId, AccountId> accounts_;  // open orders: a Trade names only ids
  std::map<AccountId, Quantity> positions_;
  std::map<Sequence, std::vector<engine::ExecutionReport>> waiting_;
  Sequence committed_{0};
};

class Api {
 public:
  // Owns the instrument's gateway: no other producer may push to `ring`. Counts what the gateway
  // refuses in `metrics`, which the engine's report sink feeds too. `stats` is the engine's.
  Api(Instrument instrument, gateway::CommandRing& ring, ReadModel& model,
      lob::metrics::Metrics& metrics, const engine::Stats& stats,
      std::chrono::milliseconds report_timeout = kReportTimeout);
  // Any thread. Every failure is a JSON error response (contract: Errors).
  Response handle(const Request& r);

 private:
  Response new_order(const Request& r, std::string_view);
  Response amend(const Request& r, std::string_view id);
  Response cancel(const Request& r, std::string_view id);
  Response book(const Request& r, std::string_view symbol);
  Response trades(const Request& r, std::string_view);
  Response position(const Request& r, std::string_view);
  Response metrics(const Request& r, std::string_view);
  Response health(const Request& r, std::string_view);
  Response replay(const Request& r, std::string_view);
  Response benchmarks(const Request& r, std::string_view);
  template <class C>
  Response command(const C& c);

  Instrument instrument_;
  const gateway::CommandRing& ring_;  // its depth, for the metrics
  ReadModel& model_;
  lob::metrics::Metrics& metrics_;
  const engine::Stats& stats_;
  std::chrono::milliseconds timeout_;
  std::mutex producer_;  // the gateway's single producer (design-doc/02 5): one submit at a time
  gateway::Gateway gateway_;
};

// WebSocket market data messages (contract: WebSocket market data). Part 2 frames and sends them.
std::string ws_snapshot(const Instrument& ins, const md::Snapshot& s);
std::string ws_diff(const Instrument& ins, const md::Diff& d);
// A client message. Throws Error 400 unless it is {"type":"resnapshot"}.
void parse_ws_request(std::string_view message);
}  // namespace lob::api
