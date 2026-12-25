// Event log (T09). Frame: u32 payload length, u32 CRC-32 of the payload, then the payload:
// u16 format version, u8 event type (the Event variant index), u64 record number, 16-byte
// symbol, the event struct's bytes. Host byte order, which the build pins to little-endian.
#include "log/event_log.hpp"
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <variant>
namespace lob::eventlog {
namespace {
static_assert(std::endian::native == std::endian::little, "the log format is little-endian");
constexpr std::size_t kFrameHead = 2 * sizeof(std::uint32_t);
constexpr std::size_t kPrefix =
    sizeof(std::uint16_t) + sizeof(std::uint8_t) + sizeof(std::uint64_t) + sizeof(Symbol);
constexpr std::size_t kMaxPayload = kPrefix + sizeof(Event);  // bounds a corrupt length

constexpr auto kCrcTable = [] {
  std::array<std::uint32_t, 256> t{};
  for (std::uint32_t i = 0; i < 256; ++i) {
    std::uint32_t c = i;
    for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    t[i] = c;
  }
  return t;
}();

template <class T>
void put(std::vector<unsigned char>& b, const T& x) {
  const auto* p = reinterpret_cast<const unsigned char*>(&x);
  b.insert(b.end(), p, p + sizeof x);
}
template <class T>
const unsigned char* get(const unsigned char* p, T& x) {
  std::memcpy(&x, p, sizeof x);
  return p + sizeof x;
}
Sequence sequence_of(const Event& e) {
  return std::visit([](const auto& x) { return x.header.sequence; }, e);
}
// The gateway uses a sequence only for a command that reaches the core (T14), and each such
// command emits at least one event: a record repeats the previous sequence or takes the next.
// A new log starts at 1, so 0 (no stamp) never follows.
bool follows(Sequence previous, Sequence s) {
  return (s == previous && s != 0) || s == previous + 1;
}

// One step of FNV-1a 64 with the whole CRC. For one CRC it maps no two values to the same one, so a
// difference in one record stays in each value after it.
std::uint64_t mix(std::uint64_t chain, std::uint32_t crc) { return (chain ^ crc) * 0x100000001b3; }

// Event structs are copied as their bytes, padding included: compare records by value. Returns the
// frame's CRC.
std::uint32_t encode(std::vector<unsigned char>& b, std::uint64_t number, const Symbol& symbol,
            const Event& e) {
  const std::size_t at = b.size();
  b.resize(at + kFrameHead);  // length and CRC, filled in once the payload is there
  put(b, kFormatVersion);
  put(b, static_cast<std::uint8_t>(e.index()));
  put(b, number);
  put(b, symbol);
  std::visit([&](const auto& x) { put(b, x); }, e);
  const auto len = static_cast<std::uint32_t>(b.size() - at - kFrameHead);
  const std::uint32_t crc = crc32(b.data() + at + kFrameHead, len);
  std::memcpy(b.data() + at, &len, sizeof len);
  std::memcpy(b.data() + at + sizeof len, &crc, sizeof crc);
  return crc;
}

// Builds the alternative with index `type` from n bytes; false if the type, size or schema
// version is not one this build writes.
template <std::size_t I = 0>
bool decode(std::size_t type, const unsigned char* p, std::size_t n, Event& out) {
  if constexpr (I == std::variant_size_v<Event>) {
    return false;
  } else {
    using T = std::variant_alternative_t<I, Event>;
    if (type != I) return decode<I + 1>(type, p, n, out);
    if (n != sizeof(T)) return false;
    T x;
    get(p, x);
    if (x.header.schema_version != kEventSchemaVersion) return false;
    out = x;
    return true;
  }
}

[[noreturn]] void fail(const std::string& what) {
  throw std::system_error(errno, std::generic_category(), what);
}
}  // namespace

std::uint32_t crc32(const void* data, std::size_t size) {
  const auto* p = static_cast<const unsigned char*>(data);
  std::uint32_t c = 0xFFFFFFFFu;
  for (std::size_t i = 0; i < size; ++i) c = kCrcTable[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

Scan scan(const std::filesystem::path& file,
          const std::function<void(const Record&)>& on_record, std::uint64_t most) {
  std::ifstream in(file, std::ios::binary);
  if (!in) throw std::runtime_error("cannot open event log " + file.string());
  Scan s{Status::Clean, 0, 0, 0};
  std::array<unsigned char, kFrameHead + kMaxPayload> buf;
  const std::uintmax_t size = std::filesystem::file_size(file);  // throws if not a regular file
  std::uintmax_t pos = 0;
  const auto read = [&](std::size_t at, std::size_t n) {
    in.read(reinterpret_cast<char*>(buf.data() + at), static_cast<std::streamsize>(n));
    const auto got = static_cast<std::size_t>(in.gcount());
    pos += got;
    // Stopping short of the size is a read error, not a clean or torn tail.
    if (got < n && pos < size)
      throw std::runtime_error("read error in event log " + file.string() + " at byte " +
                               std::to_string(pos));
    return got;
  };
  const auto stop = [&](Status why) {
    s.status = why;
    return s;
  };
  while (s.records < most) {
    const std::size_t got = read(0, kFrameHead);
    if (got == 0) return s;
    if (got < kFrameHead) return stop(Status::Truncated);
    std::uint32_t len = 0, crc = 0;
    get(get(buf.data(), len), crc);
    if (len < kPrefix || len > kMaxPayload) return stop(Status::Corrupt);
    if (read(kFrameHead, len) < len) return stop(Status::Truncated);
    const unsigned char* p = buf.data() + kFrameHead;
    if (crc32(p, len) != crc) return stop(Status::Corrupt);
    std::uint16_t format = 0;
    std::uint8_t type = 0;
    Record r{};
    get(get(get(get(p, format), type), r.number), r.symbol);
    if (format != kFormatVersion || !decode(type, p + kPrefix, len - kPrefix, r.event))
      return stop(Status::Corrupt);
    if (r.number != s.records + 1 || !follows(s.last_sequence, sequence_of(r.event)))
      return stop(Status::OutOfOrder);
    r.chain = mix(s.chain, crc);
    if (on_record) on_record(r);
    ++s.records;
    s.chain = r.chain;
    s.valid_bytes += kFrameHead + len;
    s.last_sequence = sequence_of(r.event);
  }
  return s;
}

std::filesystem::path default_dir() {
  const char* d = std::getenv("LOB_LOG_DIR");
  return d && *d ? d : "event-log";
}

Lock::Lock(const std::filesystem::path& log) {
  if (log.has_parent_path()) std::filesystem::create_directories(log.parent_path());
  const std::string file = log.string() + ".lock";
  fd_ = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (fd_ < 0) fail("open " + file);
  if (::flock(fd_, LOCK_EX | LOCK_NB) == 0) return;
  const int err = errno;
  ::close(fd_);
  if (err == EWOULDBLOCK)
    throw Locked("event log " + log.string() + " is in use by another process, which holds " +
                 file + "; do not delete the lock file: two processes would then write into one "
                 "log, and answered orders would be lost");
  errno = err;
  fail("lock " + file);
}

Lock::~Lock() { ::close(fd_); }

Writer::Writer(const std::filesystem::path& file, std::string_view symbol) {
  if (symbol.empty() || symbol.size() > symbol_.size())
    throw std::invalid_argument("event log symbol must be 1 to 16 bytes: " + std::string(symbol));
  std::copy(symbol.begin(), symbol.end(), symbol_.begin());
  const bool created = !std::filesystem::exists(file);
  if (!created) {
    const Scan s = scan(file);
    if (s.status != Status::Clean)
      throw std::runtime_error("event log " + file.string() + " is damaged after record " +
                               std::to_string(s.records) + " (byte " +
                               std::to_string(s.valid_bytes) + "); recover it before appending");
    committed_ = last_ = s.records;
    chain_ = last_chain_ = s.chain;
    last_sequence_ = s.last_sequence;
  }
  const auto dir = file.has_parent_path() ? file.parent_path() : std::filesystem::path(".");
  std::filesystem::create_directories(dir);
  fd_ = ::open(file.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
  if (fd_ < 0) fail("open " + file.string());
  if (!created) return;
  // A new file is durable only once its directory entry is.
  const int d = ::open(dir.c_str(), O_RDONLY | O_CLOEXEC);
  const bool synced = d >= 0 && ::fsync(d) == 0;
  const int err = errno;
  if (d >= 0) ::close(d);
  if (!synced) {
    ::close(fd_);
    errno = err;
    fail("fsync " + dir.string());
  }
}

Writer::~Writer() {
  if (fd_ >= 0) ::close(fd_);
}

std::uint64_t Writer::append(std::span<const Event> events) {
  if (failed_) throw std::logic_error("event log writer failed earlier; recover from the log");
  Sequence last = last_sequence_;
  for (const Event& e : events) {
    const Sequence s = sequence_of(e);
    if (!follows(last, s))
      throw std::invalid_argument("event sequence " + std::to_string(s) + " does not follow " +
                                  std::to_string(last));
    last = s;
  }
  for (const Event& e : events)
    last_chain_ = mix(last_chain_, encode(buffer_, ++last_, symbol_, e));
  last_sequence_ = last;
  return last_;
}

std::uint64_t Writer::commit() {
  if (failed_) throw std::logic_error("event log writer failed earlier; recover from the log");
  if (buffer_.empty()) return committed_;
  // Stays set if the write or fsync throws: a retried fsync can report success for data the
  // kernel already dropped, so the tail is unknown until recovery reads it.
  failed_ = true;
  const unsigned char* p = buffer_.data();
  std::size_t n = buffer_.size();
  while (n > 0) {
    const ssize_t w = ::write(fd_, p, n);
    if (w < 0 && errno == EINTR) continue;
    if (w < 0) fail("event log write");
    p += w;
    n -= static_cast<std::size_t>(w);
  }
  if (::fsync(fd_) != 0) fail("event log fsync");
  failed_ = false;
  buffer_.clear();
  committed_ = last_;
  chain_ = last_chain_;
  return committed_;
}
}  // namespace lob::eventlog
