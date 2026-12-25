// T10 acceptance: snapshot and restore (core/src/log/snapshot.hpp). "Clause N" is issue #10's Nth
// acceptance criterion. Logs and snapshots live in one temp directory, removed at exit (also
// after a failed CHECK).
#include <sys/resource.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>
#include "check.hpp"
#include "log/snapshot.hpp"
#include "seeded_workload.hpp"
using namespace lob;
using namespace lob::test;
namespace fs = std::filesystem;
// The disk of this test: the calls of the log library link to this fsync, not to the C library's.
bool fsync_fails = false;
extern "C" int fsync(int) {
  if (!fsync_fails) return 0;
  errno = EIO;
  return -1;
}
namespace {
using Bytes = std::vector<unsigned char>;
// Snapshot layout offsets (core/src/log/snapshot.cpp): versions and length, then the body's
// six fixed fields and the order count, then the orders.
constexpr std::size_t kHead = 2 + 2 + 8;
constexpr std::size_t kFirstOrder = kHead + 5 * 8 + 1 + 8;
constexpr std::size_t kOrderBytes = 3 * 8 + 3 * 4 + 5 * 8 + 1;
// Field offsets in a written order: id, client id, account (8 bytes each), side, type, tif (4
// each), price, quantity, remaining, sequence, ingress time (8 each), state (1).
constexpr std::size_t kSideAt = 3 * 8, kRemainingAt = kSideAt + 3 * 4 + 2 * 8;
constexpr std::size_t kStateAt = kOrderBytes - 1;

struct TempDir {
  fs::path path = fs::temp_directory_path() / ("lob-snapshot-" + std::to_string(::getpid()));
  TempDir() {
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
} tmp;

Bytes bytes(const fs::path& f) {
  std::ifstream in(f, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}
void put(const fs::path& f, const Bytes& b) {
  std::ofstream(f, std::ios::binary | std::ios::trunc)
      .write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}
// Rewrites the trailing CRC-32, so a test reaches the check after the hash.
void rehash(Bytes& b) {
  const std::uint32_t crc = eventlog::crc32(b.data(), b.size() - 4);
  std::memcpy(b.data() + b.size() - 4, &crc, 4);
}
template <class E, class F>
bool throws(F f) {
  try {
    f();
  } catch (const E&) {
    return true;
  }
  return false;
}

// Every field of every resting order in priority order, every level, all risk state, the ids
// and the log position.
bool same(const snapshot::State& a, const snapshot::State& b) {
  constexpr auto kAll = std::numeric_limits<std::size_t>::max();
  for (Side s : {kBuy, kSell})
    if (a.book.orders(s) != b.book.orders(s) || a.book.depth(s, kAll) != b.book.depth(s, kAll))
      return false;
  return a.risk == b.risk && a.last_id == b.last_id && a.record == b.record &&
         a.sequence == b.sequence;
}

// Applies the log's records after s.record, then checks the whole log was read.
void replay(const fs::path& log, snapshot::State& s) {
  const auto scan = eventlog::scan(log, [&](const eventlog::Record& r) {
    if (r.number > s.record) s.apply(r);
  });
  CHECK(scan.status == eventlog::Status::Clean && s.record == scan.records);
  CHECK(s.between_commands());
}

// Clause 1: a snapshot taken at a seeded point, plus the log's records after it, equals the full
// replay from record 1, and both equal the state the engine ran to. Compared by value.
void snapshot_plus_delta_equals_full_replay() {
  constexpr std::uint64_t kCommands = 300;
  std::set<std::size_t> kinds;
  std::size_t most_resting = 0;
  for (std::uint64_t seed = 1; seed <= 20; ++seed) {
    const std::string name = (tmp.path / ("seed" + std::to_string(seed))).string();
    const fs::path log = name + ".log", snap = name + ".snap";
    Engine e(log, seed);
    const std::uint64_t at = e.pick(kCommands + 1);  // commands before the snapshot
    for (std::uint64_t i = 0; i <= kCommands; ++i) {
      if (i == at) {
        e.log.commit();
        snapshot::write(snap, e.s, e.log, seed);
        CHECK(same(snapshot::read(snap).state, e.s));
        most_resting = std::max(most_resting, e.s.book.size());
      }
      if (i < kCommands) e.step();
    }
    e.log.commit();
    kinds.insert(e.kinds.begin(), e.kinds.end());

    snapshot::State full;
    replay(log, full);
    snapshot::Loaded restored = snapshot::read(snap);
    CHECK(restored.config_version == seed && restored.state.record <= full.record);
    replay(log, restored.state);
    CHECK(same(full, e.s));
    CHECK(same(restored.state, full));
    // Equal states write equal bytes, so an equal hash.
    snapshot::write(name + ".full", full, e.log, seed);
    snapshot::write(name + ".restored", restored.state, e.log, seed);
    CHECK(bytes(name + ".full") == bytes(name + ".restored"));
  }
  // The streams emitted every event kind and snapshots held resting orders.
  CHECK(kinds.size() == std::variant_size_v<Event> && most_resting > 3);
}

bool rejected(const Bytes& b, const std::string& why) {
  const fs::path f = tmp.path / "bad.snap";
  put(f, b);
  try {
    (void)snapshot::read(f);
  } catch (const snapshot::Invalid& e) {
    return std::string(e.what()).find(why) != std::string::npos;
  }
  return false;
}
Bytes written(const snapshot::State& s) {
  const fs::path f = tmp.path / "written.snap";
  static const eventlog::Writer none(tmp.path / "none.log", "TEST");  // nothing committed
  snapshot::write(f, s, none, 3);
  return bytes(f);
}

// Clause 2: every invalid snapshot is refused with its reason, never returned.
void invalid_snapshot_rejected() {
  Engine e(tmp.path / "invalid.log", 99);
  for (int i = 0; i < 60; ++i) e.step();
  e.log.commit();
  const fs::path good = tmp.path / "good.snap";
  snapshot::write(good, e.s, e.log, 3);
  snapshot::write(good, e.s, e.log, 3);  // over the old one: rename replaces it, no temp file left
  CHECK(e.s.book.size() > 0 && !fs::exists(good.string() + ".tmp"));
  CHECK(same(snapshot::read(good).state, e.s));
  const Bytes b = bytes(good);
  // For the owner only, and never through a link that is in the place of the temp file.
  CHECK(fs::status(good).permissions() == (fs::perms::owner_read | fs::perms::owner_write));
  fs::create_symlink(good, tmp.path / "linked.snap.tmp");
  CHECK(throws<std::system_error>(
      [&] { snapshot::write(tmp.path / "linked.snap", e.s, e.log, 4); }));
  CHECK(bytes(good) == b && !fs::exists(tmp.path / "linked.snap"));

  // Bad hash: a bit of the body, or of the hash itself.
  Bytes x = b;
  x[kHead + 1] ^= 1;
  CHECK(rejected(x, "hash"));
  x = b;
  x.back() ^= 1;
  CHECK(rejected(x, "hash"));
  // Truncated anywhere, or longer than its length field.
  for (std::size_t n : {std::size_t{0}, std::size_t{1}, kHead - 1, kHead, b.size() / 2, b.size() - 1})
    CHECK(rejected(Bytes(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(n)), "truncated"));
  x = b;
  x.push_back(0);
  CHECK(rejected(x, "length"));
  // Wrong format version, wrong event schema version (hash recomputed: only the version is off).
  for (std::size_t at : {std::size_t{0}, std::size_t{2}}) {
    x = b;
    ++x[at];
    rehash(x);
    CHECK(rejected(x, "version"));
  }
  CHECK(throws<std::runtime_error>([&] { (void)snapshot::read(tmp.path / "missing.snap"); }));

  // Content that breaks an invariant, under a valid hash.
  const auto order = [](OrderId id, AccountId a, Side s, PriceTicks p) {
    return Order{id, id, a, s, OrderType::Limit, kGtc, p, 5, 5, id, kT0, OrderState::Accepted};
  };
  const auto state = [](std::initializer_list<Order> os) {
    snapshot::State s;
    for (const Order& o : os) {
      CHECK(s.book.add(o));
      s.risk.apply(OrderAccepted{{kEventSchemaVersion, o.sequence, kT0}, o});
      s.last_id = std::max(s.last_id, o.id);
    }
    return s;
  };
  CHECK(!rejected(written(state({order(1, 1, kBuy, 99), order(2, 2, kSell, 101)})), ""));
  CHECK(rejected(written(state({order(1, 1, kBuy, 101), order(2, 2, kSell, 100)})), "crossed"));
  // An order that cannot rest: each term of the check, one at a time.
  auto o = order(1, 1, kBuy, 99);
  o.type = OrderType::Market;
  CHECK(rejected(written(state({o})), "cannot rest"));
  for (TimeInForce tif : {TimeInForce::ImmediateOrCancel, TimeInForce::FillOrKill}) {
    o = order(1, 1, kBuy, 99);
    o.tif = tif;
    CHECK(rejected(written(state({o})), "cannot rest"));
  }
  o = order(1, 1, kBuy, 99);
  o.remaining = o.quantity + 1;
  CHECK(rejected(written(state({o})), "cannot rest"));
  snapshot::State s = state({order(1, 1, kBuy, 99)});
  s.last_id = 0;  // id 1 was never issued
  CHECK(rejected(written(s), "cannot rest"));
  s = state({order(0, 1, kBuy, 99)});
  s.last_id = 5;  // id 0 is never issued
  CHECK(rejected(written(s), "cannot rest"));
  // The book refuses these, so they are patched into a valid one-order snapshot.
  const auto patched = [&](std::size_t at, auto value) {
    Bytes y = written(state({order(1, 1, kBuy, 99)}));
    std::memcpy(y.data() + kFirstOrder + at, &value, sizeof value);
    rehash(y);
    return y;
  };
  CHECK(rejected(patched(kRemainingAt, Quantity{0}), "cannot rest"));
  CHECK(rejected(patched(kRemainingAt, Quantity{-1}), "cannot rest"));
  CHECK(rejected(patched(kStateAt, OrderState::Filled), "cannot rest"));
  CHECK(rejected(patched(kSideAt, std::int32_t{7}), "cannot rest"));
  s = state({order(1, 1, kBuy, 99)});
  ++s.risk.accounts[1].open_buy;
  CHECK(rejected(written(s), "open lots"));
  s.risk.accounts.clear();
  CHECK(rejected(written(s), "open lots"));
  // The same id twice: the second order's id patched to the first's.
  x = written(state({order(1, 1, kBuy, 99), order(2, 2, kSell, 101)}));
  const OrderId one = 1;
  std::memcpy(x.data() + kFirstOrder + kOrderBytes, &one, sizeof one);
  rehash(x);
  CHECK(rejected(x, "twice"));
  // Lots that no sum can hold: of one account at two prices, and of two accounts at one price.
  for (const Order& second : {order(2, 1, kBuy, 98), order(2, 2, kBuy, 99)}) {
    x = written(state({order(1, 1, kBuy, 99), second}));
    constexpr Quantity kMost = std::numeric_limits<Quantity>::max();
    for (const std::size_t at : {kFirstOrder, kFirstOrder + kOrderBytes})
      for (const std::size_t field : {kRemainingAt - sizeof kMost, kRemainingAt})  // quantity first
        std::memcpy(x.data() + at + field, &kMost, sizeof kMost);
    rehash(x);
    CHECK(rejected(x, "too many lots"));
  }
}

// A log that disagrees with the matching code is refused, not applied.
void replay_refuses_a_disagreeing_log() {
  const auto h = [](Sequence s) { return EventHeader{kEventSchemaVersion, s, kT0}; };
  const auto accepted = [&](OrderId id, Side side) {
    return OrderAccepted{h(id), {id, id, id, side, OrderType::Limit, kGtc, 100, 5, 5, id, kT0,
                                 OrderState::Accepted}};
  };
  snapshot::State s;
  CHECK(throws<std::runtime_error>([&] { s.apply({2, {}, accepted(1, kSell)}); }));  // not 1
  snapshot::State t;
  CHECK(throws<std::runtime_error>(
      [&] { t.apply({1, {}, Trade{h(1), 1, 2, kBuy, 100, 5, 0, 0}}); }));  // starts no command
  snapshot::State u;
  u.apply({1, {}, accepted(1, kSell)});
  u.apply({2, {}, accepted(2, kBuy)});  // the code trades all 5 lots
  CHECK(!u.between_commands());
  CHECK(throws<std::runtime_error>([&] { u.apply({3, {}, Trade{h(2), 2, 1, kBuy, 100, 4, 1, 1}}); }));
}

// A snapshot is written only between commands.
void no_snapshot_inside_a_command() {
  Engine e(tmp.path / "mid.log", 7);
  for (int i = 0; i < 100; ++i) e.step();
  e.log.commit();
  snapshot::State part;
  bool inside = false;
  eventlog::scan(tmp.path / "mid.log", [&](const eventlog::Record& r) {
    if (inside) return;
    part.apply(r);
    inside = !part.between_commands();
  });
  CHECK(inside);
  CHECK(throws<std::logic_error>([&] { snapshot::write(tmp.path / "mid.snap", part, e.log, 1); }));
}

// A snapshot never covers records the log has not committed: a crash could lose them.
void no_snapshot_past_the_committed_log() {
  Engine e(tmp.path / "uncommitted.log", 5);
  for (int i = 0; i < 10; ++i) e.step();
  const fs::path f = tmp.path / "uncommitted.snap";
  CHECK(e.s.record > e.log.committed());
  CHECK(throws<std::logic_error>([&] { snapshot::write(f, e.s, e.log, 1); }));
  CHECK(!fs::exists(f));
  e.log.commit();
  snapshot::write(f, e.s, e.log, 1);
  CHECK(same(snapshot::read(f).state, e.s));
}

// A write that stops in the middle, as on a full disk: here the file reaches the size limit of the
// process. Then an fsync that fails. Each time the old snapshot stays as it was and no temp file is
// left, and the next write is good.
void a_failed_write_keeps_the_old_snapshot() {
  Engine e(tmp.path / "full.log", 11);
  for (int i = 0; i < 60; ++i) e.step();
  e.log.commit();
  const fs::path f = tmp.path / "full.snap";
  snapshot::write(f, e.s, e.log, 1);
  const Bytes old = bytes(f);
  rlimit all{};
  CHECK(::getrlimit(RLIMIT_FSIZE, &all) == 0);
  const auto refused = [&] {
    return throws<std::system_error>([&] { snapshot::write(f, e.s, e.log, 2); }) &&
           bytes(f) == old && !fs::exists(f.string() + ".tmp");
  };
  const rlimit half{old.size() / 2, all.rlim_max};
  std::signal(SIGXFSZ, SIG_IGN);  // the write then gives an error
  CHECK(::setrlimit(RLIMIT_FSIZE, &half) == 0);
  CHECK(refused());
  CHECK(::setrlimit(RLIMIT_FSIZE, &all) == 0);
  std::signal(SIGXFSZ, SIG_DFL);
  fsync_fails = true;
  CHECK(refused());
  fsync_fails = false;
  snapshot::write(f, e.s, e.log, 2);
  CHECK(snapshot::read(f).config_version == 2);
}

void default_dir_from_env() {
  ::setenv("LOB_SNAPSHOT_DIR", "/data/snapshots", 1);
  CHECK(snapshot::default_dir() == "/data/snapshots");
  ::unsetenv("LOB_SNAPSHOT_DIR");
  CHECK(snapshot::default_dir() == "snapshots");
}
}  // namespace

int main() {
  snapshot_plus_delta_equals_full_replay();
  invalid_snapshot_rejected();
  replay_refuses_a_disagreeing_log();
  no_snapshot_inside_a_command();
  no_snapshot_past_the_committed_log();
  a_failed_write_keeps_the_old_snapshot();
  default_dir_from_env();
  return 0;
}
