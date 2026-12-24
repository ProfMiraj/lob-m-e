#pragma once
// Order book (T03). The OrderBook concept is the interface Book A (MapBook, here) and Book B
// (T20, tick-indexed array) both satisfy, so matching (T04) is written once, as a template over
// it, with no virtual calls (design D2). The book only stores resting orders: validation, risk,
// crossing and the order's own lifecycle events are the engine's work. fill (T04) applies
// lob::fill to the stored resting order so its level total stays right.
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <vector>
#include "lob/model.hpp"
namespace lob {
// One price level as depth reports it.
struct LevelView {
  PriceTicks price;
  Quantity quantity;  // sum of the resting orders' remaining
  std::size_t count;  // resting orders at this price
  bool operator==(const LevelView&) const = default;
};

template <class B>
concept OrderBook = requires(B& b, const B& cb, const Order& o, Order& a, const EventHeader& h,
                             OrderId id, Side s, std::size_t n, PriceTicks p, Quantity q) {
  { b.add(o) } -> std::same_as<bool>;
  { b.remove(id) } -> std::same_as<std::optional<Order>>;
  { b.fill(a, h) } -> std::same_as<Event>;
  { b.amend(id, p, q, h) } -> std::same_as<Event>;
  { cb.find(id) } -> std::same_as<const Order*>;
  { cb.best(s) } -> std::same_as<std::optional<PriceTicks>>;
  { cb.front(s) } -> std::same_as<const Order*>;
  { cb.depth(s, n) } -> std::same_as<std::vector<LevelView>>;
  { cb.orders(s) } -> std::same_as<std::vector<Order>>;
  { cb.size() } -> std::same_as<std::size_t>;
};

// Book A (design D2): std::map of price levels per side, a FIFO list per level, and a hash-map
// order index to each order's list node for O(1) lookup.
class MapBook {
 private:
  // Declared before the public bodies: on() has a deduced return type, needed where called.
  struct Level {
    Quantity quantity{0};      // kept equal to the sum of orders' remaining
    std::list<Order> orders;  // FIFO: front arrived first
  };
  // Calls f on the bid or ask map; the two have different comparators, so f is generic.
  template <class Self, class F>
  static auto on(Self& self, Side s, F&& f) {
    return s == Side::Buy ? f(self.bids_) : f(self.asks_);
  }
  std::map<PriceTicks, Level, std::greater<>> bids_;  // begin() is the best bid
  std::map<PriceTicks, Level, std::less<>> asks_;     // begin() is the best ask
  std::unordered_map<OrderId, std::list<Order>::iterator> index_;

 public:
  // Not copyable: a copy's index_ would point into the original's lists. A move keeps the list
  // nodes, so the index stays valid.
  MapBook() = default;
  MapBook(const MapBook&) = delete;
  MapBook& operator=(const MapBook&) = delete;
  MapBook(MapBook&&) = default;
  MapBook& operator=(MapBook&&) = default;
  // Rests o at the back of its price level. Refused (false, nothing changes) if o is not live,
  // has nothing remaining, or its id is already resting.
  [[nodiscard]] bool add(const Order& o) {
    if (!is_live(o.state) || o.remaining <= 0 || index_.contains(o.id)) return false;
    on(*this, o.side, [&](auto& levels) {
      Level& l = levels[o.price];
      l.quantity += o.remaining;
      index_.emplace(o.id, l.orders.insert(l.orders.end(), o));
    });
    return true;
  }
  // Takes the order off the book and returns it; nullopt if it is not resting.
  [[nodiscard]] std::optional<Order> remove(OrderId id) {
    const auto it = index_.find(id);
    if (it == index_.end()) return std::nullopt;
    const auto node = it->second;
    const Order o = *node;
    index_.erase(it);
    on(*this, o.side, [&](auto& levels) {
      const auto l = levels.find(o.price);
      l->second.quantity -= o.remaining;
      l->second.orders.erase(node);
      if (l->second.orders.empty()) levels.erase(l);
    });
    return o;
  }
  // One match of the aggressor against the first resting order in priority on the other side,
  // for the smaller of the two remaining quantities, through lob::fill (its event is returned).
  // A filled resting order leaves the book. Price crossing is the caller's check. An empty side
  // refuses (OrderRejected InvalidState) and changes nothing.
  Event fill(Order& aggressor, const EventHeader& h) {
    return on(*this, opposite(aggressor.side), [&](auto& levels) -> Event {
      if (levels.empty()) return detail::refuse(aggressor, h);
      const auto l = levels.begin();
      Order& r = l->second.orders.front();
      const Event e = lob::fill(aggressor, r, std::min(aggressor.remaining, r.remaining), h);
      if (const auto* t = std::get_if<Trade>(&e)) l->second.quantity -= t->quantity;
      if (r.remaining == 0) {
        index_.erase(r.id);
        l->second.orders.pop_front();
        if (l->second.orders.empty()) levels.erase(l);
      }
      return e;
    });
  }
  // Applies lob::amend to resting order id (its event is returned) under the queue-position rule
  // (design-doc/01 6): a new total no larger, at the same price, keeps the order's place; a price
  // change or a larger total moves it to the back of the level at its new price. Crossing is the
  // caller's check. A refused amend, or an id not resting (UnknownOrder), changes nothing.
  Event amend(OrderId id, PriceTicks price, Quantity quantity, const EventHeader& h) {
    const auto it = index_.find(id);
    if (it == index_.end()) return OrderRejected{h, id, 0, 0, RejectReason::UnknownOrder};
    Order& o = *it->second;
    Order a = o;
    const Event e = lob::amend(a, price, quantity, h);
    if (!std::holds_alternative<OrderAmended>(e)) return e;
    if (price == o.price && quantity <= o.quantity) {
      on(*this, o.side, [&](auto& levels) { levels[price].quantity -= o.remaining - a.remaining; });
      o = a;
    } else {
      (void)remove(id);
      (void)add(a);  // a is live with lots remaining and id is no longer resting: always rests
    }
    return e;
  }
  const Order* find(OrderId id) const {
    const auto it = index_.find(id);
    return it == index_.end() ? nullptr : &*it->second;
  }
  // Best bid (highest) or best ask (lowest); nullopt if the side is empty.
  std::optional<PriceTicks> best(Side s) const {
    return on(*this, s, [](const auto& levels) -> std::optional<PriceTicks> {
      if (levels.empty()) return std::nullopt;
      return levels.begin()->first;
    });
  }
  // The first resting order in priority on side s, the one fill matches next (T06: STP looks at
  // it before each fill); nullptr if the side is empty.
  const Order* front(Side s) const {
    return on(*this, s, [](const auto& levels) -> const Order* {
      return levels.empty() ? nullptr : &levels.begin()->second.orders.front();
    });
  }
  // Up to n levels of one side, best first.
  std::vector<LevelView> depth(Side s, std::size_t n) const {
    std::vector<LevelView> out;
    on(*this, s, [&](const auto& levels) {
      for (auto it = levels.begin(); it != levels.end() && out.size() < n; ++it)
        out.push_back({it->first, it->second.quantity, it->second.orders.size()});
    });
    return out;
  }
  // Resting orders of one side in priority order: best price first, FIFO within a level.
  std::vector<Order> orders(Side s) const {
    std::vector<Order> out;
    on(*this, s, [&](const auto& levels) {
      for (const auto& [price, l] : levels) out.insert(out.end(), l.orders.begin(), l.orders.end());
    });
    return out;
  }
  std::size_t size() const { return index_.size(); }
};
static_assert(OrderBook<MapBook>);
static_assert(!std::is_copy_constructible_v<MapBook> && !std::is_copy_assignable_v<MapBook>);
}  // namespace lob
