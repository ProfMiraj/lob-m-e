// T17 part 1: the API edge (core/src/api) called in process: no sockets. "Clause 1" is issue #17's
// first acceptance criterion (contract documented with examples): every example in docs/api.md
// runs here against a real engine. Clause 2 (health and metrics under load) is in test_server.cpp.
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>
#include "api/api.hpp"
#include "api/feed.hpp"
#include "check.hpp"
#include "client.hpp"
#include "log/recovery.hpp"
#include "log/replay.hpp"
#include "prom_text.hpp"
#include "seeded_workload.hpp"
#include "venue.hpp"
using namespace lob;
using namespace std::chrono_literals;
using test::demo;
using test::order_body;
using test::rest;
using test::tmp;
using test::Venue;
namespace fs = std::filesystem;
namespace prom = lob::test::prom;
namespace {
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

// The values of a replay that change with each run, as docs/api.md writes them.
std::string steady(std::string json) {
  static const std::regex time(R"rx("started_at":"[-0-9]{10}T[:0-9]{8}\.[0-9]{3}Z")rx"),
      hash(R"rx(_hash":"[0-9a-f]{16}")rx"), number(R"rx(_us":[0-9]+)rx");
  json = std::regex_replace(json, time, R"("started_at":"{time}")");
  json = std::regex_replace(json, hash, R"(_hash":"{hash}")");
  return std::regex_replace(json, number, R"(_us":{number})");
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
      const std::string got = steady(last->body);
      expect(got == want, last_request + " body", want, got);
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
       {"POST /orders", "GET /orders", "PATCH /orders/", "DELETE /orders/", "GET /book/",
        "GET /trades", "GET /position", "GET /events", "GET /metrics", "GET /health", "POST /replay",
        "GET /replay", "GET /benchmarks"}) {
    bool seen = false;
    for (const std::string& r : requests) seen = seen || r.starts_with(route);
    expect(seen, "an example for every route", std::string(route), "none");
  }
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

// A command that the core rejected never looks like a success, and its report goes to the account
// that asked. For an order of another account (T40), the answer is the one for an id that was never
// issued, also when the risk checks or the book would refuse the amend. Nobody else sees it.
void reject_is_never_a_success() {
  Venue v("reject");
  std::string sell = order_body(2, 1, "sell");
  replace_all(sell, R"("quantity":1)", R"("quantity":5)");
  CHECK(v.send("POST", "/orders", sell).status == 200);              // order 1
  CHECK(v.send("POST", "/orders", order_body(7, 1)).status == 200);  // fills 1 of 5
  const auto amend = [&](AccountId account, std::string_view price, int quantity) {
    return v.send("PATCH", "/orders/1", R"({"symbol":"DEMO","account":)" +
                                            std::to_string(account) + R"(,"price":")" +
                                            std::string(price) + R"(","quantity":)" +
                                            std::to_string(quantity) + "}");
  };
  const auto cancel = [&](AccountId account, OrderId id) {
    return v.send("DELETE", "/orders/" + std::to_string(id), {},
                  "symbol=DEMO&account=" + std::to_string(account));
  };
  const auto unknown = [](const api::Response& r, OrderId id, Sequence s) {
    const std::string want =
        R"({"error":"unknown_order","message":"rejected by the core; see reports","sequence":)" +
        std::to_string(s) + R"(,"reports":[{"kind":"rejected","account":7,"client_id":0,)" +
        R"("order_id":)" + std::to_string(id) +
        R"(,"quantity":0,"remaining":0,"reason":"unknown_order"}]})";
    expect(r.status == 404 && r.body == want, "a command of account 7", want,
           std::to_string(r.status) + " " + r.body);
  };
  // What account 2 and the subscribers of the market data can see.
  const auto seen = [&] {
    return v.send("GET", "/orders", {}, "account=2").body +
           v.send("GET", "/events", {}, "account=2").body +
           api::ws_snapshot(demo(), v.model.snapshot());
  };
  const std::string before = seen();
  unknown(cancel(7, 99), 99, 3);  // never issued
  unknown(cancel(7, 1), 1, 4);
  unknown(amend(7, "100.01", 4), 1, 5);
  unknown(amend(7, "20000.00", 5), 1, 6);  // the risk checks would refuse it
  unknown(amend(7, "100.00", 1), 1, 7);    // the book would: 1 lot is filled already
  expect(seen() == before, "what the others see", before, seen());
  const api::Response own = amend(2, "20000.00", 5);
  CHECK(is_error(own, 422, "price_collar"));
  CHECK(own.body.find(R"("reports":[{"kind":"rejected","account":2,"client_id":1,"order_id":1,)"
                      R"("quantity":0,"remaining":4,)") != std::string::npos);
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
  api::Api a(demo(), *ring, model, counters, stats, test::no_replays, {.report_timeout = 20ms});
  const api::Response late = a.handle({"POST", "/orders", {}, order_body(1, 1)});
  CHECK(late.status == 504);
  CHECK(late.body == R"({"error":"report_timeout","message":"no report in time: the result is not)"
                     R"( known; a client_id never executes twice","sequence":1})");
  while (ring->try_push(NewOrder{})) {
  }
  CHECK(is_error(a.handle({"POST", "/orders", {}, order_body(1, 2)}), 503, "overload"));
  // The overloaded client may retry the same client_id once the ring has room.
  CHECK(ring->try_pop());
  CHECK(a.handle({"POST", "/orders", {}, order_body(1, 2)}).status == 504);
  const prom::Text t = prom::parse(a.handle({"GET", "/metrics", {}, {}}).body);
  CHECK(gateway_rejects(t, "Overload") == 1);
  CHECK(gateway_rejects(t, "DuplicateClientOrderId") == 0);
  CHECK(prom::value(t, "lob_rate_limited_total") == 0);
  CHECK(prom::value(t, "lob_ring_depth") == prom::value(t, "lob_ring_capacity"));
  // The time of the reject and of the scrape: health.py shows overload from their difference.
  const double overload = prom::value(t, "lob_last_overload_timestamp_seconds");
  const double scraped = prom::value(t, "lob_metrics_timestamp_seconds");
  CHECK(overload > 0 && overload <= scraped && scraped - overload < 60);
}

// The limit on order commands, all clients together: 429 comes before the gateway, so it uses no
// sequence and no client_id, and the same command goes through in a later second.
void order_rate_limit() {
  auto ring = std::make_unique<gateway::CommandRing>();
  api::ReadModel model;
  metrics::Metrics counters;
  const engine::Stats stats;
  const auto post = [](api::Api& a, ClientOrderId c) {
    return a.handle({"POST", "/orders", {}, order_body(1, c)});
  };
  api::Api closed(demo(), *ring, model, counters, stats, test::no_replays,
                  {.report_timeout = 1ms, .orders_per_second = 0});
  CHECK(is_error(post(closed, 1), 429, "rate_limited"));
  CHECK(is_error(closed.handle({"DELETE", "/orders/1", "symbol=DEMO&account=1", {}}), 429,
                 "rate_limited"));
  CHECK(is_error(closed.handle({"PATCH", "/orders/1", {}, R"({"symbol":"DEMO","account":1,)"
                                                          R"("price":"1.00","quantity":1})"}),
                 429, "rate_limited"));
  CHECK(closed.handle({"GET", "/book/DEMO", {}, {}}).status == 200);  // reads have no limit
  CHECK(!ring->try_pop());
  const prom::Text t = prom::parse(closed.handle({"GET", "/metrics", {}, {}}).body);
  CHECK(prom::value(t, "lob_rate_limited_total") == 3);
  for (const auto& s : t.at("lob_rejects_total").samples) CHECK(s.value == 0);

  // One command a second. No engine runs, so a command that got through answers 504.
  api::Api one(demo(), *ring, model, counters, stats, test::no_replays,
               {.report_timeout = 1ms, .orders_per_second = 1});
  const auto begin = std::chrono::steady_clock::now();
  for (ClientOrderId next = 1; next <= 3;) {
    const int status = post(one, next).status;
    CHECK(status == 429 || status == 504);
    if (status == 504) ++next;
  }
  // Three commands in three different seconds: more than one passed from the first to the third.
  CHECK(std::chrono::steady_clock::now() - begin > std::chrono::seconds(1));
  for (Sequence s = 1; s <= 3; ++s) CHECK(std::get<NewOrder>(*ring->try_pop()).sequence == s);
  CHECK(!ring->try_pop());
}

// The limit on open orders stops only an order that can rest, before the gateway: it uses no
// sequence and no client_id. Orders that take or cancel others always pass, or nobody could make
// room. A core that recovers more orders than the limit starts, and holds the limit from then on.
void open_order_limit() {
  const auto order = [](Venue& v, AccountId a, ClientOrderId c, std::string_view side,
                        std::string_view type, std::string_view tif) {
    std::string body = order_body(a, c, side);
    replace_all(body, R"("type":"limit","tif":"gtc")",
                R"("type":")" + std::string(type) + R"(","tif":")" + std::string(tif) + "\"");
    if (type == "market") replace_all(body, R"("price":"100.00",)", "");
    return v.send("POST", "/orders", body);
  };
  const auto cancel = [](Venue& v, OrderId id) {
    return v.send("DELETE", "/orders/" + std::to_string(id), {}, "symbol=DEMO&account=1").status;
  };
  const auto resting = [](Venue& v) { return prom::value(v.scrape(), "lob_resting_orders"); };
  {
    Venue v("open-orders", 3);
    for (ClientOrderId c = 1; c <= 3; ++c)
      CHECK(order(v, 1, c, "buy", "limit", "gtc").status == 200);  // orders 1 to 3
    const api::Response full = order(v, 1, 4, "buy", "limit", "gtc");
    CHECK(is_error(full, 503, "too_many_open_orders") && resting(v) == 3);
    // One that would trade at once can rest too: its remainder.
    CHECK(is_error(order(v, 2, 1, "sell", "limit", "gtc"), 503, "too_many_open_orders"));
    CHECK(prom::value(v.scrape(), "lob_last_sequence") == 3);
    CHECK(v.send("PATCH", "/orders/1", R"({"symbol":"DEMO","account":1,"price":"99.00",)"
                                       R"("quantity":2})").status == 200);
    CHECK(order(v, 2, 1, "sell", "limit", "ioc").status == 200 && resting(v) == 2);  // fills 2
    CHECK(order(v, 1, 4, "buy", "limit", "gtc").status == 200);  // the client_id was not used
    CHECK(order(v, 2, 2, "sell", "market", "ioc").status == 200 && resting(v) == 2);
    CHECK(order(v, 1, 5, "buy", "limit", "gtc").status == 200);
    CHECK(is_error(order(v, 1, 6, "buy", "limit", "gtc"), 503, "too_many_open_orders"));
    CHECK(cancel(v, 1) == 200 && resting(v) == 2);
    CHECK(order(v, 1, 6, "buy", "limit", "gtc").status == 200 && resting(v) == 3);
  }
  Venue v("open-orders", 2);
  CHECK(resting(v) == 3 && is_error(order(v, 1, 7, "buy", "limit", "gtc"), 503,
                                    "too_many_open_orders"));
  CHECK(order(v, 2, 3, "sell", "market", "ioc").status == 200 && resting(v) == 2);
  CHECK(is_error(order(v, 1, 7, "buy", "limit", "gtc"), 503, "too_many_open_orders"));
  CHECK(order(v, 2, 4, "sell", "limit", "ioc").status == 200 && resting(v) == 1);
  CHECK(order(v, 1, 7, "buy", "limit", "gtc").status == 200);
}

// GET /orders shows each command that was answered before it: the page reads it after each one. It
// holds the account's own open orders only, in the order of their ids. restart_after_any_command
// compares them with the core's book.
void open_orders_of_an_account() {
  Venue v("orders");
  const auto shown = [&](AccountId a) {
    const api::Response r = v.send("GET", "/orders", {}, "account=" + std::to_string(a));
    CHECK(r.status == 200);
    return r.body;
  };
  std::string open;  // what account 1 must see
  for (int i = 1; i <= 30; ++i) {
    const std::string id = std::to_string(2 * i - 1);
    CHECK(v.send("POST", "/orders", order_body(1, i)).status == 200);
    open += (i > 1 ? "," : "") + (R"({"order_id":)" + id) + R"(,"client_id":)" + std::to_string(i) +
            R"(,"side":"buy","price":"100.00","quantity":1,"remaining":1})";
    CHECK(shown(1) == R"({"account":1,"orders":[)" + open + R"(],"more":false})");
    // Gone again at once: another account's order that is cancelled.
    CHECK(v.send("POST", "/orders", order_body(2, i)).status == 200);
    CHECK(shown(2).find(R"("order_id":)" + std::to_string(2 * i)) != std::string::npos);
    CHECK(v.send("DELETE", "/orders/" + std::to_string(2 * i), {}, "symbol=DEMO&account=2")
              .status == 200);
    CHECK(shown(2) == R"({"account":2,"orders":[],"more":false})");
  }
  CHECK(is_error(v.send("GET", "/orders"), 400, "missing_field"));
  CHECK(is_error(v.send("GET", "/orders", {}, "account=10000"), 400, "invalid_value"));
  CHECK(is_error(v.send("GET", "/orders", {}, "account=1&symbol=DEMO"), 400, "unknown_field"));

  // A long list ends with the newest order.
  api::ReadModel m;
  for (Sequence s = 1; s <= 12; ++s) rest(m, s);  // of account 1
  const auto newest = m.open_orders(1, 10);
  CHECK(newest.more && newest.orders.size() == 10);
  CHECK(newest.orders.front().id == 3 && newest.orders.back().id == 12);
  CHECK(!m.open_orders(1, 12).more && m.open_orders(1, 12).orders.size() == 12);
  CHECK(m.open_orders(0, 10).orders.empty() && m.open_orders(2, 10).orders.empty());
}

// Accounts are 0 to 9999: each one that trades costs memory in the core and in each snapshot.
void account_range() {
  Venue v("accounts");
  CHECK(v.send("POST", "/orders", order_body(9999, 1)).status == 200);
  CHECK(is_error(v.send("POST", "/orders", order_body(10'000, 1)), 400, "invalid_value"));
  CHECK(is_error(v.send("PATCH", "/orders/1", R"({"symbol":"DEMO","account":10000,)"
                                              R"("price":"1.00","quantity":1})"),
                 400, "invalid_value"));
  CHECK(is_error(v.send("DELETE", "/orders/1", {}, "symbol=DEMO&account=10000"), 400,
                 "invalid_value"));
  CHECK(is_error(v.send("GET", "/position", {}, "account=10000"), 400, "invalid_value"));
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
        // A client that has its answer finds its own command in the metrics and in the events.
        const std::uint64_t sequence = std::stoull(r.body.substr(r.body.find(':') + 1));
        const bool counted =
            prom::value(v.scrape(), "lob_last_sequence") >= static_cast<double>(sequence);
        const std::string its = "from_seq=" + std::to_string(sequence) +
                                "&to_seq=" + std::to_string(sequence);
        const bool logged = v.send("GET", "/events", {}, its).body.find(mine) != std::string::npos;
        ok[t] += r.status == 200 && only_mine && counted && logged;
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

// The matching thread never waits for the read model, so for no client and no server thread: with
// the consumer of its batches stopped, it matches, logs and commits more commands than the ring
// holds. When the consumer goes on, it gets every batch, in order.
void matching_does_not_wait() {
  const fs::path log = tmp.path / "nowait.log";
  std::promise<void> go;
  std::shared_future<void> wait = go.get_future().share();
  std::vector<Sequence> reports, events;
  constexpr Sequence kCommands = 5000;
  auto ring = std::make_unique<gateway::CommandRing>();
  static_assert(kCommands > gateway::CommandRing::capacity());
  {
    api::Feed feed([&](const api::Feed::Batch& b) {
      wait.wait();
      for (const auto& r : b.reports) reports.push_back(r.sequence);
      for (const Event& e : b.events)
        events.push_back(std::visit([](const auto& x) { return x.header.sequence; }, e));
    });
    engine::Engine engine(
        demo(), *ring, log, [&](const engine::ExecutionReport& r) { feed.on_report(r); },
        [&](const std::vector<Event>& e) { feed.on_batch(e); });
    for (Sequence s = 1; s <= kCommands; ++s)  // rejected as unknown_order: one event each
      while (!ring->try_push(CancelOrder{s, 0, 1, 9})) std::this_thread::yield();
    engine.stop();  // returns only when every command is in the log
    CHECK(eventlog::scan(log).last_sequence == kCommands);
    CHECK(reports.empty());
    go.set_value();
  }
  CHECK(reports.size() == kCommands && events == reports);
  for (Sequence s = 1; s <= kCommands; ++s) CHECK(reports[s - 1] == s);
}

// A reader that holds the whole book for long, as the encoding of a snapshot of a large one does,
// holds up no report and no counter. Afterwards the book has every change, also when there were
// more than the diff buffer keeps.
void a_book_reader_holds_up_no_report() {
  api::ReadModel m;
  const auto n = static_cast<Sequence>(3 * api::kDiffBuffer);
  m.read_book([&](const md::Snapshot& s) {
    CHECK(s.sequence == 0);
    std::thread([&] {
      for (Sequence i = 1; i <= n; ++i) {
        m.expect(i);
        rest(m, i);
        CHECK(m.wait(i, std::chrono::seconds(10))->size() == 1);
      }
      CHECK(m.committed() == n && m.market_data_sequence() == n && m.position(1) == 0);
      CHECK(m.diffs_after(n - 1)->size() == 1);
    }).join();
    CHECK(s.sequence == 0 && s.state.bids.empty());  // it saw one state all the time
  });
  const md::Snapshot now = m.snapshot();
  CHECK(now.sequence == n && now.state.bids.size() == n);
  rest(m, n + 1);
  CHECK(!m.diffs_after(n - api::kDiffBuffer));  // the buffer is back at its size
  CHECK(m.diffs_after(n + 1 - api::kDiffBuffer)->size() == api::kDiffBuffer);
}

// The read model keeps the last kDiffBuffer diffs; an older sequence needs a snapshot.
void diff_buffer() {
  api::ReadModel m;
  const auto n = static_cast<Sequence>(api::kDiffBuffer + 10);
  for (Sequence s = 1; s <= n; ++s) rest(m, s);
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

// After a restart (T12) the API shows the market as it was, and the orders that rested before it
// trade, change and go like any other: the first fill of one must not end the process.
void restart_keeps_the_market() {
  ClientOrderId client = 0;
  const auto post = [&](Venue& v, AccountId a, std::string_view side, std::string_view price,
                        int quantity) {
    std::string body = order_body(a, ++client, side);
    replace_all(body, "100.00", price);
    replace_all(body, R"("quantity":1)", R"("quantity":)" + std::to_string(quantity));
    return v.send("POST", "/orders", body);
  };
  const auto get = [](Venue& v, std::string_view path, std::string_view query = {}) {
    const api::Response r = v.send("GET", path, {}, query);
    CHECK(r.status == 200);
    return r.body;
  };
  md::Client before;  // a client that keeps its state across the restart
  {
    Venue v("restart");
    CHECK(post(v, 2, "sell", "100.05", 5).status == 200);  // order 1
    CHECK(post(v, 7, "buy", "100.10", 2).status == 200);   // order 2 takes 2 lots of order 1
    CHECK(post(v, 7, "buy", "100.00", 3).status == 200);   // order 3
    CHECK(post(v, 7, "buy", "99.99", 4).status == 200);    // order 4
    CHECK(is_error(post(v, 7, "buy", "20000.00", 1), 422, "price_collar"));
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
  CHECK(post(v, 9, "sell", "100.00", 3).body.ends_with(
      R"({"kind":"fill","account":9,"client_id":6,"order_id":6,"price":"100.00","quantity":3,)"
      R"("remaining":0}]})"));
  CHECK(v.send("PATCH", "/orders/4",
               R"({"symbol":"DEMO","account":7,"price":"99.98","quantity":5})").body ==
        R"({"sequence":7,"reports":[{"kind":"amended","account":7,"client_id":4,"order_id":4,)"
        R"("price":"99.98","quantity":5,"remaining":5}]})");
  CHECK(v.send("DELETE", "/orders/1", {}, "symbol=DEMO&account=2").body ==
        R"({"sequence":8,"reports":[{"kind":"cancelled","account":2,"client_id":1,"order_id":1,)"
        R"("quantity":3,"remaining":0}]})");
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

// The first order after a restart goes through the routes like any other (#12 follow-up): the
// sequence goes on, and the client_id of any order in the log stays used, accepted or rejected,
// from a full replay and from a snapshot, which holds no client ids.
void orders_go_on_after_a_restart() {
  const auto post = [](Venue& v, AccountId a, ClientOrderId c, std::string_view price = "100.00") {
    std::string body = order_body(a, c);
    replace_all(body, "100.00", price);
    return v.send("POST", "/orders", body);
  };
  const auto cancel = [](Venue& v, AccountId a, OrderId id) {
    return v.send("DELETE", "/orders/" + std::to_string(id), {},
                  "symbol=DEMO&account=" + std::to_string(a));
  };
  const auto took = [](const api::Response& r, Sequence s) {
    return r.status == 200 && r.body.starts_with(R"({"sequence":)" + std::to_string(s) + ",");
  };
  {
    Venue v("resume");
    CHECK(took(post(v, 1, 1), 1));                                     // order 1
    CHECK(is_error(post(v, 1, 2, "20000.00"), 422, "price_collar"));   // order 2: rejected
    // Rejects of cancels use no client_id. The second names the id that the next new order takes.
    CHECK(is_error(cancel(v, 3, 2), 422, "already_terminal"));
    CHECK(is_error(cancel(v, 3, 3), 404, "unknown_order"));
    CHECK(took(post(v, 1, 3), 5));                                     // order 3
  }
  const auto restarted = [&](std::uint64_t from_record, Sequence last) {
    auto v = std::make_unique<Venue>("resume");
    CHECK(v->recovered.snapshot_record == from_record);
    CHECK(prom::value(v->scrape(), "lob_last_sequence") == static_cast<double>(last));
    for (const ClientOrderId used : {1, 2, 3})
      CHECK(is_error(post(*v, 1, used), 400, "duplicate_client_order_id"));
    return v;
  };
  {
    const auto v = restarted(0, 5);
    CHECK(took(post(*v, 3, 0), 6));  // order 4: the two rejects left account 3's client_id 0 free
    CHECK(took(cancel(*v, 1, 1), 7));
  }
  {
    const fs::path log = tmp.path / "resume" / "DEMO.log";
    const auto r = recovery::recover(log, {});
    snapshot::write(tmp.path / "resume" / "DEMO.snap", r.state, eventlog::Writer(log, "DEMO"), 1);
  }
  {
    const auto v = restarted(7, 7);  // every order is from before the snapshot
    CHECK(is_error(post(*v, 3, 0), 400, "duplicate_client_order_id"));
    CHECK(took(post(*v, 3, 1), 8));  // order 5
    CHECK(took(cancel(*v, 3, 4), 9));
  }
  const auto v = restarted(7, 9);  // order 5 is from after the snapshot
  CHECK(is_error(post(*v, 3, 1), 400, "duplicate_client_order_id"));
  CHECK(took(post(*v, 3, 2), 10));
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
    api::EventTail tail;
    const recovery::Recovered r = recovery::recover(
        log, {}, [&tail](const eventlog::Record& x) { tail.add(x.event); });
    if (i == 300) resumed.emplace(r.state, r.last_trades, tail);
    const api::ReadModel now(r.state, r.last_trades, std::move(tail));
    for (const api::ReadModel* m : {&now, resumed ? &*resumed : &now}) {
      CHECK(m->snapshot().state == live.snapshot().state);
      CHECK(m->committed() == live.committed());
      CHECK(m->market_data_sequence() >= live.market_data_sequence());
      for (AccountId a = 1; a <= 3; ++a) CHECK(m->position(a) == live.position(a));
      const auto newest = m->events({.limit = 20});
      CHECK(newest.events == live.events({.limit = 20}).events);
      CHECK(newest.events.back().record == seen && newest.oldest == 1);
    }
    // The open orders of each account are those of the core's own book.
    std::map<AccountId, std::map<OrderId, Order>> book;
    for (const Side side : {Side::Buy, Side::Sell})
      for (const Order& o : core.s.book.orders(side)) book[o.account].emplace(o.id, o);
    for (AccountId a = 1; a <= 3; ++a)
      for (const api::ReadModel* m : std::initializer_list<const api::ReadModel*>{
               &live, &now, resumed ? &*resumed : &now}) {
        const auto open = m->open_orders(a, 1000);
        CHECK(!open.more && open.orders.size() == book[a].size());
        auto want = book[a].begin();
        for (Order o : open.orders) {
          o.state = want->second.state;  // the read model does not keep it
          CHECK(o == want->second);
          ++want;
        }
      }
  }
  CHECK(core.kinds.size() == std::variant_size_v<Event>);
  CHECK(core.trades.size() > md::kTapeLength);  // so the tape was full and dropped old trades
}

// GET /events is a filter over the last kEventsKept records of the log: for each question, the tail
// finds what a plain search through the whole log finds, with the accounts of orders that were
// accepted long before, and never more than the limit: the newest, oldest first.
void events_match_the_log() {
  const fs::path log = tmp.path / "events.log";
  test::Engine core(log, 5);
  core.ins.limits.max_position = test::kNoLimit;
  std::vector<eventlog::Record> records;
  while (records.size() < api::kEventsKept + 2000) {
    for (int i = 0; i < 4000; ++i) core.step();
    core.log.commit();
    records.clear();
    eventlog::scan(log, [&](const eventlog::Record& r) { records.push_back(r); });
  }
  CHECK(core.kinds.size() == std::variant_size_v<Event>);
  api::EventTail tail;
  std::map<OrderId, Order> orders;
  for (const eventlog::Record& r : records) {
    tail.add(r.event);
    if (const auto* a = std::get_if<OrderAccepted>(&r.event)) orders.emplace(a->order.id, a->order);
  }
  // What the event says about itself: the orders it names, as the log has them.
  const auto facts = [&](const Event& e) {
    std::vector<OrderId> ids;
    if (const auto* a = std::get_if<OrderAccepted>(&e)) ids = {a->order.id};
    if (const auto* x = std::get_if<OrderRejected>(&e)) ids = {x->order_id};
    if (const auto* t = std::get_if<Trade>(&e)) ids = {t->aggressor_id, t->resting_id};
    if (const auto* c = std::get_if<OrderCancelled>(&e)) ids = {c->order_id};
    if (const auto* m = std::get_if<OrderAmended>(&e)) ids = {m->order_id};
    if (const auto* x = std::get_if<OrderExpired>(&e)) ids = {x->order_id};
    std::vector<std::pair<AccountId, ClientOrderId>> owners;
    if (const auto* x = std::get_if<OrderRejected>(&e)) owners = {{x->account, x->client_id}};
    else
      for (const OrderId id : ids) owners.push_back({orders.at(id).account, orders.at(id).client_id});
    return std::pair(ids, owners);
  };
  std::mt19937_64 rng(3);
  std::size_t cut = 0, whole = 0;
  for (int i = 0; i < 400; ++i) {
    const auto some = [&](std::uint64_t one_in) { return rng() % one_in == 0; };
    api::EventQuery q;
    if (some(3)) q.order_id = 1 + rng() % core.s.last_id;
    if (some(2)) q.account = rng() % 5;
    if (some(2)) q.type = rng() % std::variant_size_v<Event>;
    if (some(3)) q.from = rng() % core.s.sequence;
    if (some(3)) q.to = rng() % core.s.sequence;
    q.limit = 1 + rng() % 1000;
    std::vector<api::LoggedEvent> want;
    for (std::size_t n = records.size() - api::kEventsKept; n < records.size(); ++n) {
      const eventlog::Record& r = records[n];
      const auto [ids, owners] = facts(r.event);
      const Sequence s = std::visit([](const auto& e) { return e.header.sequence; }, r.event);
      bool mine = !q.account, named = !q.order_id;
      for (const auto& o : owners) mine = mine || o.first == q.account;
      for (const OrderId id : ids) named = named || id == q.order_id;
      if (mine && named && (!q.type || q.type == r.event.index()) && s >= q.from && s <= q.to)
        want.push_back({r.number, r.event, owners[0].first, owners[0].second,
                        owners.size() > 1 ? owners[1].first : 0});
    }
    const bool more = want.size() > q.limit;
    ++(more ? cut : whole);
    if (more) want.erase(want.begin(), want.end() - static_cast<std::ptrdiff_t>(q.limit));
    const auto found = tail.find(q);
    CHECK(found.events == want && found.more == more);
    CHECK(found.oldest == records.size() - api::kEventsKept + 1);
  }
  CHECK(cut > 20 && whole > 20);
  CHECK(api::EventTail{}.find({}).events.empty() && api::EventTail{}.find({}).oldest == 0);
}

// The route: each kind of event as JSON, the strict parameters, and the same answer after a
// restart. The ops service looks for a reject the way that the fourth check does.
void events_route() {
  const auto get = [](Venue& v, std::string_view query) {
    const api::Response r = v.send("GET", "/events", {}, query);
    CHECK(r.status == 200);
    return r.body;
  };
  std::string before;
  {
    Venue v("events");
    std::string sell = order_body(2, 1, "sell");
    replace_all(sell, R"("quantity":1)", R"("quantity":5)");
    std::string ioc = order_body(7, 1);
    replace_all(ioc, "gtc", "ioc");
    replace_all(ioc, R"("quantity":1)", R"("quantity":2)");
    std::string market = order_body(2, 2);  // meets its own account's sell
    replace_all(market, R"("type":"limit","tif":"gtc","price":"100.00")",
                R"("type":"market","tif":"ioc")");
    CHECK(get(v, "") == R"({"events":[],"more":false,"oldest_record":0})");
    CHECK(v.send("POST", "/orders", sell).status == 200);
    CHECK(v.send("POST", "/orders", ioc).status == 200);
    CHECK(v.send("POST", "/orders", market).status == 200);
    CHECK(v.send("PATCH", "/orders/1", R"({"symbol":"DEMO","account":2,"price":"101.00",)"
                                       R"("quantity":9})").status == 200);
    CHECK(v.send("DELETE", "/orders/2", {}, "symbol=DEMO&account=8").status == 422);
    before = get(v, "");
    CHECK(before ==
          R"({"events":[)"
          R"({"record":1,"sequence":1,"type":"OrderAccepted","order_id":1,"account":2,"client_id":1,)"
          R"("side":"sell","order_type":"limit","tif":"gtc","price":"100.00","quantity":5},)"
          R"({"record":2,"sequence":2,"type":"OrderAccepted","order_id":2,"account":7,"client_id":1,)"
          R"("side":"buy","order_type":"limit","tif":"ioc","price":"100.00","quantity":2},)"
          R"({"record":3,"sequence":2,"type":"Trade","order_id":2,"account":7,"client_id":1,)"
          R"("side":"buy","price":"100.00","quantity":2,"remaining":0,"resting_order_id":1,)"
          R"("resting_account":2,"resting_remaining":3},)"
          R"({"record":4,"sequence":3,"type":"OrderAccepted","order_id":3,"account":2,"client_id":2,)"
          R"("side":"buy","order_type":"market","tif":"ioc","quantity":1},)"
          R"({"record":5,"sequence":3,"type":"OrderCancelled","order_id":3,"account":2,)"
          R"("client_id":2,"quantity":1,"reason":"self_trade_prevention"},)"
          R"({"record":6,"sequence":4,"type":"OrderAmended","order_id":1,"account":2,"client_id":1,)"
          R"("price":"101.00","quantity":9,"remaining":7},)"
          R"({"record":7,"sequence":5,"type":"OrderRejected","order_id":2,"account":8,)"
          R"("client_id":0,"reason":"already_terminal"}],"more":false,"oldest_record":1})");
    CHECK(get(v, "type=OrderRejected&order_id=2&limit=10").find(R"("reason":"already_terminal")") !=
          std::string::npos);
    CHECK(get(v, "limit=1").find(R"("record":7)") != std::string::npos);
    CHECK(get(v, "limit=1").ends_with(R"("more":true,"oldest_record":1})"));
    CHECK(get(v, "from_seq=6") == R"({"events":[],"more":false,"oldest_record":1})");
    for (const auto& [query, code] : std::initializer_list<std::pair<const char*, const char*>>{
             {"limit=0", "invalid_value"}, {"limit=1001", "invalid_value"},
             {"limit=", "invalid_value"}, {"type=orderrejected", "invalid_value"},
             {"type=", "invalid_value"}, {"order_id=-1", "invalid_value"},
             {"account=10000", "invalid_value"}, {"from_seq=x", "invalid_value"},
             {"to_seq=1&to_seq=2", "invalid_value"}, {"symbol=DEMO", "unknown_field"}})
      CHECK(is_error(v.send("GET", "/events", {}, query), 400, code));
  }
  Venue v("events");
  CHECK(get(v, "") == before);
}

// GET /benchmarks gives a file's bytes as they are, or 404 without one. Each file that the core
// cannot use is refused at the start. test_process.cpp has the real binary with a file and without.
void benchmarks_route() {
  const fs::path file = tmp.path / "summary.json";
  const auto refused = [&](std::string_view why) {
    try {
      (void)api::read_benchmarks(file);
      return false;
    } catch (const std::exception& e) {
      return std::string_view(e.what()).find(why) != std::string_view::npos;
    }
  };
  const auto write = [&](const std::string& bytes) { std::ofstream(file, std::ios::binary) << bytes; };
  CHECK(refused("summary.json is not a file"));
  fs::create_directory(file);
  CHECK(refused("summary.json is not a file"));
  fs::remove(file);
  write("");
  CHECK(refused("has 0 bytes"));
  std::string bytes(api::kMaxBenchmarks, ' ');
  bytes[1] = '\n';
  bytes[2] = '\0';
  write(bytes);
  CHECK(api::read_benchmarks(file) == bytes);
  write(bytes + " ");
  CHECK(refused("has 250001 bytes"));

  auto ring = std::make_unique<gateway::CommandRing>();
  api::ReadModel model;
  metrics::Metrics counters;
  const engine::Stats stats;
  const auto get = [&](std::string body) {
    api::Api a(demo(), *ring, model, counters, stats, test::no_replays,
               {.benchmarks = std::move(body)});
    return a.handle({"GET", "/benchmarks", {}, {}});
  };
  CHECK(is_error(get(""), 404, "no_benchmarks"));
  CHECK(get(bytes).status == 200 && get(bytes).body == bytes);
}

std::string text(const std::string& json, const std::string& name) {
  const auto at = json.find("\"" + name + "\":\"");
  CHECK(at != std::string::npos);
  const auto from = at + name.size() + 4;
  return json.substr(from, json.find('"', from) - from);
}

// What run() throws, or 200 and the run.
std::pair<int, std::string> replay_once(api::Replays& r) {
  try {
    return {200, r.run()};
  } catch (const api::Error& e) {
    return {e.status, e.code + ": " + e.what()};
  }
}

// POST /replay while orders come in and trade: each run has the two hashes of one record, and they
// agree. The last one is also the hash of a replay by other code, and the runs are listed.
void replays_match_the_live_core() {
  Venue v("replays");
  std::atomic<bool> done{false};
  std::vector<std::thread> clients;
  for (int t = 0; t < 4; ++t)
    clients.emplace_back([&, t] {
      for (ClientOrderId c = 1; !done; ++c) {
        std::string body = order_body(t + 1, c, t % 2 ? "sell" : "buy");
        const bool rests = c % 7 == 0;  // at a price that nobody takes, and then it is cancelled
        if (rests) replace_all(body, "100.00", t % 2 ? "101.00" : "99.00");
        const api::Response r = v.send("POST", "/orders", body);
        CHECK(r.status == 200);
        if (!rests) continue;
        const std::string id = std::to_string(test::field(r.body, "order_id"));
        CHECK(v.send("DELETE", "/orders/" + id, {}, "symbol=DEMO&account=" + std::to_string(t + 1))
                  .status == 200);
      }
    });
  std::vector<std::string> runs;
  std::uint64_t records = 0;
  // On a busy machine, 25 replays can end before the clients have sent much. A minute is the end.
  const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(1);
  for (int i = 1; i <= 25 || records <= 100; ++i) {
    CHECK(std::chrono::steady_clock::now() < end);
    const api::Response r = v.send("POST", "/replay");
    CHECK(r.status == 200 && test::field(r.body, "run") == static_cast<std::uint64_t>(i));
    CHECK(r.body.find(R"("match":true)") != std::string::npos);
    CHECK(text(r.body, "live_hash") == text(r.body, "replay_hash"));
    CHECK(test::field(r.body, "records") >= records);
    records = test::field(r.body, "records");
    CHECK(records >= test::field(r.body, "last_sequence"));
    runs.insert(runs.begin(), r.body);
  }
  done = true;
  for (std::thread& c : clients) c.join();
  const std::string last = v.send("POST", "/replay").body;
  runs.insert(runs.begin(), last);
  CHECK(test::field(last, "records") > 100 && prom::value(v.scrape(), "lob_trades_total") > 0);
  const replay::Result other = replay::run(v.log);
  CHECK(test::field(last, "records") == other.records);
  CHECK(test::field(last, "last_sequence") == other.last_sequence);
  CHECK(text(last, "live_hash") ==
        replay::hex(state_hash(other.state.book, other.state.risk, other.state.last_id, {})));
  runs.resize(api::kReplaysKept);
  CHECK(v.send("GET", "/replay").body == R"({"runs":)" + api::array(runs) + "}");
  CHECK(is_error(v.send("POST", "/replay", "{}"), 400, "invalid_json"));
  CHECK(is_error(v.send("POST", "/replay", {}, "symbol=DEMO"), 400, "unknown_field"));
  CHECK(is_error(v.send("GET", "/replay", {}, "limit=1"), 400, "unknown_field"));
}

// One replay at a time, and none directly after another. At a stop the one that runs ends at once.
void replays_are_limited_and_stop() {
  const fs::path log = tmp.path / "limited.log";
  test::Engine core(log, 3);
  for (int i = 0; i < 500; ++i) core.step();
  core.log.commit();
  const engine::LiveHash now{core.s.record, core.s.sequence,
                             state_hash(core.s.book, core.s.risk, core.s.last_id, {}), {}};
  for (const bool stop : {false, true}) {
    std::promise<void> asked, go;
    api::Replays r(log, "TEST", [&] {
      asked.set_value();
      go.get_future().wait();
      return std::optional(now);
    }, {{}, 0});
    std::pair<int, std::string> first;
    std::thread runs([&] { first = replay_once(r); });
    asked.get_future().wait();
    CHECK(replay_once(r).second.starts_with("replay_running: ") && r.list() == "[]");
    if (stop) r.stop();
    go.set_value();
    runs.join();
    if (stop) {
      CHECK(first.first == 503 && first.second.starts_with("stopping: "));
      CHECK(replay_once(r).first == 503);  // before it asks for a hash: `asked` is set already
    } else {
      CHECK(first.first == 200 && first.second.find(R"("match":true)") != std::string::npos);
      CHECK(r.list() == "[" + first.second + "]");
    }
  }
  const auto live = [&] { return std::optional(now); };
  for (const api::ReplayPace pace : {api::ReplayPace{1h, 0}, api::ReplayPace{0ms, 10'000'000}}) {
    api::Replays r(log, "TEST", live, pace);
    CHECK(replay_once(r).first == 200);
    const auto [status, why] = replay_once(r);
    CHECK(status == 429 && why.starts_with("rate_limited: the next replay can start in "));
    CHECK(why.ends_with(pace.times == 0 ? " 3600 s" : " s"));
    CHECK(r.list().find(R"("run":2)") == std::string::npos);  // it did not start
  }
}

// A replay that fails says why, without a hash, and never says match. Neither does one that ends with
// another hash.
void a_failed_replay_says_why() {
  const fs::path good = tmp.path / "good.log", bad = tmp.path / "bad.log";
  test::Engine core(good, 4);
  while (core.trades.empty() || core.s.record < 300) core.step();
  core.log.commit();
  const engine::LiveHash now{core.s.record, core.s.sequence,
                             state_hash(core.s.book, core.s.risk, core.s.last_id, {}), {}};
  const auto fails = [&](const fs::path& log, std::optional<engine::LiveHash> live,
                         const std::string& why) {
    api::Replays r(log, "TEST", [&] { return live; }, {{}, 0});
    const auto [status, got] = replay_once(r);
    expect(status == 500 && got == "replay_failed: " + why, "the reason", why, got);
    const std::string runs = r.list();
    CHECK(runs.find(R"("match":false,"error":"replay_failed","message":")" + why + "\"") !=
          std::string::npos);
    CHECK(runs.find("_hash") == std::string::npos && runs.find("true") == std::string::npos);
    CHECK(replay_once(r).first == 500);  // the next one can start
  };
  const auto at = [&](std::uint64_t record) {
    engine::LiveHash h = now;
    h.record = record;
    return h;
  };
  fails(good, std::nullopt, "the matching thread gave no hash in time");
  fails(tmp.path / "none.log", now, "the event log cannot be read");
  fails(tmp.path, now, "the event log cannot be read");
  // The log ends before the record that the live core stands at.
  fails(good, at(now.record + 1),
        "the event log is damaged after record " + std::to_string(now.record));
  // One wrong byte in the middle.
  std::string bytes = read_file(good);
  bytes[bytes.size() / 2] ^= 1;
  std::ofstream(bad, std::ios::binary) << bytes;
  const std::uint64_t whole = eventlog::scan(bad).records;
  CHECK(whole > 0 && whole < now.record);
  fails(bad, now, "the event log is damaged after record " + std::to_string(whole));
  // The live core stands between two commands, so a record inside one is not where it stands.
  std::uint64_t trade = 0;
  eventlog::scan(good, [&](const eventlog::Record& r) {
    if (!trade && std::holds_alternative<Trade>(r.event)) trade = r.number;
  });
  fails(good, at(trade - 1),
        "the event log is damaged after record " + std::to_string(trade - 1));
  // Whole records, but a trade that the matching code does not make.
  fs::remove(bad);
  Trade made_up = core.trades.front();
  made_up.header.sequence = 1;
  eventlog::Writer w(bad, "TEST");
  w.append(std::vector<Event>{made_up});
  w.commit();
  fails(bad, at(1), "record 1 of the log does not agree with the matching code");

  api::Replays no_memory(good, "TEST", []() -> std::optional<engine::LiveHash> { throw std::bad_alloc(); },
                         {{}, 0});
  for (int i = 0; i < 2; ++i)
    CHECK(replay_once(no_memory).second == "replay_failed: a fault in the core");
  // Also after an exception that leaves run(), as one from the log line of the failure would.
  api::Replays leaves(good, "TEST", []() -> std::optional<engine::LiveHash> { throw 1; }, {{}, 0});
  for (int i = 0; i < 2; ++i) {
    bool left = false;
    try {
      (void)leaves.run();
    } catch (int) {
      left = true;
    }
    CHECK(left);
  }
  engine::LiveHash other = now;
  ++other.hash;
  api::Replays r(good, "TEST", [&] { return std::optional(other); }, {{}, 0});
  const auto [status, run] = replay_once(r);
  CHECK(status == 200 && run.find(R"("match":false)") != std::string::npos);
  CHECK(text(run, "live_hash") == replay::hex(other.hash));
  CHECK(text(run, "replay_hash") == replay::hex(now.hash));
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
  reject_is_never_a_success();
  strict_parser();
  body_limit();
  overload_and_timeout();
  order_rate_limit();
  open_order_limit();
  open_orders_of_an_account();
  account_range();
  concurrent_clients();
  matching_does_not_wait();
  a_book_reader_holds_up_no_report();
  diff_buffer();
  restart_keeps_the_market();
  orders_go_on_after_a_restart();
  restart_after_any_command();
  events_match_the_log();
  events_route();
  benchmarks_route();
  replays_match_the_live_core();
  replays_are_limited_and_stop();
  a_failed_replay_says_why();
  ws_requests();
  return 0;
}
