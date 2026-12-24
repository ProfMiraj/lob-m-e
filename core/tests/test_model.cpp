// T02 acceptance: order lifecycle, events and reject reasons.
#include <type_traits>
#include <variant>
#include "check.hpp"
#include "lob/model.hpp"
using namespace lob;
using S = OrderState;
using R = RejectReason;
namespace {
constexpr S kStates[] = {S::Received, S::Accepted, S::PartiallyFilled, S::Filled,
                         S::Cancelled, S::Rejected, S::Expired};
constexpr EventHeader kAt{.sequence = 42, .ingress_ns = 1'700'000'000'000'000'000};
constexpr NewOrder kNew{.sequence = 5, .ingress_ns = 1000, .client_id = 70, .account = 1,
                        .side = Side::Buy, .type = OrderType::Limit,
                        .tif = TimeInForce::GoodTillCancelled, .price = 35510, .quantity = 10};

// An order in state s with consistent quantities: 4 of 10 filled when partial, all when filled.
Order order(S s, Side side = Side::Buy, PriceTicks price = 35510) {
  NewOrder c = kNew;
  c.side = side;
  c.price = price;
  Order o = to_order(c, side == Side::Buy ? 7 : 8);
  o.state = s;
  o.remaining = s == S::PartiallyFilled ? 6 : s == S::Filled ? 0 : 10;
  return o;
}
R reason(const Event& e) {
  const auto* r = std::get_if<OrderRejected>(&e);
  return r ? r->reason : R{};  // R{} is no reason: the event is not a reject
}
const EventHeader& header(const Event& e) {
  return std::visit([](const auto& ev) -> const EventHeader& { return ev.header; }, e);
}
// Every lifecycle operation, applied to the order under test. Fills use a live counterparty.
struct Op {
  Event (*run)(Order&);
  bool needs_received;  // true: allowed only from Received; false: only from a live state
};
const Op kOps[] = {
    {[](Order& o) { return accept(o); }, true},
    {[](Order& o) { return reject(o, R::RiskLimit); }, true},
    {[](Order& o) {
       Order rest = order(S::Accepted, Side::Sell, 35506);
       return fill(o, rest, 1, kAt);
     },
     false},
    {[](Order& o) {
       Order aggr = order(S::Accepted, Side::Sell, 35506);
       return fill(aggr, o, 1, kAt);
     },
     false},
    {[](Order& o) { return cancel(o, kAt); }, false},
    {[](Order& o) { return amend(o, 35511, 12, kAt); }, false},
    {[](Order& o) { return expire(o, kAt); }, false},
};

// Clause 1: terminal states never transition.
void terminal_states_never_transition() {
  int terminal = 0;
  for (S from : kStates) {
    if (!is_terminal(from)) continue;
    ++terminal;
    for (S to : kStates) CHECK(!can_transition(from, to));
    for (const Op& op : kOps) {
      Order o = order(from);
      const Order before = o;
      CHECK(reason(op.run(o)) == R::AlreadyTerminal);
      CHECK(o == before);
    }
  }
  CHECK(terminal == 4);  // Filled, Cancelled, Rejected, Expired
  // A fill against a terminal counterparty leaves the live side untouched too.
  Order live = order(S::Accepted);
  const Order live_before = live;
  Order done = order(S::Filled, Side::Sell);
  CHECK(reason(fill(live, done, 1, kAt)) == R::AlreadyTerminal);
  CHECK(live == live_before);
}

// Clause 2: every decision path emits an event, stamped with sequence, ingress time and schema.
void every_decision_emits_an_event() {
  for (S s : kStates) {
    for (const Op& op : kOps) {
      Order o = order(s);
      const Order before = o;
      const Event e = op.run(o);
      CHECK(!e.valueless_by_exception());
      CHECK(header(e).schema_version == kEventSchemaVersion);
      const bool allowed = op.needs_received ? s == S::Received : is_live(s);
      if (!allowed) {
        CHECK(reason(e) == (is_terminal(s) ? R::AlreadyTerminal : R::InvalidState));
        CHECK(o == before);
      } else {
        CHECK(reason(e) != R::AlreadyTerminal && reason(e) != R::InvalidState);
        CHECK(o.state == before.state || can_transition(before.state, o.state));
      }
    }
  }

  // Accept and reject are decisions on the order's own NewOrder: they carry its stamp.
  Order a = order(S::Received);
  Event e = accept(a);
  CHECK(std::holds_alternative<OrderAccepted>(e) && a.state == S::Accepted);
  CHECK(header(e).sequence == 5 && header(e).ingress_ns == 1000);
  Order r = order(S::Received);
  e = reject(r, R::PriceCollar);
  CHECK(reason(e) == R::PriceCollar && r.state == S::Rejected);
  CHECK(header(e).sequence == 5 && header(e).ingress_ns == 1000);

  // Fill: one Trade at the resting price; partial then full.
  Order buy = order(S::Accepted, Side::Buy, 35510);
  Order sell = order(S::Accepted, Side::Sell, 35506);
  e = fill(buy, sell, 4, kAt);
  const auto* t = std::get_if<Trade>(&e);
  CHECK(t && t->price == 35506 && t->quantity == 4 && t->aggressor_id == 7 && t->resting_id == 8);
  CHECK(t->aggressor_remaining == 6 && t->resting_remaining == 6);
  CHECK(header(e).sequence == 42 && header(e).ingress_ns == kAt.ingress_ns);
  CHECK(buy.state == S::PartiallyFilled && sell.state == S::PartiallyFilled);
  e = fill(buy, sell, 6, kAt);
  CHECK(std::holds_alternative<Trade>(e) && buy.state == S::Filled && sell.state == S::Filled);

  // Over-fill and zero fill are refused with a reason, nothing changes.
  for (Quantity q : {Quantity{0}, Quantity{-1}, Quantity{11}}) {
    Order b = order(S::Accepted), s2 = order(S::Accepted, Side::Sell);
    const Order b0 = b, s0 = s2;
    CHECK(reason(fill(b, s2, q, kAt)) == R::InvalidQuantity);
    CHECK(b == b0 && s2 == s0);
  }

  // Cancel and expire report the quantity taken off the book.
  Order c = order(S::PartiallyFilled);
  e = cancel(c, kAt);
  CHECK(std::holds_alternative<OrderCancelled>(e) && std::get<OrderCancelled>(e).remaining == 6);
  CHECK(c.state == S::Cancelled);
  Order x = order(S::Accepted);
  e = expire(x, kAt);
  CHECK(std::holds_alternative<OrderExpired>(e) && std::get<OrderExpired>(e).remaining == 10);
  CHECK(x.state == S::Expired);

  // Amend sets the new total quantity; filled lots stay filled; the state is kept.
  Order m = order(S::PartiallyFilled);  // 4 filled
  e = amend(m, 35511, 12, kAt);
  const auto* am = std::get_if<OrderAmended>(&e);
  CHECK(am && am->price == 35511 && am->quantity == 12 && am->remaining == 8);
  CHECK(m.state == S::PartiallyFilled && m.price == 35511 && m.quantity == 12 && m.remaining == 8);
  Order m2 = order(S::PartiallyFilled);
  const Order m20 = m2;
  CHECK(reason(amend(m2, 35511, 4, kAt)) == R::InvalidQuantity);  // would leave nothing to fill
  CHECK(m2 == m20);
}

// Clause 3: reject reasons are an enumeration, never text.
static_assert(std::is_enum_v<RejectReason>);
static_assert(std::is_same_v<decltype(OrderRejected::reason), RejectReason>);
// model.hpp also static_asserts Event, Command and Order trivially copyable: no std::string.
void reject_reasons_enumerated() {
  // One value per reason in design-doc/01 section 6, plus InvalidState and (T06, FOK) Unsupported.
  constexpr R kReasons[] = {R::InvalidTick,   R::InvalidQuantity, R::InvalidInstrument,
                            R::DuplicateClientOrderId, R::UnknownOrder, R::AlreadyTerminal,
                            R::RiskLimit,     R::PriceCollar,     R::SelfTradePrevention,
                            R::MarketHalted,  R::Overload,        R::SequenceError,
                            R::InvalidState, R::UnsupportedTimeInForce};
  for (R r : kReasons) CHECK(r != R{});
}
}  // namespace

int main() {
  terminal_states_never_transition();
  every_decision_emits_an_event();
  reject_reasons_enumerated();
  return 0;
}
