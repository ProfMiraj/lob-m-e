#pragma once
// API edge (T17; design-doc/02 7; contract docs/api.md): every route is a function of a request,
// with no transport. The server around Api::handle is core/src/server; nothing here opens a socket.
// Matching, book and risk never depend on this module (design-doc/02 2).
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include "api/event_tail.hpp"
#include "api/json.hpp"
#include "api/replays.hpp"
#include "engine/engine.hpp"
#include "lob/market_data.hpp"
#include "log/snapshot.hpp"
#include "metrics/metrics.hpp"
namespace lob::api {
inline constexpr std::size_t kMaxBody = 4096;    // bytes; a larger body is 413, never parsed
inline constexpr std::size_t kDiffBuffer = 256;  // diffs kept for WebSocket catch-up
inline constexpr std::size_t kMaxList = 1000;    // orders in one answer: the newest
// Bytes of GET /benchmarks, four times the file of today: each client that does not read its answer
// makes the core hold it.
inline constexpr std::size_t kMaxBenchmarks = 250'000;
inline constexpr std::chrono::milliseconds kReportTimeout{2000};
// The core has no login (the pages send their orders to the ops service, which has one), so these
// two bound what one client can make the core keep. Each order command adds records to the log and,
// for a new order, a client id to the gateway; an account that trades adds an entry to the risk
// state, to the read model and to each snapshot (design-doc/02 7).
// shortcut: one limit for all clients together, so one of them can use it up; give each client its
// own when requests carry a login.
inline constexpr int kOrdersPerSecond = 50;
inline constexpr AccountId kMaxAccount = 9999;
// A resting order stays in the memory of the core until it fills or is cancelled, over a restart
// too, and makes each snapshot and each copy of the book longer.
inline constexpr std::uint64_t kMaxOpenOrders = 100'000;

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
// The body and status of a refused request (contract: Errors).
Response error_response(const Error& e);

// What the API reads, derived from the engine's committed events: never the engine's book.
// on_batch runs on one thread, the Feed's (feed.hpp); the rest on API threads. The matching thread
// takes none of its locks. mu_ is held only for short steps: what a batch changed, one
// account, the diffs a reader has not seen. view_mu_ is for the whole book: a reader can hold it
// as long as a large book takes, and that holds up other readers of the book, but no report. The
// events have a third lock, tail_mu_, held for one look through at most kEventsKept of them.
class ReadModel {
 public:
  // Starts from what recovery rebuilt (T12, recovery::Recovered); the defaults are a new log's.
  // Build it before the engine takes the state. `events` has seen every record of the log.
  explicit ReadModel(const snapshot::State& s = {}, const std::vector<Trade>& last_trades = {},
                     EventTail events = {});
  // One batch of the engine: its events, and the reports that wait() gives out.
  void on_batch(const std::vector<Event>& events,
                const std::vector<engine::ExecutionReport>& reports = {});

  // Before command s is pushed: keep its reports for wait(). forget(s) if the push fails.
  void expect(Sequence s);
  void forget(Sequence s);
  // The reports of command s once its batch is committed and reported; nullopt on timeout.
  // Either way s is forgotten.
  std::optional<std::vector<engine::ExecutionReport>> wait(Sequence s,
                                                           std::chrono::milliseconds timeout);
  // f(book) on the whole book and the tape as of the last diff, without a copy of them.
  template <class F>
  auto read_book(F f) const {
    const std::lock_guard lock(view_mu_);
    catch_up();
    return f(std::as_const(view_));
  }
  md::Snapshot snapshot() const {
    return read_book([](const md::Snapshot& s) { return s; });
  }
  // The open orders of an account by id, the newest `most` of them; `more`: it has older ones too.
  struct OpenOrders {
    std::vector<Order> orders;
    bool more;
  };
  OpenOrders open_orders(AccountId a, std::size_t most) const;
  EventTail::Found events(const EventQuery& q) const;
  Quantity position(AccountId a) const;  // signed lots from trades: + long, - short
  Sequence committed() const;            // the last command whose batch is reported
  Sequence market_data_sequence() const;
  // The diffs after market data sequence s, oldest first; empty if s is the latest. nullopt if s
  // is older than the buffer or ahead of it: the WebSocket client needs a snapshot.
  std::optional<std::vector<md::Diff>> diffs_after(Sequence s) const;

 private:
  std::vector<md::Diff> after(Sequence s) const;  // the diffs after s, which diffs_ must hold
  void catch_up() const;                          // with view_mu_: view_ takes the diffs it lacks
  void trim() const;                              // with mu_: drops the diffs nobody needs
  void opened(const Order& o);                    // with mu_: accounts_ and orders_ have it
  void closed(OrderId id);                        // with mu_: they no longer do

  md::Publisher publisher_;  // on_batch's thread only

  mutable std::mutex mu_;
  std::condition_variable done_;
  // The last kDiffBuffer diffs, and any older one that view_ has not taken yet.
  mutable std::deque<md::Diff> diffs_;
  Sequence sequence_{0};              // of the last diff
  mutable Sequence view_sequence_{0};  // view_ has at least the diffs up to here
  std::unordered_map<OrderId, AccountId> accounts_;  // open orders: a Trade names only ids
  std::map<std::pair<AccountId, OrderId>, Order> orders_;  // the same orders; `state` is not kept
  std::map<AccountId, Quantity> positions_;
  std::map<Sequence, std::vector<engine::ExecutionReport>> waiting_;
  Sequence committed_{0};

  mutable std::mutex view_mu_;  // before mu_, where both are held
  mutable md::Snapshot view_;   // what the publisher had at its sequence

  mutable std::mutex tail_mu_;  // never held with another one
  EventTail tail_;
};

// The body of GET /benchmarks: the bytes of a file, whose content nobody here looks at. Throws
// std::runtime_error if it is not a regular file, cannot be read, is empty or is over
// kMaxBenchmarks.
std::string read_benchmarks(const std::filesystem::path& file);

struct ApiOptions {
  gateway::Start start{};  // where the gateway goes on: recovery gives it
  // Tests use other limits.
  std::chrono::milliseconds report_timeout = kReportTimeout;
  int orders_per_second = kOrdersPerSecond;
  std::uint64_t open_orders = kMaxOpenOrders;
  std::string benchmarks{};  // read_benchmarks' bytes; empty: the route answers 404
};

class Api {
 public:
  // Owns the instrument's gateway: no other producer may push to `ring`. Counts the commands that
  // it and the gateway refuse in `metrics`, which the engine's report sink feeds too. `stats` is
  // the engine's, and `replays` has the engine's log.
  Api(Instrument instrument, gateway::CommandRing& ring, ReadModel& model,
      lob::metrics::Metrics& metrics, const engine::Stats& stats, Replays& replays,
      ApiOptions options = {});
  // Any thread. Every failure is a JSON error response (contract: Errors).
  Response handle(const Request& r);

 private:
  Response new_order(const Request& r, std::string_view);
  Response orders(const Request& r, std::string_view);
  Response amend(const Request& r, std::string_view id);
  Response cancel(const Request& r, std::string_view id);
  Response book(const Request& r, std::string_view symbol);
  Response trades(const Request& r, std::string_view);
  Response position(const Request& r, std::string_view);
  Response events(const Request& r, std::string_view);
  Response metrics(const Request& r, std::string_view);
  Response health(const Request& r, std::string_view);
  Response replay(const Request& r, std::string_view);
  Response replays(const Request& r, std::string_view);
  Response benchmarks(const Request& r, std::string_view);
  template <class C>
  Response command(const C& c);

  Instrument instrument_;
  const gateway::CommandRing& ring_;  // its depth, for the metrics
  ReadModel& model_;
  lob::metrics::Metrics& metrics_;
  const engine::Stats& stats_;
  Replays& replays_;
  ApiOptions options_;  // `start` is moved into the gateway
  std::mutex producer_;  // the gateway's single producer (design-doc/02 5): one submit at a time
  gateway::Gateway gateway_;
  std::chrono::seconds second_{0};  // that orders_in_second_ counts
  int orders_in_second_{0};
};

// WebSocket market data messages (contract: WebSocket market data).
std::string ws_snapshot(const Instrument& ins, const md::Snapshot& s);
std::string ws_diff(const Instrument& ins, const md::Diff& d);
// A client message. Throws Error 400 unless it is {"type":"resnapshot"}.
void parse_ws_request(std::string_view message);
}  // namespace lob::api
