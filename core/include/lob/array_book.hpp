#pragma once
// Book B (T20; design D2, design-doc/01 7): per side, a vector of price levels indexed by the tick
// offset from the band's lowest price, the index of the best level cached, a FIFO list per level,
// and the same hash-map order index as Book A. It satisfies lob::OrderBook, so lob::match,
// lob::submit and the invariant checker run on it unchanged. The band is the instrument's
// PriceBand, fixed at construction: a price outside it is refused (add returns false, amend
// returns OrderRejected PriceCollar). lob::submit rejects such a price first (PriceCollar), so
// through the core it never reaches the book. There is no rebasing (the band cannot drift).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <list>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <variant>
#include <vector>
#include "lob/book.hpp"
namespace lob {
class ArrayBook {
 private:
  struct Level {
    Quantity quantity{0};      // kept equal to the sum of orders' remaining
    std::list<Order> orders;  // FIFO: front arrived first
  };
  static constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
  struct Half {
    std::vector<Level> levels;  // levels[i] holds price band.min_ticks + i
    std::size_t best{kNone};    // index of the best level holding orders; kNone if none does
    std::size_t resting{0};     // orders on all levels
  };
  PriceBand band_;
  Half bids_, asks_;
  std::unordered_map<OrderId, std::list<Order>::iterator> index_;

  Half& half(Side s) { return s == Side::Buy ? bids_ : asks_; }
  const Half& half(Side s) const { return s == Side::Buy ? bids_ : asks_; }
  bool in_band(PriceTicks p) const { return band_.min_ticks <= p && p <= band_.max_ticks; }
  std::size_t offset(PriceTicks p) const { return static_cast<std::size_t>(p - band_.min_ticks); }
  // The next level of side s after index i, one tick worse; kNone past the band's end.
  std::size_t next(Side s, std::size_t i) const {
    if (s == Side::Buy) return i == 0 ? kNone : i - 1;
    return i + 1 == asks_.levels.size() ? kNone : i + 1;
  }
  // Once for each order that level i of side s lost: if it was the side's last, best is none, with
  // no scan. Else, if level i was the best and is now empty, the empty-level scan moves best to the
  // next level holding orders, towards worse prices.
  void settle(Side s, std::size_t i) {
    Half& h = half(s);
    if (--h.resting == 0) h.best = kNone;
    if (i != h.best) return;
    while (h.best != kNone && h.levels[h.best].orders.empty()) h.best = next(s, h.best);
  }

 public:
  // One level per tick of the band on each side, so memory grows with the band's width. A band
  // with no ticks, or one too wide to index, throws std::invalid_argument.
  explicit ArrayBook(PriceBand band) : band_(band) {
    const std::uint64_t width =
        static_cast<std::uint64_t>(band.max_ticks) - static_cast<std::uint64_t>(band.min_ticks);
    if (band.min_ticks > band.max_ticks || width >= bids_.levels.max_size())
      throw std::invalid_argument("ArrayBook: price band empty or too wide");
    bids_.levels.resize(width + 1);
    asks_.levels.resize(width + 1);
  }
  // Not copyable: a copy's index_ would point into the original's lists. A move keeps the vectors'
  // storage and so the list nodes, so the index stays valid.
  ArrayBook(const ArrayBook&) = delete;
  ArrayBook& operator=(const ArrayBook&) = delete;
  ArrayBook(ArrayBook&&) = default;
  ArrayBook& operator=(ArrayBook&&) = default;
  // Rests o at the back of its price level. Refused (false, nothing changes) if o is not live,
  // has nothing remaining, is priced outside the band, or its id is already resting.
  [[nodiscard]] bool add(const Order& o) {
    if (!is_live(o.state) || o.remaining <= 0 || !in_band(o.price) || index_.contains(o.id))
      return false;
    Half& h = half(o.side);
    const std::size_t i = offset(o.price);
    Level& l = h.levels[i];
    l.quantity += o.remaining;
    ++h.resting;
    index_.emplace(o.id, l.orders.insert(l.orders.end(), o));
    if (h.best == kNone || (o.side == Side::Buy ? i > h.best : i < h.best)) h.best = i;
    return true;
  }
  // Takes the order off the book and returns it; nullopt if it is not resting.
  [[nodiscard]] std::optional<Order> remove(OrderId id) {
    const auto it = index_.find(id);
    if (it == index_.end()) return std::nullopt;
    const auto node = it->second;
    const Order o = *node;
    index_.erase(it);
    const std::size_t i = offset(o.price);
    Level& l = half(o.side).levels[i];
    l.quantity -= o.remaining;
    l.orders.erase(node);
    settle(o.side, i);
    return o;
  }
  // As MapBook::fill: one match of the aggressor against the first resting order in priority on
  // the other side, through lob::fill. An empty side refuses (OrderRejected InvalidState).
  Event fill(Order& aggressor, const EventHeader& h) {
    const Side s = opposite(aggressor.side);
    Half& side = half(s);
    if (side.best == kNone) return detail::refuse(aggressor, h);
    Level& l = side.levels[side.best];
    Order& r = l.orders.front();
    const Event e = lob::fill(aggressor, r, std::min(aggressor.remaining, r.remaining), h);
    if (const auto* t = std::get_if<Trade>(&e)) l.quantity -= t->quantity;
    if (r.remaining == 0) {
      index_.erase(r.id);
      l.orders.pop_front();
      settle(s, side.best);
    }
    return e;
  }
  // As MapBook::amend (queue-position rule of design-doc/01 6), and a new price outside the band
  // is rejected PriceCollar. A refused amend, or an id not resting (UnknownOrder), changes nothing.
  Event amend(OrderId id, PriceTicks price, Quantity quantity, const EventHeader& h) {
    const auto it = index_.find(id);
    if (it == index_.end()) return OrderRejected{h, id, 0, 0, RejectReason::UnknownOrder};
    Order& o = *it->second;
    if (!in_band(price)) return detail::refuse(o, h, RejectReason::PriceCollar);
    Order a = o;
    const Event e = lob::amend(a, price, quantity, h);
    if (!std::holds_alternative<OrderAmended>(e)) return e;
    if (price == o.price && quantity <= o.quantity) {
      half(o.side).levels[offset(price)].quantity -= o.remaining - a.remaining;
      o = a;
    } else {
      (void)remove(id);
      (void)add(a);  // a is live, in band, with lots remaining, and id no longer rests: it rests
    }
    return e;
  }
  const Order* find(OrderId id) const {
    const auto it = index_.find(id);
    return it == index_.end() ? nullptr : &*it->second;
  }
  // Best bid (highest) or best ask (lowest), from the cached index; nullopt if the side is empty.
  std::optional<PriceTicks> best(Side s) const {
    const std::size_t i = half(s).best;
    if (i == kNone) return std::nullopt;
    return band_.min_ticks + static_cast<PriceTicks>(i);
  }
  // The first resting order in priority on side s, the one fill matches next; nullptr if empty.
  const Order* front(Side s) const {
    const Half& h = half(s);
    return h.best == kNone ? nullptr : &h.levels[h.best].orders.front();
  }
  // Up to n levels of one side, best first; empty levels are skipped.
  std::vector<LevelView> depth(Side s, std::size_t n) const {
    std::vector<LevelView> out;
    const Half& h = half(s);
    for (std::size_t i = h.best; i != kNone && out.size() < n; i = next(s, i))
      if (const Level& l = h.levels[i]; !l.orders.empty())
        out.push_back({band_.min_ticks + static_cast<PriceTicks>(i), l.quantity, l.orders.size()});
    return out;
  }
  // Resting orders of one side in priority order: best price first, FIFO within a level.
  std::vector<Order> orders(Side s) const {
    std::vector<Order> out;
    const Half& h = half(s);
    for (std::size_t i = h.best; i != kNone; i = next(s, i))
      out.insert(out.end(), h.levels[i].orders.begin(), h.levels[i].orders.end());
    return out;
  }
  std::size_t size() const { return index_.size(); }
};
static_assert(OrderBook<ArrayBook>);
static_assert(!std::is_copy_constructible_v<ArrayBook> && !std::is_copy_assignable_v<ArrayBook>);
}  // namespace lob
