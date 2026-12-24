#pragma once
// The matching loop (T04, design-doc/01 6): one template over the OrderBook concept, so Book A
// and Book B (T20) share it with no virtual calls (design D2).
#include <variant>
#include <vector>
#include "lob/book.hpp"
namespace lob {
// True if an incoming order may trade against a resting order at price p.
constexpr bool crosses(const Order& o, PriceTicks p) {
  return o.type == OrderType::Market || (o.side == Side::Buy ? p <= o.price : p >= o.price);
}

// Accepts c as order `id` and matches it against the book by price-time priority, each fill at
// the resting price. Appends to out, in emission order and all with c's sequence: OrderAccepted,
// one Trade per fill, then OrderCancelled for the remainder of a market order (any time in
// force) or an IOC limit. A GTC limit remainder rests. Preconditions, the caller's checks before
// this (T06): c is valid (positive quantity, on tick), passed risk and STP, and has time in
// force GTC or IOC (FOK is not built, design-doc/01 6); `id` is not resting already.
template <OrderBook B>
void match(B& book, const NewOrder& c, OrderId id, std::vector<Event>& out) {
  Order o = to_order(c, id);
  out.push_back(accept(o));
  const EventHeader h{kEventSchemaVersion, c.sequence, c.ingress_ns};
  while (o.remaining > 0) {
    const auto p = book.best(opposite(o.side));
    if (!p || !crosses(o, *p)) break;
    out.push_back(book.fill(o, h));
    // A refused fill (a book bug) makes no progress: stop with it in out rather than spin.
    if (!std::holds_alternative<Trade>(out.back())) break;
  }
  if (o.remaining == 0) return;
  // add refuses only an id already resting: that remainder is cancelled, never lost unseen.
  if (o.type == OrderType::Limit && o.tif == TimeInForce::GoodTillCancelled && book.add(o)) return;
  out.push_back(cancel(o, h));
}
}  // namespace lob
