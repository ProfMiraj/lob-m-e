#include "api/event_tail.hpp"
#include <algorithm>
#include <utility>
#include <variant>
namespace lob::api {
void EventTail::add(const Event& e) {
  LoggedEvent x{++last_, e, {}, {}};
  // The order's owner; with nothing remaining, the order is no longer open.
  const auto owner = [this](OrderId id, Quantity remaining) {
    const Owner o = owners_.at(id);
    if (remaining == 0) owners_.erase(id);
    return o;
  };
  const auto of = [&x](const Owner& o) {
    x.account = o.account;
    x.client_id = o.client_id;
  };
  if (const auto* a = std::get_if<OrderAccepted>(&e)) {
    of(owners_[a->order.id] = {a->order.account, a->order.client_id});
  } else if (const auto* r = std::get_if<OrderRejected>(&e)) {
    of({r->account, r->client_id});
  } else if (const auto* t = std::get_if<Trade>(&e)) {
    of(owner(t->aggressor_id, t->aggressor_remaining));
    x.resting_account = owner(t->resting_id, t->resting_remaining).account;
  } else if (const auto* m = std::get_if<OrderAmended>(&e)) {
    of(owner(m->order_id, m->remaining));
  } else if (const auto* c = std::get_if<OrderCancelled>(&e)) {
    of(owner(c->order_id, 0));
  } else {
    of(owner(std::get<OrderExpired>(e).order_id, 0));
  }
  events_.push_back(x);
  if (events_.size() > kEventsKept) events_.pop_front();
}

EventTail::Found EventTail::find(const EventQuery& q) const {
  Found out{{}, false, events_.empty() ? 0 : events_.front().record};
  const auto matches = [&q](const LoggedEvent& x) {
    const auto* t = std::get_if<Trade>(&x.event);
    if (q.type && *q.type != x.event.index()) return false;
    if (q.account && *q.account != x.account && !(t && *q.account == x.resting_account))
      return false;
    if (!q.order_id) return true;
    if (t) return *q.order_id == t->aggressor_id || *q.order_id == t->resting_id;
    if (const auto* a = std::get_if<OrderAccepted>(&x.event)) return *q.order_id == a->order.id;
    return std::visit(
        [&q](const auto& e) {
          if constexpr (requires { e.order_id; }) return *q.order_id == e.order_id;
          else return false;
        },
        x.event);
  };
  for (auto it = events_.rbegin(); it != events_.rend(); ++it) {  // sequences never go down
    const Sequence s = std::visit([](const auto& e) { return e.header.sequence; }, it->event);
    if (s < q.from) break;
    if (s > q.to || !matches(*it)) continue;
    if ((out.more = out.events.size() == q.limit)) break;
    out.events.push_back(*it);
  }
  std::reverse(out.events.begin(), out.events.end());
  return out;
}
}  // namespace lob::api
