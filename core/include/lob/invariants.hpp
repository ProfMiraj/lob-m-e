#pragma once
// Invariant checker (T07, design-doc/01 4.1 and 5). After each command it checks the book against
// the events of every command so far: one sequence per command's events, quantity conservation
// (no over-fill), index and book agreement, FIFO within a level, level totals and price order,
// and an uncrossed book. It reads the book only through the OrderBook concept, so Book B (T20)
// is checked the same way.
// Compile-time switch: LOB_INVARIANTS=1 turns it on; it is off unless a target defines it.
// Without it, check() compiles to `return nullptr` and keeps no state. CMake defines it for every
// core test target only; lob_core and the benchmark (T18) do not include this file.
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>
#include "lob/book.hpp"
#ifndef LOB_INVARIANTS
#define LOB_INVARIANTS 0
#endif
namespace lob {
inline constexpr bool kInvariants = LOB_INVARIANTS != 0;

class InvariantChecker {
 public:
  // Call once per command, after the core applied it, with all of its events; start with an
  // empty book. Returns the name of the first broken invariant, or nullptr if all hold.
  template <OrderBook B>
  const char* check(const B& book, Sequence seq, const std::vector<Event>& out) {
    if constexpr (!kInvariants) {
      return nullptr;
    } else {
      constexpr const char* kEvents = "events: one command, one sequence, at least one event";
      constexpr const char* kConserved = "conservation: traded + cancelled + resting = quantity";
      constexpr const char* kIndex = "index: book, order index and events agree";
      if (out.empty()) return kEvents;
      std::vector<OrderId> touched;
      for (const Event& e : out) {
        if (std::visit([](const auto& x) { return x.header.sequence; }, e) != seq) return kEvents;
        if (const auto* a = std::get_if<OrderAccepted>(&e)) {
          const Order& o = a->order;
          const Live l{o.side, o.price, o.quantity, ++stamps_};
          if (!live_.emplace(o.id, l).second) return kIndex;
          touched.push_back(o.id);
        } else if (const auto* t = std::get_if<Trade>(&e)) {
          for (const auto& [id, left] : {std::pair{t->aggressor_id, t->aggressor_remaining},
                                        std::pair{t->resting_id, t->resting_remaining}}) {
            const auto it = live_.find(id);
            if (it == live_.end()) return kIndex;
            it->second.traded += t->quantity;
            if (t->quantity <= 0 || left < 0 || left != it->second.left()) return kConserved;
            touched.push_back(id);
          }
        } else if (const auto* m = std::get_if<OrderAmended>(&e)) {
          const auto it = live_.find(m->order_id);
          if (it == live_.end()) return kIndex;
          Live& l = it->second;
          if (m->price != l.price || m->quantity > l.quantity) l.stamp = ++stamps_;  // to the back
          l.price = m->price;
          l.quantity = m->quantity;
          if (m->remaining != l.left()) return kConserved;
          touched.push_back(m->order_id);
        } else if (const auto [id, lots] = taken(e); id) {  // cancelled or expired
          const auto it = live_.find(id);
          if (it == live_.end()) return kIndex;
          if (lots != it->second.left()) return kConserved;
          it->second.cancelled += lots;
          touched.push_back(id);
        }  // OrderRejected changes nothing
      }
      std::size_t resting = 0;
      for (const Side s : {Side::Buy, Side::Sell}) {
        const std::vector<Order> orders = book.orders(s);
        resting += orders.size();
        std::vector<LevelView> levels;
        std::uint64_t last_stamp = 0;
        for (const Order& o : orders) {
          const Order* f = book.find(o.id);
          const auto it = live_.find(o.id);
          if (!f || !(*f == o) || it == live_.end() || o.side != s || it->second.side != s ||
              o.price != it->second.price || !is_live(o.state))
            return kIndex;
          if (o.remaining <= 0 || o.remaining != it->second.left()) return kConserved;
          const bool same_level = !levels.empty() && levels.back().price == o.price;
          if (same_level && it->second.stamp <= last_stamp) return "FIFO within a level";
          if (!same_level) levels.push_back({o.price, 0, 0});
          levels.back().quantity += o.remaining;
          ++levels.back().count;
          last_stamp = it->second.stamp;
        }
        if (book.depth(s, levels.size() + 1) != levels) return "levels: totals and price order";
        for (std::size_t i = 1; i < levels.size(); ++i)
          if (s == Side::Buy ? levels[i].price >= levels[i - 1].price
                             : levels[i].price <= levels[i - 1].price)
            return "levels: totals and price order";
        const Order* front = book.front(s);
        if (orders.empty() ? front || book.best(s)
                           : !front || front->id != orders[0].id || book.best(s) != orders[0].price)
          return kIndex;
      }
      // A touched order off the book must be fully accounted for; then it is no longer live.
      for (const OrderId id : touched) {
        const auto it = live_.find(id);
        if (it == live_.end() || book.find(id)) continue;
        if (it->second.left() != 0) return kConserved;
        live_.erase(it);
      }
      if (resting != book.size() || resting != live_.size()) return kIndex;
      const auto bid = book.best(Side::Buy), ask = book.best(Side::Sell);
      if (bid && ask && *bid >= *ask) return "uncrossed book";
      return nullptr;
    }
  }

 private:
  // What the events say about one live order.
  struct Live {
    Side side;
    PriceTicks price;
    Quantity quantity;     // current total, amendments included
    std::uint64_t stamp;   // time priority: set on accept, and again by an amend that moves it
    Quantity traded{0};
    Quantity cancelled{0};
    Quantity left() const { return quantity - traded - cancelled; }
  };
  // The order and lots an OrderCancelled or OrderExpired takes off; {0, 0} for other events.
  static std::pair<OrderId, Quantity> taken(const Event& e) {
    if (const auto* c = std::get_if<OrderCancelled>(&e)) return {c->order_id, c->remaining};
    if (const auto* x = std::get_if<OrderExpired>(&e)) return {x->order_id, x->remaining};
    return {0, 0};
  }
  std::unordered_map<OrderId, Live> live_;  // accepted orders not yet filled or cancelled
  std::uint64_t stamps_{0};
};
}  // namespace lob
