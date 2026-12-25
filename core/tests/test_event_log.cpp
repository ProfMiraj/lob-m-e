// T09 acceptance: the event log (core/src/log). One test per clause plus the round trip; all
// files live in one temp directory, removed at exit (also after a failed CHECK).
#include <unistd.h>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#include "check.hpp"
#include "lob/matching.hpp"
#include "log/event_log.hpp"
using namespace lob;
namespace fs = std::filesystem;
// The disk of this test: the event log's calls link to this fsync, not to the C library's.
bool fsync_fails = false;
extern "C" int fsync(int) {
  if (!fsync_fails) return 0;
  errno = EIO;
  return -1;
}
namespace {
struct TempDir {
  fs::path path = fs::temp_directory_path() / ("lob-event-log-" + std::to_string(::getpid()));
  TempDir() {
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
} tmp;

// Commands through the real matching loop: odd sequences rest a sell (1 event), even ones buy
// it out (OrderAccepted, Trade). Buyer and seller are different accounts, so STP stays out.
struct Venue {
  MapBook book;
  Sequence seq = 0;
  std::vector<Event> next() {
    ++seq;
    const Side s = seq % 2 ? Side::Sell : Side::Buy;
    const AccountId account = seq % 2 ? 7 : 8;
    const NewOrder c{seq, 1000 + static_cast<TimestampNs>(seq), seq, account, s, OrderType::Limit,
                     TimeInForce::GoodTillCancelled, 100, 5};
    std::vector<Event> out;
    match(book, c, seq, out);
    return out;
  }
};
// The event kinds the loop above does not emit.
std::vector<Event> other_kinds(Sequence s) {
  const EventHeader h{kEventSchemaVersion, s, 2000};
  return {OrderRejected{h, 501, 1, 7, RejectReason::RiskLimit}, OrderCancelled{h, 502, 3},
          OrderAmended{h, 503, 98, 12, 12}, OrderExpired{h, 504, 4}};
}
// One command's single event.
std::vector<Event> one(Sequence s) {
  return {OrderCancelled{{kEventSchemaVersion, s, 2000}, 9, 1}};
}

struct Read {
  eventlog::Scan scan;
  std::vector<eventlog::Record> records;
};
Read read(const fs::path& f) {
  Read r{};
  r.scan = eventlog::scan(f, [&](const eventlog::Record& x) { r.records.push_back(x); });
  return r;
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

// Proof: every event kind reads back equal, with the symbol and numbers 1..n.
void round_trip() {
  const fs::path f = tmp.path / "round_trip.log";
  Venue v;
  std::vector<Event> written;
  {
    eventlog::Writer w(f, "XYZ");
    for (int i = 0; i < 4; ++i) {
      const auto es = v.next();
      w.append(es);
      written.insert(written.end(), es.begin(), es.end());
    }
    const auto es = other_kinds(++v.seq);
    w.append(es);
    written.insert(written.end(), es.begin(), es.end());
    CHECK(w.commit() == written.size());
  }
  std::set<std::size_t> kinds;
  for (const Event& e : written) kinds.insert(e.index());
  CHECK(kinds.size() == std::variant_size_v<Event>);
  const Read r = read(f);
  CHECK(r.scan.status == eventlog::Status::Clean);
  CHECK(r.scan.records == written.size() && r.records.size() == written.size());
  CHECK(r.scan.valid_bytes == fs::file_size(f));
  CHECK(r.scan.last_sequence == v.seq);
  for (std::size_t i = 0; i < written.size(); ++i) {
    CHECK(r.records[i].number == i + 1);
    CHECK(std::string_view(r.records[i].symbol.data()) == "XYZ");
    CHECK(r.records[i].event == written[i]);
  }
}

// Clause: corrupt/truncated tail detected. The reader stops at the last good record and says
// where the valid prefix ends; the writer refuses to append after a damaged tail.
void tail_damage_detected() {
  CHECK(eventlog::crc32("123456789", 9) == 0xCBF43926u);  // the standard CRC-32 check value
  const fs::path base = tmp.path / "tail_base.log";
  {
    Venue v;
    eventlog::Writer w(base, "XYZ");
    for (int i = 0; i < 4; ++i) w.append(v.next());  // 6 records, the last one a Trade
    CHECK(w.commit() == 6);
  }
  const auto size = fs::file_size(base);
  const fs::path f = tmp.path / "tail.log";
  const auto damaged = [&](auto&& damage, eventlog::Status want) {
    fs::copy_file(base, f, fs::copy_options::overwrite_existing);
    damage();
    const Read r = read(f);
    CHECK(r.scan.status == want);
    CHECK(r.records.size() == r.scan.records);
    CHECK(throws<std::runtime_error>([&] { eventlog::Writer w(f, "XYZ"); }));
    return r.scan;
  };
  // Torn write: the file ends 1 byte short. Cutting back to valid_bytes leaves a clean log.
  const auto torn = damaged([&] { fs::resize_file(f, size - 1); }, eventlog::Status::Truncated);
  CHECK(torn.records == 5 && torn.valid_bytes < size - 1);
  fs::resize_file(f, torn.valid_bytes);
  CHECK(read(f).scan.status == eventlog::Status::Clean && read(f).scan.records == 5);
  // Torn inside the next frame's header: 3 bytes past the last good frame.
  const auto torn_header = damaged([&] { fs::resize_file(f, torn.valid_bytes + 3); },
                                   eventlog::Status::Truncated);
  CHECK(torn_header.records == 5 && torn_header.valid_bytes == torn.valid_bytes);
  // One flipped bit in the last record.
  const auto flipped = damaged(
      [&] {
        std::fstream io(f, std::ios::in | std::ios::out | std::ios::binary);
        io.seekg(static_cast<std::streamoff>(size - 1));
        const char c = static_cast<char>(io.get() ^ 0x01);
        io.seekp(static_cast<std::streamoff>(size - 1));
        io.put(c);
      },
      eventlog::Status::Corrupt);
  CHECK(flipped.records == 5 && flipped.valid_bytes == torn.valid_bytes);
  // A zero-filled tail, as a file system can leave after a crash.
  const auto zeros = damaged([&] { fs::resize_file(f, size + 16); }, eventlog::Status::Corrupt);
  CHECK(zeros.records == 6 && zeros.valid_bytes == size);
  // The last record with another version and the right CRC, as another build would write it. A
  // frame is the length, the CRC and the payload; that starts with the format version and ends
  // with the event, here a Trade.
  const auto payload = torn.valid_bytes + 2 * sizeof(std::uint32_t);
  const auto other_version = [&](std::uintmax_t at, std::uint16_t ours) {
    const auto s = damaged(
        [&] {
          std::ifstream in(f, std::ios::binary);
          std::string b{std::istreambuf_iterator<char>(in), {}};
          const auto crc = [&] { return eventlog::crc32(&b[payload], b.size() - payload); };
          std::uint32_t stored = 0;
          std::memcpy(&stored, &b[payload - sizeof stored], sizeof stored);
          CHECK(stored == crc() && std::memcmp(&b[at], &ours, sizeof ours) == 0);
          ++b[at];
          stored = crc();
          std::memcpy(&b[payload - sizeof stored], &stored, sizeof stored);
          std::ofstream(f, std::ios::binary | std::ios::trunc) << b;
        },
        eventlog::Status::Corrupt);
    CHECK(s.records == 5 && s.valid_bytes == torn.valid_bytes);
  };
  other_version(payload, eventlog::kFormatVersion);
  other_version(size - sizeof(Trade) + offsetof(Trade, header) +
                    offsetof(EventHeader, schema_version),
                kEventSchemaVersion);
  // A read error is not an end of file: a directory reads as 0 bytes on libc++ (EISDIR).
  CHECK(throws<std::runtime_error>([&] { eventlog::scan(tmp.path); }));
}

// Clause: ack semantics match the documented policy (design-doc/02 6.1, group commit). Nothing
// reaches the file before commit; commit makes every appended record durable and returns the
// number a command may be acknowledged up to; what was not committed is lost, never acked.
void ack_after_commit() {
  const fs::path f = tmp.path / "ack.log";
  Venue v;
  std::uint64_t c = 0;
  {
    eventlog::Writer w(f, "XYZ");
    const auto a = w.append(v.next());  // 1 record
    CHECK(a == 1 && w.committed() == 0);
    CHECK(read(f).records.empty());
    CHECK(w.commit() == a && w.committed() == a);
    CHECK(read(f).records.size() == a);
    // Group commit: two commands, one commit.
    const auto b = w.append(v.next());
    c = w.append(v.next());
    CHECK(b == 3 && c == 4 && w.committed() == a);
    CHECK(read(f).records.size() == a);
    CHECK(w.commit() == c);
    CHECK(read(f).records.size() == c);
    w.append(v.next());  // never committed: the writer goes away as in a crash
  }
  eventlog::Writer w(f, "XYZ");
  CHECK(w.committed() == c && read(f).records.size() == c);
  // Numbering resumes from what is durable; the lost command's sequence is used again.
  CHECK(w.append(one(v.seq)) == c + 1);
}

// Clause: ack semantics. After a failed fsync nobody knows what is on the disk, and a second one
// can report a false success. So the writer takes and acknowledges nothing more.
void failed_fsync_ends_the_writer() {
  eventlog::Writer w(tmp.path / "fsync.log", "XYZ");
  w.append(one(1));
  CHECK(w.commit() == 1);
  w.append(one(2));
  fsync_fails = true;
  CHECK(throws<std::system_error>([&] { w.commit(); }));
  fsync_fails = false;
  CHECK(throws<std::logic_error>([&] { w.append(one(3)); }));
  CHECK(throws<std::logic_error>([&] { w.commit(); }));
  CHECK(w.committed() == 1);
}

// Clause: sequence gap-free for accepted commands. Every accepted command is in the log once,
// in order, and record numbers run 1..n with no gap, also across a reopen. The gateway uses a
// sequence only for a command that reaches the core (T14), and each such command emits at
// least one event, so a missing record or a missing command is detected.
void sequence_gap_free() {
  const fs::path f = tmp.path / "gap.log";
  Venue v;
  std::vector<Sequence> accepted;
  std::vector<std::uintmax_t> ends;  // file size after each command
  for (int session = 0; session < 2; ++session) {
    eventlog::Writer w(f, "XYZ");
    for (int i = 0; i < 3; ++i) {
      w.append(v.next());
      accepted.push_back(v.seq);
      w.commit();
      ends.push_back(fs::file_size(f));
    }
  }
  const Read r = read(f);
  CHECK(r.scan.status == eventlog::Status::Clean && r.records.size() == 9);
  std::vector<Sequence> logged;
  for (std::size_t i = 0; i < r.records.size(); ++i) {
    CHECK(r.records[i].number == i + 1);
    if (const auto* a = std::get_if<OrderAccepted>(&r.records[i].event))
      logged.push_back(a->header.sequence);
  }
  CHECK(logged == accepted);

  // Cut command 2 (records 2 and 3) out of the middle: every frame left is intact.
  const fs::path cut = tmp.path / "gap_cut.log";
  {
    std::ifstream in(f, std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(in), {}};
    std::ofstream(cut, std::ios::binary) << bytes.substr(0, ends[0]) << bytes.substr(ends[1]);
  }
  const auto s = eventlog::scan(cut);
  CHECK(s.status == eventlog::Status::OutOfOrder && s.records == 1 && s.valid_bytes == ends[0]);

  // A command missing with record numbers still dense. Log p holds command 1 as 2 records; log
  // q holds commands 1, 2, 3 as 1 record each. p, then q's record 3: sequences 1, 1, 3.
  const fs::path p = tmp.path / "gap_p.log", q = tmp.path / "gap_q.log";
  std::uintmax_t q_two = 0;
  {
    eventlog::Writer wp(p, "XYZ"), wq(q, "XYZ");
    std::vector<Event> two = one(1);
    two.push_back(two.front());
    wp.append(two);
    wp.commit();
    wq.append(one(1));
    wq.append(one(2));
    wq.commit();
    q_two = fs::file_size(q);
    wq.append(one(3));
    wq.commit();
  }
  {
    std::ifstream in_p(p, std::ios::binary), in_q(q, std::ios::binary);
    const std::string bp{std::istreambuf_iterator<char>(in_p), {}};
    const std::string bq{std::istreambuf_iterator<char>(in_q), {}};
    std::ofstream(cut, std::ios::binary | std::ios::trunc) << bp << bq.substr(q_two);
  }
  const auto missing = eventlog::scan(cut);
  CHECK(missing.status == eventlog::Status::OutOfOrder && missing.records == 2);

  // The writer refuses a sequence that goes down or skips one, and buffers none of it.
  eventlog::Writer w(f, "XYZ");
  CHECK(throws<std::invalid_argument>([&] { w.append(other_kinds(v.seq - 1)); }));
  CHECK(throws<std::invalid_argument>([&] { w.append(other_kinds(v.seq + 2)); }));
  CHECK(w.commit() == 9);
  // A new log starts at sequence 1: an event with no sequence stamp (0) is refused.
  eventlog::Writer z(tmp.path / "zero.log", "XYZ");
  CHECK(throws<std::invalid_argument>([&] { z.append(one(0)); }));
}

// #12 follow-up: one holder at a time for each log, in a directory that need not exist yet. The
// lock ends with its holder. Two processes and a kill: docs/runbooks/crash-recovery-drill.sh.
void one_lock_per_log() {
  const fs::path f = tmp.path / "locked" / "DEMO.log";
  {
    const eventlog::Lock held(f);
    CHECK(throws<eventlog::Locked>([&] { eventlog::Lock second(f); }));
    const eventlog::Lock other(tmp.path / "locked" / "TEST.log");
    CHECK(!fs::exists(f));  // the log itself is not touched
    // A restore puts another file in the place of the log: the lock still holds.
    eventlog::Writer(tmp.path / "locked" / "new.log", "DEMO");
    fs::rename(tmp.path / "locked" / "new.log", f);
    CHECK(throws<eventlog::Locked>([&] { eventlog::Lock second(f); }));
    // For the owner only: a user who can open the lock file, also only to read, can take the lock.
    for (const char* file : {"DEMO.log.lock", "DEMO.log"})
      CHECK(fs::status(tmp.path / "locked" / file).permissions() ==
            (fs::perms::owner_read | fs::perms::owner_write));
  }
  const eventlog::Lock again(f);
}
}  // namespace

int main() {
  round_trip();
  tail_damage_detected();
  ack_after_commit();
  failed_fsync_ends_the_writer();
  sequence_gap_free();
  one_lock_per_log();
  return 0;
}
