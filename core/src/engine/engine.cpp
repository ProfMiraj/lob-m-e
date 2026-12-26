// Matching thread (T15). Loop, batching, ack and shutdown policy: design-doc/02 6.2.
#include "engine/engine.hpp"
#include <array>
#include <chrono>
#include <stdexcept>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>
#include "lob/state_hash.hpp"
#include "metrics/log.hpp"
namespace lob::engine {
namespace {
// shortcut: fixed batch; it bounds how long a batch's first command waits for its ack. Size it
// from the T18 benchmark.
constexpr std::size_t kMaxBatch = 64;
// Log records between snapshots (T12): how many a restart re-runs through the matching code.
// shortcut: fixed, and the matching thread waits for the write; measure the wait, and move the
// write off the thread if it shows.
constexpr std::uint64_t kSnapshotEvery = 10'000;
#ifndef LOB_BOOK_B
// shortcut: instruments have no config version yet; store it here when they do.
constexpr std::uint64_t kConfigVersion = 1;
#endif
}  // namespace

Engine::Engine(Instrument instrument, gateway::CommandRing& ring,
               const std::filesystem::path& log_file, ReportSink sink, EventSink events,
               State state, std::filesystem::path snapshot_file)
    : instrument_(std::move(instrument)),
      ring_(ring),
      log_(log_file, instrument_.symbol),
      sink_(std::move(sink)),
      event_sink_(std::move(events)),
      state_(std::move(state)),
      snapshot_file_(std::move(snapshot_file)) {
  if (log_.committed() != state_.record)
    throw std::runtime_error("event log " + log_file.string() + " holds " +
                             std::to_string(log_.committed()) + " records, the state covers " +
                             std::to_string(state_.record) + "; recover from the log first (T12)");
  for (const Side side : {Side::Buy, Side::Sell})
    for (const Order& o : state_.book.orders(side))
      owners_.emplace(o.id, Owner{o.account, o.client_id});
  stats_.last_sequence = state_.sequence;
  stats_.resting_orders = state_.book.size();
  thread_ = std::thread([this] { run(); });
}

void Engine::stop() {
  if (!thread_.joinable()) return;
  stopping_.store(true, std::memory_order_release);
  thread_.join();
}

std::optional<LiveHash> Engine::live_hash() {
  const auto until = std::chrono::steady_clock::now() + kHashTimeout;
  const std::uint64_t mine = asked_.load(std::memory_order_relaxed) + 1;
  asked_.store(mine, std::memory_order_release);
  // An answer to an earlier caller, who gave up, can still come: it has a lower number.
  while (given_.load(std::memory_order_acquire) != mine) {
    if (std::chrono::steady_clock::now() > until) return std::nullopt;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return live_;
}

// Between two batches: the log on disk ends with state_.record, and the reports are out.
void Engine::answer_hash() {
  const std::uint64_t asked = asked_.load(std::memory_order_acquire);
  if (asked == given_.load(std::memory_order_relaxed)) return;
  const auto start = std::chrono::steady_clock::now();
  const std::uint64_t hash = state_hash(state_.book, state_.risk, state_.last_id, {});
  live_ = {state_.record, state_.sequence, hash, std::chrono::steady_clock::now() - start};
  given_.store(asked, std::memory_order_release);
}

// Drain policy: the flag is read before the ring, so once the thread sees it, the pop that follows
// sees every push made before stop(); the thread exits only when that pop finds the ring empty.
// A log write or fsync failure throws out of run() and terminates the process (fail-stop): no
// command past the last commit was acknowledged, and restart recovers from the log (T12).
void Engine::run() {
  for (;;) {
    answer_hash();
    const bool stopping = stopping_.load(std::memory_order_acquire);
    if (batch() > 0) continue;
    if (stopping) return;
    // shortcut: an idle shard sleeps 50 us between polls, so it does not hold a core; the first
    // command after idle waits for it. Spin or block on the ring if T18 shows it.
    std::this_thread::sleep_for(std::chrono::microseconds(50));
  }
}

// Group commit (design-doc/02 6.1): up to kMaxBatch commands, one commit, then their reports.
std::size_t Engine::batch() {
  std::array<TimestampNs, kMaxBatch> received;
  std::size_t n = 0;
  for (; n < kMaxBatch; ++n) {
    const auto c = ring_.try_pop();
    if (!c) break;
    received[n] = std::visit([](const auto& x) { return x.ingress_ns; }, *c);
    if (n == 0) stats_.batch_receipt_ns.store(received[0], std::memory_order_relaxed);
    process(*c);
  }
  if (n == 0) return 0;
  const std::uint64_t before = log_.committed();
  // The only two clock reads of a batch. The second one ends the latency of all its commands: from
  // here their reports may leave. It has to be the clock that stamped them.
  const TimestampNs commit_start = gateway::now_ns();
  log_.commit();
  const TimestampNs committed = gateway::now_ns();
  for (const ExecutionReport& r : pending_) sink_(r);
  pending_.clear();
  for (std::size_t i = 0; i < n; ++i) stats_.receipt_to_report.record(committed - received[i]);
  stats_.log_commit.record(committed - commit_start);
  stats_.last_sequence.store(state_.sequence, std::memory_order_relaxed);
  stats_.resting_orders.store(state_.book.size(), std::memory_order_relaxed);
  if (event_sink_) event_sink_(batch_events_);
  batch_events_.clear();
  // At each multiple of kSnapshotEvery, so restarts do not put it off; after the reports, so they
  // do not wait for it.
  if (!snapshot_file_.empty() && log_.committed() / kSnapshotEvery != before / kSnapshotEvery)
#ifdef LOB_BOOK_B
    throw std::logic_error("Book B has no snapshots");  // never runs: no caller can pass a file
#else
    try {
      snapshot::write(snapshot_file_, state_, log_, kConfigVersion);
    } catch (const std::system_error& e) {
      // An I/O error costs only this snapshot: the log has every record, and the next multiple
      // tries again. Any other exception ends the process, as in run().
      logjson::write("error", "snapshot_failed",
                     {{"record", static_cast<std::int64_t>(state_.record)}, {"what", e.what()}});
    }
#endif
  stats_.batch_receipt_ns.store(0, std::memory_order_relaxed);
  return n;
}

void Engine::process(const Command& c) {
  events_.clear();
  std::visit(
      [&](const auto& x) {
        // Dense ids: each NewOrder takes the next one, rejected or not.
        if constexpr (std::is_same_v<std::decay_t<decltype(x)>, NewOrder>) ++state_.last_id;
        submit(state_.book, state_.risk, instrument_, x, state_.last_id, events_);
        state_.sequence = x.sequence;
      },
      c);
  state_.record = log_.append(events_);
  if (event_sink_) batch_events_.insert(batch_events_.end(), events_.begin(), events_.end());
  for (const Event& e : events_) report(e);
}

void Engine::report(const Event& e) {
  const Sequence seq = std::visit([](const auto& x) { return x.header.sequence; }, e);
  const auto add = [&](ReportKind kind, OrderId id, PriceTicks price, Quantity q, Quantity left,
                       RejectReason why = {}) {
    const Owner o = owners_.at(id);  // an event other than a reject names an accepted order
    if (left == 0) owners_.erase(id);
    pending_.push_back({kind, seq, o.account, o.client_id, id, price, q, left, why});
  };
  if (const auto* a = std::get_if<OrderAccepted>(&e)) {
    const Order& o = a->order;
    owners_.emplace(o.id, Owner{o.account, o.client_id});
    add(ReportKind::Accepted, o.id, o.price, o.quantity, o.remaining);
  } else if (const auto* t = std::get_if<Trade>(&e)) {
    add(ReportKind::Fill, t->aggressor_id, t->price, t->quantity, t->aggressor_remaining);
    add(ReportKind::Fill, t->resting_id, t->price, t->quantity, t->resting_remaining);
  } else if (const auto* x = std::get_if<OrderCancelled>(&e)) {
    add(ReportKind::Cancelled, x->order_id, 0, x->remaining, 0, x->reason);
  } else if (const auto* m = std::get_if<OrderAmended>(&e)) {
    add(ReportKind::Amended, m->order_id, m->price, m->quantity, m->remaining);
  } else if (const auto* x = std::get_if<OrderExpired>(&e)) {
    add(ReportKind::Expired, x->order_id, 0, x->remaining, 0);
  } else {
    // A rejected command changed nothing: an order it names keeps what it had open. UnknownOrder
    // can name an order of another account: its lots are not for the account that asked (T40).
    const auto& r = std::get<OrderRejected>(e);
    const Order* o = state_.book.find(r.order_id);
    pending_.push_back({ReportKind::Rejected, seq, r.account, r.client_id, r.order_id, 0, 0,
                        o && r.reason != RejectReason::UnknownOrder ? o->remaining : 0, r.reason});
  }
}
}  // namespace lob::engine
