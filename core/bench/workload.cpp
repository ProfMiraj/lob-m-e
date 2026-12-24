// T18 seeded workload generator. The stream depends only on (mix, seed, n), never on matching
// results, so its hash is the identity of the workload.
#include <algorithm>
#include <limits>
#include <random>
#include <type_traits>
#include "bench/bench.hpp"
namespace lob::bench {
Instrument instrument() {
  constexpr std::int64_t kNoLimit = std::numeric_limits<std::int64_t>::max();
  return {"BENCH", {1, 2}, 1, {1, 1'000'000}, {kNoLimit, kNoLimit, kNoLimit, kNoLimit}};
}

const Mix* find_mix(std::string_view name) {
  const auto it = std::find_if(kMixes.begin(), kMixes.end(),
                               [&](const Mix& m) { return m.name == name; });
  return it == kMixes.end() ? nullptr : &*it;
}

// New orders: side and account uniform; price 1..kLevels ticks from kMid, on the near side
// (passive) or through it (crossing); client id = order id, so the gateway sees no duplicate.
// Cancels and amends name, with its owner's account, one of the newest kWindow limit orders
// this stream has not cancelled. Some have filled since, and the core rejects those, as it would
// a client racing a fill. Half the amends keep the price; the rest move to a fresh passive price.
std::vector<Command> generate(const Mix& m, std::uint64_t seed, std::size_t n) {
  std::mt19937_64 rng(seed);  // its output is fixed by the standard; std distributions are not
  const auto pick = [&](std::uint64_t k) { return rng() % k; };
  struct Open {
    OrderId id;
    AccountId account;
    Side side;
    PriceTicks price;
  };
  std::vector<Open> open;  // newest at the back; a cancel swaps the back into its slot
  OrderId last_id = 0;     // ids are issued densely, one per NewOrder
  std::vector<Command> out;
  out.reserve(n);
  for (Sequence seq = 1; seq <= n; ++seq) {
    const auto roll = static_cast<int>(pick(100));
    const auto lots = static_cast<Quantity>(1 + pick(kMaxLots));
    const auto off = static_cast<PriceTicks>(1 + pick(kLevels));
    if (roll < m.new_pct || open.empty()) {
      const Side side = pick(2) ? Side::Buy : Side::Sell;
      const bool market = static_cast<int>(pick(100)) < m.market_pct;
      const bool cross = static_cast<int>(pick(100)) < m.cross_pct;
      const PriceTicks price = kMid + ((side == Side::Buy) == cross ? off : -off);
      const AccountId account = 1 + pick(kAccounts);
      ++last_id;
      if (!market) open.push_back({last_id, account, side, price});
      out.push_back(NewOrder{seq, 0, last_id, account, side,
                             market ? OrderType::Market : OrderType::Limit,
                             market ? TimeInForce::ImmediateOrCancel
                                    : TimeInForce::GoodTillCancelled,
                             market ? 0 : price, lots});
    } else {
      Open& o = open[open.size() - 1 - pick(std::min<std::uint64_t>(open.size(), kWindow))];
      if (roll < m.new_pct + m.cancel_pct) {
        out.push_back(CancelOrder{seq, 0, o.account, o.id});
        o = open.back();
        open.pop_back();
      } else {
        if (pick(2)) o.price = kMid + (o.side == Side::Buy ? -off : off);
        out.push_back(AmendOrder{seq, 0, o.account, o.id, o.price, lots});
      }
    }
  }
  return out;
}

std::uint64_t stream_hash(std::span<const Command> commands) {
  std::uint64_t h = 14695981039346656037ull;  // FNV-1a 64
  const auto add = [&](auto field) {
    const auto v = static_cast<std::uint64_t>(field);
    for (int i = 0; i < 64; i += 8) h = (h ^ ((v >> i) & 0xff)) * 1099511628211ull;
  };
  for (const Command& c : commands) {
    add(c.index());
    std::visit(
        [&](const auto& x) {
          using T = std::decay_t<decltype(x)>;
          add(x.sequence);
          add(x.account);
          if constexpr (std::is_same_v<T, NewOrder>) {
            add(x.client_id);
            add(x.side);
            add(x.type);
            add(x.tif);
          } else {
            add(x.order_id);
          }
          if constexpr (!std::is_same_v<T, CancelOrder>) {
            add(x.price);
            add(x.quantity);
          }
        },
        c);
  }
  return h;
}
}  // namespace lob::bench
