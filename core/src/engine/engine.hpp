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
#include "lob/array_book.hpp"
#include "lob/risk.hpp"
#include "log/event_log.hpp"
namespace lob::engine {
// The book type, fixed at compile time: Book A. Only the benchmark's Book B targets (T21,
// CMakeLists.txt) define LOB_BOOK_B.
#ifdef LOB_BOOK_B
using Book = ArrayBook;
inline Book make_book(const Instrument& ins) { return Book(ins.band); }
#else
using Book = MapBook;
inline Book make_book(const Instrument&) { return {}; }
#endif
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
  // Opens the event log at log_file and starts the matching thread. Throws what
  // eventlog::Writer throws, and std::runtime_error if the log already holds records: resuming
  // order ids and sequences from a log is recovery (T12).
  Engine(Instrument instrument, gateway::CommandRing& ring, const std::filesystem::path& log_file,
         ReportSink sink);
  ~Engine() { stop(); }
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Drains and joins: every command pushed before the call is matched, logged, committed and
  // reported before it returns. Stop the producer first. A second call does nothing.
  void stop();
  // The last order id issued (ids are 1, 2, 3...: one per NewOrder, rejected ones included).
  // Read it only after stop().
  OrderId last_id() const { return last_id_; }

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
  Book book_ = make_book(instrument_);
  RiskState risk_;
  OrderId last_id_{0};
  std::unordered_map<OrderId, Owner> owners_;  // orders still open: events name only their id
  std::vector<Event> events_;                  // of the command being processed
  std::vector<ExecutionReport> pending_;       // of the batch, released after its commit
  std::atomic<bool> stopping_{false};
  std::thread thread_;
};
}  // namespace lob::engine
