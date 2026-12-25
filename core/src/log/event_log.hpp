#pragma once
// Event log (T09, design-doc/02 6): append-only, CRC-framed, one file per instrument. The
// matching thread is its only writer. Format, ack policy and recovery: design-doc/02 6.1.
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>
#include "lob/model.hpp"
namespace lob::eventlog {
// Bump when the frame or record layout changes; every record carries it.
inline constexpr std::uint16_t kFormatVersion = 1;
using Symbol = std::array<char, 16>;  // NUL-padded

struct Record {
  std::uint64_t number;  // 1, 2, 3...: the log's own dense identity, one per event
  Symbol symbol;         // the instrument whose book wrote the event
  Event event;           // its header carries the command's gateway sequence
  // Names records 1 to this one: the CRC of each frame, mixed into the value of the record before.
  // It is not in the file; the writer and each scan compute it. So another log, or the same one
  // with one earlier record changed, has another value here.
  std::uint64_t chain{0};
};

enum class Status {
  Clean,      // the file ends on a frame boundary
  Truncated,  // the file ends inside a frame (a torn write)
  Corrupt,    // bad length, CRC, type, format or schema version
  OutOfOrder  // record number not previous + 1, or sequence not previous or previous + 1
};
struct Scan {
  Status status;
  std::uint64_t records;      // valid records before the first bad one
  std::uint64_t valid_bytes;  // where the valid prefix ends
  Sequence last_sequence;     // of the last valid record, 0 if none
  std::uint64_t chain{0};     // Record::chain of the last valid record, 0 if none
};
// Reads the file from the start, calls on_record for each valid record in order, and stops at the
// first bad one, or after `most` records: a reader of a log that grows must not see its tail, where
// a write can be half done. Throws std::runtime_error (std::filesystem_error included) if the file
// cannot be opened, is not a regular file, or a read fails before its end.
Scan scan(const std::filesystem::path& file,
          const std::function<void(const Record&)>& on_record = {},
          std::uint64_t most = std::numeric_limits<std::uint64_t>::max());

// CRC-32/IEEE (the zlib one) over the payload of each frame.
std::uint32_t crc32(const void* data, std::size_t size);

// $LOB_LOG_DIR, or ./event-log when it is not set.
std::filesystem::path default_dir();

struct Locked : std::runtime_error {
  using std::runtime_error::runtime_error;
};
// One process at a time may write a log. Take the lock before recovery, which can cut the log
// (T12), and keep it until the Writer is gone. It is an flock on <log>.lock, so the kernel ends it
// with the process, also after a kill; the empty file stays. It is not on the log itself, because
// a restore replaces that file and a lock on the old one protects nothing.
// shortcut: holds between the processes and containers of one machine; a network file system can
// ignore it.
class Lock {
 public:
  // Throws Locked if another holder has it, std::system_error if the lock file cannot be opened.
  explicit Lock(const std::filesystem::path& log);
  ~Lock();
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;

 private:
  int fd_;
};

// Group commit: append buffers a command's events, commit writes and fsyncs everything buffered.
// A command may be acknowledged only once committed() reaches the number append returned for it.
class Writer {
 public:
  // Opens or creates file for append. Throws std::invalid_argument for an empty symbol or one
  // over 16 bytes, std::runtime_error if the file does not scan Clean (recovery decides, T12),
  // std::system_error if it cannot be opened.
  Writer(const std::filesystem::path& file, std::string_view symbol);
  // No commit here: what was not committed is lost, as in a crash, and was never acknowledged.
  ~Writer();
  Writer(const Writer&) = delete;
  Writer& operator=(const Writer&) = delete;

  // Buffers one command's events in order; returns the number of the last record appended.
  // Throws std::invalid_argument, buffering none of them, unless each sequence equals the one
  // before it or the next (a new log starts at 1): a command missing or out of order.
  std::uint64_t append(std::span<const Event> events);
  // Writes and fsyncs the buffer; returns committed(). Throws std::system_error; after that
  // append and commit throw std::logic_error, as the file tail is unknown: recover (T12).
  std::uint64_t commit();
  std::uint64_t committed() const { return committed_; }
  std::uint64_t chain() const { return chain_; }  // Record::chain of record committed()

 private:
  int fd_{-1};
  bool failed_{false};
  Symbol symbol_{};
  std::uint64_t committed_{0};
  std::uint64_t last_{0};  // number of the last record appended
  std::uint64_t chain_{0}, last_chain_{0};  // of those two records
  Sequence last_sequence_{0};
  std::vector<unsigned char> buffer_;
};
}  // namespace lob::eventlog
