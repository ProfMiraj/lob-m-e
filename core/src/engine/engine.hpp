#pragma once
// Matching thread (T15, design-doc/02 4 steps 6-13, 5 and 6.2): the only consumer of one
// instrument's command ring and the only writer of its book, risk state and event log.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#include "gateway/gateway.hpp"
#include "lob/array_book.hpp"
#include "log/event_log.hpp"
#include "log/snapshot.hpp"
#include "metrics/histogram.hpp"
namespace lob::engine {
// The book type, fixed at compile time: Book A. Only the benchmark's Book B targets (T21,
// CMakeLists.txt) define LOB_BOOK_B.
#ifdef LOB_BOOK_B
using Book = ArrayBook;
inline Book make_book(const Instrument& ins) { return Book(ins.band); }
// The fields of snapshot::State that Engine uses, with Book B. The log library holds Book A, so
// this engine has no recovery and no snapshots.
struct State {
  Book book;
  RiskState risk{};
  OrderId last_id{0};
  std::uint64_t record{0};
  Sequence sequence{0};
};
#else
using Book = MapBook;
inline Book make_book(const Instrument&) { return {}; }
using State = snapshot::State;
#endif
// What an order's owner is told, derived from one event. A Trade gives two, aggressor first.
enum class ReportKind : std::uint8_t { Accepted, Rejected, Fill, Cancelled, Amended, Expired };
struct ExecutionReport {
  ReportKind kind;
  Sequence sequence;        // of the command that caused it
  AccountId account;        // the order's owner; the requester if the command names an order
                            // that does not rest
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
// Called on the matching thread once per batch, after the batch's reports, with its events in
// emission order: a consumer of emitted events (design-doc/02 5), such as market data. Same rules
// as ReportSink. Its call tells a consumer that every report of the batch is out.
using EventSink = std::function<void(const std::vector<Event>&)>;

// What the matching thread publishes for the metrics (T28), once per batch, after the batch's
// reports and before its EventSink call, so that a client that the call lets answer finds its own
// command here. Any thread reads it, without a lock. The first two start from the recovered state;
// the histograms start empty. What each latency is and is not: design-doc/02 10.
struct Stats {
  std::atomic<Sequence> last_sequence{0};        // of the last command reported
  std::atomic<std::uint64_t> resting_orders{0};  // in the book
  // The receipt stamp of the first, so the oldest, command of the batch in work; 0 between batches.
  // Set before its commit. An old one shows a matching thread that is stuck, also when the ring is
  // empty, or that far behind: the time since the receipt includes the wait in the ring.
  std::atomic<TimestampNs> batch_receipt_ns{0};
  metrics::Histogram receipt_to_report;  // each command: ingress stamp to the end of its commit
  metrics::Histogram log_commit;         // each batch: log write and fsync
};

// The state of the matching thread between two batches, for a replay to compare with (T17).
struct LiveHash {
  std::uint64_t record;  // the state covers the log up to here, and the log on disk has it all
  Sequence sequence;     // of that record
  std::uint64_t hash;    // state_hash with no trades: the engine keeps none
  std::chrono::steady_clock::duration took;  // how long the matching thread did nothing else
};
inline constexpr std::chrono::milliseconds kHashTimeout{2000};

class Engine {
#ifdef LOB_BOOK_B
  Engine(Instrument instrument, gateway::CommandRing& ring, const std::filesystem::path& log_file,
         ReportSink sink, EventSink events, State state, std::filesystem::path snapshot_file);

 public:
  // Book B: a new log and an empty book on the instrument's band. The constructor above is private,
  // so a call that passes a recovered state or a snapshot file does not compile.
  Engine(Instrument ins, gateway::CommandRing& ring, const std::filesystem::path& log_file,
         ReportSink sink, EventSink events = {})
      : Engine(ins, ring, log_file, std::move(sink), std::move(events), State{make_book(ins)},
               {}) {}
#else
 public:
  // Opens the event log at log_file and starts the matching thread from state: the default for a
  // new log, recovery::recover's for one that holds records (T12). With a snapshot_file, the
  // thread replaces it as the log grows (design-doc/02 6.4); if it cannot, it logs snapshot_failed
  // and goes on. Throws what eventlog::Writer throws, and std::runtime_error if state does not
  // cover the whole log.
  Engine(Instrument instrument, gateway::CommandRing& ring, const std::filesystem::path& log_file,
         ReportSink sink, EventSink events = {}, State state = {},
         std::filesystem::path snapshot_file = {});
#endif
  ~Engine() { stop(); }
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Drains and joins: every command pushed before the call is matched, logged, committed and
  // reported before it returns. Stop the producer first. A second call does nothing.
  void stop();
  // The last order id issued (ids are 1, 2, 3...: one per NewOrder, rejected ones included).
  // Read it only after stop().
  OrderId last_id() const { return state_.last_id; }
  const Stats& stats() const { return stats_; }
  // Asks the matching thread for its hash and waits. nullopt if there is none within kHashTimeout:
  // the thread hangs in a commit, or has ended. One caller at a time. The hash of a book with many
  // orders takes the thread many milliseconds, in which no command goes on (design-doc/02 7.3), so
  // the caller must limit how often a client can get here.
  std::optional<LiveHash> live_hash();

 private:
  struct Owner {
    AccountId account;
    ClientOrderId client_id;
  };
  void run();
  std::size_t batch();
  void process(const Command& c);
  void report(const Event& e);
  void answer_hash();

  Instrument instrument_;
  gateway::CommandRing& ring_;
  eventlog::Writer log_;
  ReportSink sink_;
  EventSink event_sink_;
  State state_;  // book, risk state, last order id, and the log record they stand at
  std::filesystem::path snapshot_file_;
  std::unordered_map<OrderId, Owner> owners_;  // orders still open: events name only their id
  std::vector<Event> events_;                  // of the command being processed
  std::vector<ExecutionReport> pending_;       // of the batch, released after its commit
  std::vector<Event> batch_events_;            // of the batch, for event_sink_
  Stats stats_;
  std::atomic<bool> stopping_{false};
  // live_hash() counts up asked_; the matching thread writes live_ and then sets given_ to the
  // number that it answered. So nobody writes live_ while the caller of that number reads it.
  std::atomic<std::uint64_t> asked_{0}, given_{0};
  LiveHash live_{};
  std::thread thread_;

 public:
  // The type of the book that state_ holds. A benchmark result takes its book's name from here.
  using Book = decltype(state_.book);
};
}  // namespace lob::engine
