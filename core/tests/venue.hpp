#pragma once
// lob_core without its process, for the tests of the API edge (T17): test_api.cpp calls it in
// process, test_server.cpp through sockets. Log files live in one temp directory, removed at exit.
#include <unistd.h>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "api/api.hpp"
#include "api/feed.hpp"
#include "log/recovery.hpp"
#include "metrics/metrics.hpp"
#include "prom_text.hpp"
namespace lob::test {
struct TempDir {
  std::filesystem::path path =
      std::filesystem::temp_directory_path() / ("lob-api-" + std::to_string(::getpid()));
  TempDir() {
    std::filesystem::remove_all(path);
    std::filesystem::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};
inline const TempDir tmp;

// The instrument lob_core runs (core/src/main.cpp); docs/api.md's examples assume it.
inline Instrument demo() {
  return {"DEMO", {1, 2}, 1, {1, 1'000'000}, {10'000, 100'000, 10'000'000'000, 1'000}};
}

// For an Api without an engine, in a test that asks for no replay.
inline api::Replays no_replays{{}, {}, {}};

// Recovery, ring, metrics, read model, feed, engine and API, wired as lob_core wires them: a second
// Venue of the same name is a restart on the first one's log, from its snapshot if there is one.
// Destroyed in reverse: the engine drains into the feed and the feed into the model before it goes.
struct Venue {
  std::filesystem::path log, snap;
  std::uint64_t open_orders;  // the limit
  api::EventTail events;
  recovery::Recovered recovered = recovery::recover(
      log, snap, [this](const eventlog::Record& r) { events.add(r.event); });
  std::unique_ptr<gateway::CommandRing> ring = std::make_unique<gateway::CommandRing>();
  metrics::Metrics counters;
  api::ReadModel model{recovered.state, recovered.last_trades, std::move(events)};
  api::Feed feed{[this](const api::Feed::Batch& b) { model.on_batch(b.events, b.reports); }};
  engine::Engine engine{demo(), *ring, log,
                        [this](const engine::ExecutionReport& r) {
                          counters.on_report(r);
                          feed.on_report(r);
                        },
                        [this](const std::vector<Event>& e) { feed.on_batch(e); },
                        std::move(recovered.state)};
  // One replay directly after another: a test has no time to wait.
  api::Replays replays{log, "DEMO", [this] { return engine.live_hash(); }, {{}, 0}};
  api::Api api{demo(), *ring, model, counters, engine.stats(), replays,
               {.start = {recovered.last_sequence + 1, std::move(recovered.client_ids)},
                .orders_per_second = 1'000'000,  // no limit that a test can meet
                .open_orders = open_orders,
                .benchmarks = R"({"schema":"lob-bench-summary/1"})"}};
  explicit Venue(const std::string& name, std::uint64_t most_open = api::kMaxOpenOrders)
      : log(tmp.path / name / "DEMO.log"),
        snap(tmp.path / name / "DEMO.snap"),
        open_orders(most_open) {}
  api::Response send(std::string_view method, std::string_view path, std::string_view body = {},
                     std::string_view query = {}) {
    return api.handle({method, path, query, body});
  }
  prom::Text scrape() { return prom::parse(send("GET", "/metrics").body); }
};

inline std::string order_body(AccountId account, ClientOrderId cid, std::string_view side = "buy") {
  return R"({"symbol":"DEMO","account":)" + std::to_string(account) + R"(,"client_id":)" +
         std::to_string(cid) + R"(,"side":")" + std::string(side) +
         R"(","type":"limit","tif":"gtc","price":"100.00","quantity":1})";
}

// Command s as one batch, for a read model without an engine: a buy that rests alone at price s.
inline void rest(api::ReadModel& m, Sequence s) {
  const Order o{s, s, 1, Side::Buy, OrderType::Limit, TimeInForce::GoodTillCancelled,
                static_cast<PriceTicks>(s), 1, 1, s, 0, OrderState::Accepted};
  m.on_batch({OrderAccepted{{kEventSchemaVersion, s, 0}, o}},
             {{engine::ReportKind::Accepted, s, 1, s, s, o.price, 1, 1, {}}});
}
}  // namespace lob::test
