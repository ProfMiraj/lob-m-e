#pragma once
// T08 reference matcher, test-only: slow and plain on purpose, written from design-doc/01 section 6
// (matching, cancel and amend, STP, risk checks), not from the core's code. It shares only the
// data types of lob/model.hpp, so the differential test can compare its events with the core's.
// All resting orders sit in one flat vector; the next order on a side is found by a linear scan
// for the best price, then the earliest arrival. An account's open lots are summed from that
// vector at each check; positions come from trades. The halt is not modelled: no command sets it.
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <variant>
#include <vector>
#include "lob/model.hpp"
namespace lob::test {
class Reference {
 public:
  // bug: the differential test's injected bug (its clause 2 self-test), off otherwise: an amend
  // that keeps its price and does not raise its quantity loses its place in the queue.
  explicit Reference(const Instrument& ins, bool bug = false) : ins_(ins), bug_(bug) {}

  // The events of one command, in emission order.
  std::vector<Event> apply(const Command& c) {
    std::vector<Event> out;
    std::visit([&](const auto& x) { on(x, out); }, c);
    return out;
  }
  // Resting orders of side s in priority order: best price first, then earliest arrival.
  std::vector<Order> orders(Side s) const {
    std::vector<Resting> v;
    for (const Resting& r : book_)
      if (r.o.side == s) v.push_back(r);
    std::sort(v.begin(), v.end(), before);
    std::vector<Order> out;
    for (const Resting& r : v) out.push_back(r.o);
    return out;
  }

 private:
  struct Resting {
    Order o;
    std::uint64_t arrival;  // larger is later; a moved order gets a new one
  };
  static bool before(const Resting& a, const Resting& b) {
    if (a.o.price != b.o.price) return a.o.side == Side::Buy ? a.o.price > b.o.price
                                                             : a.o.price < b.o.price;
    return a.arrival < b.arrival;
  }
  // Index of the first resting order in priority on side s; book_.size() if the side is empty.
  std::size_t first(Side s) const {
    std::size_t best = book_.size();
    for (std::size_t i = 0; i < book_.size(); ++i)
      if (book_[i].o.side == s && (best == book_.size() || before(book_[i], book_[best])))
        best = i;
    return best;
  }
  std::size_t find(OrderId id) const {
    std::size_t i = 0;
    while (i < book_.size() && book_[i].o.id != id) ++i;
    return i;
  }
  Quantity open(AccountId a, Side s) const {
    Quantity q = 0;
    for (const Resting& r : book_)
      if (r.o.account == a && r.o.side == s) q += r.o.remaining;
    return q;
  }
  static EventHeader header(const auto& c) { return {kEventSchemaVersion, c.sequence, c.ingress_ns}; }

  // The risk checks in the doc's order; the first that fails names the reason. `added`: the lots
  // the command adds on its side (an amend's position check counts only those). `rate`: a new
  // order; amends do not count toward the rate.
  std::optional<RejectReason> check(const NewOrder& c, Quantity added, bool rate) const {
    const RiskLimits& lim = ins_.limits;
    const bool market = c.type == OrderType::Market;
    if (c.quantity <= 0) return RejectReason::InvalidQuantity;
    if (c.tif == TimeInForce::FillOrKill) return RejectReason::UnsupportedTimeInForce;
    if (!market && (c.price < ins_.band.min_ticks || c.price > ins_.band.max_ticks))
      return RejectReason::PriceCollar;
    if (c.quantity > lim.max_order_quantity) return RejectReason::RiskLimit;
    // shortcut: price x lots can overflow for huge values; the test's stay under 2000.
    if ((market ? ins_.band.max_ticks : c.price) * c.quantity > lim.max_notional)
      return RejectReason::RiskLimit;
    const auto p = position_.find(c.account);
    const Quantity pos = p == position_.end() ? 0 : p->second;
    const Quantity worst = c.side == Side::Buy ? pos + open(c.account, Side::Buy) + added
                                               : open(c.account, Side::Sell) - pos + added;
    if (added > 0 && worst > lim.max_position) return RejectReason::RiskLimit;
    const auto n = accepted_.find({c.account, c.ingress_ns / 1'000'000'000});
    if (rate && n != accepted_.end() && n->second >= lim.max_orders_per_second)
      return RejectReason::RiskLimit;
    return std::nullopt;
  }

  // o trades while the next resting order on the other side crosses, each fill at the resting
  // price. If that order is o's own account's, o's remainder is cancelled (STP, cancel-newest) and
  // the resting order stays. Then a GTC limit remainder rests at the back; any other is cancelled.
  void trade(Order o, const EventHeader& h, std::vector<Event>& out) {
    while (o.remaining > 0) {
      const std::size_t i = first(opposite(o.side));
      if (i == book_.size()) break;
      Order& r = book_[i].o;
      if (o.type == OrderType::Limit && (o.side == Side::Buy ? r.price > o.price : r.price < o.price))
        break;
      if (r.account == o.account) {
        out.push_back(OrderCancelled{h, o.id, o.remaining, RejectReason::SelfTradePrevention});
        return;
      }
      const Quantity q = std::min(o.remaining, r.remaining);
      for (Order* x : {&o, &r}) {
        x->remaining -= q;
        x->state = x->remaining == 0 ? OrderState::Filled : OrderState::PartiallyFilled;
        position_[x->account] += x->side == Side::Buy ? q : -q;
      }
      out.push_back(Trade{h, o.id, r.id, o.side, r.price, q, o.remaining, r.remaining});
      if (r.remaining == 0) book_.erase(book_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    if (o.remaining == 0) return;
    if (o.type == OrderType::Limit && o.tif == TimeInForce::GoodTillCancelled) {
      book_.push_back({o, ++clock_});
      return;
    }
    out.push_back(OrderCancelled{h, o.id, o.remaining, {}});
  }

  // Ids are issued densely from 1, one per new order, rejected ones too.
  void on(const NewOrder& c, std::vector<Event>& out) {
    const EventHeader h = header(c);
    const Order o{++last_id_, c.client_id, c.account, c.side,     c.type,       c.tif,
                  c.price,    c.quantity,  c.quantity, c.sequence, c.ingress_ns, OrderState::Accepted};
    if (const auto why = check(c, c.quantity, true)) {
      out.push_back(OrderRejected{h, o.id, c.client_id, c.account, *why});
      return;
    }
    ++accepted_[{c.account, c.ingress_ns / 1'000'000'000}];
    out.push_back(OrderAccepted{h, o});
    trade(o, h, out);
  }
  // Cancel and amend act only on a resting order of the account that asks. A resting order of
  // another account is UnknownOrder, as an id that was never issued. An issued id that does not
  // rest is AlreadyTerminal for every account. The reject has no client id.
  bool resting(OrderId id, AccountId account, const EventHeader& h, std::vector<Event>& out) const {
    const std::size_t i = find(id);
    const bool rests = i < book_.size();
    if (rests && book_[i].o.account == account) return true;
    const bool finished = !rests && id >= 1 && id <= last_id_;
    out.push_back(OrderRejected{
        h, id, 0, account, finished ? RejectReason::AlreadyTerminal : RejectReason::UnknownOrder});
    return false;
  }
  void on(const CancelOrder& c, std::vector<Event>& out) {
    const EventHeader h = header(c);
    if (!resting(c.order_id, c.account, h, out)) return;
    const std::size_t i = find(c.order_id);
    out.push_back(OrderCancelled{h, c.order_id, book_[i].o.remaining, {}});
    book_.erase(book_.begin() + static_cast<std::ptrdiff_t>(i));
  }
  // New price and new total quantity (filled lots included), after the same risk checks as a new
  // order; a total at or below the filled lots is InvalidQuantity. The same price and a total no
  // larger keep the queue place; anything else goes to the back at the new price and, if that
  // crosses, trades at once as the aggressor at resting prices.
  void on(const AmendOrder& c, std::vector<Event>& out) {
    const EventHeader h = header(c);
    if (!resting(c.order_id, c.account, h, out)) return;
    const std::size_t i = find(c.order_id);
    Order& o = book_[i].o;
    const NewOrder as_new{c.sequence, c.ingress_ns, o.client_id, o.account, o.side,
                          o.type,     o.tif,        c.price,     c.quantity};
    const Quantity filled = o.quantity - o.remaining;
    auto why = check(as_new, c.quantity - o.quantity, false);
    if (!why && c.quantity <= filled) why = RejectReason::InvalidQuantity;
    if (why) {
      out.push_back(OrderRejected{h, o.id, o.client_id, o.account, *why});
      return;
    }
    const bool keeps = c.price == o.price && c.quantity <= o.quantity && !bug_;
    o.price = c.price;
    o.quantity = c.quantity;
    o.remaining = c.quantity - filled;
    out.push_back(OrderAmended{h, o.id, o.price, o.quantity, o.remaining});
    if (keeps) return;
    const Order moved = o;
    book_.erase(book_.begin() + static_cast<std::ptrdiff_t>(i));
    trade(moved, h, out);  // rests it last at its price, after any fills
  }

  Instrument ins_;
  bool bug_;
  std::vector<Resting> book_;
  std::uint64_t clock_ = 0;
  OrderId last_id_ = 0;
  std::map<AccountId, Quantity> position_;
  std::map<std::pair<AccountId, std::int64_t>, std::int64_t> accepted_;  // new orders per second
};
}  // namespace lob::test
