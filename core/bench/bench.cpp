// T18 benchmark runner: repetitions, the two latency paths, environment capture, JSON.
// A benchmark never runs with the T07 invariant checker on: it would time the checker.
#if defined(LOB_INVARIANTS) && LOB_INVARIANTS != 0
#error "lob_bench must build without LOB_INVARIANTS (CMake sets it on test_*.cpp targets only)"
#endif
#include "bench/bench.hpp"
#include <sys/utsname.h>
#include <unistd.h>
#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include "engine/engine.hpp"
#include "gateway/price_convert.hpp"
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif
namespace lob::bench {
namespace {
namespace fs = std::filesystem;
std::int64_t now_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
// No latency below this is real: e.g. Apple silicon's steady_clock steps 41.67 ns at a time.
std::int64_t clock_resolution_ns() {
  std::int64_t best = INT64_MAX;
  for (int i = 0; i < 1000; ++i) {
    const std::int64_t a = now_ns();
    std::int64_t b = now_ns();
    while (b == a) b = now_ns();
    best = std::min(best, b - a);
  }
  return best;
}
std::uint64_t per_second(std::size_t commands, std::int64_t elapsed_ns) {
  return elapsed_ns > 0 ? commands * 1'000'000'000ull / static_cast<std::uint64_t>(elapsed_ns) : 0;
}

// Core: lob::submit on a fresh book of the Engine's type, one command at a time on this thread. Ids
// as the Engine issues them: the next one for each NewOrder, rejected or not.
Rep run_core(const std::vector<Command>& commands, Counts& counts) {
  const Instrument ins = instrument();
  engine::Book book = engine::make_book(ins);
  RiskState risk;
  OrderId last_id = 0;
  std::vector<Event> out;
  out.reserve(64);
  Rep rep{std::vector<std::int64_t>(commands.size()), 0};
  const std::int64_t start = now_ns();
  for (std::size_t i = 0; i < commands.size(); ++i) {
    out.clear();
    const std::int64_t t0 = now_ns();
    std::visit(
        [&](const auto& c) {
          if constexpr (std::is_same_v<std::decay_t<decltype(c)>, NewOrder>) ++last_id;
          submit(book, risk, ins, c, last_id, out);
        },
        commands[i]);
    rep.latency_ns[i] = now_ns() - t0;
    counts.events += out.size();
    for (const Event& e : out) {
      counts.trades += std::holds_alternative<Trade>(e);
      counts.rejects += std::holds_alternative<OrderRejected>(e);
    }
  }
  rep.elapsed_ns = now_ns() - start;
  return rep;
}

// End to end: this thread is the gateway's producer; the Engine's thread matches, logs, commits
// and reports. A command's clock starts just before the Gateway::submit that puts it in the ring
// (paced: at its due time, so a late producer counts against it) and stops at its first report.
// sent[] is written before the ring push that publishes the command (release), so the matching
// thread reads it after its pop (acquire) without a race; done[] is read only after stop().
Rep run_e2e(const std::vector<Command>& commands, const std::vector<std::string>& prices,
            const fs::path& file, std::uint64_t rate, Counts& counts) {
  const Instrument ins = instrument();
  const std::size_t n = commands.size();
  std::vector<std::int64_t> sent(n + 1), done(n + 1);  // by sequence
  std::uint64_t reports = 0, rejected = 0, fills = 0;
  auto ring = std::make_unique<gateway::CommandRing>();  // slots are inline: heap, not stack
  gateway::Gateway gw(ins, *ring);
  fs::remove(file);
  engine::Engine eng(ins, *ring, file, [&](const engine::ExecutionReport& r) {
    if (done[r.sequence] == 0) done[r.sequence] = now_ns();
    ++reports;
    rejected += r.kind == engine::ReportKind::Rejected;
    fills += r.kind == engine::ReportKind::Fill;
  });
  const std::int64_t start = now_ns();
  for (std::size_t i = 0; i < n; ++i) {
    if (rate) {
      const std::int64_t due = start + static_cast<std::int64_t>(i * 1'000'000'000ull / rate);
      while (now_ns() < due) {
      }
      sent[i + 1] = due;
    }
    std::optional<RejectReason> why;
    do {
      if (!rate) sent[i + 1] = now_ns();
      why = std::visit(
          [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, NewOrder>)
              return gw.submit(gateway::NewOrderRequest{ins.symbol, c.account, c.client_id,
                                                        c.side, c.type, c.tif, prices[i],
                                                        c.quantity});
            else if constexpr (std::is_same_v<T, CancelOrder>)
              return gw.submit(gateway::CancelRequest{ins.symbol, c.account, c.order_id});
            else
              return gw.submit(
                  gateway::AmendRequest{ins.symbol, c.account, c.order_id, prices[i], c.quantity});
          },
          commands[i]);
    } while (why == RejectReason::Overload);  // the ring is full: the engine is behind
    if (why)
      throw std::runtime_error("gateway rejected generated command " + std::to_string(i + 1));
  }
  eng.stop();
  const std::uint64_t records = eventlog::scan(file).records;
  fs::remove(file);
  Rep rep{std::vector<std::int64_t>(n), done[n] - sent[1]};
  for (std::size_t s = 1; s <= n; ++s) {
    if (done[s] == 0) throw std::runtime_error("no report for command " + std::to_string(s));
    rep.latency_ns[s - 1] = done[s] - sent[s];
  }
  // The same commands through the same submit: the Engine must match the core run exactly.
  if (records != counts.events || reports != counts.events + counts.trades ||
      rejected != counts.rejects || fills != 2 * counts.trades)
    throw std::runtime_error("end-to-end run diverged from the core run");
  counts.reports = reports;
  return rep;
}

std::string cpu_model() {
#ifdef __APPLE__
  char name[256] = {};
  std::size_t size = sizeof name;
  if (::sysctlbyname("machdep.cpu.brand_string", name, &size, nullptr, 0) == 0 && name[0])
    return name;
#endif
  std::ifstream in("/proc/cpuinfo");
  std::string line, part;
  while (std::getline(in, line)) {
    const auto colon = line.find(':');
    if (colon == std::string::npos || colon + 2 > line.size()) continue;
    if (line.starts_with("model name")) return line.substr(colon + 2);
    if (line.starts_with("CPU part") && part.empty())
      part = "arm CPU part " + line.substr(colon + 2);
  }
  return part.empty() ? "unknown" : part;  // arm64 Linux has no model name line
}
std::string os_name() {
  utsname u{};
  if (::uname(&u) != 0) return "unknown";
  return std::string(u.sysname) + " " + u.release + " " + u.machine;
}
std::string utc_now() {
  const std::time_t t = std::time(nullptr);
  std::tm tm{};
  char text[32];
  ::gmtime_r(&t, &tm);
  std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%SZ", &tm);
  return text;
}
std::string hex(std::uint64_t v) {
  char text[24];
  std::snprintf(text, sizeof text, "0x%016" PRIx64, v);
  return text;
}
std::string quote(std::string_view s) {
  std::string out = "\"";
  for (const char c : s) {
    if (static_cast<unsigned char>(c) < 0x20) {
      char esc[8];
      std::snprintf(esc, sizeof esc, "\\u%04x", static_cast<unsigned>(c));
      out += esc;
      continue;
    }
    if (c == '"' || c == '\\') out += '\\';
    out += c;
  }
  return out + "\"";
}
std::string or_none(std::string_view s) { return s.empty() ? "(none)" : std::string(s); }

// The name comes from the book that the Engine holds, and the core run must use the same type.
static_assert(std::is_same_v<engine::Engine::Book, engine::Book>);
constexpr const char* kBook =
    std::is_same_v<engine::Engine::Book, ArrayBook> ? "Book B ArrayBook" : "Book A MapBook";
const std::string kCoreDefinition =
    std::string("lob::submit (risk checks, match, ") + kBook +
    ") for one command on one thread; no ring, no log; includes one steady_clock read";
constexpr const char* kEndToEndDefinition =
    "Gateway::submit into the SPSC ring, to the first ExecutionReport for that command, released "
    "by the Engine after its event log commit (fsync); rate 0 includes time queued in the ring";

struct Pooled {
  Percentiles p;
  std::size_t samples;
  std::uint64_t per_second;
};
Pooled pool(const std::vector<Rep>& reps) {
  std::vector<std::int64_t> all;
  std::int64_t elapsed = 0;
  for (const Rep& r : reps) {
    all.insert(all.end(), r.latency_ns.begin(), r.latency_ns.end());
    elapsed += r.elapsed_ns;
  }
  return {percentiles(all), all.size(), per_second(all.size(), elapsed)};
}
std::string fields(const Percentiles& p, const char* sep) {
  return "\"p50_ns\": " + std::to_string(p.p50) + sep + "\"p90_ns\": " + std::to_string(p.p90) +
         sep + "\"p99_ns\": " + std::to_string(p.p99) + sep + "\"p99_9_ns\": " +
         std::to_string(p.p99_9) + sep + "\"max_ns\": " + std::to_string(p.max);
}
// One latency section: percentiles pooled over every measured repetition, then each one's.
std::string section(std::string_view definition, const std::vector<Rep>& reps) {
  const Pooled all = pool(reps);
  std::string out = "{\n    \"definition\": " + quote(definition) + ",\n    \"samples\": " +
                    std::to_string(all.samples) + ",\n    " + fields(all.p, ",\n    ") +
                    ",\n    \"throughput_cmds_per_s\": " + std::to_string(all.per_second) +
                    ",\n    \"per_rep\": [";
  for (std::size_t i = 0; i < reps.size(); ++i) {
    const Rep& r = reps[i];
    out += std::string(i ? "," : "") + "\n      {" + fields(percentiles(r.latency_ns), ", ") +
           ", \"elapsed_ns\": " + std::to_string(r.elapsed_ns) + ", \"throughput_cmds_per_s\": " +
           std::to_string(per_second(r.latency_ns.size(), r.elapsed_ns)) + "}";
  }
  return out + "\n    ]\n  }";
}
}  // namespace

Percentiles percentiles(std::vector<std::int64_t> v) {
  if (v.empty()) throw std::invalid_argument("percentiles of no samples");
  std::sort(v.begin(), v.end());
  const auto at = [&](std::uint64_t num, std::uint64_t den) {  // rank = ceil(n * num / den)
    return v[std::max<std::uint64_t>((v.size() * num + den - 1) / den, 1) - 1];
  };
  return {at(50, 100), at(90, 100), at(99, 100), at(999, 1000), v.back()};
}

Result run(const Config& config) {
  const Mix* mix = find_mix(config.mix);
  if (!mix) throw std::invalid_argument("unknown mix: " + config.mix);
  if (config.commands == 0 || config.reps < 1 || config.warmup < 0)
    throw std::invalid_argument("commands and reps must be at least 1, warmup at least 0");
  Result r{config, *mix, 0, {}, {}, {}, utc_now(), clock_resolution_ns()};
  r.config.log_dir =
      fs::absolute(config.log_dir.empty() ? eventlog::default_dir() : config.log_dir);
  const std::vector<Command> commands = generate(*mix, config.seed, config.commands);
  r.stream_hash = stream_hash(commands);
  // The client's decimal text, made before any clock starts; the gateway parses it back.
  const TickSize tick = instrument().tick;
  std::vector<std::string> prices(commands.size());
  for (std::size_t i = 0; i < commands.size(); ++i) {
    if (const auto* a = std::get_if<AmendOrder>(&commands[i]))
      prices[i] = gateway::to_decimal(a->price, tick);
    else if (const auto* o = std::get_if<NewOrder>(&commands[i]); o && o->type == OrderType::Limit)
      prices[i] = gateway::to_decimal(o->price, tick);
  }
  const fs::path file = r.config.log_dir / ("lob-bench-" + std::to_string(::getpid()) + ".log");
  for (int i = 0; i < config.warmup + config.reps; ++i) {
    Counts counts{};
    Rep core = run_core(commands, counts);
    Rep e2e = run_e2e(commands, prices, file, config.rate, counts);
    if (i == 0) r.counts = counts;
    if (counts != r.counts)
      throw std::runtime_error("repetition " + std::to_string(i) + " counts differ from the first");
    if (i < config.warmup) continue;
    r.core.push_back(std::move(core));
    r.end_to_end.push_back(std::move(e2e));
  }
  return r;
}

std::string to_json(const Result& r) {
  const Config& c = r.config;
  const auto num = [](auto v) { return std::to_string(v); };
  const std::pair<const char*, std::string> method[] = {
      {"book", quote(kBook)},
      {"mix", quote(r.mix.name)},
      {"seed", num(c.seed)},
      {"commands", num(c.commands)},
      {"warmup", num(c.warmup)},
      {"reps", num(c.reps)},
      {"rate_cmds_per_s", num(c.rate)},
      {"new_pct", num(r.mix.new_pct)},
      {"cancel_pct", num(r.mix.cancel_pct)},
      {"amend_pct", num(100 - r.mix.new_pct - r.mix.cancel_pct)},
      {"cross_pct", num(r.mix.cross_pct)},
      {"market_pct", num(r.mix.market_pct)},
      {"price_levels", num(kLevels)},
      {"accounts", num(kAccounts)},
      {"target_window", num(kWindow)},
      {"max_lots", num(kMaxLots)},
      {"symbols", num(1)},
      {"stream_hash", quote(hex(r.stream_hash))},
      {"clock", quote("std::chrono::steady_clock, integer nanoseconds")},
      {"clock_resolution_ns", num(r.clock_resolution_ns)},
      {"percentiles",
       quote("exact: nearest rank over the sorted samples of all measured repetitions; per_rep "
             "the same for each")},
      {"cpu", quote(cpu_model())},
      {"cores", num(std::thread::hardware_concurrency())},
      {"os", quote(os_name())},
      {"compiler", quote(LOB_COMPILER)},
      {"build_type", quote(or_none(LOB_BUILD_TYPE))},
      {"flags", quote(or_none(LOB_FLAGS))},
      {"git_sha", quote(LOB_GIT_SHA)},
      {"invariants", "false"},  // the #error at the top of this file makes it so
      {"log_fsync", quote("fsync(2) per group commit: eventlog::Writer::commit, one per engine "
                          "batch")},
      {"log_dir", quote(c.log_dir.string())},
      {"pinning", quote("none: threads not pinned, CPU governor as found")},
      {"started_utc", quote(r.started_utc)},
  };
  std::string out = "{\n  \"schema\": \"lob-bench/1\",\n  \"method\": {";
  for (std::size_t i = 0; i < std::size(method); ++i)
    out += std::string(i ? "," : "") + "\n    \"" + method[i].first + "\": " + method[i].second;
  return out + "\n  },\n  \"counts\": {\"commands\": " + num(c.commands) +
         ", \"events\": " + num(r.counts.events) + ", \"trades\": " + num(r.counts.trades) +
         ", \"rejects\": " + num(r.counts.rejects) + ", \"reports\": " + num(r.counts.reports) +
         "},\n  \"reproducible\": " +
         quote("the stream hash and counts repeat for the same seed, mix and commands; "
               "latencies differ run to run") +
         ",\n  \"core\": " + section(kCoreDefinition, r.core) +
         ",\n  \"end_to_end\": " + section(kEndToEndDefinition, r.end_to_end) + "\n}\n";
}

std::string summary(const Result& r) {
  const Config& c = r.config;
  const auto line = [](const char* name, const std::vector<Rep>& reps) {
    const Pooled all = pool(reps);
    char text[256];
    std::snprintf(text, sizeof text,
                  "%-10s p50 %" PRId64 " ns, p90 %" PRId64 ", p99 %" PRId64 ", p99.9 %" PRId64
                  ", max %" PRId64 "; %" PRIu64 " commands/s\n",
                  name, all.p.p50, all.p.p90, all.p.p99, all.p.p99_9, all.p.max, all.per_second);
    return std::string(text);
  };
  return "lob_bench: " + std::string(kBook) + ", mix " + std::string(r.mix.name) + ", seed " +
         std::to_string(c.seed) + ", " + std::to_string(c.commands) + " commands x " +
         std::to_string(c.reps) + " reps (warmup " + std::to_string(c.warmup) + "), rate " +
         (c.rate ? std::to_string(c.rate) + " commands/s" : std::string("unpaced")) + "\n" +
         "host: " + cpu_model() + ", " + std::to_string(std::thread::hardware_concurrency()) +
         " cores, " + os_name() + "; " + LOB_COMPILER + " " + or_none(LOB_BUILD_TYPE) + " [" +
         or_none(LOB_FLAGS) + "]; git " + LOB_GIT_SHA + "\n" +
         "log: fsync per group commit in " + c.log_dir.string() + "\n" + "stream " +
         hex(r.stream_hash) + ": " + std::to_string(r.counts.events) + " events, " +
         std::to_string(r.counts.trades) + " trades, " + std::to_string(r.counts.rejects) +
         " rejects, " + std::to_string(r.counts.reports) + " reports in every rep\n" +
         line("core", r.core) + line("end_to_end", r.end_to_end) +
         "Latencies differ run to run; the stream hash and counts repeat for the same seed, mix "
         "and commands.\n";
}
}  // namespace lob::bench
