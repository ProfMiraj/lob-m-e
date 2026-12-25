#pragma once
// Pre-trade risk checks (T06; design-doc/01 6, design-doc/02 4 steps 7-8, 12). Each new order
// and amend is checked against the instrument's config and the risk state before any mutation;
// a failed check is one OrderRejected event and changes nothing. STP is checked before each fill
// in lob::execute (matching.hpp).
// The risk state is derived from events only (apply), so replay rebuilds it.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>
#include "lob/matching.hpp"
namespace lob {
inline constexpr TimestampNs kNsPerSecond = 1'000'000'000;

// One account's risk usage on this instrument.
struct AccountRisk {
  Quantity position{0};   // signed lots: + long, - short
  Quantity open_buy{0};   // lots of the account's live buy orders not yet filled
  Quantity open_sell{0};
  std::int64_t second{0};  // ingress second (ingress_ns / 1e9) that orders_in_second counts
  std::int64_t orders_in_second{0};
  bool operator==(const AccountRisk&) const = default;
};
// Calls f on every field of a in declaration order (as order_fields, model.hpp).
template <class A, class F>
constexpr void account_fields(A& a, F&& f) {
  f(a.position); f(a.open_buy); f(a.open_sell); f(a.second); f(a.orders_in_second);
}
static_assert(sizeof(AccountRisk) == 40);

struct RiskState {
  struct Live {  // Trade, OrderCancelled and the rest carry only the order id
    AccountId account;
    Side side;
    Quantity remaining;
    bool operator==(const Live&) const = default;
  };
  bool halted{false};  // operator halt: new orders and amends rejected MarketHalted
  std::unordered_map<AccountId, AccountRisk> accounts;
  std::unordered_map<OrderId, Live> live;
  bool operator==(const RiskState&) const = default;

  // The first failing check's reason (in the private check's order below), or nullopt. Limits
  // are inclusive, and a limit of 0 means zero (fail closed): "no limit" is the type's max.
  std::optional<RejectReason> check(const Instrument& ins, const NewOrder& c) const {
    return check(ins, c, c.quantity, true);
  }
  // An amend (T05) of resting order o: the same checks on the new price and total quantity, but
  // the position check counts only the lots it adds, and the rate counts new orders only.
  std::optional<RejectReason> check(const Instrument& ins, const Order& o,
                                    const AmendOrder& c) const {
    const NewOrder n{c.sequence, c.ingress_ns, o.client_id, o.account, o.side,
                     o.type,     o.tif,        c.price,     c.quantity};
    return check(ins, n, c.quantity - o.quantity, false);
  }

  void apply(const Event& e) {
    if (const auto* x = std::get_if<OrderAccepted>(&e)) {
      const Order& o = x->order;
      AccountRisk& a = accounts[o.account];
      (o.side == Side::Buy ? a.open_buy : a.open_sell) += o.remaining;
      const std::int64_t s = x->header.ingress_ns / kNsPerSecond;
      a.orders_in_second = a.second == s ? a.orders_in_second + 1 : 1;
      a.second = s;
      live.emplace(o.id, Live{o.account, o.side, o.remaining});
    } else if (const auto* t = std::get_if<Trade>(&e)) {
      take(t->aggressor_id, t->quantity, true);
      take(t->resting_id, t->quantity, true);
    } else if (const auto* c = std::get_if<OrderCancelled>(&e)) {
      take(c->order_id, c->remaining, false);
    } else if (const auto* x = std::get_if<OrderExpired>(&e)) {
      take(x->order_id, x->remaining, false);
    } else if (const auto* m = std::get_if<OrderAmended>(&e)) {
      Live& l = live.at(m->order_id);
      AccountRisk& a = accounts[l.account];
      (l.side == Side::Buy ? a.open_buy : a.open_sell) += m->remaining - l.remaining;
      l.remaining = m->remaining;
    }  // OrderRejected changes nothing
  }

 private:
  // `added`: the lots this command adds to the account's open quantity on its side.
  std::optional<RejectReason> check(const Instrument& ins, const NewOrder& c, Quantity added,
                                    bool counts_in_rate) const {
    const RiskLimits& lim = ins.limits;
    const bool market = c.type == OrderType::Market;
    if (halted) return RejectReason::MarketHalted;
    if (c.quantity <= 0) return RejectReason::InvalidQuantity;
    if (c.tif == TimeInForce::FillOrKill) return RejectReason::UnsupportedTimeInForce;
    if (!market && (c.price < ins.band.min_ticks || c.price > ins.band.max_ticks))
      return RejectReason::PriceCollar;
    if (c.quantity > lim.max_order_quantity) return RejectReason::RiskLimit;
    // Notional at the limit price; a market order at the band top, the highest resting price.
    const PriceTicks p = market ? ins.band.max_ticks : c.price;
    if (p > 0 && c.quantity > lim.max_notional / p) return RejectReason::RiskLimit;
    const auto it = accounts.find(c.account);
    const AccountRisk a = it == accounts.end() ? AccountRisk{} : it->second;
    // Worst case: every open order on this side fills, then this one, so no fill can breach.
    const Quantity exposure =
        c.side == Side::Buy ? a.position + a.open_buy : a.open_sell - a.position;
    if (added > 0 && exposure > lim.max_position - added) return RejectReason::RiskLimit;
    // shortcut: fixed one-second windows let 2x the rate through across a boundary; slide the
    // window if T15's simulator shows bursts there.
    const std::int64_t sent = a.second == c.ingress_ns / kNsPerSecond ? a.orders_in_second : 0;
    if (counts_in_rate && sent >= lim.max_orders_per_second) return RejectReason::RiskLimit;
    return std::nullopt;
  }

  // q lots leave a live order's open quantity; filled ones move into the position.
  void take(OrderId id, Quantity q, bool filled) {
    Live& l = live.at(id);  // every event's order was accepted first: a miss is a bug, so throw
    AccountRisk& a = accounts[l.account];
    (l.side == Side::Buy ? a.open_buy : a.open_sell) -= q;
    if (filled) a.position += l.side == Side::Buy ? q : -q;
    if ((l.remaining -= q) == 0) live.erase(id);
  }
};

// The core's command paths (design-doc/02 4 steps 7-12): risk checks, then the book operation,
// then the risk state updated from the events it appended, all with the command's sequence. A
// failed check appends one OrderRejected and changes nothing. A halt stops new orders and
// amends; cancels pass. An amend of an order of another account skips the risk checks: their
// answer would tell that the order rests, and amend_order rejects it UnknownOrder (T40).
template <OrderBook B>
void submit(B& book, RiskState& risk, const Instrument& ins, const NewOrder& c, OrderId id,
            std::vector<Event>& out) {
  if (const auto why = risk.check(ins, c)) {
    Order o = to_order(c, id);
    out.push_back(reject(o, *why));
    return;
  }
  const std::size_t first = out.size();
  match(book, c, id, out);
  for (std::size_t i = first; i < out.size(); ++i) risk.apply(out[i]);
}
template <OrderBook B>
void submit(B& book, RiskState& risk, const Instrument& ins, const AmendOrder& c,
            OrderId last_id, std::vector<Event>& out) {
  if (const Order* o = book.find(c.order_id); o && o->account == c.account) {
    if (const auto why = risk.check(ins, *o, c)) {
      const EventHeader h{kEventSchemaVersion, c.sequence, c.ingress_ns};
      out.push_back(OrderRejected{h, o->id, o->client_id, o->account, *why});
      return;
    }
  }
  const std::size_t first = out.size();
  amend_order(book, c, last_id, out);
  for (std::size_t i = first; i < out.size(); ++i) risk.apply(out[i]);
}
template <OrderBook B>
void submit(B& book, RiskState& risk, const Instrument&, const CancelOrder& c, OrderId last_id,
            std::vector<Event>& out) {
  const std::size_t first = out.size();
  cancel_order(book, c, last_id, out);
  for (std::size_t i = first; i < out.size(); ++i) risk.apply(out[i]);
}
}  // namespace lob
