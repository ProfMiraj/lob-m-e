// T17: the server (core/src/server) on real sockets, around the engine of venue.hpp. Clause 2 of
// issue #17 (health and metrics respond under load) is health_and_metrics_under_load. Malformed
// bytes in depth: test_http.cpp and test_websocket.cpp. The real process: test_process.cpp.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "check.hpp"
#include "client.hpp"
#include "server/server.hpp"
#include "venue.hpp"
using namespace lob;
using namespace std::chrono_literals;
using server::Limits;
using test::Client;
using test::client_frame;
using test::field;
using test::order_body;
using test::request;
using Clock = std::chrono::steady_clock;
namespace {
struct Core {
  test::Venue venue;
  server::Server server;
  explicit Core(const std::string& name, Limits limits = {}, std::string domain = {})
      : venue(name),
        server("127.0.0.1:0", venue.api, venue.model, test::demo(), limits, std::move(domain)) {}
  Client client() { return Client(server.port()); }
  Client websocket(int receive_buffer = 0) {
    return test::websocket(server.port(), receive_buffer);
  }
  std::string snapshot() { return api::ws_snapshot(test::demo(), venue.model.snapshot()); }
};

// Order i of load client t. Even clients buy and odd ones sell at one price, so orders trade; each
// uses 100 accounts, so that no account meets its risk limit of orders a second.
std::string load_order(int t, ClientOrderId i) {
  return request("POST", "/orders", order_body(static_cast<AccountId>(t * 100) + i % 100, i,
                                               t % 2 ? "sell" : "buy"));
}

bool is_error(const std::optional<test::Answer>& a, int status, const std::string& code) {
  return a && a->status == status && a->body.starts_with(R"({"error":")" + code + "\"");
}
bool is_close(const std::optional<test::ServerFrame>& f, int code) {
  return f && f->first == 0x88 &&
         f->payload == std::string{static_cast<char>(code >> 8), static_cast<char>(code & 0xFF)};
}
// Tries for up to 10 seconds: a thread of the server needs a moment to end.
template <class F>
void await(F done) {
  const auto until = Clock::now() + 10s;
  while (!done()) {
    CHECK(Clock::now() < until);
    std::this_thread::sleep_for(5ms);
  }
}

// One connection carries any number of requests, also several in one write, and an error of the
// API does not end it.
void requests_on_one_connection() {
  Core core("requests");
  Client c = core.client();
  const auto health = c.ask(request("GET", "/health"));
  CHECK(health && health->status == 200);
  CHECK(health->body == core.venue.send("GET", "/health").body);
  CHECK(health->head.find("\r\nContent-Type: application/json\r\n") != std::string::npos);

  CHECK(c.send(request("POST", "/orders", order_body(1, 1)) + request("GET", "/book/DEMO?depth=1") +
               request("GET", "/nope") + request("GET", "/health", "{}") +
               request("POST", "/health")));
  CHECK(field(c.answer()->body, "sequence") == 1);
  CHECK(c.answer()->body == core.venue.send("GET", "/book/DEMO", {}, "depth=1").body);
  CHECK(is_error(c.answer(), 404, "not_found"));
  CHECK(is_error(c.answer(), 400, "invalid_json"));  // a body on GET, which is not the next request
  const auto post = c.answer();
  CHECK(is_error(post, 405, "method_not_allowed"));
  CHECK(post->head.find("\r\nAllow: GET\r\n") != std::string::npos);

  // The answer to HEAD has no body, so the next answer starts right after it.
  CHECK(c.send(request("HEAD", "/health") + request("GET", "/health")));
  CHECK(c.answer(true)->status == 405);
  CHECK(c.answer()->body == health->body);

  const auto last = c.ask(request("GET", "/health", {}, "Connection: close\r\n"));
  CHECK(last && last->status == 200);
  CHECK(last->head.find("\r\nConnection: close\r\n") != std::string::npos);
  CHECK(c.ended());
}

// A page of another site can make a visitor's browser send any of these requests, without asking the
// core first. The browser names the page's site in Origin, so each such request gets 403 and nothing
// happens: no order, no WebSocket, no other route.
void pages_of_other_sites_are_refused() {
  Core core("origin", {}, "Lob.example.org");
  Client c = core.client();
  ClientOrderId next = 0;
  Sequence orders = 0;
  const auto handshake = [](const std::string& headers) {
    std::string h = test::kHandshake;
    return h.insert(h.find("\r\n") + 2, headers);
  };
  const std::string foreign[] = {
      "https://evil.example",
      "null",
      "",
      "http://localhost.evil.example",
      "http://127.0.0.1.evil.example",
      "https://lob.example.org.evil.example",
      "https://evil-lob.example.org",
      "http://evil.localhost",
      "http://localhost@evil.example",
      "http://localhost:80@evil.example",
      "https://lob.example.org:443@evil.example",
      "http://evil.example/http://localhost",
      "http://localhost/",
      "http://localhost:",
      "http://localhost, http://evil.example",
      "http://evil.example:65536",
      "localhost",
      "//localhost",
      "x://localhost",
  };
  std::vector<std::string> refused;
  for (const std::string& o : foreign) refused.push_back("Origin: " + o + "\r\n");
  refused.push_back("Origin: http://localhost\r\nOrigin: http://localhost\r\n");
  refused.push_back("origin: http://localhost\r\nORIGIN: https://evil.example\r\n");
  for (const std::string& headers : refused) {
    const std::string text = "Content-Type: text/plain\r\n" + headers;  // no preflight for POST
    for (const std::string& r :
         {request("POST", "/orders", order_body(1, ++next), text), handshake(headers),
          request("PATCH", "/orders/1", R"({"symbol":"DEMO","account":1,"price":"1.00",)"
                                        R"("quantity":1})", headers),
          request("DELETE", "/orders/1?symbol=DEMO&account=1", {}, headers),
          request("GET", "/position?account=1", {}, headers), request("GET", "/nope", {}, headers)}) {
      const auto a = c.ask(r);
      if (!is_error(a, 403, "forbidden_origin")) std::cerr << r << (a ? a->body : "(closed)") << "\n";
      CHECK(is_error(a, 403, "forbidden_origin"));
    }
  }
  // The project's own pages, on any port, and clients that are no web page.
  for (const std::string& headers :
       {std::string{}, std::string("Origin: http://localhost\r\n"),
        std::string("Origin: https://localhost:8443\r\n"),
        std::string("Origin: http://127.0.0.1:5173\r\n"),
        std::string("Origin: http://localhost:65536\r\n"),  // no port, but the host decides
        std::string("Origin: https://lob.example.org\r\n")}) {
    const auto a = c.ask(request("POST", "/orders", order_body(1, ++next), headers));
    CHECK(a && a->status == 200 && field(a->body, "sequence") == ++orders);  // no refused one took it
    CHECK(core.client().ask(handshake(headers))->status == 101);
  }
  // Without a domain, its pages are foreign too.
  Core local("no-domain");
  CHECK(is_error(local.client().ask(request("GET", "/health", {}, "Origin: https://\r\n")), 403,
                 "forbidden_origin"));
  CHECK(is_error(local.client().ask(handshake("Origin: https://lob.example.org\r\n")), 403,
                 "forbidden_origin"));
}

// After a request that the parser refuses, nobody knows where the next one starts. So what follows
// it never runs: this is where a request that Caddy did not see would hide.
void a_malformed_request_ends_the_connection() {
  Core core("malformed");
  const std::string hidden = request("POST", "/orders", order_body(1, 1));
  const std::string post = "POST /orders HTTP/1.1\r\nHost: x\r\nContent-Length: ";
  const std::pair<std::string, int> table[] = {
      {post + "0\r\nContent-Length: 9\r\n\r\n", 400},
      {"GET /health HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 411},
      {"GET /health HTTP/1.1\nHost: x\n\n", 400}};
  for (const auto& [malformed, status] : table) {
    Client c = core.client();
    const auto a = c.ask(malformed + hidden);
    CHECK(a && a->status == status);
    CHECK(a->head.find("\r\nConnection: close\r\n") != std::string::npos);
    CHECK(c.ended());
  }
  // Before the body arrives.
  CHECK(is_error(core.client().ask(post + "4097\r\n\r\n"), 413, "body_too_large"));
  // The rest of a refused body can be on its way. If the server closed at once, the first of these
  // would bring a reset, which can destroy the answer before the client reads it.
  Client late = core.client();
  CHECK(is_error(late.ask(post + "9999999\r\n\r\n"), 413, "body_too_large"));
  for (int i = 0; i < 2; ++i) {
    CHECK(late.send(std::string(1000, 'x')));
    std::this_thread::sleep_for(50ms);
  }
  CHECK(field(core.client().ask(hidden)->body, "sequence") == 1);  // so no hidden one took it

  // The server reads on for a second, for the sake of its answer, but not for as long as a client
  // sends. One thread cannot send without a gap, and in a gap the server closes in any case.
  Client flood[2] = {core.client(), core.client()};
  const std::string noise(1 << 20, 'x');
  const auto start = Clock::now();
  std::vector<std::thread> senders;
  for (int i = 0; i < 8; ++i)
    senders.emplace_back([&, i] {
      while (Clock::now() - start < 10s && flood[i % 2].send(noise)) {
      }
    });
  for (std::thread& s : senders) s.join();
  CHECK(Clock::now() - start < 2500ms);
}

// A request has its whole time from its first byte: more bytes do not give it more time.
void slow_clients_are_closed() {
  Limits limits;
  limits.request = 500ms;
  limits.idle = 600ms;
  Core core("slow", limits);
  for (const char* part : {"G", "GET /health HTTP/1.1\r\nHost: x\r\n",
                           "POST /orders HTTP/1.1\r\nHost: x\r\nContent-Length: 9\r\n\r\n{"}) {
    Client c = core.client();
    CHECK(is_error(c.ask(part), 408, "request_timeout") && c.ended());
  }
  Client drip = core.client();
  await([&] { return drip.ready() || !drip.send("G"); });
  CHECK(is_error(drip.answer(), 408, "request_timeout"));

  CHECK(core.client().ended());  // it never sent anything
  Client idle = core.client();
  CHECK(idle.ask(request("GET", "/health"))->status == 200);
  CHECK(idle.ended());
}

void connection_limits() {
  Limits limits;
  limits.connections = 3;
  limits.websockets = 1;
  Core core("limits", limits);
  Client a = core.client();
  CHECK(a.ask(request("GET", "/health"))->status == 200);
  {
    Client b = core.client();
    Client ws = core.websocket();
    Client over = core.client();
    CHECK(is_error(over.answer(), 503, "too_many_connections") && over.ended());
    // One more WebSocket than allowed: refused, and the connection goes on.
    CHECK(is_error(b.ask(test::kHandshake), 503, "too_many_connections"));
    CHECK(b.ask(request("GET", "/health"))->status == 200);
  }
  // Both are gone, so their places are free again.
  await([&] {
    const auto r = core.client().ask(test::kHandshake);
    return r && r->status == 101;
  });
}

// Each connection has a thread, and the server joins the ended ones when the next client comes. So
// many short connections, from several clients at once, find a place every time.
void many_short_connections() {
  Core core("short");
  constexpr int kClients = 8, kRequests = 2000;
  static_assert(kRequests > 10 * Limits{}.connections);
  std::vector<std::thread> clients;
  for (int t = 0; t < kClients; ++t)
    clients.emplace_back([&] {
      for (int i = 0; i < kRequests / kClients; ++i) {
        Client c = core.client();
        c.end_with_reset();
        const auto a = c.ask(request("GET", "/health", {}, "Connection: close\r\n"));
        CHECK(a && a->status == 200);
      }
    });
  for (std::thread& c : clients) c.join();
}

void websocket_market_data() {
  Limits limits;
  limits.snapshot = 300ms;
  Core core("websocket", limits);
  CHECK(core.venue.send("POST", "/orders", order_body(1, 1)).status == 200);
  const auto start = Clock::now();
  Client ws = core.websocket();
  const auto first = ws.frame();
  CHECK(first && first->first == 0x81 && first->payload == core.snapshot());

  // Then each change of the market, in order, none twice.
  Sequence sent = field(first->payload, "sequence");
  for (ClientOrderId c = 2; c <= 20; ++c) {
    CHECK(core.venue.send("POST", "/orders", order_body(c % 3, c, c % 2 ? "buy" : "sell")).status ==
          200);
    const auto f = ws.frame();
    CHECK(f && f->first == 0x81);
    CHECK(f->payload == api::ws_diff(test::demo(), core.venue.model.diffs_after(sent++)->front()));
  }

  // A resnapshot, but not more than one in each `snapshot` time.
  CHECK(ws.send(client_frame(0x81, R"({"type":"resnapshot"})")));
  CHECK(ws.frame()->payload == core.snapshot());
  CHECK(Clock::now() - start >= limits.snapshot);

  CHECK(ws.send(client_frame(0x89, "are you there")));
  const auto pong = ws.frame();
  CHECK(pong->first == 0x8A && pong->payload == "are you there");
  CHECK(ws.send(client_frame(0x88, "\x03\xE8")));
  CHECK(is_close(ws.frame(), 1000) && ws.ended());

  const std::pair<std::string, int> refused[] = {
      {client_frame(0x81, R"({"type":"subscribe"})"), 1008},
      {client_frame(0x82, "x"), 1003},
      {"\x81\x01x", 1002}};
  for (const auto& [bytes, code] : refused) {
    Client c = core.websocket();
    CHECK(c.frame()->payload == core.snapshot());
    CHECK(c.send(bytes));
    CHECK(is_close(c.frame(), code) && c.ended());
  }

  Client c = core.client();
  CHECK(is_error(c.ask(request("GET", "/ws/")), 400, "bad_request"));
  CHECK(is_error(c.ask(request("GET", "/ws/?symbol=DEMO")), 400, "unknown_field"));
  CHECK(is_error(c.ask(request("POST", "/ws/")), 405, "method_not_allowed"));
  CHECK(is_error(c.ask(request("GET", "/ws")), 404, "not_found"));
}

// When more diffs passed in one tick than the read model keeps, the client gets the whole book
// again in place of them. Here the market moves without an engine, 2000 times at once.
void a_client_too_far_behind_gets_a_snapshot() {
  auto ring = std::make_unique<gateway::CommandRing>();
  api::ReadModel model;
  metrics::Metrics counters;
  const engine::Stats stats;
  api::Api api(test::demo(), *ring, model, counters, stats, test::no_replays);
  Limits limits;
  limits.tick = 200ms;
  limits.snapshot = 0ms;
  server::Server server("127.0.0.1:0", api, model, test::demo(), limits);
  Client ws = test::websocket(server.port());
  Sequence at = field(ws.frame()->payload, "sequence");
  CHECK(at == 0);
  for (Sequence s = 1; s <= 2000; ++s) test::rest(model, s);
  int snapshots = 0;
  while (at < 2000) {
    const std::string m = ws.frame()->payload;
    const Sequence s = field(m, "sequence");
    if (m.starts_with(R"({"type":"snapshot")")) {
      CHECK(s > at);
      ++snapshots;
    } else {
      CHECK(s == at + 1);
    }
    at = s;
  }
  CHECK(snapshots > 0);
}

// A client that is gone without a word gives no error: the pings find it.
void a_silent_websocket_is_closed() {
  Limits limits;
  limits.ping = 200ms;
  limits.tick = 10ms;
  Core core("silent", limits);
  Client silent = core.websocket();
  CHECK(silent.frame()->first == 0x81);
  for (int i = 0; i < 2; ++i) CHECK(silent.frame()->first == 0x89);
  CHECK(silent.ended());
  Client alive = core.websocket();
  CHECK(alive.frame()->first == 0x81);
  for (int i = 0; i < 6; ++i) {
    CHECK(alive.frame()->first == 0x89);
    CHECK(alive.send(client_frame(0x8A, "")));
  }
}

// A WebSocket client that asks for more and more and reads none of it, or a few bytes at a time:
// the server gives up on it after the write time, and meanwhile every order gets its answer.
void a_stalled_reader_is_closed(bool sips) {
  Limits limits;
  limits.websockets = 1;
  limits.write = 300ms;
  limits.tick = 1ms;
  limits.snapshot = 0ms;
  Core core(sips ? "sips" : "stalled", limits);
  for (int i = 0; i < 500; ++i) {  // a book of 500 levels: about 20 kB for each snapshot
    std::string body = order_body(1, static_cast<ClientOrderId>(i));
    body.replace(body.find("100.00"), 6, std::to_string(50 + i / 100) + "." +
                                             std::to_string(10 + i % 100 % 90));
    CHECK(core.venue.send("POST", "/orders", body).status == 200);
  }
  Client stalled = core.websocket(4096);
  std::atomic<bool> closed{false};
  std::thread asks([&] {
    const auto until = Clock::now() + 20s;
    while (stalled.send(client_frame(0x81, R"({"type":"resnapshot"})")) &&
           (!sips || stalled.sip())) {
      CHECK(Clock::now() < until);
      std::this_thread::sleep_for(1ms);
    }
    closed = true;
  });
  Client c = core.client();
  for (ClientOrderId i = 0; !closed || i < 100; ++i)
    CHECK(c.ask(load_order(2, i))->status == 200);
  asks.join();
  await([&] { return c.ask(test::kHandshake)->status == 101; });  // its place is free again
}

// The server reads at most 4096 bytes of a WebSocket's frames in each tick, however many come.
void a_flood_waits_for_the_ticks() {
  Limits limits;
  limits.tick = 50ms;
  Core core("flood", limits);
  Client ws = core.websocket();
  CHECK(ws.frame()->first == 0x81);
  constexpr int kPings = 160;  // of 131 bytes: more than 5 buffers
  std::string pings;
  for (int i = 0; i < kPings; ++i) pings += client_frame(0x89, std::string(125, 'x'));
  const auto start = Clock::now();
  CHECK(ws.send(pings));
  for (int i = 0; i < kPings; ++i) CHECK(ws.frame()->first == 0x8A);
  CHECK(Clock::now() - start >= 5 * limits.tick);  // 6 reads
}

// The shutdown of lob_core: server first, then the engine. When stop() returns, every order that a
// client got through is in the log and has its answer, and none can come after it. In main.cpp the
// scope of the server gives this order.
void stop_answers_what_it_took() {
  Core core("stop");
  std::vector<std::thread> clients;
  std::atomic<Sequence> answered{0};
  for (int t = 0; t < 4; ++t)
    clients.emplace_back([&, t] {
      Client c = core.client();
      for (ClientOrderId i = 0;; ++i) {
        const auto a = c.ask(load_order(t, i));
        if (!a) return;  // the server stopped
        CHECK(a->status == 200);  // 504 here is an order that the engine did not take any more
        ++answered;
      }
    });
  await([&] { return answered >= 200; });
  core.server.stop();
  const Sequence at_stop = core.venue.model.committed();
  core.venue.engine.stop();
  for (std::thread& c : clients) c.join();
  CHECK(at_stop == answered);  // so the engine had nothing left to do for a client
  CHECK(eventlog::scan(core.venue.log).last_sequence == answered);
}

// A clean stop does not wait for the clients, whatever state their connections are in.
void stop_with_open_connections() {
  Core core("open");
  Client fresh = core.client(), idle = core.client(), half = core.client();
  CHECK(idle.ask(request("GET", "/health"))->status == 200);
  CHECK(half.send("POST /orders HTTP/1.1\r\nHost: x\r\nContent-Length: 200\r\n\r\n{"));
  Client ws = core.websocket();
  CHECK(ws.frame()->first == 0x81);
  const auto start = Clock::now();
  core.server.stop();
  const auto took = Clock::now() - start;
  CHECK(took < 5s);  // all of these limits are longer
  CHECK(is_close(ws.frame(), 1001) && ws.ended());
  CHECK(fresh.ended() && idle.ended() && half.ended());
  CHECK(!core.client().connected);
  core.server.stop();  // does nothing
}

// A program can send many requests in one write and read no answer until the server has stopped. The
// kernel still holds requests that the server did not read. A close would then be a reset, which
// destroys the answers that are on their way. So the server first reads what is left.
void stop_keeps_the_answers_on_their_way() {
  constexpr ClientOrderId kOrders = 100;
  constexpr int kReads = 400;  // about 19 kB for each answer: more than the kernel holds for a client
  Core core("late");
  Client late(core.server.port(), 16384);  // less than the answers of the orders
  std::string all;
  for (ClientOrderId i = 0; i < kOrders; ++i) all += load_order(0, i);
  for (int i = 0; i < kReads; ++i) all += request("GET", "/events?limit=1000");
  all += load_order(0, kOrders);  // it arrives whole, but the server does not start it
  CHECK(late.send(all));
  await([&] { return core.venue.model.committed() >= kOrders; });
  const auto start = Clock::now();
  core.server.stop();
  CHECK(Clock::now() - start < 5s);  // `late` keeps its end open
  for (Sequence s = 1; s <= kOrders; ++s) {
    const auto a = late.answer();
    CHECK(a && a->status == 200 && field(a->body, "sequence") == s);
  }
  int reads = 0;
  for (; const auto a = late.answer(); ++reads) CHECK(a->status == 200);
  CHECK(!late.reset);
  CHECK(reads <= kReads - 100);  // so more was left than the 4096 bytes that the server reads at once
  core.venue.engine.stop();
  CHECK(eventlog::scan(core.venue.log).last_sequence == kOrders);
}

// The same for a WebSocket: a ping that the server did not read must not destroy the close code.
void stop_after_a_ping() {
  Limits limits;
  limits.tick = 10s;  // so the server reads nothing between the ping and the stop
  Core core("ping", limits);
  Client ws = core.websocket();
  CHECK(ws.frame()->first == 0x81);
  CHECK(ws.send(client_frame(0x89, "are you there")));
  core.server.stop();
  std::this_thread::sleep_for(20ms);  // a reset can come a moment after the normal end
  CHECK(is_close(ws.frame(), 1001) && ws.ended() && !ws.reset);
}

// Clause 2: "health and metrics respond under load". Four clients send orders as fast as the core
// answers them, two WebSockets follow the market, one more does not read, and four connections do
// nothing. Meanwhile every GET /health and GET /metrics answers 200 within kBound. The bound is the
// API's own report timeout, not a measure of speed: a machine that is slower than this gives order
// commands no answer either.
void health_and_metrics_under_load() {
  constexpr auto kBound = api::kReportTimeout;
  constexpr int kOrders = 1000, kPolls = 200;
  Limits limits;
  limits.snapshot = 0ms;  // the followers fall behind on a fast machine: a whole book in each tick
  Core core("load", limits);
  std::atomic<int> orders{0};
  std::atomic<int> polling{2};
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t)
    threads.emplace_back([&, t] {
      Client c = core.client();
      for (ClientOrderId i = 0; polling > 0; ++i) {
        const auto a = c.ask(load_order(t, i));
        CHECK(a && a->status == 200);
        ++orders;
      }
    });
  std::vector<std::thread> followers;
  for (int t = 0; t < 2; ++t)
    followers.emplace_back([&] {
      Client ws = core.websocket();
      int messages = 0;
      while (const auto f = ws.frame()) messages += f->first == 0x81;  // until the server stops
      CHECK(messages > 0);
    });
  Client stalled = core.websocket(4096);
  std::vector<Client> idle;
  for (int i = 0; i < 4; ++i) idle.push_back(core.client());

  std::chrono::microseconds slowest[2]{};
  int polls[2]{};
  for (int p = 0; p < 2; ++p)
    threads.emplace_back([&, p] {
      Client c = core.client();
      for (; polls[p] < kPolls || orders < kOrders; ++polls[p]) {
        const auto start = Clock::now();
        const auto a = c.ask(request("GET", p ? "/metrics" : "/health"));
        const auto took = Clock::now() - start;
        CHECK(a && a->status == 200 && !a->body.empty());
        CHECK(took < kBound);
        slowest[p] = std::max(slowest[p],
                              std::chrono::duration_cast<std::chrono::microseconds>(took));
      }
      --polling;
    });
  for (std::thread& t : threads) t.join();
  core.server.stop();
  for (std::thread& t : followers) t.join();
  std::cout << "under " << orders << " orders from 4 clients: /health " << polls[0]
            << " answers, slowest " << slowest[0].count() << " us; /metrics " << polls[1]
            << " answers, slowest " << slowest[1].count() << " us" << std::endl;
}

void the_probe() {
  std::optional<Core> core(std::in_place, "probe");
  const std::string url = "http://127.0.0.1:" + std::to_string(core->server.port());
  CHECK(server::probe(url + "/health", 5s));
  CHECK(!server::probe(url + "/nope", 5s));
  core.reset();
  CHECK(!server::probe(url + "/health", 5s));
  for (const char* bad : {"127.0.0.1:8080/health", "http://127.0.0.1:8080", "http://core:80/health",
                          "http://127.0.0.1/health", "http://127.0.0.1:65536/health"}) {
    bool refused = false;
    try {
      (void)server::probe(bad, 1s);
    } catch (const std::runtime_error&) {
      refused = true;
    }
    CHECK(refused);
  }
}

// The number of the next descriptor that this process opens.
int next_descriptor() {
  const int fd = ::dup(1);
  CHECK(fd > 0);
  ::close(fd);
  return fd;
}
}  // namespace

int main() {
  const int descriptors = next_descriptor();
  requests_on_one_connection();
  pages_of_other_sites_are_refused();
  a_malformed_request_ends_the_connection();
  slow_clients_are_closed();
  connection_limits();
  many_short_connections();
  websocket_market_data();
  a_client_too_far_behind_gets_a_snapshot();
  a_silent_websocket_is_closed();
  a_stalled_reader_is_closed(false);
  a_stalled_reader_is_closed(true);
  a_flood_waits_for_the_ticks();
  stop_answers_what_it_took();
  stop_with_open_connections();
  stop_keeps_the_answers_on_their_way();
  stop_after_a_ping();
  health_and_metrics_under_load();
  the_probe();
  CHECK(next_descriptor() == descriptors);  // no connection left one open
  return 0;
}
