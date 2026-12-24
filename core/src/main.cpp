// lob_core: runs the matching engine for one instrument until SIGINT or SIGTERM, then stops it
// cleanly (design-doc/02 6.2). Requests reach its ring through the API edge (T17, core/src/api);
// until its server (T17 part 2) listens, nothing feeds it.
#include <pthread.h>
#include <csignal>
#include <exception>
#include <iostream>
#include <memory>
#include <vector>
#include "api/api.hpp"
#include "engine/engine.hpp"
int main() {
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
    // The engine feeds the API's read model: reports back to the requests, events into market
    // data. Declared before the engine, the model outlives it.
    lob::api::ReadModel model;
    lob::engine::Engine engine(
        ins, *ring, log, [&model](const lob::engine::ExecutionReport& r) { model.on_report(r); },
        [&model](const std::vector<lob::Event>& e) { model.on_batch(e); });
    lob::api::Api api(ins, *ring, model);  // the only producer; part 2 serves api.handle
    std::cout << "lob-m-e core " << lob::kVersion << ": " << ins.symbol
              << " matching thread running, event log " << log.string() << std::endl;
    int sig = 0;
    sigwait(&stop, &sig);
    engine.stop();
    std::cout << "signal " << sig << ": ring drained, log committed, matching thread stopped"
              << " (last order id " << engine.last_id() << ")" << std::endl;
  } catch (const std::exception& e) {
    std::cerr << "lob-m-e core: " << e.what() << std::endl;
    return 1;
  }
  return 0;
}
