// T16 acceptance: market data snapshot + diffs with gap detection (lob::md, market_data.hpp).
// "Clause N" is issue #16's Nth acceptance criterion. Events come from lob::submit over Book A.
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>
#include "check.hpp"
#include "lob/market_data.hpp"
#include "lob/risk.hpp"
using namespace lob;
namespace {
constexpr auto kBuy = Side::Buy;
constexpr auto kSell = Side::Sell;
constexpr auto kLimit = OrderType::Limit;
constexpr auto kMarket = OrderType::Market;
constexpr auto kGtc = TimeInForce::GoodTillCancelled;
constexpr auto kIoc = TimeInForce::ImmediateOrCancel;
constexpr std::int64_t kNoLimit = std::numeric_limits<std::int64_t>::max();
constexpr TimestampNs kT0 = 1'800'000'000'000'000'000;
using Levels = std::vector<md::LevelUpdate>;
using Prints = std::vector<md::TradePrint>;

// The core and a publisher fed every event it emits. Each command takes the next sequence, and
// a new order's id is that sequence.
struct Venue {
  Instrument ins{"TEST", {1, 2}, 1, {1, 1000}, {kNoLimit, kNoLimit, kNoLimit, kNoLimit}};
  MapBook book;
  RiskState risk;
  md::Publisher pub;
  Sequence seq = 0;

  template <class C>
  void run(const C& c) {
    std::vector<Event> out;
    lob::submit(book, risk, ins, c, seq, out);  // new order id, or the last id issued: seq
    for (const Event& e : out) pub.apply(e);
  }
  void submit(AccountId a, Side s, OrderType t, TimeInForce tif, PriceTicks p, Quantity q) {
    ++seq;
    run(NewOrder{seq, kT0, seq, a, s, t, tif, p, q});
  }
  void order(Side s, PriceTicks p, Quantity q) { submit(seq + 1, s, kLimit, kGtc, p, q); }
  // The account of a resting order, else 0: a cancel and an amend come from the owner.
  AccountId owner(OrderId id) const {
    const Order* o = book.find(id);
    return o ? o->account : 0;
  }
  void amend(OrderId id, PriceTicks p, Quantity q) {
    ++seq;
    run(AmendOrder{seq, kT0, owner(id), id, p, q});
  }
  void cancel(OrderId id) {
    ++seq;
    run(CancelOrder{seq, kT0, owner(id), id});
  }
};

md::Diff next(Venue& v) {
  const std::optional<md::Diff> d = v.pub.flush();
  CHECK(d);
  return *d;
}

// One publish batch: the client applies its diff, then equals a fresh snapshot, and that
// snapshot equals the book level by level, best prices and spread included.
std::optional<md::Diff> publish(Venue& v, md::Client& c) {
  const std::optional<md::Diff> d = v.pub.flush();
  if (d) {
    std::set<std::pair<Side, PriceTicks>> seen;  // coalesced: each level at most once
    for (const md::LevelUpdate& u : d->levels) CHECK(seen.insert({u.side, u.price}).second);
    CHECK(c.apply(*d));
  }
  const md::Snapshot fresh = v.pub.snapshot();
  CHECK(!c.stale() && c.sequence() == fresh.sequence && c.state() == fresh.state);
  for (const Side s : {kBuy, kSell}) {
    std::map<PriceTicks, Quantity> book;
    for (const LevelView& l : v.book.depth(s, std::numeric_limits<std::size_t>::max()))
      book[l.price] = l.quantity;
    CHECK(fresh.state.side(s) == book && fresh.state.best(s) == v.book.best(s));
  }
  const auto bid = v.book.best(kBuy), ask = v.book.best(kSell);
  CHECK(fresh.state.spread() == (bid && ask ? std::optional(*ask - *bid) : std::nullopt));
  return d;
}

// Clause 1: a lost diff is a gap. The client marks itself stale and applies nothing until a
// fresh snapshot; then it equals the publisher again and goes on with the next diff.
void gap_marks_stale_until_resnapshot() {
  Venue v;
  md::Client c;
  CHECK(c.stale());  // no state before its first snapshot
  c.apply(v.pub.snapshot());
  CHECK(!c.stale() && c.sequence() == 0);
  v.order(kSell, 101, 5);
  CHECK(c.apply(next(v)));  // diff 1
  v.order(kSell, 102, 4);
  const md::Diff lost = next(v);  // diff 2 never arrives
  v.order(kBuy, 101, 2);          // partial fill
  const md::Diff d3 = next(v);
  const md::State before = c.state();
  CHECK(!c.apply(d3) && c.stale());  // 3 after 1: gap
  v.cancel(2);
  const md::Diff d4 = next(v);
  CHECK(!c.apply(d4) && !c.apply(lost));  // dropped while stale, the lost one too
  CHECK(c.stale() && c.sequence() == 1 && c.state() == before);
  const md::Snapshot fresh = v.pub.snapshot();  // the resnapshot the stale client asks for
  c.apply(fresh);
  CHECK(!c.stale() && c.sequence() == 4 && c.state() == fresh.state);
  CHECK(c.state().asks == (std::map<PriceTicks, Quantity>{{101, 3}}));
  CHECK(!c.apply(d4) && !c.stale());  // already in the snapshot: dropped, not a gap
  v.order(kBuy, 100, 1);
  CHECK(c.apply(next(v)) && c.state() == v.pub.snapshot().state);
}

// Clause 2, named cases: partial fills, a cancel that empties a level (removed), amends in place,
// moved and crossing, an aggressor resting its remainder, a market order, coalescing.
void diffs_equal_fresh_snapshot() {
  Venue v;
  md::Client c;
  c.apply(v.pub.snapshot());
  v.order(kSell, 101, 5);  // id 1
  v.order(kSell, 101, 3);  // id 2
  v.order(kSell, 102, 4);  // id 3
  v.order(kBuy, 99, 6);    // id 4
  auto d = publish(v, c);  // ask 101 changed twice in the batch: one update, the latest total
  CHECK(d && d->levels == (Levels{{kBuy, 99, 6}, {kSell, 101, 8}, {kSell, 102, 4}}));
  CHECK(c.state().spread() == 2);
  v.order(kBuy, 101, 6);  // id 5: fills id 1 and 1 lot of id 2; nothing rests
  d = publish(v, c);      // bid 101 came and went within the batch: no update for it
  CHECK(d && d->levels == (Levels{{kSell, 101, 2}}));
  CHECK(d->trades == (Prints{{101, 5, kBuy}, {101, 1, kBuy}}));
  CHECK(c.state().tape == std::deque<md::TradePrint>(d->trades.begin(), d->trades.end()));
  v.cancel(2);  // the last order at ask 101
  d = publish(v, c);
  CHECK(d && d->levels == (Levels{{kSell, 101, 0}}) && !c.state().asks.contains(101));
  CHECK(c.state().best(kSell) == 102);
  v.amend(4, 99, 4);   // in place, smaller
  v.amend(4, 100, 4);  // moved up a tick
  d = publish(v, c);
  CHECK(d && d->levels == (Levels{{kBuy, 99, 0}, {kBuy, 100, 4}}));
  v.order(kBuy, 103, 7);  // id 9: takes ask 102 (4 lots), rests 3 at 103
  publish(v, c);
  CHECK(c.state().bids.at(103) == 3 && c.state().asks.empty() && !c.state().spread());
  v.order(kSell, 104, 5);  // id 10
  v.amend(10, 103, 5);     // crosses: trades 3 with id 9, rests 2 at 103
  publish(v, c);
  CHECK(c.state().asks == (std::map<PriceTicks, Quantity>{{103, 2}}));
  CHECK(c.state().best(kBuy) == 100 && c.state().spread() == 3);
  v.submit(99, kSell, kMarket, kIoc, 0, 10);  // takes bid 100 (4 lots); the rest is cancelled
  publish(v, c);
  CHECK(c.state().bids.empty() && c.state().tape.back() == (md::TradePrint{100, 4, kSell}));
  CHECK(!publish(v, c));  // nothing changed: no diff, no sequence used
}

// Clause 2, breadth: a seeded stream of new orders (limit and market, GTC and IOC, three
// accounts so STP happens), cancels and amends, published in batches of one or more commands.
void random_stream_diffs_equal_fresh_snapshot() {
  Venue v;
  md::Client c;
  c.apply(v.pub.snapshot());
  std::uint64_t x = 16;
  const auto rnd = [&x](std::uint64_t n) {
    x = x * 6364136223846793005u + 1442695040888963407u;
    return static_cast<std::int64_t>((x >> 33) % n);
  };
  for (int i = 0; i < 2000; ++i) {
    const std::int64_t op = rnd(10);
    const PriceTicks p = 95 + rnd(11);
    const Quantity q = 1 + rnd(10);
    const OrderId id = 1 + rnd(v.seq + 1);
    const AccountId a = 1 + rnd(3);
    const Side s = rnd(2) ? kBuy : kSell;
    if (op < 6) v.submit(a, s, op == 0 ? kMarket : kLimit, op == 1 ? kIoc : kGtc, p, q);
    else if (op < 8) v.cancel(id);
    else v.amend(id, p, q);
    if (rnd(3) == 0) publish(v, c);
  }
  publish(v, c);
  CHECK(c.state().tape.size() == md::kTapeLength);  // bounded: older prints dropped
}
}  // namespace

int main() {
  gap_marks_stale_until_resnapshot();
  diffs_equal_fresh_snapshot();
  random_stream_diffs_equal_fresh_snapshot();
  return 0;
}
