// T12 acceptance: crash recovery (core/src/log/recovery.hpp) and the engine that takes up its
// state. "Clause N" is issue #12's Nth acceptance criterion. With no argument it runs the tests,
// in one temp directory, removed at exit (also after a failed CHECK). The kill itself needs a
// second process: docs/runbooks/crash-recovery-drill.sh runs this binary as the process it kills
// and as the check on what the client saw, and lob_core as the restarted core:
//   test_recovery load <seed>          engine under load on $LOB_LOG_DIR/DEMO.log until killed;
//                                      each execution report becomes one line on stdout
//   test_recovery check <log> <acks>   every report the client received is in the log
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include "check.hpp"
#include "engine/engine.hpp"
#include "gateway/price_convert.hpp"
#include "lob/market_data.hpp"
#include "lob/state_hash.hpp"
#include "log/recovery.hpp"
#include "log/replay.hpp"
#include "seeded_workload.hpp"
using namespace lob;
using engine::ExecutionReport;
using test::kBuy;
using test::kGtc;
using test::kNoLimit;
using test::kSell;
using test::kT0;
using K = engine::ReportKind;
namespace fs = std::filesystem;
namespace {
using Bytes = std::vector<unsigned char>;
struct TempDir {
  fs::path path = fs::temp_directory_path() / ("lob-recovery-" + std::to_string(::getpid()));
  TempDir() {
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

Bytes bytes(const fs::path& f) {
  std::ifstream in(f, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}
void put(const fs::path& f, const Bytes& b, std::size_t n) {
  std::ofstream(f, std::ios::binary | std::ios::trunc)
      .write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(n));
}
// The client ids of the log's new orders. An oracle of its own: seeded_workload.hpp gives each new
// order its command's sequence as client id, and no other event carries its own sequence there.
std::set<std::pair<AccountId, ClientOrderId>> client_ids(const fs::path& log) {
  std::set<std::pair<AccountId, ClientOrderId>> out;
  eventlog::scan(log, [&](const eventlog::Record& r) {
    if (const auto* a = std::get_if<OrderAccepted>(&r.event); a)
      out.emplace(a->order.account, a->order.client_id);
    if (const auto* x = std::get_if<OrderRejected>(&r.event);
        x && x->client_id == x->header.sequence)
      out.emplace(x->account, x->client_id);
  });
  return out;
}
bool refuses(const fs::path& log, const fs::path& snap) {
  try {
    (void)recovery::recover(log, snap);
  } catch (const std::runtime_error&) {
    return true;
  }
  return false;
}
Instrument demo() {
  return {"DEMO", {1, 2}, 1, {1, 1'000'000}, {kNoLimit, kNoLimit, kNoLimit, kNoLimit}};
}

// A seeded run, committed after every command, with where the log and the state stood each time.
struct Point {
  std::uintmax_t bytes;
  std::uint64_t record;
  Sequence sequence;
  std::string hash;
};
struct Run {
  fs::path log, snap;  // the snapshot was taken after command kSnapshotAt
  std::vector<Point> points;
  std::vector<Trade> trades;  // every trade, in order
};
constexpr std::size_t kCommands = 300, kSnapshotAt = 150;
Run seeded_run(const TempDir& tmp, const std::string& name) {
  Run r{tmp.path / (name + ".log"), tmp.path / (name + ".snap"), {}, {}};
  test::Engine e(r.log, 12);
  for (std::size_t i = 1; i <= kCommands; ++i) {
    e.step();
    e.log.commit();
    char hex[17];
    std::snprintf(hex, sizeof hex, "%016" PRIx64,
                  state_hash(e.s.book, e.s.risk, e.s.last_id, std::span<const Trade>(e.trades)));
    r.points.push_back({fs::file_size(r.log), e.s.record, e.s.sequence, hex});
    if (i == kSnapshotAt) snapshot::write(r.snap, e.s, e.log, 1);
  }
  r.trades = e.trades;
  return r;
}

// Clause 1, a crash inside a log write. The log is cut at every byte of its last 10 commands: each
// time recovery gives the state after the last whole command, which is the last one that could
// have been acknowledged, and leaves a log that ends there.
void torn_tail_is_cut_to_the_last_whole_command(const TempDir& tmp) {
  const Run run = seeded_run(tmp, "torn");
  const Bytes all = bytes(run.log);
  const fs::path log = tmp.path / "cut.log";
  bool inside_command = false;  // some cut fell between two whole records of one command
  std::size_t last = kCommands - 11;
  for (std::size_t n = run.points[last].bytes; n <= all.size(); ++n) {
    while (last + 1 < run.points.size() && run.points[last + 1].bytes <= n) ++last;
    const Point& want = run.points[last];
    put(log, all, n);
    inside_command = inside_command || (n != want.bytes && eventlog::scan(log).status ==
                                                               eventlog::Status::Clean);
    const auto got = recovery::recover(log, run.snap);
    CHECK(got.records == want.record && got.state.record == want.record);
    CHECK(got.last_sequence == want.sequence && got.state_hash == want.hash);
    CHECK(got.cut_bytes == n - want.bytes && fs::file_size(log) == want.bytes);
    // The client may send an order that the cut removed again, with the same client id.
    CHECK(got.client_ids == client_ids(log));
  }
  CHECK(inside_command && last == kCommands - 1);
}

// The snapshot is used when valid, passed over for a full replay when invalid, and the three ways
// give one state. With no log and no snapshot the state is empty: a first start.
void snapshot_or_full_replay_give_one_state(const TempDir& tmp) {
  const Run run = seeded_run(tmp, "snap");
  const Point& end = run.points.back();
  const auto with = recovery::recover(run.log, run.snap);
  CHECK(with.snapshot_record == run.points[kSnapshotAt - 1].record);
  CHECK(with.state_hash == end.hash && with.snapshot_refused.empty() && with.cut_bytes == 0);
  const auto without = recovery::recover(run.log, tmp.path / "none.snap");
  CHECK(without.snapshot_record == 0 && without.state_hash == end.hash);
  CHECK(without.snapshot_refused.empty());
  // The last trades come from the log, so the snapshot does not hide the ones before it.
  const auto kept = std::min(run.trades.size(), md::kTapeLength);
  CHECK(kept > 0 && with.last_trades == without.last_trades);
  CHECK(with.last_trades == std::vector<Trade>(run.trades.end() - static_cast<std::ptrdiff_t>(kept),
                                               run.trades.end()));
  // So do the client ids, of the orders before the snapshot and after it, rejected ones included.
  const auto used = client_ids(run.log);
  CHECK(with.client_ids == used && without.client_ids == used);
  CHECK(used.size() == with.state.last_id);  // one for each new order

  Bytes b = bytes(run.snap);
  b[b.size() / 2] ^= 1;
  put(run.snap, b, b.size());
  const auto invalid = recovery::recover(run.log, run.snap);
  CHECK(invalid.snapshot_record == 0 && invalid.state_hash == end.hash);
  CHECK(invalid.snapshot_refused.find("hash mismatch") != std::string::npos);

  const auto first = recovery::recover(tmp.path / "none.log", tmp.path / "none.snap");
  CHECK(first.records == 0 && first.last_sequence == 0 && first.state.book.size() == 0);
}

// Clause 1: when acknowledged records may be gone, recovery refuses, so no gateway opens, and
// leaves the files as they were.
void lost_or_damaged_records_are_refused(const TempDir& tmp) {
  const Run run = seeded_run(tmp, "lost");
  const Bytes all = bytes(run.log), snap = bytes(run.snap);
  const Point& taken = run.points[kSnapshotAt - 1];

  // The log ends one command before the snapshot: whole records, then a torn one.
  for (const std::size_t n : {run.points[kSnapshotAt - 2].bytes, taken.bytes - 1}) {
    put(run.log, all, n);
    CHECK(refuses(run.log, run.snap));
    CHECK(bytes(run.log).size() == n && bytes(run.snap) == snap);
  }
  // It ends at the snapshot's record: nothing is missing.
  put(run.log, all, taken.bytes);
  CHECK(recovery::recover(run.log, run.snap).state_hash == taken.hash);
  // It is empty or missing, under a valid snapshot and an invalid one.
  const fs::path bad = tmp.path / "bad.snap";
  put(bad, snap, snap.size() - 1);
  put(run.log, all, 0);
  CHECK(refuses(run.log, run.snap) && refuses(run.log, bad));
  fs::remove(run.log);
  CHECK(refuses(run.log, run.snap) && refuses(run.log, bad) && !fs::exists(run.log));

  // One bit flipped before the snapshot, then after it.
  for (const std::size_t at : {taken.bytes / 2, taken.bytes + 60}) {
    Bytes b = all;
    b[at] ^= 1;
    put(run.log, b, b.size());
    CHECK(refuses(run.log, run.snap));
    CHECK(bytes(run.log) == b);
  }
}

// Two logs share one snapshot file. The snapshot of the other log is not used, and recovery gives
// the state of a full replay. The two logs of `twins` differ only in record 1, so the snapshot's own
// record is the same in both.
void a_snapshot_of_another_log_is_refused(const TempDir& tmp) {
  const fs::path snap = tmp.path / "shared.snap", none = tmp.path / "none.snap";
  const auto refused = [&](const fs::path& log) {
    const auto want = recovery::recover(log, none);
    const auto got = recovery::recover(log, snap);
    CHECK(got.snapshot_refused.find("not from this log") != std::string::npos);
    CHECK(got.snapshot_record == 0 && got.records == want.records);
    CHECK(got.state_hash == want.state_hash && got.client_ids == want.client_ids);
    bool thrown = false;  // lob_replay --snapshot
    try {
      (void)replay::run(log, snap);
    } catch (const snapshot::Invalid&) {
      thrown = true;
    }
    CHECK(thrown);
  };
  const Run run = seeded_run(tmp, "own");
  test::Engine other(tmp.path / "other.log", 13);
  for (std::size_t i = 0; i < kSnapshotAt; ++i) other.step();
  other.log.commit();
  snapshot::write(snap, other.s, other.log, 1);
  CHECK(other.s.record < run.points.back().record);
  refused(run.log);

  // Both logs write the same three objects. A record has the padding bytes of its event too, and two
  // equal events can differ there.
  std::vector<Event> events;
  for (OrderId id = 1; id <= 3; ++id)
    events.push_back(OrderAccepted{{kEventSchemaVersion, id, kT0},
                                   {id, id, 1, kBuy, OrderType::Limit, kGtc, 100, 5, 5, id, kT0,
                                    OrderState::Accepted}});
  const auto twins = [&](const std::string& name, PriceTicks first) {
    std::get<OrderAccepted>(events[0]).order.price = first;
    const fs::path log = tmp.path / name;
    eventlog::Writer w(log, "TEST");
    snapshot::State s;
    for (const Event& e : events) s.apply({w.append({&e, 1}), {}, e});
    w.commit();
    snapshot::write(snap, s, w, 1);
    CHECK(recovery::recover(log, snap).snapshot_record == 3);  // its own log takes it
    return log;
  };
  const fs::path first = twins("twin-1.log", 98), second = twins("twin-2.log", 99);
  const Bytes a = bytes(first), b = bytes(second);
  CHECK(a.size() == b.size() && a != b);
  CHECK(std::equal(a.begin() + static_cast<std::ptrdiff_t>(a.size() / 3), a.end(),
                   b.begin() + static_cast<std::ptrdiff_t>(b.size() / 3)));
  refused(first);
}

// The restarted engine continues the log: the next order id, and reports to the owner of an order
// that rested before the restart. It refuses a state that does not cover the whole log.
void engine_resumes_the_recovered_state(const TempDir& tmp) {
  const fs::path log = tmp.path / "resume.log", snap = tmp.path / "resume.snap";
  const auto order = [](Sequence s, AccountId a, ClientOrderId client, Side side) {
    return NewOrder{s, kT0, client, a, side, OrderType::Limit, kGtc, 100, 5};
  };
  auto ring = std::make_unique<gateway::CommandRing>();
  CHECK(ring->try_push(order(1, 1, 11, kSell)));
  engine::Engine(demo(), *ring, log, [](const ExecutionReport&) {}).stop();

  auto rec = recovery::recover(log, snap);
  CHECK(rec.last_sequence == 1 && rec.state.last_id == 1);
  std::vector<ExecutionReport> got;
  engine::Engine again(demo(), *ring, log, [&](const ExecutionReport& r) { got.push_back(r); },
                       {}, std::move(rec.state), snap);
  CHECK(ring->try_push(order(rec.last_sequence + 1, 2, 21, kBuy)));
  again.stop();
  const std::vector<ExecutionReport> want{
      {K::Accepted, 2, 2, 21, 2, 100, 5, 5, {}},
      {K::Fill, 2, 2, 21, 2, 100, 5, 0, {}},
      {K::Fill, 2, 1, 11, 1, 100, 5, 0, {}},
  };
  CHECK(got == want && again.last_id() == 2);

  bool refused = false;
  try {
    engine::Engine stale(demo(), *ring, log, [](const ExecutionReport&) {});
  } catch (const std::runtime_error&) {
    refused = true;
  }
  CHECK(refused);
}

// A snapshot that the engine cannot write costs only that snapshot: every order gets its report,
// and a restart gives the same state, from the old snapshot or from the whole log. Once the fault
// is gone, the next multiple of 10,000 records writes a good one. These faults stop root too.
void a_failed_snapshot_stops_nothing(const TempDir& tmp) {
  const fs::path log = tmp.path / "goes-on.log", dir = tmp.path / "goes-on";
  const fs::path away = tmp.path / "away", other = tmp.path / "other";
  const fs::path snap = dir / "DEMO.snap", link = dir / "DEMO.snap.tmp";
  auto ring = std::make_unique<gateway::CommandRing>();
  std::atomic<Sequence> reported{0};
  const auto on_report = [&](const ExecutionReport& r) {
    CHECK(r.kind == K::Accepted && r.sequence == reported + 1);
    reported = r.sequence;
  };
  // Orders that rest up to number `last`, so one record and one report each. The hash comes after
  // the snapshot that the last one makes due.
  const auto trade_to = [&](engine::Engine& eng, Sequence last) {
    for (Sequence s = reported + 1; s <= last; ++s)
      while (!ring->try_push(NewOrder{s, kT0, s, 1, kBuy, OrderType::Limit, kGtc, 100, 1}))
        std::this_thread::yield();
    while (reported < last) std::this_thread::yield();
    const auto now = eng.live_hash();
    CHECK(now && now->record == last);
    return replay::hex(now->hash);
  };
  std::string hash;
  {
    engine::Engine eng(demo(), *ring, log, on_report, {}, {}, snap);
    trade_to(eng, 10'000);
    const Bytes old = bytes(snap);
    CHECK(snapshot::read(snap).state.record == 10'000);
    put(other, old, 1);
    fs::create_symlink(other, link);
    hash = trade_to(eng, 20'000);
    CHECK(eng.stats().batch_receipt_ns == 0);  // the batch ended, also for the metrics
    CHECK(bytes(snap) == old && bytes(other).size() == 1);
  }
  auto rec = recovery::recover(log, snap);
  CHECK(rec.snapshot_record == 10'000 && rec.records == 20'000 && rec.state_hash == hash);
  {
    engine::Engine eng(demo(), *ring, log, on_report, {}, std::move(rec.state), snap);
    fs::remove(link);
    trade_to(eng, 30'000);
    CHECK(snapshot::read(snap).state.record == 30'000 && !fs::exists(link));
    fs::rename(dir, away);
    put(dir, {0}, 1);  // a file in the place of the folder
    hash = trade_to(eng, 40'000);
  }
  rec = recovery::recover(log, snap);  // there is no snapshot
  CHECK(rec.snapshot_record == 0 && rec.records == 40'000 && rec.state_hash == hash);
  rec = recovery::recover(log, away / "DEMO.snap");
  CHECK(rec.snapshot_record == 30'000 && rec.state_hash == hash);
}

// ---- The two processes of the drill.

// What the client keeps of a report, and what the log says it must have been.
struct Ack {
  Sequence sequence;
  OrderId id;
  int kind;
  Quantity remaining;
  bool operator==(const Ack&) const = default;
};

// Runs until it is killed. The client's side of the wire is stdout, one write per report: what is
// in the file was acknowledged.
int load(std::uint64_t seed) {
  ::alarm(120);  // a load that nobody kills ends itself
  std::setvbuf(stdout, nullptr, _IOLBF, BUFSIZ);
  const fs::path log = eventlog::default_dir() / "DEMO.log";
  const fs::path snap = snapshot::default_dir() / "DEMO.snap";
  const eventlog::Lock lock(log);  // the kill must end it, or lob_core cannot start after it
  auto rec = recovery::recover(log, snap);
  OrderId ids = rec.state.last_id;  // also the last client id: each new order takes the next
  const Instrument ins = demo();
  auto ring = std::make_unique<gateway::CommandRing>();
  engine::Engine eng(
      ins, *ring, log,
      [](const ExecutionReport& r) {
        std::printf("%" PRIu64 " %" PRIu64 " %d %" PRId64 "\n", r.sequence, r.order_id,
                    static_cast<int>(r.kind), r.remaining);
      },
      {}, std::move(rec.state), snap);
  gateway::Gateway gw(ins, *ring, {rec.last_sequence + 1, std::move(rec.client_ids)});
  std::mt19937_64 rng(seed);
  const auto pick = [&](std::uint64_t n) { return rng() % n; };
  const auto submit = [&](const auto& request) {
    for (;;) {
      const auto why = gw.submit(request);
      if (!why) return;
      CHECK(*why == RejectReason::Overload);  // the engine is behind: send it again
      std::this_thread::yield();
    }
  };
  // The account follows from the order id, because an order from before the restart can still rest.
  // One cancel or amend in 16 names another account than the owner's.
  const auto account = [](OrderId id) -> AccountId { return 1 + id % 4; };
  for (;;) {
    const std::string price =
        gateway::to_decimal(static_cast<PriceTicks>(9'995 + pick(11)), ins.tick);
    const auto lots = static_cast<Quantity>(1 + pick(9));
    const OrderId id = 1 + ids - pick(std::min<OrderId>(ids, 64) + 1);  // a recent one, or unknown
    const AccountId sender = account(pick(16) ? id : id + 1);
    const auto roll = pick(10);
    if (roll < 6) {
      ++ids;
      submit(gateway::NewOrderRequest{ins.symbol, account(ids), ids, pick(2) ? kBuy : kSell,
                                      OrderType::Limit, kGtc, price, lots});
    } else if (roll < 8) {
      submit(gateway::AmendRequest{ins.symbol, sender, id, price, lots});
    } else {
      submit(gateway::CancelRequest{ins.symbol, sender, id});
    }
  }
}

// Clause 1: the reports the client received are one unbroken run of the reports that the log's
// events give, value for value.
int check(const fs::path& log, const fs::path& file) {
  std::vector<Ack> want;
  std::map<OrderId, Quantity> open;  // lots still open, which a reject reports
  const auto scan = eventlog::scan(log, [&](const eventlog::Record& r) {
    std::visit(
        [&](const auto& e) {
          using T = std::decay_t<decltype(e)>;
          const auto add = [&](K kind, OrderId id, Quantity left) {
            open[id] = left;
            want.push_back({e.header.sequence, id, static_cast<int>(kind), left});
          };
          if constexpr (std::is_same_v<T, OrderAccepted>) {
            add(K::Accepted, e.order.id, e.order.remaining);
          } else if constexpr (std::is_same_v<T, Trade>) {
            add(K::Fill, e.aggressor_id, e.aggressor_remaining);
            add(K::Fill, e.resting_id, e.resting_remaining);
          } else if constexpr (std::is_same_v<T, OrderCancelled>) {
            add(K::Cancelled, e.order_id, 0);
          } else if constexpr (std::is_same_v<T, OrderAmended>) {
            add(K::Amended, e.order_id, e.remaining);
          } else if constexpr (std::is_same_v<T, OrderExpired>) {
            add(K::Expired, e.order_id, 0);
          } else {
            // It changed nothing in `open`, and UnknownOrder shows no lots of an order that rests.
            want.push_back({e.header.sequence, e.order_id, static_cast<int>(K::Rejected),
                            e.reason == RejectReason::UnknownOrder ? 0 : open[e.order_id]});
          }
        },
        r.event);
  });
  CHECK(scan.status == eventlog::Status::Clean);

  std::vector<Ack> acks;
  std::ifstream in(file);
  // A last line without its newline was cut by the kill: the client did not receive it.
  for (std::string line; std::getline(in, line) && !in.eof();) {
    Ack a{};
    CHECK(std::istringstream(line) >> a.sequence >> a.id >> a.kind >> a.remaining);
    acks.push_back(a);
  }
  CHECK(!acks.empty());
  const auto from = std::find_if(want.begin(), want.end(), [&](const Ack& a) {
    return a.sequence == acks.front().sequence;
  });
  const auto lost = std::mismatch(acks.begin(), acks.end(), from, want.end()).first;
  if (lost != acks.end()) {
    std::printf("acknowledged but not in the log: sequence %" PRIu64 ", order %" PRIu64 "\n",
                lost->sequence, lost->id);
    return 1;
  }
  std::printf("%zu acknowledgements, sequences %" PRIu64 " to %" PRIu64
              ", all in the recovered log, which ends at sequence %" PRIu64 "\n",
              acks.size(), acks.front().sequence, acks.back().sequence, scan.last_sequence);
  return 0;
}
}  // namespace

int main(int argc, char** argv) {
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "load" && argc == 3) return load(std::strtoull(argv[2], nullptr, 10));
  if (mode == "check" && argc == 4) return check(argv[2], argv[3]);
  CHECK(argc == 1);
  static const TempDir tmp;  // static: CHECK leaves with std::exit
  torn_tail_is_cut_to_the_last_whole_command(tmp);
  snapshot_or_full_replay_give_one_state(tmp);
  lost_or_damaged_records_are_refused(tmp);
  a_snapshot_of_another_log_is_refused(tmp);
  engine_resumes_the_recovered_state(tmp);
  a_failed_snapshot_stops_nothing(tmp);
  return 0;
}
