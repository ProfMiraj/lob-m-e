#pragma once
// Market data (T16; design-doc/01 4.5, design-doc/02 5 and 7): depth per price level, a bounded
// trade tape, best bid/ask and spread, all in ticks and lots, derived from the core's events only.
// The publisher answers a connect or a resnapshot request with a snapshot (the market data
// sequence it reflects), then sends one diff per publish batch, sequence + 1 each time. The
// client applies them in sequence; on a gap it goes stale and drops diffs until a new snapshot.
// The API's read model (T17, src/api) feeds the publisher with the matching thread's events.
#include <cstddef>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>
#include "lob/model.hpp"
namespace lob::md {
inline constexpr std::size_t kTapeLength = 100;  // trades kept on the tape, newest last

// A level's new total; 0 removes the level.
struct LevelUpdate {
  Side side;
  PriceTicks price;
  Quantity quantity;
  bool operator==(const LevelUpdate&) const = default;
};
struct TradePrint {
  PriceTicks price;
  Quantity quantity;
  Side aggressor_side;
  bool operator==(const TradePrint&) const = default;
};
// One publish batch: each level it changed once, with its latest total, and its trades in order.
struct Diff {
  Sequence sequence;  // market data sequence: the previous message's + 1
  std::vector<LevelUpdate> levels;
  std::vector<TradePrint> trades;
};

// What a client sees. Publisher and client change it only through apply(Diff), so a client that
// applied every diff equals the publisher's snapshot.
struct State {
  std::map<PriceTicks, Quantity> bids, asks;  // ascending price, no empty level: best bid is last
  std::deque<TradePrint> tape;               // oldest first, at most kTapeLength
  bool operator==(const State&) const = default;

  std::map<PriceTicks, Quantity>& side(Side s) { return s == Side::Buy ? bids : asks; }
  const std::map<PriceTicks, Quantity>& side(Side s) const { return s == Side::Buy ? bids : asks; }
  Quantity level(Side s, PriceTicks p) const {
    const auto it = side(s).find(p);
    return it == side(s).end() ? 0 : it->second;
  }
  std::optional<PriceTicks> best(Side s) const {
    const auto& l = side(s);
    if (l.empty()) return std::nullopt;
    return s == Side::Buy ? l.rbegin()->first : l.begin()->first;
  }
  // Best ask minus best bid, in ticks; nullopt unless both sides have a level.
  std::optional<PriceTicks> spread() const {
    const auto bid = best(Side::Buy), ask = best(Side::Sell);
    if (!bid || !ask) return std::nullopt;
    return *ask - *bid;
  }
  void apply(const Diff& d) {
    for (const LevelUpdate& u : d.levels) {
      if (u.quantity == 0) side(u.side).erase(u.price);
      else side(u.side)[u.price] = u.quantity;
    }
    tape.insert(tape.end(), d.trades.begin(), d.trades.end());
    while (tape.size() > kTapeLength) tape.pop_front();
  }
};
struct Snapshot {
  Sequence sequence;  // of the last diff it includes; the next diff to apply is sequence + 1
  State state;
};

// Fed every event the core emits, in emission order, from the first (design-doc/02 5: a
// consumer of emitted events). flush() turns the changes since the last flush into one diff;
// the caller decides how often (throttling). Flush only between commands: an accepted GTC limit
// counts on its level until its own fills in the same command take it off.
// Publisher is not thread-safe: apply, flush and snapshot must run on one thread (the read model's
// feed, src/api/feed.hpp); the edge gives out snapshots from a copy that takes up each diff.
class Publisher {
 public:
  Publisher() = default;
  // Goes on after a restart as if fed from the first event, from what recovery (T12) rebuilds: the
  // resting orders and the last trades, oldest first and at most kTapeLength. The next diff is
  // sequence + 1.
  Publisher(std::span<const Order> resting, std::span<const Trade> trades, Sequence sequence)
      : sequence_(sequence) {
    for (const Order& o : resting) {
      live_.emplace(o.id, Live{o.side, o.price, o.remaining});
      published_.side(o.side)[o.price] += o.remaining;
    }
    for (const Trade& t : trades)
      published_.tape.push_back({t.price, t.quantity, t.aggressor_side});
  }
  void apply(const Event& e) {
    if (const auto* x = std::get_if<OrderAccepted>(&e)) {
      const Order& o = x->order;
      if (o.type != OrderType::Limit || o.tif != TimeInForce::GoodTillCancelled) return;
      live_.emplace(o.id, Live{o.side, o.price, o.remaining});  // only a GTC limit can rest
      change(o.side, o.price, o.remaining);
    } else if (const auto* t = std::get_if<Trade>(&e)) {
      take(t->resting_id, t->quantity);
      take(t->aggressor_id, t->quantity);
      trades_.push_back({t->price, t->quantity, t->aggressor_side});
    } else if (const auto* c = std::get_if<OrderCancelled>(&e)) {
      take(c->order_id, c->remaining);
    } else if (const auto* x = std::get_if<OrderExpired>(&e)) {
      take(x->order_id, x->remaining);
    } else if (const auto* m = std::get_if<OrderAmended>(&e)) {
      Live& l = live_.at(m->order_id);  // only a resting order is amended: a miss is a bug
      change(l.side, l.price, -l.remaining);
      l.price = m->price;
      l.remaining = m->remaining;
      change(l.side, l.price, l.remaining);
    }  // OrderRejected changes nothing
  }
  // The next diff, or nullopt if nothing changed (no sequence used). Coalesced: one update per
  // level with its latest total, none for a level back at its published total.
  std::optional<Diff> flush() {
    Diff d{sequence_ + 1, {}, std::exchange(trades_, {})};
    for (const auto& [key, q] : pending_) {
      const auto [s, p] = key;
      if (q != published_.level(s, p)) d.levels.push_back({s, p, q});
    }
    pending_.clear();
    if (d.levels.empty() && d.trades.empty()) return std::nullopt;
    published_.apply(d);
    sequence_ = d.sequence;
    return d;
  }
  // The state as of the last diff: changes not yet flushed go out in the next one.
  Snapshot snapshot() const { return {sequence_, published_}; }

 private:
  struct Live {  // Trade, OrderCancelled and the rest carry only the order id
    Side side;
    PriceTicks price;
    Quantity remaining;
  };
  Quantity current(Side s, PriceTicks p) const {
    const auto it = pending_.find({s, p});
    return it == pending_.end() ? published_.level(s, p) : it->second;
  }
  void change(Side s, PriceTicks p, Quantity delta) { pending_[{s, p}] = current(s, p) + delta; }
  // q lots of order id leave its level; a market or IOC order never had one.
  void take(OrderId id, Quantity q) {
    const auto it = live_.find(id);
    if (it == live_.end()) return;
    change(it->second.side, it->second.price, -q);
    if ((it->second.remaining -= q) == 0) live_.erase(it);
  }

  std::unordered_map<OrderId, Live> live_;  // orders that rest or may rest
  std::map<std::pair<Side, PriceTicks>, Quantity> pending_;  // level totals since the last flush
  std::vector<TradePrint> trades_;                          // since the last flush
  State published_;
  Sequence sequence_{0};
};

// The receiving side. Stale (no usable state) until its first snapshot, and again from a gap to
// the next snapshot; while stale it drops every diff, and its edge asks for a snapshot.
class Client {
 public:
  void apply(const Snapshot& s) {
    state_ = s.state;
    sequence_ = s.sequence;
    stale_ = false;
  }
  // Applies d if it is the next diff; false if dropped. A diff at or below the current sequence
  // is already in the state (sent before the snapshot was taken): dropped, not a gap.
  bool apply(const Diff& d) {
    if (stale_ || d.sequence <= sequence_) return false;
    if (d.sequence != sequence_ + 1) {
      stale_ = true;
      return false;
    }
    state_.apply(d);
    sequence_ = d.sequence;
    return true;
  }
  bool stale() const { return stale_; }
  Sequence sequence() const { return sequence_; }
  const State& state() const { return state_; }

 private:
  State state_;
  Sequence sequence_{0};
  bool stale_{true};
};
}  // namespace lob::md
