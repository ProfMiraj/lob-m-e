// T08 differential test: the seeded command streams of the property test (stream.hpp) go into the
// core (lob::submit over Book A) and into the reference matcher (reference.hpp, written from the
// design doc). After every command both must give the same events, every field, and the same
// resting orders on each side, in priority order. Trades are events, so they are compared too.
// T20: a second core, lob::submit over Book B (its band the instrument's), gets the same commands
// and is compared with the reference the same way, so A and B agree with each other too.
// T40: each seed also prints how many cancels and amends of a wrong account named a resting order.
// Usage: test_differential [commands [seed...]]. The ctest run is the default: 3000 commands for
// each of seeds 101 to 105; CI's property-long job runs 100000 per seed. A divergence prints its
// seed, command, first difference and replay command at once, then the stream shrunk by delta
// debugging to a short one that still diverges, and exits 1.
// Last, the shrinker's own test, the same for every command line: a bug injected in the reference
// must diverge, and shrink to at most 10 commands that still diverge.
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>
#include "books.hpp"
#include "check.hpp"
#include "lob/risk.hpp"
#include "reference.hpp"
#include "stream.hpp"
using namespace lob;
using std::to_string;
namespace {
// Limits that bind, so every risk check fires: over 9 lots, a notional over 900 (9 lots above 100
// ticks, or a 9-lot market order, priced at the band top), a worst-case position over 50, and a
// third new order of one account in one second (the stream sends 10 commands a second).
const Instrument kIns{"TEST", {1, 2}, 1, {90, 110}, {9, 50, 900, 2}};
constexpr TimestampNs kStepNs = 100'000'000;

// ---- Every field of an event, an order and a command, in readable form.
const char* name(Side s) { return s == Side::Buy ? "Buy" : "Sell"; }
const char* name(OrderType t) { return t == OrderType::Limit ? "Limit" : "Market"; }
const char* name(TimeInForce t) {
  return t == TimeInForce::GoodTillCancelled ? "GTC"
         : t == TimeInForce::ImmediateOrCancel ? "IOC"
                                               : "FOK";
}
template <std::size_t N, class E>
std::string name(const char* const (&names)[N], E e) {
  const auto i = static_cast<std::size_t>(e);
  return i < N ? names[i] : "?" + to_string(i);
}
std::string name(RejectReason r) {
  static constexpr const char* kNames[] = {
      "none",          "InvalidTick",     "InvalidQuantity",       "InvalidInstrument",
      "DuplicateClientOrderId", "UnknownOrder", "AlreadyTerminal", "RiskLimit",
      "PriceCollar",   "SelfTradePrevention", "MarketHalted",      "Overload",
      "SequenceError", "InvalidState",    "UnsupportedTimeInForce"};
  return name(kNames, r);
}
std::string name(OrderState s) {
  static constexpr const char* kNames[] = {"Received",  "Accepted", "PartiallyFilled", "Filled",
                                           "Cancelled", "Rejected", "Expired"};
  return name(kNames, s);
}
std::string describe(const EventHeader& h) {
  return "[v" + to_string(h.schema_version) + " seq " + to_string(h.sequence) + " t " +
         to_string(h.ingress_ns) + "]";
}
std::string describe(const Order& o) {
  return "order " + to_string(o.id) + " client " + to_string(o.client_id) + " account " +
         to_string(o.account) + " " + name(o.side) + " " + name(o.type) + " " + name(o.tif) +
         " price " + to_string(o.price) + " qty " + to_string(o.quantity) + " remaining " +
         to_string(o.remaining) + " seq " + to_string(o.sequence) + " t " +
         to_string(o.ingress_ns) + " " + name(o.state);
}
std::string describe(const OrderAccepted& x) {
  return "Accepted " + describe(x.header) + " " + describe(x.order);
}
std::string describe(const OrderRejected& x) {
  return "Rejected " + describe(x.header) + " order " + to_string(x.order_id) + " client " +
         to_string(x.client_id) + " account " + to_string(x.account) + " " + name(x.reason);
}
std::string describe(const Trade& x) {
  return "Trade " + describe(x.header) + " aggressor " + to_string(x.aggressor_id) + " resting " +
         to_string(x.resting_id) + " " + name(x.aggressor_side) + " price " + to_string(x.price) +
         " qty " + to_string(x.quantity) + " remaining " + to_string(x.aggressor_remaining) +
         " / " + to_string(x.resting_remaining);
}
std::string describe(const OrderCancelled& x) {
  return "Cancelled " + describe(x.header) + " order " + to_string(x.order_id) + " remaining " +
         to_string(x.remaining) + " " + name(x.reason);
}
std::string describe(const OrderAmended& x) {
  return "Amended " + describe(x.header) + " order " + to_string(x.order_id) + " price " +
         to_string(x.price) + " qty " + to_string(x.quantity) + " remaining " +
         to_string(x.remaining);
}
std::string describe(const OrderExpired& x) {
  return "Expired " + describe(x.header) + " order " + to_string(x.order_id) + " remaining " +
         to_string(x.remaining);
}
std::string describe(const Event& e) {
  return std::visit([](const auto& x) { return describe(x); }, e);
}
// `id`: the id a NewOrder gets in the stream printed.
std::string describe(const Command& c, OrderId id) {
  if (const auto* x = std::get_if<NewOrder>(&c))
    return "seq " + to_string(x->sequence) + " t " + to_string(x->ingress_ns) + ": new order " +
           to_string(id) + " client " + to_string(x->client_id) + " account " +
           to_string(x->account) + " " + name(x->side) + " " + name(x->type) + " " +
           name(x->tif) + " price " + to_string(x->price) + " qty " + to_string(x->quantity);
  if (const auto* x = std::get_if<CancelOrder>(&c))
    return "seq " + to_string(x->sequence) + " t " + to_string(x->ingress_ns) + ": cancel order " +
           to_string(x->order_id) + " account " + to_string(x->account);
  const auto& x = std::get<AmendOrder>(c);
  return "seq " + to_string(x.sequence) + " t " + to_string(x.ingress_ns) + ": amend order " +
         to_string(x.order_id) + " account " + to_string(x.account) + " to price " +
         to_string(x.price) + " qty " + to_string(x.quantity);
}

// The first item where the two lists differ, "" if none. The values decide, not their text: a
// field that describe() misses still counts. `book`: which core's list `core` is.
template <class T>
std::string diff(const char* book, const std::string& what, const std::vector<T>& core,
                 const std::vector<T>& ref) {
  for (std::size_t i = 0; i < std::max(core.size(), ref.size()); ++i) {
    if (i < core.size() && i < ref.size() && core[i] == ref[i]) continue;
    const std::string a = i < core.size() ? describe(core[i]) : "(none)";
    const std::string b = i < ref.size() ? describe(ref[i]) : "(none)";
    return book + (" " + what) + " " + to_string(i) + "\n    core:      " + a +
           "\n    reference: " + b +
           (a == b ? "\n    (they differ in a field that describe() does not print)" : "");
  }
  return "";
}

// One core: lob::submit over book B with its own risk state.
template <class B>
struct Core {
  B book = test::make_book<B>(kIns.band);
  RiskState risk;
  std::vector<Event> out;  // the events of the last command
  // Applies c; returns the first difference from the reference's events and book, "" if none.
  std::string step(const Command& c, OrderId last_id, const std::vector<Event>& ref_out,
                   const test::Reference& ref) {
    out.clear();
    std::visit([&](const auto& x) { submit(book, risk, kIns, x, last_id, out); }, c);
    std::string d = diff(test::book_name<B>(), "event", out, ref_out);
    for (const Side s : {Side::Buy, Side::Sell})
      if (d.empty())
        d = diff(test::book_name<B>(), std::string("book ") + name(s) + " order", book.orders(s),
                 ref.orders(s));
    return d;
  }
};

// The two cores and the reference, fed the same commands.
struct Engines {
  explicit Engines(bool bug) : ref(kIns, bug) {}
  Core<MapBook> a;
  Core<ArrayBook> b;
  OrderId last_id = 0;
  test::Reference ref;
  // Applies c to all three; returns the first difference of a core from the reference, "" if
  // both agree with it.
  std::string step(const Command& c) {
    last_id += std::holds_alternative<NewOrder>(c);  // a NewOrder gets the next id
    const std::vector<Event> ref_out = ref.apply(c);
    std::string d = a.step(c, last_id, ref_out, ref);
    if (d.empty()) d = b.step(c, last_id, ref_out, ref);
    return d;
  }
};

struct Divergence {
  std::size_t at;  // index of the command after which they differ
  std::string what;
};
std::optional<Divergence> diverge(const std::vector<Command>& cmds, bool bug) {
  Engines e(bug);
  for (std::size_t i = 0; i < cmds.size(); ++i)
    if (std::string d = e.step(cmds[i]); !d.empty()) return Divergence{i, d};
  return std::nullopt;
}

struct Stats {
  std::uint64_t events = 0, trades = 0, stp = 0, rejects = 0, risk_limit = 0;
  // Of a wrong account, for an order that rests: the commands that the owner check refuses.
  std::uint64_t wrong_cancels = 0, wrong_amends = 0;
  std::size_t resting = 0;
};
struct Run {
  std::vector<Command> cmds;  // up to the divergence, if there is one
  std::optional<Divergence> divergence;
  Stats st;
};
// The seed's stream, checked as it is generated (targets come from the core's book).
Run run(std::uint64_t seed, std::uint64_t commands, bool bug) {
  test::Stream stream(seed, kStepNs);
  Engines e(bug);
  Run r;
  for (Sequence seq = 1; seq <= commands; ++seq) {
    r.cmds.push_back(stream.next(seq, e.a.book));
    const auto wrong = [&](const auto* x) {
      const Order* o = x ? e.a.book.find(x->order_id) : nullptr;
      return o && o->account != x->account;
    };
    r.st.wrong_cancels += wrong(std::get_if<CancelOrder>(&r.cmds.back()));
    r.st.wrong_amends += wrong(std::get_if<AmendOrder>(&r.cmds.back()));
    if (std::string d = e.step(r.cmds.back()); !d.empty()) {
      r.divergence = Divergence{r.cmds.size() - 1, d};
      return r;
    }
    for (const Event& ev : e.a.out) {
      ++r.st.events;
      r.st.trades += std::holds_alternative<Trade>(ev);
      if (const auto* x = std::get_if<OrderRejected>(&ev)) {
        ++r.st.rejects;
        r.st.risk_limit += x->reason == RejectReason::RiskLimit;
      }
      if (const auto* x = std::get_if<OrderCancelled>(&ev))
        r.st.stp += x->reason == RejectReason::SelfTradePrevention;
    }
  }
  r.st.resting = e.a.book.size();
  CHECK(e.b.book.size() == r.st.resting);
  return r;
}

// cmds without commands i..j-1. Ids are issued densely, so the later cancels and amends are
// renumbered to keep their targets: an id above the cut's new orders moves down by their count,
// and the id of a new order cut away becomes 0 (unknown).
std::vector<Command> cut(const std::vector<Command>& cmds, std::size_t i, std::size_t j) {
  const auto news = [&](std::size_t from, std::size_t to) {
    return static_cast<OrderId>(std::count_if(cmds.begin() + static_cast<std::ptrdiff_t>(from),
                                              cmds.begin() + static_cast<std::ptrdiff_t>(to),
                                              [](const Command& c) {
                                                return std::holds_alternative<NewOrder>(c);
                                              }));
  };
  const OrderId kept = news(0, i), gone = news(i, j);  // ids kept+1..kept+gone are cut away
  std::vector<Command> out(cmds.begin(), cmds.begin() + static_cast<std::ptrdiff_t>(i));
  for (std::size_t k = j; k < cmds.size(); ++k) {
    Command c = cmds[k];
    std::visit(
        [&](auto& x) {
          if constexpr (!std::is_same_v<std::decay_t<decltype(x)>, NewOrder>)
            x.order_id = x.order_id > kept + gone ? x.order_id - gone
                         : x.order_id > kept      ? 0
                                                  : x.order_id;
        },
        c);
    out.push_back(c);
  }
  return out;
}

// Delta debugging: drops chunks of commands, halving the chunk down to single commands, while the
// stream still diverges (each kept cut also drops what follows its new divergence), and stops when
// no single command can go. shortcut: quadratic in the stream's length at worst, fine for a
// divergence within thousands of commands; cap the trials if a long-run divergence makes it slow.
std::vector<Command> shrink(std::vector<Command> cmds, bool bug) {
  for (std::size_t chunk = std::max<std::size_t>(cmds.size() / 2, 1);;) {
    bool shrunk = false;
    for (std::size_t i = 0; i < cmds.size();) {
      std::vector<Command> trial = cut(cmds, i, std::min(i + chunk, cmds.size()));
      if (const auto d = diverge(trial, bug)) {
        trial.resize(d->at + 1);
        cmds = std::move(trial);
        shrunk = true;
      } else {
        i += chunk;
      }
    }
    if (chunk == 1 && !shrunk) return cmds;
    chunk = std::max<std::size_t>(chunk / 2, 1);
  }
}

void print_divergence(std::FILE* f, std::uint64_t seed, const Divergence& d) {
  std::fprintf(f, "DIVERGED seed %" PRIu64 " command %zu: %s\n", seed, d.at + 1, d.what.c_str());
}

// The shrunk stream: each command keeps its sequence, which is its place in the original stream,
// and new orders show the id they get in the shrunk stream.
void print_minimal(std::FILE* f, const std::vector<Command>& small, bool bug) {
  const auto s = diverge(small, bug);
  std::fprintf(f, "minimal stream: %zu commands; it diverges at its command %zu: %s\n",
               small.size(), s ? s->at + 1 : 0, s ? s->what.c_str() : "(no longer diverges)");
  OrderId id = 0;
  for (const Command& c : small)
    std::fprintf(f, "  %s\n", describe(c, id += std::holds_alternative<NewOrder>(c)).c_str());
}
}  // namespace

int main(int argc, char** argv) {
  const std::uint64_t commands = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 3000;
  std::vector<std::uint64_t> seeds{101, 102, 103, 104, 105};
  if (argc > 2) seeds.assign(argc - 2, 0);
  for (int i = 2; i < argc; ++i) seeds[i - 2] = std::strtoull(argv[i], nullptr, 10);
  CHECK(commands > 0);
  // Clause 1: zero divergence on the seed set.
  for (const std::uint64_t seed : seeds) {
    const Run r = run(seed, commands, false);
    if (r.divergence) {
      print_divergence(stderr, seed, *r.divergence);
      std::fprintf(stderr, "replay: test_differential %" PRIu64 " %" PRIu64 "\n", commands, seed);
      std::fflush(nullptr);  // the shrink of a deep divergence can outlast CI's timeout
      print_minimal(stderr, shrink(r.cmds, false), false);
      return 1;
    }
    std::printf("seed %" PRIu64 ": %" PRIu64 " commands, %" PRIu64 " events, %" PRIu64
                " trades, %" PRIu64 " STP cancels, %" PRIu64 " rejects (%" PRIu64
                " RiskLimit), %zu resting, %" PRIu64 " cancels and %" PRIu64
                " amends of a wrong account for a resting order: core on Book A, core on Book B "
                "and reference agree after every command\n",
                seed, commands, r.st.events, r.st.trades, r.st.stp, r.st.rejects, r.st.risk_limit,
                r.st.resting, r.st.wrong_cancels, r.st.wrong_amends);
    // Without them, the seed says nothing about the owner check. A short run can have none.
    if (argc == 1) CHECK(r.st.wrong_cancels > 0 && r.st.wrong_amends > 0);
  }
  // Clause 2: with a bug injected in the reference (an amend to a smaller quantity at the same
  // price loses its place), the stream diverges and shrinks to at most 10 commands that still
  // diverge; the bug-free reference agrees with the core on them, so the bug is why. The seed and
  // the size are fixed: the bug first shows at command 79, which a short run does not reach.
  constexpr std::uint64_t kBugSeed = 101;
  const Run r = run(kBugSeed, 3000, true);
  CHECK(r.divergence);
  const std::vector<Command> small = shrink(r.cmds, true);
  CHECK(small.size() <= 10);
  CHECK(diverge(small, true));
  CHECK(!diverge(small, false));
  std::printf("shrinker self-test, with a bug injected in the reference:\n");
  print_divergence(stdout, kBugSeed, *r.divergence);
  print_minimal(stdout, small, true);
  return 0;
}
