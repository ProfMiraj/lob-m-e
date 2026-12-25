// T15 acceptance: the matching thread (core/src/engine). Commands go in through the real gateway
// while the engine thread runs; every check reads state only after stop() has joined the thread.
// Log files live in one temp directory, removed at exit (also after a failed CHECK).
#include <unistd.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "check.hpp"
#include "engine/engine.hpp"
#include "lob/state_hash.hpp"
#include "log/replay.hpp"
using namespace lob;
using engine::Engine;
using engine::ExecutionReport;
using K = engine::ReportKind;
using R = RejectReason;
namespace fs = std::filesystem;
namespace {
struct TempDir {
  fs::path path = fs::temp_directory_path() / ("lob-engine-" + std::to_string(::getpid()));
  TempDir() {
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
} tmp;

constexpr std::int64_t kNoLimit = std::numeric_limits<std::int64_t>::max();
Instrument vod() {
  return {"VOD", {1, 2}, 1, {1, 1'000'000}, {kNoLimit, kNoLimit, kNoLimit, kNoLimit}};
}

gateway::NewOrderRequest order(AccountId a, ClientOrderId cid, Side s, const char* price,
                               Quantity q, TimeInForce tif = TimeInForce::GoodTillCancelled) {
  return {"VOD", a, cid, s, OrderType::Limit, tif, price, q};
}
// Submits until the ring takes it: Overload only means the engine is behind.
template <class Request>
void send(gateway::Gateway& gw, const Request& r) {
  std::optional<RejectReason> why;
  while ((why = gw.submit(r)) == R::Overload) std::this_thread::yield();
  CHECK(!why);
}
eventlog::Scan scan(const fs::path& f) { return eventlog::scan(f); }

// Clause 1: an order, the trade it makes and the reports, end to end: gateway -> ring -> matching
// thread -> event log -> reports. Covers every report kind the core emits today, and checks that
// each report is released only once the log on disk holds its command (group commit).
void order_trade_report_end_to_end() {
  const fs::path file = tmp.path / "e2e" / "VOD.log";
  auto ring = std::make_unique<gateway::CommandRing>();  // slots are inline: heap, not stack
  gateway::Gateway gw(vod(), *ring);
  std::vector<ExecutionReport> got;
  bool all_committed = true;
  Engine eng(vod(), *ring, file, [&](const ExecutionReport& r) {
    all_committed = all_committed && scan(file).last_sequence >= r.sequence;
    got.push_back(r);
  });
  send(gw, order(1, 11, Side::Sell, "100.00", 10));                           // seq 1, id 1
  send(gw, order(2, 21, Side::Buy, "100.00", 4));                             // seq 2, id 2
  CHECK(gw.submit(order(2, 99, Side::Buy, "100.005", 1)) == R::InvalidTick);  // response only
  send(gw, order(2, 22, Side::Buy, "100.00", 1, TimeInForce::FillOrKill));    // seq 3, id 3
  send(gw, gateway::AmendRequest{"VOD", 1, 1, "100.01", 8});                  // seq 4
  send(gw, gateway::NewOrderRequest{"VOD", 2, 23, Side::Buy, OrderType::Market,
                                    TimeInForce::ImmediateOrCancel, "", 5});  // seq 5, id 4
  send(gw, gateway::CancelRequest{"VOD", 1, 1});                              // seq 6
  send(gw, gateway::CancelRequest{"VOD", 3, 99});                             // seq 7
  send(gw, order(5, 51, Side::Sell, "101.00", 3));                            // seq 8, id 5
  send(gw, order(5, 52, Side::Buy, "101.00", 2));                             // seq 9, id 6
  send(gw, gateway::CancelRequest{"VOD", 5, 5});                              // seq 10
  eng.stop();

  // kind, sequence, account, client id, order id, price, quantity, remaining, reason
  const std::vector<ExecutionReport> want{
      {K::Accepted, 1, 1, 11, 1, 10000, 10, 10, {}},
      {K::Accepted, 2, 2, 21, 2, 10000, 4, 4, {}},
      {K::Fill, 2, 2, 21, 2, 10000, 4, 0, {}},  // aggressor first
      {K::Fill, 2, 1, 11, 1, 10000, 4, 6, {}},
      {K::Rejected, 3, 2, 22, 3, 0, 0, 0, R::UnsupportedTimeInForce},
      {K::Amended, 4, 1, 11, 1, 10001, 8, 4, {}},  // 4 of the 8 already filled
      {K::Accepted, 5, 2, 23, 4, 0, 5, 5, {}},
      {K::Fill, 5, 2, 23, 4, 10001, 4, 1, {}},
      {K::Fill, 5, 1, 11, 1, 10001, 4, 0, {}},
      {K::Cancelled, 5, 2, 23, 4, 0, 1, 0, {}},  // market remainder
      {K::Rejected, 6, 1, 0, 1, 0, 0, 0, R::AlreadyTerminal},
      {K::Rejected, 7, 3, 0, 99, 0, 0, 0, R::UnknownOrder},
      {K::Accepted, 8, 5, 51, 5, 10100, 3, 3, {}},
      {K::Accepted, 9, 5, 52, 6, 10100, 2, 2, {}},
      {K::Cancelled, 9, 5, 52, 6, 0, 2, 0, R::SelfTradePrevention},
      {K::Cancelled, 10, 5, 51, 5, 0, 3, 0, {}},
  };
  CHECK(got == want);
  CHECK(all_committed);
  CHECK(eng.last_id() == 6);  // dense: the rejected FOK took id 3
  const auto s = scan(file);
  CHECK(s.status == eventlog::Status::Clean);
  CHECK(s.records == 14);  // events: 1+2+1+1+3+1+1+1+2+1
  CHECK(s.last_sequence == 10);
  // The log already holds records: restarting on it is recovery (T12), so the engine refuses.
  bool threw = false;
  try {
    Engine again(vod(), *ring, file, [](const ExecutionReport&) {});
  } catch (const std::runtime_error&) {
    threw = true;
  }
  CHECK(threw);
}

// T40: the reject of a cancel or an amend of an order of another account goes to the account that
// asked, in the report and in the log, without its lots or any other field. The order's owner gets
// no report. The log then replays to the state of the live core.
void refused_strangers_learn_nothing() {
  const fs::path file = tmp.path / "owner" / "VOD.log";
  auto ring = std::make_unique<gateway::CommandRing>();
  gateway::Gateway gw(vod(), *ring);
  std::vector<ExecutionReport> got;
  Engine eng(vod(), *ring, file, [&](const ExecutionReport& r) { got.push_back(r); });
  send(gw, order(1, 11, Side::Sell, "100.00", 10));               // seq 1, id 1
  send(gw, gateway::CancelRequest{"VOD", 3, 1});                  // seq 2
  send(gw, gateway::AmendRequest{"VOD", 3, 1, "100.01", 8});      // seq 3
  send(gw, gateway::AmendRequest{"VOD", 3, 1, "20000.00", 8});    // seq 4: over the band
  send(gw, gateway::AmendRequest{"VOD", 1, 1, "20000.00", 8});    // seq 5: the owner sees the open lots
  send(gw, gateway::AmendRequest{"VOD", 1, 1, "100.00", 9});      // seq 6
  while (eng.stats().last_sequence < 6) std::this_thread::yield();
  const auto live = eng.live_hash();
  eng.stop();
  const std::vector<ExecutionReport> want{
      {K::Accepted, 1, 1, 11, 1, 10000, 10, 10, {}},
      {K::Rejected, 2, 3, 0, 1, 0, 0, 0, R::UnknownOrder},
      {K::Rejected, 3, 3, 0, 1, 0, 0, 0, R::UnknownOrder},
      {K::Rejected, 4, 3, 0, 1, 0, 0, 0, R::UnknownOrder},
      {K::Rejected, 5, 1, 11, 1, 0, 0, 10, R::PriceCollar},
      {K::Amended, 6, 1, 11, 1, 10000, 9, 9, {}},
  };
  CHECK(got == want);
  std::size_t refused = 0;
  eventlog::scan(file, [&](const eventlog::Record& r) {
    const auto* x = std::get_if<OrderRejected>(&r.event);
    if (!x || x->header.sequence == 5) return;
    CHECK(*x == (OrderRejected{x->header, 1, 0, 3, R::UnknownOrder}));
    ++refused;
  });
  CHECK(refused == 3);
  const replay::Result again = replay::run(file);
  CHECK(live && live->record == again.records && again.records == 6);
  CHECK(live->hash == state_hash(again.state.book, again.state.risk, again.state.last_id, {}));
}

// Clause 2: stop() drains. Commands queued before stop() are all matched, logged, committed and
// reported before the thread exits; the ring is left empty. A second stop() is a no-op.
void stop_drains_the_ring() {
  const fs::path file = tmp.path / "drain" / "VOD.log";
  auto ring = std::make_unique<gateway::CommandRing>();
  gateway::Gateway gw(vod(), *ring);
  constexpr Sequence kQueued = 1000;  // more than one batch, less than the ring
  for (Sequence i = 1; i <= kQueued; ++i)
    send(gw, order(i % 2 ? 1 : 2, i, i % 2 ? Side::Sell : Side::Buy, "100.00", 1));
  std::set<Sequence> reported;
  Engine eng(vod(), *ring, file, [&](const ExecutionReport& r) { reported.insert(r.sequence); });
  eng.stop();  // at once: most commands are still in the ring
  eng.stop();
  CHECK(!ring->try_pop());
  CHECK(reported.size() == kQueued);
  CHECK(*reported.rbegin() == kQueued);
  CHECK(eng.last_id() == kQueued);
  const auto s = scan(file);
  CHECK(s.status == eventlog::Status::Clean);
  CHECK(s.last_sequence == kQueued);
  CHECK(s.records == kQueued + kQueued / 2);  // each buy: OrderAccepted and a Trade
}

// Simulator: a seeded random stream of new orders, cancels and amends sent while the engine runs.
// Whatever the interleaving, every command the gateway took is logged once, in sequence order,
// and reported; order ids stay dense.
void simulator_stream() {
  const fs::path file = tmp.path / "sim" / "VOD.log";
  auto ring = std::make_unique<gateway::CommandRing>();
  gateway::Gateway gw(vod(), *ring);
  std::vector<Sequence> reported;
  Engine eng(vod(), *ring, file, [&](const ExecutionReport& r) { reported.push_back(r.sequence); });
  std::mt19937 rng(15);
  constexpr Sequence kCommands = 1000;
  OrderId news = 0;
  const char* prices[] = {"99.98", "99.99", "100.00", "100.01", "100.02"};
  // The account follows from the order id, so each cancel and amend comes from the order's owner.
  const auto account = [](OrderId id) -> AccountId { return 1 + id % 4; };
  for (Sequence i = 1; i <= kCommands; ++i) {
    const auto pick = rng() % 10;
    const OrderId id = rng() % (news + 2);  // 0 to one past the last: some unknown, some terminal
    const auto q = static_cast<Quantity>(rng() % 9 + 1);
    const char* price = prices[rng() % 5];
    if (pick < 6) {
      ++news;
      send(gw, order(account(news), i, rng() % 2 ? Side::Buy : Side::Sell, price, q));
    } else if (pick < 8) {
      send(gw, gateway::CancelRequest{"VOD", account(id), id});
    } else {
      send(gw, gateway::AmendRequest{"VOD", account(id), id, price, q});
    }
  }
  eng.stop();
  CHECK(eng.last_id() == news);
  CHECK(!reported.empty() && reported.front() == 1);
  for (std::size_t i = 1; i < reported.size(); ++i)
    CHECK(reported[i] == reported[i - 1] || reported[i] == reported[i - 1] + 1);
  CHECK(reported.back() == kCommands);
  const auto s = scan(file);
  CHECK(s.status == eventlog::Status::Clean);
  CHECK(s.last_sequence == kCommands);
}

// A live hash (T17) is of the state between two batches, with the record that it stands at. A thread
// that hangs gives none in time, and the next question gets its answer. Not tested: that a late
// answer is not taken for the next one. For that, a test would have to hold the thread inside
// answer_hash().
void live_hash_between_batches() {
  const fs::path file = tmp.path / "hash" / "VOD.log";
  auto ring = std::make_unique<gateway::CommandRing>();
  gateway::Gateway gw(vod(), *ring);
  std::promise<void> in_sink, go;
  Engine eng(vod(), *ring, file, [&](const ExecutionReport& r) {
    if (r.sequence != 1) return;
    in_sink.set_value();
    go.get_future().wait();
  });
  CHECK(eng.live_hash()->record == 0);
  send(gw, order(1, 1, Side::Buy, "100.00", 5));
  in_sink.get_future().wait();
  CHECK(!eng.live_hash());
  go.set_value();
  const auto now = eng.live_hash();
  CHECK(now && now->record == 1 && now->sequence == 1);
  CHECK(now->hash == replay::hash(replay::run(file)));  // no trade yet, so the same hash
}
}  // namespace

int main() {
  order_trade_report_end_to_end();
  refused_strangers_learn_nothing();
  stop_drains_the_ring();
  simulator_stream();
  live_hash_between_batches();
  return 0;
}
