// API edge, part 1 (T17). Routes, statuses and bodies: docs/api.md, whose examples test_api runs.
#include "api/api.hpp"
#include <algorithm>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <variant>
#include "gateway/price_convert.hpp"
namespace lob::api {
namespace {
const char* reason_name(RejectReason r) {
  switch (r) {
    case RejectReason::InvalidTick: return "invalid_tick";
    case RejectReason::InvalidQuantity: return "invalid_quantity";
    case RejectReason::InvalidInstrument: return "invalid_instrument";
    case RejectReason::DuplicateClientOrderId: return "duplicate_client_order_id";
    case RejectReason::UnknownOrder: return "unknown_order";
    case RejectReason::AlreadyTerminal: return "already_terminal";
    case RejectReason::RiskLimit: return "risk_limit";
    case RejectReason::PriceCollar: return "price_collar";
    case RejectReason::SelfTradePrevention: return "self_trade_prevention";
    case RejectReason::MarketHalted: return "market_halted";
    case RejectReason::Overload: return "overload";
    case RejectReason::SequenceError: return "sequence_error";
    case RejectReason::InvalidState: return "invalid_state";
    case RejectReason::UnsupportedTimeInForce: return "unsupported_time_in_force";
  }
  return "unknown_reason";
}
const char* kind_name(engine::ReportKind k) {
  switch (k) {
    case engine::ReportKind::Accepted: return "accepted";
    case engine::ReportKind::Rejected: return "rejected";
    case engine::ReportKind::Fill: return "fill";
    case engine::ReportKind::Cancelled: return "cancelled";
    case engine::ReportKind::Amended: return "amended";
    case engine::ReportKind::Expired: return "expired";
  }
  return "unknown_kind";
}
const char* side_name(Side s) { return s == Side::Buy ? "buy" : "sell"; }

constexpr std::pair<std::string_view, Side> kSides[] = {{"buy", Side::Buy}, {"sell", Side::Sell}};
constexpr std::pair<std::string_view, OrderType> kTypes[] = {{"limit", OrderType::Limit},
                                                             {"market", OrderType::Market}};
constexpr std::pair<std::string_view, TimeInForce> kTifs[] = {
    {"gtc", TimeInForce::GoodTillCancelled},
    {"ioc", TimeInForce::ImmediateOrCancel},
    {"fok", TimeInForce::FillOrKill}};
// In the order of Event's alternatives: the value is Event::index().
constexpr std::pair<std::string_view, std::size_t> kEventTypes[] = {
    {"OrderAccepted", 0},  {"OrderRejected", 1}, {"Trade", 2},
    {"OrderCancelled", 3}, {"OrderAmended", 4},  {"OrderExpired", 5}};
static_assert(std::size(kEventTypes) == std::variant_size_v<Event> &&
              std::is_same_v<std::variant_alternative_t<1, Event>, OrderRejected> &&
              std::is_same_v<std::variant_alternative_t<5, Event>, OrderExpired>);
template <class E, std::size_t N>
std::string_view name_of(E value, const std::pair<std::string_view, E> (&names)[N]) {
  for (const auto& [name, e] : names)
    if (e == value) return name;
  return "unknown";
}
template <class E, std::size_t N>
E pick(std::string_view field, std::string_view value,
       const std::pair<std::string_view, E> (&names)[N]) {
  std::string list;
  for (const auto& [name, e] : names) {
    if (name == value) return e;
    list += (list.empty() ? "" : ", ") + std::string(name);
  }
  throw Error(400, "invalid_value", std::string(field) + " must be one of: " + list);
}

std::uint64_t field_id(const Fields& f, std::string_view name) {
  const std::int64_t v = f.integer(name);
  if (v < 0) throw Error(400, "invalid_value", std::string(name) + " must be 0 or more");
  return static_cast<std::uint64_t>(v);
}
std::string_view need(const std::map<std::string_view, std::string_view>& q,
                      std::string_view name) {
  const auto it = q.find(name);
  if (it == q.end())
    throw Error(400, "missing_field", "missing query parameter: " + std::string(name));
  return it->second;
}
std::uint64_t query_id(const std::map<std::string_view, std::string_view>& q,
                       std::string_view name) {
  const auto v = parse_uint(need(q, name));
  if (!v)
    throw Error(400, "invalid_value",
                std::string(name) + " must be an integer from 0 to 9007199254740991");
  return *v;
}
// How many entries the client wants of a list.
std::size_t query_count(const std::map<std::string_view, std::string_view>& q,
                        std::string_view name, std::size_t otherwise) {
  if (!q.contains(name)) return otherwise;
  const auto n = parse_uint(q.at(name));
  if (!n || *n < 1 || *n > kMaxList)
    throw Error(400, "invalid_value",
                std::string(name) + " must be from 1 to " + std::to_string(kMaxList));
  return static_cast<std::size_t>(*n);
}
AccountId account(std::uint64_t id) {
  if (id > kMaxAccount)
    throw Error(400, "invalid_value", "account must be from 0 to " + std::to_string(kMaxAccount));
  return id;
}
OrderId path_id(std::string_view text) {
  const auto v = parse_uint(text);
  if (!v)
    throw Error(400, "invalid_value", "the order id must be an integer from 0 to 9007199254740991");
  return *v;
}

Response reply(int status, std::string body) {
  return {status, {{"Content-Type", "application/json"}}, std::move(body)};
}

std::string price(const Instrument& ins, PriceTicks p) {
  return quote(gateway::to_decimal(p, ins.tick));
}
template <class It>
std::string levels(const Instrument& ins, It first, It last, std::size_t depth) {
  std::vector<std::string> out;
  for (; first != last && out.size() < depth; ++first)
    out.push_back(Object().raw("price", price(ins, first->first)).num("quantity", first->second).done());
  return array(out);
}
template <class Prints>
std::string tape(const Instrument& ins, const Prints& trades) {
  std::vector<std::string> out;
  for (const md::TradePrint& t : trades)
    out.push_back(Object()
                      .raw("price", price(ins, t.price))
                      .num("quantity", t.quantity)
                      .str("aggressor_side", side_name(t.aggressor_side))
                      .done());
  return array(out);
}
std::string report(const Instrument& ins, const engine::ExecutionReport& r) {
  Object o;
  o.str("kind", kind_name(r.kind))
      .num("account", r.account)
      .num("client_id", r.client_id)
      .num("order_id", r.order_id);
  if (r.price != 0) o.raw("price", price(ins, r.price));  // 0: the report carries no price
  o.num("quantity", r.quantity).num("remaining", r.remaining);
  if (r.reason != RejectReason{}) o.str("reason", reason_name(r.reason));
  return o.done();
}
std::string logged(const Instrument& ins, const LoggedEvent& x) {
  Object o;
  const Sequence sequence = std::visit([](const auto& e) { return e.header.sequence; }, x.event);
  o.num("record", x.record)
      .num("sequence", sequence)
      .str("type", name_of(x.event.index(), kEventTypes));
  const auto order = [&](OrderId id) -> Object& {
    return o.num("order_id", id).num("account", x.account).num("client_id", x.client_id);
  };
  if (const auto* a = std::get_if<OrderAccepted>(&x.event)) {
    const Order& n = a->order;
    order(n.id)
        .str("side", side_name(n.side))
        .str("order_type", name_of(n.type, kTypes))
        .str("tif", name_of(n.tif, kTifs));
    if (n.type == OrderType::Limit) o.raw("price", price(ins, n.price));
    o.num("quantity", n.quantity);
  } else if (const auto* r = std::get_if<OrderRejected>(&x.event)) {
    order(r->order_id).str("reason", reason_name(r->reason));
  } else if (const auto* t = std::get_if<Trade>(&x.event)) {
    order(t->aggressor_id)
        .str("side", side_name(t->aggressor_side))
        .raw("price", price(ins, t->price))
        .num("quantity", t->quantity)
        .num("remaining", t->aggressor_remaining)
        .num("resting_order_id", t->resting_id)
        .num("resting_account", x.resting_account)
        .num("resting_remaining", t->resting_remaining);
  } else if (const auto* c = std::get_if<OrderCancelled>(&x.event)) {
    order(c->order_id).num("quantity", c->remaining);
    if (c->reason != RejectReason{}) o.str("reason", reason_name(c->reason));
  } else if (const auto* m = std::get_if<OrderAmended>(&x.event)) {
    order(m->order_id)
        .raw("price", price(ins, m->price))
        .num("quantity", m->quantity)
        .num("remaining", m->remaining);
  } else {
    const auto& e = std::get<OrderExpired>(x.event);
    order(e.order_id).num("quantity", e.remaining);
  }
  return o.done();
}
}  // namespace

Response error_response(const Error& e) {
  return reply(e.status, Object().str("error", e.code).str("message", e.what()).done());
}

// ---- ReadModel

ReadModel::ReadModel(const snapshot::State& s, const std::vector<Trade>& last_trades,
                     EventTail events)
    : committed_(s.sequence), tail_(std::move(events)) {
  std::vector<Order> resting = s.book.orders(Side::Buy);
  const std::vector<Order> asks = s.book.orders(Side::Sell);
  resting.insert(resting.end(), asks.begin(), asks.end());
  for (const Order& o : resting) opened(o);
  for (const auto& [account, risk] : s.risk.accounts) positions_.emplace(account, risk.position);
  // The log does not hold market data sequences. A diff covers at least one command, so none sent
  // before the restart is past the log's last command: from there, a client never sees the
  // sequence go down, which would make it drop new diffs as old ones.
  publisher_ = md::Publisher(resting, last_trades, s.sequence);
  sequence_ = view_sequence_ = s.sequence;
  view_ = publisher_.snapshot();
}

void ReadModel::on_batch(const std::vector<Event>& events,
                         const std::vector<engine::ExecutionReport>& reports) {
  {  // first: a client that has its answer finds its events
    const std::lock_guard lock(tail_mu_);
    for (const Event& e : events) tail_.add(e);
  }
  for (const Event& e : events) publisher_.apply(e);
  std::optional<md::Diff> diff = publisher_.flush();  // one diff per batch: between commands
  bool view_is_behind = false;
  {
    const std::lock_guard lock(mu_);
    for (const engine::ExecutionReport& r : reports)
      if (const auto it = waiting_.find(r.sequence); it != waiting_.end()) it->second.push_back(r);
    for (const Event& e : events) {
      const auto open = [this](OrderId id) -> Order& { return orders_.at({accounts_.at(id), id}); };
      if (const auto* a = std::get_if<OrderAccepted>(&e)) {
        opened(a->order);
      } else if (const auto* t = std::get_if<Trade>(&e)) {
        const Quantity bought = t->aggressor_side == Side::Buy ? t->quantity : -t->quantity;
        const auto fill = [&](OrderId id, Quantity lots, Quantity remaining) {
          positions_[accounts_.at(id)] += lots;
          open(id).remaining = remaining;
          if (remaining == 0) closed(id);
        };
        fill(t->aggressor_id, bought, t->aggressor_remaining);
        fill(t->resting_id, -bought, t->resting_remaining);
      } else if (const auto* m = std::get_if<OrderAmended>(&e)) {
        Order& o = open(m->order_id);
        o.price = m->price;
        o.quantity = m->quantity;
        o.remaining = m->remaining;
      } else if (const auto* c = std::get_if<OrderCancelled>(&e)) {
        closed(c->order_id);
      } else if (const auto* x = std::get_if<OrderExpired>(&e)) {
        closed(x->order_id);
      }
    }
    if (diff) {
      sequence_ = diff->sequence;
      diffs_.push_back(std::move(*diff));
      trim();
      view_is_behind = diffs_.size() > kDiffBuffer;
    }
    if (!events.empty())
      committed_ = std::visit([](const auto& x) { return x.header.sequence; }, events.back());
  }
  done_.notify_all();
  // No reader of the book for kDiffBuffer diffs. A reader that has the lock now does it itself.
  if (view_is_behind)
    if (const std::unique_lock lock(view_mu_, std::try_to_lock); lock) catch_up();
}

void ReadModel::opened(const Order& o) {
  accounts_.emplace(o.id, o.account);
  orders_.emplace(std::pair(o.account, o.id), o);
}

void ReadModel::closed(OrderId id) {
  const auto it = accounts_.find(id);
  orders_.erase({it->second, id});
  accounts_.erase(it);
}

std::vector<md::Diff> ReadModel::after(Sequence s) const {
  if (s == sequence_) return {};
  const auto skip = static_cast<std::ptrdiff_t>(s + 1 - diffs_.front().sequence);
  return {std::next(diffs_.begin(), skip), diffs_.end()};
}

void ReadModel::trim() const {
  while (diffs_.size() > kDiffBuffer && diffs_.front().sequence <= view_sequence_)
    diffs_.pop_front();
}

void ReadModel::catch_up() const {
  std::vector<md::Diff> missing;
  {
    const std::lock_guard lock(mu_);
    missing = after(view_.sequence);
  }
  for (const md::Diff& d : missing) {
    view_.state.apply(d);  // a client that applies every diff equals the publisher (T16)
    view_.sequence = d.sequence;
  }
  const std::lock_guard lock(mu_);  // not earlier: without memory, the next reader needs the rest
  view_sequence_ = view_.sequence;
  trim();
}

void ReadModel::expect(Sequence s) {
  const std::lock_guard lock(mu_);
  waiting_[s];
}

void ReadModel::forget(Sequence s) {
  const std::lock_guard lock(mu_);
  waiting_.erase(s);
}

std::optional<std::vector<engine::ExecutionReport>> ReadModel::wait(
    Sequence s, std::chrono::milliseconds timeout) {
  std::unique_lock lock(mu_);
  const bool done = done_.wait_for(lock, timeout, [&] { return committed_ >= s; });
  auto node = waiting_.extract(s);
  if (!done || node.empty()) return std::nullopt;
  return std::move(node.mapped());
}

ReadModel::OpenOrders ReadModel::open_orders(AccountId a, std::size_t most) const {
  OpenOrders out{{}, false};
  {
    const std::lock_guard lock(mu_);
    // From the newest back: ids grow, and the next account's orders come after them.
    for (auto it = orders_.lower_bound({a + 1, 0}); it != orders_.begin();) {
      if ((--it)->first.first != a) break;
      if ((out.more = out.orders.size() == most)) break;
      out.orders.push_back(it->second);
    }
  }
  std::reverse(out.orders.begin(), out.orders.end());
  return out;
}

EventTail::Found ReadModel::events(const EventQuery& q) const {
  const std::lock_guard lock(tail_mu_);
  return tail_.find(q);
}

Quantity ReadModel::position(AccountId a) const {
  const std::lock_guard lock(mu_);
  const auto it = positions_.find(a);
  return it == positions_.end() ? 0 : it->second;
}

Sequence ReadModel::committed() const {
  const std::lock_guard lock(mu_);
  return committed_;
}

Sequence ReadModel::market_data_sequence() const {
  const std::lock_guard lock(mu_);
  return sequence_;
}

std::optional<std::vector<md::Diff>> ReadModel::diffs_after(Sequence s) const {
  const std::lock_guard lock(mu_);
  // The buffer is empty until the first diff after a start.
  if (s > sequence_ || (s < sequence_ && (diffs_.empty() || s + 1 < diffs_.front().sequence)))
    return std::nullopt;
  return after(s);
}

// ---- Api

std::string read_benchmarks(const std::filesystem::path& file) {
  // First: to open a FIFO would wait for its writer.
  if (!std::filesystem::is_regular_file(file))
    throw std::runtime_error(file.string() + " is not a file");
  const std::uintmax_t size = std::filesystem::file_size(file);
  if (size == 0 || size > kMaxBenchmarks)
    throw std::runtime_error(file.string() + " has " + std::to_string(size) +
                             " bytes, allowed are 1 to " + std::to_string(kMaxBenchmarks));
  std::string bytes(size, '\0');
  if (!std::ifstream(file, std::ios::binary).read(bytes.data(), static_cast<std::streamsize>(size)))
    throw std::runtime_error(file.string() + " cannot be read");
  return bytes;
}

Api::Api(Instrument instrument, gateway::CommandRing& ring, ReadModel& model,
         lob::metrics::Metrics& metrics, const engine::Stats& stats, Replays& replays,
         ApiOptions options)
    : instrument_(std::move(instrument)),
      ring_(ring),
      model_(model),
      metrics_(metrics),
      stats_(stats),
      replays_(replays),
      options_(std::move(options)),
      gateway_(instrument_, ring, std::move(options_.start)) {}

Response Api::handle(const Request& r) {
  struct Route {
    std::string_view method, resource;
    Response (Api::*run)(const Request&, std::string_view);
  };
  static constexpr Route kRoutes[] = {
      {"POST", "/orders", &Api::new_order},   {"GET", "/orders", &Api::orders},
      {"PATCH", "/orders/{}", &Api::amend},   {"DELETE", "/orders/{}", &Api::cancel},
      {"GET", "/book/{}", &Api::book},        {"GET", "/trades", &Api::trades},
      {"GET", "/position", &Api::position},   {"GET", "/events", &Api::events},
      {"GET", "/metrics", &Api::metrics},     {"GET", "/health", &Api::health},
      {"POST", "/replay", &Api::replay},      {"GET", "/replay", &Api::replays},
      {"GET", "/benchmarks", &Api::benchmarks},
  };
  try {
    if (r.body.size() > kMaxBody) throw Error(413, "body_too_large", "the body is over 4096 bytes");
    // "/orders/12" is the resource "/orders/{}" with the argument "12".
    std::string resource(r.path);
    std::string_view arg;
    for (const std::string_view prefix : {"/orders/", "/book/"}) {
      if (r.path.size() > prefix.size() && r.path.starts_with(prefix) &&
          r.path.find('/', prefix.size()) == std::string_view::npos) {
        resource = std::string(prefix) + "{}";
        arg = r.path.substr(prefix.size());
      }
    }
    std::string allow;
    for (const Route& x : kRoutes) {
      if (x.resource != resource) continue;
      if (x.method == r.method) {
        if ((r.method == "GET" || r.method == "DELETE") && !r.body.empty())
          throw Error(400, "invalid_json", "this route takes no body");
        return (this->*x.run)(r, arg);
      }
      allow += (allow.empty() ? "" : ", ") + std::string(x.method);
    }
    if (allow.empty()) throw Error(404, "not_found", "no such route");
    Response res = error_response(
        {405, "method_not_allowed", "the route does not take this method; see the Allow header"});
    res.headers.emplace_back("Allow", allow);
    return res;
  } catch (const Error& e) {
    return error_response(e);
  } catch (const std::exception&) {
    // Never the exception's text: it could carry request bytes (contract: Errors, rule 3).
    return error_response({500, "internal_error", "internal error"});
  }
}

// Gateway, then wait for the reports. The producer lock makes the gateway's single producer
// (design-doc/02 5) hold with many client threads; expect() runs before the push, so the
// matching thread cannot report the command before the API is waiting for it.
template <class C>
Response Api::command(const C& c) {
  Sequence seq = 0;
  {
    const std::lock_guard lock(producer_);
    // shortcut: fixed one-second windows let 2x the limit through across a boundary, as the risk
    // check's do (risk.hpp).
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::steady_clock::now().time_since_epoch());
    if (now != second_) orders_in_second_ = 0;
    second_ = now;
    if (orders_in_second_ >= options_.orders_per_second) {
      metrics_.on_rate_limited();
      throw Error(429, "rate_limited",
                  "too many order commands; nothing was sent: try again in a second");
    }
    ++orders_in_second_;
    seq = gateway_.next_sequence();
    model_.expect(seq);
    if (const auto why = gateway_.submit(c)) {
      model_.forget(seq);
      const bool overload = *why == RejectReason::Overload;
      metrics_.on_gateway_reject(*why, gateway::now_ns());
      throw Error(overload ? 503 : 400, reason_name(*why),
                  "rejected by the gateway; no sequence was used");
    }
  }
  const auto reports = model_.wait(seq, options_.report_timeout);
  if (!reports)
    return reply(504, Object()
                          .str("error", "report_timeout")
                          .str("message", "no report in time: the result is not known; a client_id "
                                          "never executes twice")
                          .num("sequence", seq)
                          .done());
  std::vector<std::string> mine;
  RejectReason rejected{};
  for (const engine::ExecutionReport& x : *reports) {
    // The command's own reject, whoever gets its report: an amend's can go to the order's owner.
    if (x.kind == engine::ReportKind::Rejected) rejected = x.reason;
    // Another account's report is for its owner only.
    if (x.account == c.account) mine.push_back(report(instrument_, x));
  }
  Object o;
  int status = 200;
  if (rejected != RejectReason{}) {
    status = rejected == RejectReason::UnknownOrder ? 404 : 422;
    o.str("error", reason_name(rejected))
        .str("message", mine.empty() ? "rejected by the core"
                                     : "rejected by the core; see reports");
  }
  return reply(status, o.num("sequence", seq).raw("reports", array(mine)).done());
}

Response Api::new_order(const Request& r, std::string_view) {
  parse_query(r.query, {});
  const Fields f = parse(
      r.body, {"symbol", "account", "client_id", "side", "type", "tif", "price", "quantity"});
  // Braced initialisation runs in order, so the first bad field is the one reported.
  gateway::NewOrderRequest c{f.text("symbol"),
                             account(field_id(f, "account")),
                             field_id(f, "client_id"),
                             pick("side", f.text("side"), kSides),
                             pick("type", f.text("type"), kTypes),
                             pick("tif", f.text("tif"), kTifs),
                             {},
                             f.integer("quantity")};
  if (c.type == OrderType::Limit) c.price = f.text("price");
  else if (f.has("price")) throw Error(400, "invalid_value", "a market order takes no price");
  // Only an order that can rest. The count is of the last batch, so the orders on their way at this
  // moment can still go over the limit: one from each connection, or more if a connection got a 504
  // and its order is still in the ring.
  if (c.type == OrderType::Limit && c.tif == TimeInForce::GoodTillCancelled &&
      stats_.resting_orders.load(std::memory_order_relaxed) >= options_.open_orders)
    throw Error(503, "too_many_open_orders",
                "the book holds its limit of open orders; nothing was sent: cancel one or try later");
  return command(c);
}

Response Api::orders(const Request& r, std::string_view) {
  const AccountId a = account(query_id(parse_query(r.query, {"account"}), "account"));
  const ReadModel::OpenOrders open = model_.open_orders(a, kMaxList);
  std::vector<std::string> out;
  for (const Order& o : open.orders)
    out.push_back(Object()
                      .num("order_id", o.id)
                      .num("client_id", o.client_id)
                      .str("side", side_name(o.side))
                      .raw("price", price(instrument_, o.price))
                      .num("quantity", o.quantity)
                      .num("remaining", o.remaining)
                      .done());
  return reply(200, Object()
                        .num("account", a)
                        .raw("orders", array(out))
                        .raw("more", open.more ? "true" : "false")
                        .done());
}

Response Api::amend(const Request& r, std::string_view id) {
  parse_query(r.query, {});
  const Fields f = parse(r.body, {"symbol", "account", "price", "quantity"});
  return command(gateway::AmendRequest{f.text("symbol"), account(field_id(f, "account")),
                                       path_id(id), f.text("price"), f.integer("quantity")});
}

Response Api::cancel(const Request& r, std::string_view id) {
  const auto q = parse_query(r.query, {"symbol", "account"});
  return command(
      gateway::CancelRequest{need(q, "symbol"), account(query_id(q, "account")), path_id(id)});
}

Response Api::book(const Request& r, std::string_view symbol) {
  const auto q = parse_query(r.query, {"depth"});
  if (symbol != instrument_.symbol) throw Error(404, "unknown_symbol", "no such symbol");
  const std::size_t depth = query_count(q, "depth", 10);
  return reply(200, model_.read_book([&](const md::Snapshot& s) {
    return Object()
        .str("symbol", symbol)
        .num("sequence", s.sequence)
        .raw("bids", levels(instrument_, s.state.bids.rbegin(), s.state.bids.rend(), depth))
        .raw("asks", levels(instrument_, s.state.asks.begin(), s.state.asks.end(), depth))
        .done();
  }));
}

Response Api::trades(const Request& r, std::string_view) {
  parse_query(r.query, {});
  return reply(200, model_.read_book([&](const md::Snapshot& s) {
    return Object()
        .str("symbol", instrument_.symbol)
        .num("sequence", s.sequence)
        .raw("trades", tape(instrument_, s.state.tape))
        .done();
  }));
}

Response Api::position(const Request& r, std::string_view) {
  const AccountId a = account(query_id(parse_query(r.query, {"account"}), "account"));
  return reply(200, Object().num("account", a).num("position", model_.position(a)).done());
}

Response Api::events(const Request& r, std::string_view) {
  const auto q =
      parse_query(r.query, {"order_id", "account", "type", "from_seq", "to_seq", "limit"});
  EventQuery want;
  if (q.contains("order_id")) want.order_id = query_id(q, "order_id");
  if (q.contains("account")) want.account = account(query_id(q, "account"));
  if (q.contains("type")) want.type = pick("type", q.at("type"), kEventTypes);
  if (q.contains("from_seq")) want.from = query_id(q, "from_seq");
  if (q.contains("to_seq")) want.to = query_id(q, "to_seq");
  want.limit = query_count(q, "limit", want.limit);
  const EventTail::Found found = model_.events(want);
  std::vector<std::string> out;
  for (const LoggedEvent& x : found.events) out.push_back(logged(instrument_, x));
  return reply(200, Object()
                        .raw("events", array(out))
                        .raw("more", found.more ? "true" : "false")
                        .num("oldest_record", found.oldest)
                        .done());
}

Response Api::metrics(const Request& r, std::string_view) {
  parse_query(r.query, {});
  return {200,
          {{"Content-Type", "text/plain; version=0.0.4; charset=utf-8"}},
          metrics_.render(ring_.size(), ring_.capacity(), stats_, gateway::now_ns())};
}

Response Api::health(const Request& r, std::string_view) {
  parse_query(r.query, {});
  return reply(
      200,
      Object().str("status", "ok").str("version", kVersion).str("symbol", instrument_.symbol).done());
}

Response Api::replay(const Request& r, std::string_view) {
  parse_query(r.query, {});
  if (!r.body.empty()) throw Error(400, "invalid_json", "this route takes no body");
  return reply(200, replays_.run());
}

Response Api::replays(const Request& r, std::string_view) {
  parse_query(r.query, {});
  return reply(200, Object().raw("runs", replays_.list()).done());
}

Response Api::benchmarks(const Request& r, std::string_view) {
  parse_query(r.query, {});
  if (options_.benchmarks.empty())
    throw Error(404, "no_benchmarks", "this server has no benchmark summary");
  return reply(200, options_.benchmarks);
}

// ---- WebSocket messages

std::string ws_snapshot(const Instrument& ins, const md::Snapshot& s) {
  constexpr auto all = std::numeric_limits<std::size_t>::max();
  return Object()
      .str("type", "snapshot")
      .str("symbol", ins.symbol)
      .num("sequence", s.sequence)
      .raw("bids", levels(ins, s.state.bids.rbegin(), s.state.bids.rend(), all))
      .raw("asks", levels(ins, s.state.asks.begin(), s.state.asks.end(), all))
      .raw("trades", tape(ins, s.state.tape))
      .done();
}

std::string ws_diff(const Instrument& ins, const md::Diff& d) {
  std::vector<std::string> changed;
  for (const md::LevelUpdate& u : d.levels)
    changed.push_back(Object()
                          .str("side", side_name(u.side))
                          .raw("price", price(ins, u.price))
                          .num("quantity", u.quantity)
                          .done());
  return Object()
      .str("type", "diff")
      .str("symbol", ins.symbol)
      .num("sequence", d.sequence)
      .raw("levels", array(changed))
      .raw("trades", tape(ins, d.trades))
      .done();
}

void parse_ws_request(std::string_view message) {
  if (parse(message, {"type"}).text("type") != "resnapshot")
    throw Error(400, "invalid_value", "type must be resnapshot");
}
}  // namespace lob::api
