#pragma once
// The matching loop (T04, design-doc/01 6): one template over the OrderBook concept, so Book A
// and Book B (T20) share it with no virtual calls (design D2). Cancel and amend: T05.
#include <variant>
#include <vector>
#include "lob/book.hpp"
namespace lob {
// True if an incoming order may trade against a resting order at price p.
constexpr bool crosses(const Order& o, PriceTicks p) {
  return o.type == OrderType::Market || (o.side == Side::Buy ? p <= o.price : p >= o.price);
}

// Matches live order o against the book while the best opposite price crosses, then rests a GTC
// limit remainder or cancels any other remainder. Shared by match and amend_order.
// STP cancel-newest (T06, design-doc/01 6), checked before each fill: if the next resting order
// is o's own account's, o's remainder is cancelled (reason SelfTradePrevention), whatever its
// type or time in force, and the resting order stays. Fills before it stand.
template <OrderBook B>
void execute(B& book, Order& o, const EventHeader& h, std::vector<Event>& out) {
  while (o.remaining > 0) {
    const Order* r = book.front(opposite(o.side));
    if (!r || !crosses(o, r->price)) break;
    if (r->account == o.account) {
      out.push_back(cancel(o, h, RejectReason::SelfTradePrevention));
      return;
    }
    out.push_back(book.fill(o, h));
    // A refused fill (a book bug) makes no progress: stop with it in out rather than spin.
    if (!std::holds_alternative<Trade>(out.back())) break;
  }
  if (o.remaining == 0) return;
  // add refuses an id already resting, or (Book B, T20) a price outside its band, which
  // lob::submit rejects first: that remainder is cancelled, never lost unseen.
  if (o.type == OrderType::Limit && o.tif == TimeInForce::GoodTillCancelled && book.add(o)) return;
  out.push_back(cancel(o, h));
}

// Accepts c as order `id` and matches it against the book by price-time priority, each fill at
// the resting price. Appends to out, in emission order and all with c's sequence: OrderAccepted,
// one Trade per fill, then OrderCancelled for the remainder of a market order (any time in
// force), an IOC limit or an STP stop (execute). A GTC limit remainder rests. Preconditions: c
// passed the risk checks (lob::submit, risk.hpp, T06: positive quantity, in band, limits, GTC or
// IOC since FOK is not built); `id` is not resting already. STP is execute's per-fill check.
template <OrderBook B>
void match(B& book, const NewOrder& c, OrderId id, std::vector<Event>& out) {
  Order o = to_order(c, id);
  out.push_back(accept(o));
  execute(book, o, {kEventSchemaVersion, c.sequence, c.ingress_ns}, out);
}

// Cancel and amend act only on a resting order of the command's own account (T40). A resting order
// of another account is rejected UnknownOrder, as an id that was never issued. An issued id
// (1..last_id, issued densely by the engine) that is not resting has reached a terminal state: it
// is AlreadyTerminal for every account. Price and quantity validity, and risk on the new values,
// are the caller's checks (lob::submit, risk.hpp, T06), as for match.
namespace detail {
template <OrderBook B, class C>
const Order* target(const B& book, const C& c, OrderId last_id, std::vector<Event>& out) {
  const Order* o = book.find(c.order_id);
  if (o && o->account == c.account) return o;
  const bool terminal = !o && c.order_id != 0 && c.order_id <= last_id;
  // client_id 0: the order is no longer held, or it is not the account's to see.
  out.push_back(OrderRejected{{kEventSchemaVersion, c.sequence, c.ingress_ns}, c.order_id, 0,
                              c.account,
                              terminal ? RejectReason::AlreadyTerminal
                                       : RejectReason::UnknownOrder});
  return nullptr;
}
}  // namespace detail

// Takes the order off the book: OrderCancelled with the lots it had left.
template <OrderBook B>
void cancel_order(B& book, const CancelOrder& c, OrderId last_id, std::vector<Event>& out) {
  if (!detail::target(book, c, last_id, out)) return;
  Order o = *book.remove(c.order_id);
  out.push_back(cancel(o, {kEventSchemaVersion, c.sequence, c.ingress_ns}));
}

// Amends price and total quantity under the book's queue-position rule; if the new price crosses,
// the order trades at once as the aggressor and its remainder rests (it is a GTC limit), unless
// STP stops it (execute). Events, all with c's sequence: OrderAmended (or OrderRejected), then
// one Trade per fill, then OrderCancelled after an STP stop.
template <OrderBook B>
void amend_order(B& book, const AmendOrder& c, OrderId last_id, std::vector<Event>& out) {
  if (!detail::target(book, c, last_id, out)) return;
  const EventHeader h{kEventSchemaVersion, c.sequence, c.ingress_ns};
  out.push_back(book.amend(c.order_id, c.price, c.quantity, h));
  if (!std::holds_alternative<OrderAmended>(out.back())) return;
  const Order& a = *book.find(c.order_id);
  const auto p = book.best(opposite(a.side));
  if (!p || !crosses(a, *p)) return;
  // Only a moved order can cross, and it is last at its level: off and back on keeps it there.
  Order o = *book.remove(c.order_id);
  execute(book, o, h, out);
}
}  // namespace lob
