// lob_core: recovers one instrument's state from its snapshot and event log, runs its matching
// engine until SIGINT or SIGTERM, then stops it cleanly (design-doc/02 6.2, 6.4). Requests reach
// its ring through the server and the API edge (T17, core/src/server and core/src/api).
//   lob_core                run. LOB_LISTEN: the address to listen on, 127.0.0.1:8080 without it.
//   lob_core --probe <url>  ask a running one: exit 0 if GET <url> answers 200, else 1.
// Exit codes of a run: 0 stopped by a signal, 1 failed or refused to start, 2 wrong arguments, 3
// another process has the event log.
#include <pthread.h>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "api/api.hpp"
#include "api/feed.hpp"
#include "engine/engine.hpp"
#include "log/recovery.hpp"
#include "server/server.hpp"
int main(int argc, char** argv) {
  const std::vector<std::string> args(argv + 1, argv + argc);
  if (args.size() == 2 && args[0] == "--probe") {
    try {
      return lob::server::probe(args[1], std::chrono::seconds(3)) ? 0 : 1;
    } catch (const std::exception& e) {
      std::cerr << "lob_core --probe: " << e.what() << std::endl;
      return 1;
    }
  }
  if (!args.empty()) {
    std::cerr << "usage: lob_core [--probe http://<IPv4 address>:<port>/<path>]" << std::endl;
    return 2;
  }
  // Blocked before any thread starts, so every thread inherits the mask and only sigwait gets them.
  sigset_t stop;
  sigemptyset(&stop);
  sigaddset(&stop, SIGINT);
  sigaddset(&stop, SIGTERM);
  pthread_sigmask(SIG_BLOCK, &stop, nullptr);
  // shortcut: one built-in instrument (tick 0.01); load instruments from config when T17 needs
  // more than one.
  const lob::Instrument ins{
      "DEMO", {1, 2}, 1, {1, 1'000'000}, {10'000, 100'000, 10'000'000'000, 1'000}};
  try {
    auto ring = std::make_unique<lob::gateway::CommandRing>();  // slots are inline: heap
    const auto log = lob::eventlog::default_dir() / (ins.symbol + ".log");
    const auto snapshot = lob::snapshot::default_dir() / (ins.symbol + ".snap");
    // Held until this process ends, so no other one cuts or appends to the log.
    const lob::eventlog::Lock lock(log);
    // Recovery (T12) comes first: if it throws, no engine runs and no gateway opens on the ring.
    const auto start = std::chrono::steady_clock::now();
    auto recovered = lob::recovery::recover(log, snapshot);
    // The engine feeds the API's read model: reports back to the requests, events into market
    // data. Declared before the engine, the feed and the model outlive it.
    lob::api::ReadModel model(recovered.state, recovered.last_trades);
    lob::api::Feed feed(
        [&model](const lob::api::Feed::Batch& b) { model.on_batch(b.events, b.reports); });
    lob::engine::Engine engine(
        ins, *ring, log, [&feed](const lob::engine::ExecutionReport& r) { feed.on_report(r); },
        [&feed](const std::vector<lob::Event>& e) { feed.on_batch(e); },
        std::move(recovered.state), snapshot);
    const auto took = std::chrono::steady_clock::now() - start;
    // The only producer. It goes on where the log ends.
    lob::api::Api api(ins, *ring, model,
                      {recovered.last_sequence + 1, std::move(recovered.client_ids)});
    if (!recovered.snapshot_refused.empty())
      std::cerr << "lob-m-e core: " << recovered.snapshot_refused
                << "; replayed the whole log instead" << std::endl;
    std::cout << "{\"event\":\"recovered\",\"records\":" << recovered.records
              << ",\"last_sequence\":" << recovered.last_sequence
              << ",\"snapshot_record\":" << recovered.snapshot_record
              << ",\"cut_bytes\":" << recovered.cut_bytes << ",\"recovery_us\":"
              << std::chrono::duration_cast<std::chrono::microseconds>(took).count()
              << ",\"state_hash\":\"" << recovered.state_hash << "\"}" << std::endl;
    std::cout << "lob-m-e core " << lob::kVersion << ": " << ins.symbol
              << " matching thread running, event log " << log.string() << std::endl;
    const char* env = std::getenv("LOB_LISTEN");
    const std::string address = env && *env ? env : "127.0.0.1:8080";
    lob::server::Server server(address, api, model, ins);
    std::cout << "listening on " << address << ", port " << server.port() << std::endl;
    int sig = 0;
    sigwait(&stop, &sig);
    // The server first: every command that it pushed is then in the ring, and none comes later.
    server.stop();
    engine.stop();
    std::cout << "signal " << sig << ": ring drained, log committed, matching thread stopped"
              << " (last order id " << engine.last_id() << ")" << std::endl;
  } catch (const lob::eventlog::Locked& e) {
    std::cerr << "lob-m-e core: " << e.what() << "; not started" << std::endl;
    return 3;
  } catch (const std::exception& e) {
    std::cerr << "lob-m-e core: " << e.what() << std::endl;
    return 1;
  }
  return 0;
}
