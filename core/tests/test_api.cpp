// T17 part 1: the API edge (core/src/api) called in process: no sockets. "Clause 1" is issue #17's
// first acceptance criterion (contract documented with examples): every example in docs/api.md
// runs here against a real engine. Clause 2 (health and metrics under load) needs the server:
// part 2. Log files live in one temp directory, removed at exit.
#include <unistd.h>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>
#include "api/api.hpp"
#include "check.hpp"
#include "log/recovery.hpp"
#include "prom_text.hpp"
#include "seeded_workload.hpp"
using namespace lob;
namespace fs = std::filesystem;
namespace prom = lob::test::prom;
namespace {
struct TempDir {
  fs::path path = fs::temp_directory_path() / ("lob-api-" + std::to_string(::getpid()));
  TempDir() {
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
} tmp;

// The instrument lob_core runs (core/src/main.cpp); docs/api.md's examples assume it.
Instrument demo() {
  return {"DEMO", {1, 2}, 1, {1, 1'000'000}, {10'000, 100'000, 10'000'000'000, 1'000}};
}

// Recovery, ring, metrics, read model, engine and API, wired as lob_core wires them: a second Venue
// of the same name is a restart on the first one's log. Destroyed in reverse: the engine drains into the
// model before the model goes.
struct Venue {
  fs::path log;
  recovery::Recovered recovered = recovery::recover(log, {});
  std::unique_ptr<gateway::CommandRing> ring = std::make_unique<gateway::CommandRing>();
  api::ReadModel model{recovered.state, recovered.last_trades};
  metrics::Metrics counters;
  engine::Engine engine{demo(), *ring, log,
                        [this](const engine::ExecutionReport& r) {
                          counters.on_report(r);
                          model.on_report(r);
                        },
                        [this](const std::vector<Event>& e) { model.on_batch(e); },
                        std::move(recovered.state)};
  api::Api api{demo(), *ring, model, counters, engine.stats()};
  explicit Venue(const std::string& name) : log(tmp.path / name / "DEMO.log") {}
  api::Response send(std::string_view method, std::string_view path, std::string_view body = {},
                     std::string_view query = {}) {
    return api.handle({method, path, query, body});
  }
  prom::Text scrape() { return prom::parse(send("GET", "/metrics").body); }
};

double gateway_rejects(const prom::Text& t, const std::string& reason) {
  return prom::value(t, "lob_rejects_total", {{"source", "gateway"}, {"reason", reason}});
}

std::string read_file(const fs::path& p) {
  std::ifstream in(p);
  CHECK(in);
  std::stringstream s;
  s << in.rdbuf();
  return s.str();
}

// JSON without the whitespace outside strings: how the API writes it.
std::string squeeze(std::string_view json) {
  std::string out;
  bool in_string = false;
  for (const char c : json) {
    if (c == '"') in_string = !in_string;
    if (in_string || (c != ' ' && c != '\n' && c != '\t' && c != '\r')) out += c;
  }
  return out;
}

void replace_all(std::string& s, std::string_view from, std::string_view to) {
  for (auto i = s.find(from); i != std::string::npos; i = s.find(from, i + to.size()))
    s.replace(i, from.size(), to);
}

struct Block {
  std::string kind;  // the fence's info string
  std::vector<std::string> lines;
};
// The fenced blocks of a Markdown file whose info string starts with request, response or ws-.
std::vector<Block> blocks(const std::string& doc) {
  std::vector<Block> out;
  std::istringstream in(doc);
  std::optional<Block> open;
  bool other = false;  // inside a fence we do not run
  for (std::string line; std::getline(in, line);) {
    if (!line.starts_with("```")) {
      if (open) open->lines.push_back(line);
      continue;
    }
    if (open) {
      out.push_back(std::move(*open));
      open.reset();
    } else if (other) {
      other = false;
    } else {
      const std::string kind = line.substr(3);
      if (kind == "request" || kind.starts_with("response") || kind.starts_with("ws-"))
        open = Block{kind, {}};
      else
        other = true;
    }
  }
  CHECK(!open && !other);
  return out;
}

std::string join(const std::vector<std::string>& lines, std::size_t from) {
  std::string s;
  for (std::size_t i = from; i < lines.size(); ++i) s += lines[i] + "\n";
  return s;
}

bool has_header(const api::Response& r, const std::string& line) {
  for (const auto& [name, value] : r.headers)
    if (name + ": " + value == line) return true;
  return false;
}

void expect(bool ok, const std::string& what, const std::string& want, const std::string& got) {
  if (ok) return;
  std::cerr << what << "\n  want: " << want << "\n  got:  " << got << "\n";
  CHECK(false);
}

// Clause 1: each request block runs in document order and must give the response block that
// follows it, status, headers and body. The ws- blocks are the messages the encoders give for
// the state at that point. Every route of design-doc/02 section 7 has at least one example.
void contract_examples_hold() {
  Venue v("doc");
  const std::vector<Block> doc = blocks(read_file(LOB_API_DOC));
  std::optional<api::Response> last;
  std::string last_request;
  std::vector<std::string> requests;
  for (const Block& b : doc) {
    if (b.kind == "request") {
      CHECK(!last && !b.lines.empty());  // every request has its response
      const std::string& first = b.lines[0];
      const auto space = first.find(' ');
      CHECK(space != std::string::npos);
      const std::string method = first.substr(0, space), target = first.substr(space + 1);
      const auto q = target.find('?');
      const std::string path = target.substr(0, q);
      const std::string query = q == std::string::npos ? "" : target.substr(q + 1);
      const std::string body = b.lines.size() > 1 ? join(b.lines, 1) : "";
      last = v.send(method, path, body, query);
      last_request = first;
      requests.push_back(method + " " + path);
    } else if (b.kind == "response") {
      CHECK(last && !b.lines.empty());
      const int status = std::stoi(b.lines[0]);
      std::size_t i = 1;
      for (; i < b.lines.size() && !b.lines[i].starts_with("{"); ++i)
        expect(has_header(*last, b.lines[i]), last_request + " header", b.lines[i], "(missing)");
      std::string want = squeeze(join(b.lines, i));
      replace_all(want, "{version}", kVersion);
      expect(last->status == status, last_request + " status", std::to_string(status),
             std::to_string(last->status));
      expect(last->body == want, last_request + " body", want, last->body);
      bool json = false;
      for (const auto& [name, value] : last->headers)
        json = json || (name == "Content-Type" && value == "application/json");
      CHECK(json);
      last.reset();
    } else if (b.kind == "response-lines") {
      // A body that changes with time: the block has its status, its Content-Type and some of its
      // lines, in the body's order. The whole body must be valid Prometheus text.
      CHECK(last && b.lines.size() > 2);
      CHECK(last->status == std::stoi(b.lines[0]) && has_header(*last, b.lines[1]));
      (void)prom::parse(last->body);
      const std::string body = "\n" + last->body;
      std::size_t at = 0;
      for (std::size_t i = 2; i < b.lines.size(); ++i) {
        at = body.find("\n" + b.lines[i] + "\n", at);
        expect(at != std::string::npos, last_request + " line", b.lines[i], last->body);
        at += b.lines[i].size() + 1;
      }
      last.reset();
    } else if (b.kind == "ws-snapshot") {
      const std::string got = api::ws_snapshot(demo(), v.model.snapshot());
      expect(got == squeeze(join(b.lines, 0)), "ws-snapshot", squeeze(join(b.lines, 0)), got);
    } else if (b.kind == "ws-diff") {
      const Sequence s = v.model.market_data_sequence();
      const auto diffs = v.model.diffs_after(s - 1);
      CHECK(diffs && diffs->size() == 1);
      const std::string got = api::ws_diff(demo(), diffs->back());
      expect(got == squeeze(join(b.lines, 0)), "ws-diff", squeeze(join(b.lines, 0)), got);
    } else if (b.kind == "ws-request") {
      api::parse_ws_request(join(b.lines, 0));  // throws if the server would refuse it
    } else {
      CHECK(false);  // an unknown ws- block: add it here
    }
  }
  CHECK(!last);
  for (const std::string_view route :
       {"POST /orders", "PATCH /orders/", "DELETE /orders/", "GET /book/", "GET /trades",
        "GET /position", "GET /metrics", "GET /health", "POST /replay", "GET /benchmarks"}) {
    bool seen = false;
    for (const std::string& r : requests) seen = seen || r.starts_with(route);
    expect(seen, "an example for every route", std::string(route), "none");
  }
}

std::string order_body(AccountId account, ClientOrderId cid, std::string_view side = "buy") {
  return R"({"symbol":"DEMO","account":)" + std::to_string(account) + R"(,"client_id":)" +
         std::to_string(cid) + R"(,"side":")" + std::string(side) +
         R"(","type":"limit","tif":"gtc","price":"100.00","quantity":1})";
}

// POST /orders answers only after the event log on disk holds the command (group commit).
void report_follows_commit() {
  Venue v("commit");
  const api::Response r = v.send("POST", "/orders", order_body(1, 1));
  CHECK(r.status == 200);
  CHECK(r.body.starts_with(R"({"sequence":1,"reports":[{"kind":"accepted")"));
  CHECK(eventlog::scan(v.log).last_sequence == 1);
}

bool is_error(const api::Response& r, int status, std::string_view code) {
  return r.status == status && r.body.starts_with(R"({"error":")" + std::string(code) + "\"");
}

// The strict parser: each body is refused with its code before anything reaches the gateway.
void strict_parser() {
  Venue v("parser");
  const std::string ok = order_body(1, 1);
  const std::pair<std::string, std::string_view> refused[] = {
      {"", "invalid_json"},
      {"[]", "invalid_json"},
      {"{}", "missing_field"},
      {ok + "x", "invalid_json"},
      {ok + ok, "invalid_json"},
      {R"({"symbol":"DEMO",})", "invalid_json"},
      {R"({"symbol":"DEMO","symbol":"DEMO"})", "invalid_json"},
      {R"({"symbol":"DE\u004dO"})", "invalid_json"},
      {"{\"symbol\":\"D\xc3\x89MO\"}", "invalid_json"},
      {"{\"symbol\":\"DE\tMO\"}", "invalid_json"},
      {R"({"account":07})", "invalid_json"},
      {R"({"account":-})", "invalid_json"},
      {R"({"account":tru})", "invalid_json"},
      {R"({"symbol":{}})", "wrong_type"},
      {R"({"symbol":["DEMO"]})", "wrong_type"},
      {R"({"symbol":null})", "wrong_type"},
      {R"({"account":true})", "wrong_type"},
      {R"({"symbol":1})", "wrong_type"},
      {R"({"account":9007199254740992})", "invalid_number"},
      {R"({"account":-9007199254740992})", "invalid_number"},
      {R"({"account":99999999999999999999999})", "invalid_number"},
      {R"({"account":1e3})", "invalid_number"},
      {R"({"account":1.0})", "invalid_number"},
      {R"({"colour":"red"})", "unknown_field"},
  };
  for (const auto& [body, code] : refused) {
    const api::Response r = v.send("POST", "/orders", body);
    expect(is_error(r, 400, code), "POST /orders " + body, std::string(code), r.body);
  }
  // Values the parser takes but the route refuses.
  std::string market = order_body(1, 2);
  replace_all(market, R"("type":"limit")", R"("type":"market")");
  CHECK(is_error(v.send("POST", "/orders", market), 400, "invalid_value"));  // a priced market
  CHECK(is_error(v.send("POST", "/orders", order_body(1, 2, "BUY")), 400, "invalid_value"));
  std::string negative = order_body(1, 2);
  replace_all(negative, R"("account":1)", R"("account":-1)");
  CHECK(is_error(v.send("POST", "/orders", negative), 400, "invalid_value"));
  CHECK(is_error(v.send("PATCH", "/orders/x1", R"({"symbol":"DEMO","account":1,"price":"1.00",
      "quantity":1})"), 400, "invalid_value"));
  CHECK(is_error(v.send("DELETE", "/orders/1", {}, "symbol=DEMO"), 400, "missing_field"));
  CHECK(is_error(v.send("DELETE", "/orders/1", {}, "symbol=DEMO&account=1&x=1"), 400,
                 "unknown_field"));
  CHECK(is_error(v.send("DELETE", "/orders/1", {}, "symbol=DEMO&account=1&account=1"), 400,
                 "invalid_value"));
  CHECK(is_error(v.send("DELETE", "/orders/1", "{}", "symbol=DEMO&account=1"), 400,
                 "invalid_json"));
  CHECK(is_error(v.send("GET", "/health", {}, "verbose=1"), 400, "unknown_field"));
  CHECK(is_error(v.send("GET", "/position"), 400, "missing_field"));
  CHECK(is_error(v.send("GET", "/book/DEMO", {}, "depth=1001"), 400, "invalid_value"));
  // None of the above reached the gateway: the first order takes sequence 1, and the largest
  // safe integer is a valid client id.
  std::string largest = order_body(1, 2);
  replace_all(largest, R"("client_id":2)", R"("client_id":9007199254740991)");
  CHECK(v.send("POST", "/orders", largest).body.starts_with(R"({"sequence":1,)"));
  const prom::Text t = v.scrape();
  CHECK(prom::value(t, "lob_last_sequence") == 1);
  for (const auto& s : t.at("lob_rejects_total").samples) CHECK(s.value == 0);
}

// A body of exactly 4096 bytes is parsed; one byte more is refused unread.
void body_limit() {
  Venue v("limit");
  std::string body = order_body(1, 1);
  body.append(api::kMaxBody - body.size(), ' ');
  CHECK(v.send("POST", "/orders", body).status == 200);
  body += ' ';
  CHECK(is_error(v.send("POST", "/orders", body), 413, "body_too_large"));
  CHECK(is_error(v.send("POST", "/replay", body), 413, "body_too_large"));
}

// No engine: a full ring is 503 at once, and a command nobody processes is 504 after the timeout.
void overload_and_timeout() {
  auto ring = std::make_unique<gateway::CommandRing>();
  api::ReadModel model;
  metrics::Metrics counters;
  const engine::Stats stats;
  api::Api a(demo(), *ring, model, counters, stats, std::chrono::milliseconds(20));
  const api::Response late = a.handle({"POST", "/orders", {}, order_body(1, 1)});
  CHECK(late.status == 504);
  CHECK(late.body == R"({"error":"report_timeout","message":"the command is in the ring; its)"
                     R"( report did not arrive in time","sequence":1})");
  while (ring->try_push(NewOrder{})) {
  }
  CHECK(is_error(a.handle({"POST", "/orders", {}, order_body(1, 2)}), 503, "overload"));
  // The overloaded client may retry the same client_id once the ring has room.
  CHECK(ring->try_pop());
  CHECK(a.handle({"POST", "/orders", {}, order_body(1, 2)}).status == 504);
  const prom::Text t = prom::parse(a.handle({"GET", "/metrics", {}, {}}).body);
  CHECK(gateway_rejects(t, "Overload") == 1);
  CHECK(gateway_rejects(t, "DuplicateClientOrderId") == 0);
  CHECK(prom::value(t, "lob_ring_depth") == prom::value(t, "lob_ring_capacity"));
  // The time of the reject and of the scrape: health.py shows overload from their difference.
  const double overload = prom::value(t, "lob_last_overload_timestamp_seconds");
  const double scraped = prom::value(t, "lob_metrics_timestamp_seconds");
  CHECK(overload > 0 && overload <= scraped && scraped - overload < 60);
}

// Several client threads at once: the gateway still has one producer at a time, and each
// response holds its own command's reports, for its own account only.
void concurrent_clients() {
  Venue v("concurrent");
  constexpr int kThreads = 4, kOrders = 50;
  std::vector<std::thread> clients;
  std::vector<int> ok(kThreads, 0);
  for (int t = 0; t < kThreads; ++t)
    clients.emplace_back([&, t] {
      for (int i = 0; i < kOrders; ++i) {
        // Even threads buy and odd ones sell at the same price, so orders trade across accounts.
        const auto r = v.send("POST", "/orders", order_body(t + 1, i + 1, t % 2 ? "sell" : "buy"));
        const std::string mine = R"("account":)" + std::to_string(t + 1) + ",";
        bool only_mine = r.body.find(R"("account":)") != std::string::npos;
        for (auto at = r.body.find(R"("account":)"); at != std::string::npos;
             at = r.body.find(R"("account":)", at + 1))
          only_mine = only_mine && r.body.compare(at, mine.size(), mine) == 0;
        ok[t] += r.status == 200 && only_mine;
      }
    });
  for (std::thread& c : clients) c.join();
  for (const int n : ok) CHECK(n == kOrders);
  const prom::Text t = v.scrape();
  CHECK(prom::value(t, "lob_last_sequence") == 200);
  CHECK(prom::value(t, "lob_receipt_to_report_seconds", {}, "_count") == 200);
  // Every lot bought was sold: positions sum to zero.
  Quantity sum = 0;
  for (AccountId a = 1; a <= kThreads; ++a) sum += v.model.position(a);
  CHECK(sum == 0);
}

// The read model keeps the last kDiffBuffer diffs; an older sequence needs a snapshot.
void diff_buffer() {
  api::ReadModel m;
  const auto n = static_cast<Sequence>(api::kDiffBuffer + 10);
  for (Sequence s = 1; s <= n; ++s) {
    Order o{s, s, 1, Side::Buy, OrderType::Limit, TimeInForce::GoodTillCancelled,
            static_cast<PriceTicks>(s), 1, 1, s, 0, OrderState::Accepted};
    m.on_batch({OrderAccepted{{kEventSchemaVersion, s, 0}, o}});
  }
  CHECK(m.committed() == n && m.market_data_sequence() == n);
  CHECK(!m.diffs_after(0));
  CHECK(!m.diffs_after(n - api::kDiffBuffer - 1));
  const auto all = m.diffs_after(n - api::kDiffBuffer);
  CHECK(all && all->size() == api::kDiffBuffer && all->front().sequence == 11);
  CHECK(m.diffs_after(n - 1)->size() == 1);
  CHECK(m.diffs_after(n)->empty());
  CHECK(!m.diffs_after(n + 1));
  CHECK(m.snapshot().state.bids.size() == n);
}

// Pushes c as the gateway would and returns its reports. shortcut: goes around the Gateway, which
// cannot start past sequence 1 yet; send the requests through the API when it can (T17 part 2).
std::vector<engine::ExecutionReport> run(Venue& v, const Command& c) {
  const Sequence s = std::visit([](const auto& x) { return x.sequence; }, c);
  v.model.expect(s);
  CHECK(v.ring->try_push(c));
  const auto reports = v.model.wait(s, api::kReportTimeout);
  CHECK(reports);
  return *reports;
}

// After a restart (T12) the API shows the market as it was, and the orders that rested before it
// trade, change and go like any other: the first fill of one must not end the process.
void restart_keeps_the_market() {
  const auto limit = [](Sequence s, AccountId a, Side side, PriceTicks price, Quantity q) {
    return NewOrder{s, 0, s, a, side, OrderType::Limit, TimeInForce::GoodTillCancelled, price, q};
  };
  const auto get = [](Venue& v, std::string_view path, std::string_view query = {}) {
    const api::Response r = v.send("GET", path, {}, query);
    CHECK(r.status == 200);
    return r.body;
  };
  md::Client before;  // a client that keeps its state across the restart
  {
    Venue v("restart");
    run(v, limit(1, 2, Side::Sell, 10'005, 5));  // order 1
    run(v, limit(2, 7, Side::Buy, 10'010, 2));   // order 2 takes 2 lots of order 1
    run(v, limit(3, 7, Side::Buy, 10'000, 3));   // order 3
    run(v, limit(4, 7, Side::Buy, 9'999, 4));    // order 4
    CHECK(run(v, limit(5, 7, Side::Buy, 2'000'000, 1))[0].reason == RejectReason::PriceCollar);
    before.apply(v.model.snapshot());
    CHECK(before.sequence() == 4);  // the reject changed no market data
  }

  Venue v("restart");
  // The market data sequence goes on from the log's last command, never below what a client saw.
  CHECK(get(v, "/book/DEMO") ==
        R"({"symbol":"DEMO","sequence":5,"bids":[{"price":"100.00","quantity":3},)"
        R"({"price":"99.99","quantity":4}],"asks":[{"price":"100.05","quantity":3}]})");
  CHECK(get(v, "/trades") == R"({"symbol":"DEMO","sequence":5,"trades":[)"
                             R"({"price":"100.05","quantity":2,"aggressor_side":"buy"}]})");
  CHECK(get(v, "/position", "account=7") == R"({"account":7,"position":2})");
  CHECK(get(v, "/position", "account=2") == R"({"account":2,"position":-2})");
  CHECK(v.model.committed() == 5);
  const prom::Text t = v.scrape();
  CHECK(prom::value(t, "lob_last_sequence") == 5 && prom::value(t, "lob_resting_orders") == 3);
  CHECK(prom::value(t, "lob_trades_total") == 0);  // counters start again
  CHECK(v.model.diffs_after(5)->empty());
  CHECK(!v.model.diffs_after(4));  // the diffs before the restart are gone: send a snapshot
  md::Client after;
  after.apply(v.model.snapshot());

  // Order 3 fills, order 4 is amended, order 1 is cancelled.
  const auto fill = run(v, limit(6, 9, Side::Sell, 10'000, 3));
  CHECK(fill.size() == 3 && fill[2].kind == engine::ReportKind::Fill);
  CHECK(fill[2].order_id == 3 && fill[2].account == 7 && fill[2].remaining == 0);
  const auto amend = run(v, AmendOrder{7, 0, 7, 4, 9'998, 5});
  CHECK(amend.size() == 1 && amend[0].kind == engine::ReportKind::Amended);
  const auto cancel = run(v, CancelOrder{8, 0, 2, 1});
  CHECK(cancel.size() == 1 && cancel[0].kind == engine::ReportKind::Cancelled);
  CHECK(cancel[0].quantity == 3);
  CHECK(get(v, "/book/DEMO") == R"({"symbol":"DEMO","sequence":8,"bids":[)"
                                R"({"price":"99.98","quantity":5}],"asks":[]})");
  CHECK(get(v, "/position", "account=7") == R"({"account":7,"position":5})");
  CHECK(get(v, "/position", "account=9") == R"({"account":9,"position":-3})");

  const auto diffs = v.model.diffs_after(5);
  CHECK(diffs && diffs->size() == 3);
  for (const md::Diff& d : *diffs) CHECK(after.apply(d));
  CHECK(after.state() == v.model.snapshot().state);
  // The client from before the restart sees a gap, so it asks for a snapshot.
  CHECK(!before.apply(diffs->front()) && before.stale());
}

// A restart after any command of a seeded stream (every event kind) changes nothing a reader sees:
// the model taken up from the log equals the one that was fed every event, and goes on equal.
void restart_after_any_command() {
  const fs::path log = tmp.path / "seeded.log";
  test::Engine core(log, 17);
  core.ins.limits.max_position = test::kNoLimit;  // or the accounts reach it and stop trading
  api::ReadModel live;
  std::optional<api::ReadModel> resumed;  // from the log, half way
  std::uint64_t seen = 0;
  for (int i = 1; i <= 600; ++i) {
    core.step();
    core.log.commit();
    std::vector<Event> events;
    eventlog::scan(log, [&](const eventlog::Record& r) {
      if (r.number > seen) events.push_back(r.event);
    });
    seen += events.size();
    live.on_batch(events);
    if (resumed) resumed->on_batch(events);
    const recovery::Recovered r = recovery::recover(log, {});
    if (i == 300) resumed.emplace(r.state, r.last_trades);
    const api::ReadModel now(r.state, r.last_trades);
    for (const api::ReadModel* m : {&now, resumed ? &*resumed : &now}) {
      CHECK(m->snapshot().state == live.snapshot().state);
      CHECK(m->committed() == live.committed());
      CHECK(m->market_data_sequence() >= live.market_data_sequence());
      for (AccountId a = 1; a <= 3; ++a) CHECK(m->position(a) == live.position(a));
    }
  }
  CHECK(core.kinds.size() == std::variant_size_v<Event>);
  CHECK(core.trades.size() > md::kTapeLength);  // so the tape was full and dropped old trades
}

// The only client message is a resnapshot request.
void ws_requests() {
  for (const std::string_view bad :
       {R"({"type":"snapshot"})", R"({"type":"resnapshot","symbol":"DEMO"})", "{}", "resnapshot"}) {
    bool refused = false;
    try {
      api::parse_ws_request(bad);
    } catch (const api::Error& e) {
      refused = e.status == 400;
    }
    CHECK(refused);
  }
}
}  // namespace

int main() {
  contract_examples_hold();
  report_follows_commit();
  strict_parser();
  body_limit();
  overload_and_timeout();
  concurrent_clients();
  diff_buffer();
  restart_keeps_the_market();
  restart_after_any_command();
  ws_requests();
  return 0;
}
