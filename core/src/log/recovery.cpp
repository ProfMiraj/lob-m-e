// Crash recovery (T12). Steps and what each one proves: design-doc/02 6.4.
#include "log/recovery.hpp"
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <utility>
#include "lob/market_data.hpp"
#include "log/replay.hpp"
namespace lob::recovery {
namespace fs = std::filesystem;
namespace {
// The byte where the log's record n ends. Frame: u32 payload length, u32 CRC, payload (6.1).
std::uint64_t end_of(const fs::path& log, std::uint64_t n) {
  std::ifstream in(log, std::ios::binary);
  std::uint64_t at = 0;
  for (; n > 0; --n) {
    std::uint32_t length = 0;
    in.read(reinterpret_cast<char*>(&length), sizeof length);
    in.ignore(static_cast<std::streamsize>(sizeof(std::uint32_t)) + length);
    at += 2 * sizeof(std::uint32_t) + length;
  }
  if (!in) throw std::runtime_error("read error in event log " + log.string());
  return at;
}

// Durable before anything is appended, so a second crash cannot bring the old tail back.
void cut(const fs::path& log, std::uint64_t bytes) {
  const int fd = ::open(log.c_str(), O_WRONLY | O_CLOEXEC);
  const bool done = fd >= 0 && ::ftruncate(fd, static_cast<off_t>(bytes)) == 0 && ::fsync(fd) == 0;
  const int err = errno;
  if (fd >= 0) ::close(fd);
  if (!done) throw std::system_error(err, std::generic_category(), "cut " + log.string());
}
}  // namespace

Recovered recover(const fs::path& log, const fs::path& snapshot_file) {
  Recovered out;
  snapshot::State s;
  const bool has_snapshot = fs::exists(snapshot_file);
  if (has_snapshot) {
    try {
      s = snapshot::read(snapshot_file).state;
    } catch (const snapshot::Invalid& e) {
      out.snapshot_refused = e.what();
    }
  }
  out.snapshot_record = s.record;

  eventlog::Scan scan{};         // a missing log holds no records
  std::uint64_t whole = s.record;  // the last record that ends a command
  if (fs::exists(log))
    scan = eventlog::scan(log, [&](const eventlog::Record& r) {
      if (r.number <= out.snapshot_record) return;
      s.apply(r);
      if (s.between_commands()) whole = r.number;
    });
  const std::string at = "event log " + log.string() + " ";
  if (scan.status == eventlog::Status::Corrupt || scan.status == eventlog::Status::OutOfOrder)
    throw std::runtime_error(at + "is damaged after record " + std::to_string(scan.records) +
                             " (byte " + std::to_string(scan.valid_bytes) + ")");
  // Only committed records reach a snapshot, so a log without them has lost some.
  if (scan.records < out.snapshot_record || (has_snapshot && scan.records == 0))
    throw std::runtime_error(at + "ends at record " + std::to_string(scan.records) +
                             ", but snapshot " + snapshot_file.string() +
                             " was taken after it: committed records are missing");

  replay::Result r;
  if (fs::exists(log)) {
    const std::uint64_t end = whole == scan.records ? scan.valid_bytes : end_of(log, whole);
    if (const std::uint64_t size = fs::file_size(log); size != end) {
      cut(log, end);
      out.cut_bytes = size - end;
    }
    // The replay proven in T11 builds the state from the cut log and checks it once more.
    r = replay::run(log, out.snapshot_record ? snapshot_file : fs::path{});
  }
  char hex[17];
  std::snprintf(hex, sizeof hex, "%016" PRIx64, replay::hash(r));
  out.state_hash = hex;
  out.records = r.records;
  out.last_sequence = r.last_sequence;
  // A copy: moving r.trades would keep the memory of every trade in the log.
  const auto kept = std::min(r.trades.size(), md::kTapeLength);
  out.last_trades.assign(r.trades.end() - static_cast<std::ptrdiff_t>(kept), r.trades.end());
  out.state = std::move(r.state);
  return out;
}
}  // namespace lob::recovery
