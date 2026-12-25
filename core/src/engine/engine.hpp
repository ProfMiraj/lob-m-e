#pragma once
// Matching thread (T15, design-doc/02 4 steps 6-13, 5 and 6.2): the only consumer of one
// instrument's command ring and the only writer of its book, risk state and event log.
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <thread>
#include <unordered_map>
#include <vector>
#include "gateway/gateway.hpp"
#include "log/event_log.hpp"
#include "log/snapshot.hpp"
namespace lob::engine {
// What an order's owner is told, derived from one event. A Trade gives two, aggressor first.
enum class ReportKind : std::uint8_t { Accepted, Rejected, Fill, Cancelled, Amended, Expired };
struct ExecutionReport {
  ReportKind kind;
  Sequence sequence;        // of the command that caused it
  AccountId account;        // the order's owner; for a reject, the requester
  ClientOrderId client_id;  // 0 when a cancel or amend names an order the core no longer holds
  OrderId order_id;
  PriceTicks price;    // Fill: the trade price. Accepted, Amended: the order's price. Else 0
  Quantity quantity;   // Fill: lots traded. Accepted, Amended: the order's total. Cancelled,
                       // Expired: lots taken off the book. Rejected: 0
  Quantity remaining;  // lots the order still has open after the event
  RejectReason reason;  // Rejected, or SelfTradePrevention on an STP cancel; zero otherwise
  bool operator==(const ExecutionReport&) const = default;
};
// Called on the matching thread, only after the log has committed the report's command. Must
// not throw or block for long: it holds up every later command.
using ReportSink = std::function<void(const ExecutionReport&)>;

class Engine {
 public:
  // Opens the event log at log_file and starts the matching thread from state: the default for a
  // new log, recovery::recover's for one that holds records (T12). With a snapshot_file, the
  // thread replaces it as the log grows (design-doc/02 6.4). Throws what eventlog::Writer throws,
  // and std::runtime_error if state does not cover the whole log.
  Engine(Instrument instrument, gateway::CommandRing& ring, const std::filesystem::path& log_file,
         ReportSink sink, snapshot::State state = {}, std::filesystem::path snapshot_file = {});
  ~Engine() { stop(); }
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Drains and joins: every command pushed before the call is matched, logged, committed and
  // reported before it returns. Stop the producer first. A second call does nothing.
  void stop();
  // The last order id issued (ids are 1, 2, 3...: one per NewOrder, rejected ones included).
  // Read it only after stop().
  OrderId last_id() const { return state_.last_id; }

 private:
  struct Owner {
    AccountId account;
    ClientOrderId client_id;
  };
  void run();
  std::size_t batch();
  void process(const Command& c);
  void report(const Event& e);

  Instrument instrument_;
  gateway::CommandRing& ring_;
  eventlog::Writer log_;
  ReportSink sink_;
  snapshot::State state_;  // book, risk state, last order id, and the log record they stand at
  std::filesystem::path snapshot_file_;
  std::unordered_map<OrderId, Owner> owners_;  // orders still open: events name only their id
  std::vector<Event> events_;                  // of the command being processed
  std::vector<ExecutionReport> pending_;       // of the batch, released after its commit
  std::atomic<bool> stopping_{false};
  std::thread thread_;
};
}  // namespace lob::engine
