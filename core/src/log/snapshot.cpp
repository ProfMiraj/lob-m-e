// Snapshot (T10). Layout: u16 format version | u16 event schema version | u64 body length | body |
// u32 CRC-32 of every byte before it. Body: u64 config version, u64 record, u64 chain (one value
// over the CRC of each log record up to this one: it names the log), u64 sequence, u64 last_id, u8
// halted, u64 order count, the resting orders (bids then asks, each side in priority order, so FIFO
// within a level), u64 account count, the accounts by id. Each field is written on its own, never a
// whole struct, so equal states give equal bytes. Host byte order (little-endian, as the event
// log). The risk state's per-order map is not stored: it is the resting orders.
#include "log/snapshot.hpp"
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>
namespace lob::snapshot {
namespace {
using Bytes = std::vector<unsigned char>;

template <class T>
void put(Bytes& b, const T& x) {
  const auto* p = reinterpret_cast<const unsigned char*>(&x);
  b.insert(b.end(), p, p + sizeof x);
}
struct Reader {
  const unsigned char* p;
  const unsigned char* end;
  template <class T>
  void operator()(T& x) {
    if (static_cast<std::size_t>(end - p) < sizeof x) throw Invalid("truncated");
    std::memcpy(&x, p, sizeof x);
    p += sizeof x;
  }
  template <class T>
  T get() {
    T x;
    (*this)(x);
    return x;
  }
};
Bytes encode(const State& s, std::uint64_t config_version, std::uint64_t chain) {
  Bytes body;
  const auto f = [&](const auto& x) { put(body, x); };
  for (std::uint64_t x : {config_version, s.record, chain, s.sequence, s.last_id}) put(body, x);
  put(body, static_cast<std::uint8_t>(s.risk.halted));
  std::vector<Order> orders = s.book.orders(Side::Buy);
  const std::vector<Order> asks = s.book.orders(Side::Sell);
  orders.insert(orders.end(), asks.begin(), asks.end());
  put(body, static_cast<std::uint64_t>(orders.size()));
  for (const Order& o : orders) order_fields(o, f);
  const std::map<AccountId, AccountRisk> accounts(s.risk.accounts.begin(), s.risk.accounts.end());
  put(body, static_cast<std::uint64_t>(accounts.size()));
  for (const auto& [id, a] : accounts) {
    put(body, id);
    account_fields(a, f);
  }
  Bytes b;
  put(b, kFormatVersion);
  put(b, kEventSchemaVersion);
  put(b, static_cast<std::uint64_t>(body.size()));
  b.insert(b.end(), body.begin(), body.end());
  put(b, eventlog::crc32(b.data(), b.size()));
  return b;
}

Loaded decode(const Bytes& b) {
  Reader r{b.data(), b.data() + b.size()};
  const auto format = r.get<std::uint16_t>();
  const auto schema = r.get<std::uint16_t>();
  if (format != kFormatVersion || schema != kEventSchemaVersion)
    throw Invalid("format version " + std::to_string(format) + ", event schema version " +
                  std::to_string(schema) + "; this build reads " +
                  std::to_string(kFormatVersion) + ", " + std::to_string(kEventSchemaVersion));
  const auto length = r.get<std::uint64_t>();
  const auto rest = static_cast<std::size_t>(r.end - r.p);  // body and CRC
  constexpr std::size_t kCrc = sizeof(std::uint32_t);
  if (rest < kCrc || rest - kCrc < length) throw Invalid("truncated");
  if (rest - kCrc > length) throw Invalid("longer than its length field");
  r.end -= kCrc;
  std::uint32_t crc = 0;
  std::memcpy(&crc, r.end, kCrc);
  if (crc != eventlog::crc32(b.data(), b.size() - kCrc)) throw Invalid("hash mismatch");

  Loaded out{};
  State& s = out.state;
  for (std::uint64_t* x : {&out.config_version, &s.record, &out.chain, &s.sequence, &s.last_id})
    r(*x);
  s.risk.halted = r.get<std::uint8_t>() != 0;
  std::map<AccountId, std::pair<Quantity, Quantity>> open;  // buy, sell lots resting per account
  // All buy, all sell lots. If these fit, so does the sum of each account and of each price level.
  std::pair<Quantity, Quantity> side_lots;
  for (auto n = r.get<std::uint64_t>(); n > 0; --n) {
    Order o{};
    order_fields(o, r);
    const std::string id = std::to_string(o.id);
    if (!(o.side == Side::Buy || o.side == Side::Sell) || o.type != OrderType::Limit ||
        o.tif != TimeInForce::GoodTillCancelled || !is_live(o.state) || o.remaining <= 0 ||
        o.remaining > o.quantity || o.id == 0 || o.id > s.last_id)
      throw Invalid("order " + id + " cannot rest on the book");
    Quantity& lots = o.side == Side::Buy ? side_lots.first : side_lots.second;
    if (o.remaining > std::numeric_limits<Quantity>::max() - lots)
      throw Invalid("order " + id + " brings too many lots to its side");
    lots += o.remaining;
    if (!s.book.add(o)) throw Invalid("order " + id + " twice");
    (o.side == Side::Buy ? open[o.account].first : open[o.account].second) += o.remaining;
    s.risk.live.emplace(o.id, RiskState::Live{o.account, o.side, o.remaining});
  }
  const auto bid = s.book.best(Side::Buy), ask = s.book.best(Side::Sell);
  if (bid && ask && *bid >= *ask) throw Invalid("crossed book");
  for (auto n = r.get<std::uint64_t>(); n > 0; --n) {
    const auto id = r.get<AccountId>();
    AccountRisk a{};
    account_fields(a, r);
    const auto it = open.find(id);
    const auto lots = it == open.end() ? std::pair<Quantity, Quantity>{} : it->second;
    if (it != open.end()) open.erase(it);
    if (a.open_buy != lots.first || a.open_sell != lots.second)
      throw Invalid("account " + std::to_string(id) + " open lots differ from its resting orders");
    if (!s.risk.accounts.emplace(id, a).second)
      throw Invalid("account " + std::to_string(id) + " twice");
  }
  if (!open.empty())
    throw Invalid("account " + std::to_string(open.begin()->first) +
                  " has resting orders but no open lots");
  if (r.p != r.end) throw Invalid("bytes after the accounts");
  return out;
}

[[noreturn]] void fail(const std::string& what) {
  throw std::system_error(errno, std::generic_category(), what);
}
}  // namespace

void State::apply(const eventlog::Record& rec) {
  const std::string at = "record " + std::to_string(rec.number);
  if (rec.number != record + 1)
    throw std::runtime_error(at + " does not follow record " + std::to_string(record));
  const Event& e = rec.event;
  const EventHeader h = std::visit([](const auto& x) { return x.header; }, e);
  if (!expected_.empty()) {
    if (!(e == expected_.front())) throw std::runtime_error(at + " differs from the matching code");
    expected_.pop_front();
  } else if (!std::holds_alternative<OrderRejected>(e)) {  // a rejected command changed nothing
    // Cancel and amend events do not carry the account: it is the resting order's.
    const auto account = [&](OrderId id) {
      const Order* o = book.find(id);
      return o ? o->account : AccountId{0};
    };
    std::vector<Event> out;
    if (const auto* x = std::get_if<OrderAccepted>(&e)) {
      const Order& o = x->order;
      match(book,
            NewOrder{h.sequence, h.ingress_ns, o.client_id, o.account, o.side, o.type, o.tif,
                     o.price, o.quantity},
            o.id, out);
    } else if (const auto* x = std::get_if<OrderAmended>(&e)) {
      amend_order(book,
                  AmendOrder{h.sequence, h.ingress_ns, account(x->order_id), x->order_id, x->price,
                             x->quantity},
                  last_id, out);
    } else if (const auto* x = std::get_if<OrderCancelled>(&e)) {
      cancel_order(book, CancelOrder{h.sequence, h.ingress_ns, account(x->order_id), x->order_id},
                   last_id, out);
    } else if (const auto* x = std::get_if<OrderExpired>(&e)) {
      if (auto o = book.remove(x->order_id)) out.push_back(expire(*o, h));
    }  // a Trade never starts a command: out stays empty
    if (out.empty() || !(out.front() == e))
      throw std::runtime_error(at + " differs from the matching code");
    expected_.assign(out.begin() + 1, out.end());
  }
  risk.apply(e);
  // A new order's accept or reject carries the id issued for it; any other reject carries an id
  // already issued, except UnknownOrder, whose id may never have been.
  if (const auto* x = std::get_if<OrderAccepted>(&e)) {
    last_id = std::max(last_id, x->order.id);
  } else if (const auto* x = std::get_if<OrderRejected>(&e);
             x && x->reason != RejectReason::UnknownOrder) {
    last_id = std::max(last_id, x->order_id);
  }
  record = rec.number;
  sequence = h.sequence;
}

void check_log(const eventlog::Record& r, std::uint64_t record, std::uint64_t chain) {
  if (r.number == record && r.chain != chain)
    throw Invalid("snapshot at record " + std::to_string(r.number) + " is not from this log");
}

void write(const std::filesystem::path& file, const State& s, const eventlog::Writer& log,
           std::uint64_t config_version) {
  const std::string at = "snapshot at record " + std::to_string(s.record);
  if (!s.between_commands()) throw std::logic_error(at + " is inside a command");
  if (s.record != log.committed())
    throw std::logic_error(at + " is not at the log's committed record " +
                           std::to_string(log.committed()));
  const Bytes b = encode(s, config_version, log.chain());
  const auto dir = file.has_parent_path() ? file.parent_path() : std::filesystem::path(".");
  std::filesystem::create_directories(dir);
  const std::filesystem::path tmp = file.string() + ".tmp";
  // O_NOFOLLOW: a link that someone put there must not make this overwrite the file behind it.
  const int fd =
      ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) fail("open " + tmp.string());
  // A failure before the rename leaves the old snapshot as it was and removes the temp file.
  const auto abandon = [&](bool close_fd, const std::string& what) {
    const int err = errno;
    if (close_fd) ::close(fd);
    ::unlink(tmp.c_str());
    errno = err;
    fail(what);
  };
  const unsigned char* p = b.data();
  std::size_t n = b.size();
  while (n > 0) {
    const ssize_t w = ::write(fd, p, n);
    if (w < 0 && errno == EINTR) continue;
    if (w < 0) abandon(true, "write " + tmp.string());
    p += w;
    n -= static_cast<std::size_t>(w);
  }
  if (::fsync(fd) != 0) abandon(true, "fsync " + tmp.string());
  if (::close(fd) != 0) abandon(false, "close " + tmp.string());
  if (::rename(tmp.c_str(), file.c_str()) != 0) abandon(false, "rename " + tmp.string());
  // The rename is durable only once the directory is. If this fsync fails, the file holds the new
  // snapshot but a crash may bring back the old one.
  const int d = ::open(dir.c_str(), O_RDONLY | O_CLOEXEC);
  const bool synced = d >= 0 && ::fsync(d) == 0;
  const int err = errno;
  if (d >= 0) ::close(d);
  errno = err;
  if (!synced) fail("fsync " + dir.string());
}

Loaded read(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) throw std::runtime_error("cannot open snapshot " + file.string());
  // A read that stops short gives fewer bytes: rejected below as truncated or by the hash.
  const Bytes b(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>{});
  try {
    return decode(b);
  } catch (const Invalid& e) {
    throw Invalid("snapshot " + file.string() + ": " + e.what());
  }
}

std::filesystem::path default_dir() {
  const char* d = std::getenv("LOB_SNAPSHOT_DIR");
  return d && *d ? d : "snapshots";
}
}  // namespace lob::snapshot
