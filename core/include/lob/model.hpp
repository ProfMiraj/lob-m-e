#pragma once
// Order, command and event model (T02). Integer fields only (design D1). Every type here is
// trivially copyable: commands cross the SPSC ring (T13) and events go to the log (T09).
#include <cstdint>
#include <type_traits>
#include <variant>
#include "lob/types.hpp"
namespace lob {
// Bump when an event's fields change; the log (T09) writes it in every record.
inline constexpr std::uint16_t kEventSchemaVersion = 2;  // 2: OrderCancelled::reason (T06)
using TimestampNs = std::int64_t;  // ns since Unix epoch, stamped once at gateway ingress

// ---- Commands: stamped by the gateway with sequence and ingress time (design-doc/02 4).
struct NewOrder {
  Sequence sequence;
  TimestampNs ingress_ns;
  ClientOrderId client_id;
  AccountId account;
  Side side;
  OrderType type;
  TimeInForce tif;
  PriceTicks price;  // ignored for Market
  Quantity quantity;
};
struct CancelOrder {
  Sequence sequence;
  TimestampNs ingress_ns;
  AccountId account;
  OrderId order_id;
};
struct AmendOrder {
  Sequence sequence;
  TimestampNs ingress_ns;
  AccountId account;
  OrderId order_id;
  PriceTicks price;
  Quantity quantity;  // new total quantity, filled lots included
};
using Command = std::variant<NewOrder, CancelOrder, AmendOrder>;
static_assert(std::is_trivially_copyable_v<Command>);

// ---- Lifecycle (design-doc/01 6): Received -> Accepted -> PartiallyFilled -> terminal.
enum class OrderState : std::uint8_t {
  Received,  // built from a NewOrder, not yet accepted or rejected
  Accepted,
  PartiallyFilled,
  Filled,     // terminal
  Cancelled,  // terminal
  Rejected,   // terminal
  Expired,    // terminal
};
constexpr bool is_live(OrderState s) {
  return s == OrderState::Accepted || s == OrderState::PartiallyFilled;
}
constexpr bool is_terminal(OrderState s) { return s != OrderState::Received && !is_live(s); }
// The only edges an order may take. Terminal states have none.
constexpr bool can_transition(OrderState from, OrderState to) {
  if (from == OrderState::Received) return to == OrderState::Accepted || to == OrderState::Rejected;
  return is_live(from) && to != OrderState::Received && to != OrderState::Accepted &&
         to != OrderState::Rejected;
}

struct Order {
  OrderId id;
  ClientOrderId client_id;
  AccountId account;
  Side side;
  OrderType type;
  TimeInForce tif;
  PriceTicks price;
  Quantity quantity;   // current total, amendments included; filled = quantity - remaining
  Quantity remaining;
  Sequence sequence;   // of the NewOrder
  TimestampNs ingress_ns;
  OrderState state{OrderState::Received};
  bool operator==(const Order&) const = default;
};
static_assert(std::is_trivially_copyable_v<Order>);
// Calls f on every field of o in declaration order: the one list the snapshot (T10) and the state
// hash (T11) write. A field added to Order must be added here; the size check is the reminder.
template <class O, class F>
constexpr void order_fields(O& o, F&& f) {
  f(o.id); f(o.client_id); f(o.account); f(o.side); f(o.type); f(o.tif); f(o.price);
  f(o.quantity); f(o.remaining); f(o.sequence); f(o.ingress_ns); f(o.state);
}
static_assert(sizeof(Order) == 88);
constexpr Order to_order(const NewOrder& c, OrderId id) {
  return {id, c.client_id, c.account, c.side, c.type, c.tif, c.price, c.quantity, c.quantity,
          c.sequence, c.ingress_ns};
}

// ---- Reject reasons (design-doc/01 6). 0 is not a reason: a zeroed event never reads as one.
enum class RejectReason : std::uint8_t {
  InvalidTick = 1,
  InvalidQuantity,
  InvalidInstrument,
  DuplicateClientOrderId,
  UnknownOrder,
  AlreadyTerminal,
  RiskLimit,
  PriceCollar,
  SelfTradePrevention,
  MarketHalted,
  Overload,
  SequenceError,
  InvalidState,  // engine guard: operation not allowed from a non-terminal state
  UnsupportedTimeInForce,  // FOK: not built (design-doc/01 6), rejected by the risk checks
};

// ---- Events. sequence and ingress_ns are those of the command that caused the event;
// one command may cause several events, in emission order.
struct EventHeader {
  std::uint16_t schema_version{kEventSchemaVersion};
  Sequence sequence;
  TimestampNs ingress_ns;
  bool operator==(const EventHeader&) const = default;
};
struct OrderAccepted {
  EventHeader header;
  Order order;
  bool operator==(const OrderAccepted&) const = default;
};
struct OrderRejected {
  EventHeader header;
  OrderId order_id;
  ClientOrderId client_id;
  AccountId account;
  RejectReason reason;
  bool operator==(const OrderRejected&) const = default;
};
struct Trade {
  EventHeader header;
  OrderId aggressor_id;
  OrderId resting_id;
  Side aggressor_side;
  PriceTicks price;  // the resting order's price
  Quantity quantity;
  Quantity aggressor_remaining;
  Quantity resting_remaining;
  bool operator==(const Trade&) const = default;
};
struct OrderCancelled {
  EventHeader header;
  OrderId order_id;
  Quantity remaining;  // taken off the book
  RejectReason reason{};  // SelfTradePrevention for an STP cancel (T06); zero, no reason, otherwise
  bool operator==(const OrderCancelled&) const = default;
};
struct OrderAmended {
  EventHeader header;
  OrderId order_id;
  PriceTicks price;
  Quantity quantity;
  Quantity remaining;
  bool operator==(const OrderAmended&) const = default;
};
struct OrderExpired {
  EventHeader header;
  OrderId order_id;
  Quantity remaining;  // taken off the book
  bool operator==(const OrderExpired&) const = default;
};
using Event =
    std::variant<OrderAccepted, OrderRejected, Trade, OrderCancelled, OrderAmended, OrderExpired>;
static_assert(std::is_trivially_copyable_v<Event>);

// ---- Lifecycle operations. Each returns the event it emits: a refused operation returns
// OrderRejected (AlreadyTerminal or InvalidState; InvalidQuantity for an over-fill, a fill of
// zero or fewer lots, or an amend to the filled quantity or below) and changes nothing.
namespace detail {
inline OrderRejected refuse(const Order& o, const EventHeader& h,
                            RejectReason why = RejectReason::InvalidState) {
  if (is_terminal(o.state)) why = RejectReason::AlreadyTerminal;
  return {h, o.id, o.client_id, o.account, why};
}
inline EventHeader own(const Order& o) { return {kEventSchemaVersion, o.sequence, o.ingress_ns}; }
}  // namespace detail

// Accept and reject decide the order's own NewOrder, so they carry its stamp.
inline Event accept(Order& o) {
  if (!can_transition(o.state, OrderState::Accepted)) return detail::refuse(o, detail::own(o));
  o.state = OrderState::Accepted;
  return OrderAccepted{detail::own(o), o};
}
inline Event reject(Order& o, RejectReason why) {
  if (!can_transition(o.state, OrderState::Rejected)) return detail::refuse(o, detail::own(o));
  o.state = OrderState::Rejected;
  return OrderRejected{detail::own(o), o.id, o.client_id, o.account, why};
}
// One match of q lots between two live orders, at the resting price. Price crossing, sides
// and STP are the matching loop's checks (T04, T06), not this one's.
inline Event fill(Order& aggressor, Order& resting, Quantity q, const EventHeader& h) {
  for (const Order* o : {&aggressor, &resting})
    if (!is_live(o->state)) return detail::refuse(*o, h);
  if (q <= 0 || q > aggressor.remaining || q > resting.remaining)
    return detail::refuse(aggressor, h, RejectReason::InvalidQuantity);
  for (Order* o : {&aggressor, &resting}) {
    o->remaining -= q;
    o->state = o->remaining == 0 ? OrderState::Filled : OrderState::PartiallyFilled;
  }
  return Trade{h, aggressor.id, resting.id, aggressor.side, resting.price, q,
               aggressor.remaining, resting.remaining};
}
inline Event cancel(Order& o, const EventHeader& h, RejectReason why = {}) {
  if (!is_live(o.state)) return detail::refuse(o, h);
  o.state = OrderState::Cancelled;
  return OrderCancelled{h, o.id, o.remaining, why};
}
// Queue position on amend is the book's rule (T05); this keeps quantities and state right.
inline Event amend(Order& o, PriceTicks price, Quantity quantity, const EventHeader& h) {
  if (!is_live(o.state)) return detail::refuse(o, h);
  const Quantity filled = o.quantity - o.remaining;
  if (quantity <= filled) return detail::refuse(o, h, RejectReason::InvalidQuantity);
  o.price = price;
  o.quantity = quantity;
  o.remaining = quantity - filled;
  return OrderAmended{h, o.id, o.price, o.quantity, o.remaining};
}
inline Event expire(Order& o, const EventHeader& h) {
  if (!is_live(o.state)) return detail::refuse(o, h);
  o.state = OrderState::Expired;
  return OrderExpired{h, o.id, o.remaining};
}
}  // namespace lob
