// Matching thread (T15). Loop, batching, ack and shutdown policy: design-doc/02 6.2.
#include "engine/engine.hpp"
#include <chrono>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
namespace lob::engine {
namespace {
// shortcut: fixed batch; it bounds how long a batch's first command waits for its ack. Size it
// from the T18 benchmark.
constexpr std::size_t kMaxBatch = 64;
}  // namespace

Engine::Engine(Instrument instrument, gateway::CommandRing& ring,
               const std::filesystem::path& log_file, ReportSink sink, EventSink events)
    : instrument_(std::move(instrument)),
      ring_(ring),
      log_(log_file, instrument_.symbol),
      sink_(std::move(sink)),
      event_sink_(std::move(events)) {
  if (log_.committed() != 0)
    throw std::runtime_error("event log " + log_file.string() + " already holds " +
                             std::to_string(log_.committed()) +
                             " records; resuming from it is recovery (T12)");
  thread_ = std::thread([this] { run(); });
}

void Engine::stop() {
  if (!thread_.joinable()) return;
  stopping_.store(true, std::memory_order_release);
  thread_.join();
}

// Drain policy: the flag is read before the ring, so once the thread sees it, the pop that follows
// sees every push made before stop(); the thread exits only when that pop finds the ring empty.
// A log write or fsync failure throws out of run() and terminates the process (fail-stop): no
// command past the last commit was acknowledged, and restart recovers from the log (T12).
void Engine::run() {
  for (;;) {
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
  std::size_t n = 0;
  for (; n < kMaxBatch; ++n) {
    const auto c = ring_.try_pop();
    if (!c) break;
    process(*c);
  }
  if (n == 0) return 0;
  log_.commit();
  for (const ExecutionReport& r : pending_) sink_(r);
  pending_.clear();
  if (event_sink_) event_sink_(batch_events_);
  batch_events_.clear();
  return n;
}

void Engine::process(const Command& c) {
  events_.clear();
  std::visit(
      [&](const auto& x) {
        // Dense ids: each NewOrder takes the next one, rejected or not.
        if constexpr (std::is_same_v<std::decay_t<decltype(x)>, NewOrder>) ++last_id_;
        submit(book_, risk_, instrument_, x, last_id_, events_);
      },
      c);
  log_.append(events_);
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
    // A rejected command changed nothing: an order it names keeps what it had open.
    const auto& r = std::get<OrderRejected>(e);
    const Order* o = book_.find(r.order_id);
    pending_.push_back({ReportKind::Rejected, seq, r.account, r.client_id, r.order_id, 0, 0,
                        o ? o->remaining : 0, r.reason});
  }
}
}  // namespace lob::engine
