// T17: the real lob_core as a process, over HTTP: start, kill -9, restart, clean stop, the probe
// and the refusals to start. test_server.cpp has the server in depth; crash-recovery-drill.sh has
// kills under load.
#include <fcntl.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "check.hpp"
#include "client.hpp"
#include "lob/matching.hpp"
#include "prom_text.hpp"
#include "venue.hpp"
extern char** environ;
using namespace lob;
using namespace std::chrono_literals;
using test::Client;
using test::field;
using test::order_body;
using test::request;
using test::tmp;
namespace prom = lob::test::prom;
namespace {
class Process {
 public:
  explicit Process(std::vector<std::string> args = {}) {
    args.insert(args.begin(), LOB_CORE_EXE);
    std::vector<char*> argv;
    for (std::string& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, 1, out_.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(::posix_spawn(&pid_, LOB_CORE_EXE, &files, nullptr, argv.data(), environ) == 0);
    posix_spawn_file_actions_destroy(&files);
    running_.insert(pid_);
  }
  ~Process() {
    if (pid_ > 0) stop(SIGKILL);
  }
  // The exit code, or 128 + the signal that ended it.
  int wait() {
    int status = 0;
    CHECK(::waitpid(pid_, &status, 0) == pid_);
    running_.erase(pid_);
    pid_ = -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  }
  int stop(int signal) {
    CHECK(::kill(pid_, signal) == 0);
    return wait();
  }
  // The rest of its log line for an event, once the line is whole.
  std::string logged(const std::string& event) const {
    const std::string text = "\"event\":\"" + event + "\"";
    for (int i = 0; i < 600; ++i) {
      std::stringstream all;
      all << std::ifstream(out_).rdbuf();
      const std::string s = all.str();
      const auto at = s.find(text), end = s.find('\n', at);
      if (at != std::string::npos && end != std::string::npos)
        return s.substr(at + text.size(), end - at - text.size());
      std::this_thread::sleep_for(50ms);
    }
    CHECK(!"no such log line within 30 seconds");
    return {};
  }
  // The kernel chose it (LOB_LISTEN has port 0).
  std::uint16_t port() const {
    return static_cast<std::uint16_t>(field(logged("listening"), "port"));
  }

 private:
  // A failed CHECK ends this process without the destructors above: no lob_core stays behind.
  struct Running : std::set<pid_t> {
    ~Running() {
      for (const pid_t p : *this) ::kill(p, SIGKILL);
    }
  };
  static inline Running running_;
  static inline int count_ = 0;
  std::filesystem::path out_ = tmp.path / ("stdout-" + std::to_string(++count_));
  pid_t pid_{-1};
};
int run(std::vector<std::string> args) { return Process(std::move(args)).wait(); }

test::Answer ask(std::uint16_t port, const std::string& request) {
  const auto a = Client(port).ask(request);
  CHECK(a);
  return *a;
}

// The follow-ups of #12 in one: an order over HTTP survives kill -9, the next lob_core takes the
// log at once (the lock ended with the process), shows the order, refuses its client_id and goes on
// with the next sequence. The metrics of each process count its own reports.
void a_killed_core_goes_on() {
  const auto scrape = [](std::uint16_t port) {
    return prom::parse(ask(port, request("GET", "/metrics")).body);
  };
  const prom::Labels accepted{{"kind", "accepted"}};
  Process first;
  CHECK(ask(first.port(), request("POST", "/orders", order_body(1, 1))).status == 200);
  const std::string book = ask(first.port(), request("GET", "/book/DEMO")).body;
  const std::string events = ask(first.port(), request("GET", "/events")).body;
  CHECK(events.find("OrderAccepted") != std::string::npos);
  const prom::Text counted = scrape(first.port());
  CHECK(prom::value(counted, "lob_reports_total", accepted) == 1);
  CHECK(prom::value(counted, "lob_last_sequence") == 1);
  const std::string latency = "lob_receipt_to_report_seconds";  // one value: that of the order
  CHECK(prom::value(counted, latency, {}, "_count") == 1);
  CHECK(prom::value(counted, latency, {}, "_sum") > 0);
  CHECK(prom::value(counted, latency, {{"quantile", "1"}}) >=
        prom::value(counted, latency, {}, "_sum"));
  CHECK(first.stop(SIGKILL) == 128 + SIGKILL);

  Process second;
  const std::uint16_t port = second.port();
  CHECK(ask(port, request("GET", "/book/DEMO")).body == book);
  CHECK(ask(port, request("GET", "/events")).body == events);
  CHECK(prom::value(scrape(port), "lob_reports_total", accepted) == 0);
  CHECK(prom::value(scrape(port), "lob_last_sequence") == 1);
  const test::Answer again = ask(port, request("POST", "/orders", order_body(1, 1)));
  CHECK(again.status == 400 &&
        again.body.starts_with(R"({"error":"duplicate_client_order_id")"));
  const test::Answer next = ask(port, request("POST", "/orders", order_body(2, 1, "sell")));
  CHECK(next.status == 200 && field(next.body, "sequence") == 2);
  CHECK(next.body.find(R"("kind":"fill")") != std::string::npos);  // with the recovered order
  CHECK(prom::value(scrape(port), "lob_trades_total") == 1);
  Process third;  // on the log of the second
  CHECK(third.wait() == 3);
  CHECK(third.logged("locked").find("DEMO.log") != std::string::npos);
  CHECK(second.stop(SIGINT) == 0);
  CHECK(field(second.logged("stopped"), "last_sequence") == 2);
}

// The lock comes before the recovery, which cuts the torn end off a log: that end can be the write
// of the core that holds the lock. So a second core must leave the file as it is.
void a_locked_log_is_not_recovered() {
  const std::filesystem::path dir = tmp.path / "torn", log = dir / "DEMO.log";
  ::setenv("LOB_LOG_DIR", dir.c_str(), 1);
  {
    Process core;
    CHECK(ask(core.port(), request("POST", "/orders", order_body(1, 1))).status == 200);
    CHECK(core.stop(SIGTERM) == 0);
  }
  using namespace std::string_literals;
  std::ofstream(log, std::ios::binary | std::ios::app) << "\x50\0\0\0half"s;  // of 0x50 bytes
  const auto torn = std::filesystem::file_size(log);
  {
    const eventlog::Lock lock(log);
    Process core;
    CHECK(core.wait() == 3 && std::filesystem::file_size(log) == torn);
    CHECK(core.logged("locked").find("do not delete the lock file") != std::string::npos);
  }
  Process core;  // the end is one that a recovery cuts
  CHECK(field(core.logged("recovered"), "cut_bytes") == 8);
  ::setenv("LOB_LOG_DIR", tmp.path.c_str(), 1);
}

// The folder of a log with orders that rest: one record each.
std::filesystem::path log_of(const std::string& name, Sequence orders, PriceTicks price) {
  const std::filesystem::path dir = tmp.path / name;
  eventlog::Writer log(dir / "DEMO.log", "DEMO");
  for (Sequence s = 1; s <= orders; ++s) {
    const Event e = OrderAccepted{{kEventSchemaVersion, s, 0},
                                  {s, s, 1, Side::Buy, OrderType::Limit,
                                   TimeInForce::GoodTillCancelled, price, 1, 1, s, 0,
                                   OrderState::Accepted}};
    log.append({&e, 1});
  }
  log.commit();
  return dir;
}

// Two cores on two logs with one snapshot folder, one after the other. The second one finds the
// snapshot of the first, does not use it, and has the book of its own log.
void the_snapshot_of_another_core_is_refused() {
  const auto shared = tmp.path / "shared";
  ::setenv("LOB_SNAPSHOT_DIR", shared.c_str(), 1);
  ::setenv("LOB_LOG_DIR", log_of("one", 9'999, 9'000).c_str(), 1);  // the next record is the 10,000th
  {
    Process core;
    CHECK(ask(core.port(), request("POST", "/orders", order_body(1, 1'000'000))).status == 200);
    CHECK(core.stop(SIGTERM) == 0 && std::filesystem::exists(shared / "DEMO.snap"));
  }
  {
    Process core;  // on its own log it is good
    CHECK(field(core.logged("recovered"), "snapshot_record") == 10'000);
    CHECK(core.stop(SIGTERM) == 0);
  }
  ::setenv("LOB_LOG_DIR", log_of("two", 10'005, 8'000).c_str(), 1);
  Process core;
  CHECK(ask(core.port(), request("GET", "/book/DEMO")).body.find(R"("price":"80.00")") !=
        std::string::npos);
  CHECK(field(core.logged("recovered"), "snapshot_record") == 0);
  CHECK(core.logged("snapshot_refused").find("not from this log") != std::string::npos);
  ::setenv("LOB_LOG_DIR", tmp.path.c_str(), 1);
  ::setenv("LOB_SNAPSHOT_DIR", tmp.path.c_str(), 1);
}

// The core cannot write its snapshot, because a link is in the place of the temp file. It logs that
// and takes the next order, and a restart has the same book from the log.
void a_failed_snapshot_is_logged() {
  const std::filesystem::path dir = log_of("blocked", 9'999, 9'000), link = dir / "DEMO.snap.tmp";
  ::setenv("LOB_LOG_DIR", dir.c_str(), 1);
  ::setenv("LOB_SNAPSHOT_DIR", dir.c_str(), 1);
  std::filesystem::create_symlink(dir / "behind", link);
  std::string book;
  {
    Process core;
    CHECK(ask(core.port(), request("POST", "/orders", order_body(1, 1'000'000))).status == 200);
    const std::string line = core.logged("snapshot_failed");
    CHECK(field(line, "record") == 10'000 && line.find(link.string()) != std::string::npos);
    CHECK(ask(core.port(), request("POST", "/orders", order_body(1, 1'000'001))).status == 200);
    book = ask(core.port(), request("GET", "/book/DEMO")).body;
    CHECK(core.stop(SIGTERM) == 0 && !std::filesystem::exists(dir / "behind"));
  }
  Process core;
  CHECK(field(core.logged("recovered"), "snapshot_record") == 0);
  CHECK(ask(core.port(), request("GET", "/book/DEMO")).body == book);
  ::setenv("LOB_LOG_DIR", tmp.path.c_str(), 1);
  ::setenv("LOB_SNAPSHOT_DIR", tmp.path.c_str(), 1);
}

// The core cannot write its event log, because the file is at the size limit of the process. That
// ends it. The orders that got an answer are in the log, and the one without an answer is not.
void a_failed_log_write_ends_the_core() {
  const std::filesystem::path dir = log_of("full", 100, 9'000);
  ::setenv("LOB_LOG_DIR", dir.c_str(), 1);
  rlimit all{};
  CHECK(::getrlimit(RLIMIT_FSIZE, &all) == 0);
  const rlimit full{std::filesystem::file_size(dir / "DEMO.log"), all.rlim_max};
  std::signal(SIGXFSZ, SIG_IGN);  // the write then gives an error, as on a full disk
  CHECK(::setrlimit(RLIMIT_FSIZE, &full) == 0);
  Sequence answered = 0;
  const auto send = [&](const Process& core) {
    const std::string order = order_body(1, 1'000'000 + answered);
    const auto a = Client(core.port()).ask(request("POST", "/orders", order));
    CHECK(!a || a->status == 200);
    return a.has_value();
  };
  {
    Process core;  // takes over both
    CHECK(::setrlimit(RLIMIT_FSIZE, &all) == 0);
    while (send(core)) CHECK(++answered < 3);  // macOS sees the size only after the first write
    CHECK(core.wait() == 128 + SIGABRT);
  }
  std::signal(SIGXFSZ, SIG_DFL);
  Process core;
  CHECK(field(core.logged("recovered"), "records") == 100 + answered);
  CHECK(send(core));  // so its client id was not used
  ::setenv("LOB_LOG_DIR", tmp.path.c_str(), 1);
}

// SIGTERM with open connections, a WebSocket, and orders on their way: the process ends with 0, and
// each order that got through has its answer and is in the log.
void sigterm_loses_no_order() {
  Process core;
  const std::uint16_t port = core.port();
  Client idle(port), ws = test::websocket(port);
  CHECK(ws.frame()->first == 0x81);
  std::atomic<Sequence> answered{0};
  std::vector<std::thread> clients;
  for (int t = 0; t < 4; ++t)
    clients.emplace_back([&, t] {
      Client c(port);
      const auto account = static_cast<AccountId>(10 + t);
      for (ClientOrderId i = 0;; ++i) {
        const auto a = c.ask(request("POST", "/orders", order_body(account, i)));
        if (!a) return;  // the server stopped
        CHECK(a->status == 200 || a->status == 429);  // over the limit of the real process
        answered += a->status == 200;
      }
    });
  while (answered < 20) std::this_thread::sleep_for(1ms);
  CHECK(core.stop(SIGTERM) == 0);
  for (std::thread& c : clients) c.join();
  test::ServerFrame last{};
  while (const auto f = ws.frame()) last = *f;
  CHECK(last.first == 0x88 && last.payload == "\x03\xE9");  // 1001: going away
  // Two commands are in the log from the test before this one.
  CHECK(eventlog::scan(tmp.path / "DEMO.log").last_sequence == 2 + answered);
}

// POST /replay of the log that the tests above filled: the core that recovered from it, and went
// on, has the same state as its log. A stop while one can run ends the process with 0.
void a_replay_of_the_running_core() {
  Process core;
  Client c(core.port());
  CHECK(c.ask(request("POST", "/orders", order_body(20, 1)))->status == 200);
  const auto run = c.ask(request("POST", "/replay"));
  CHECK(run && run->status == 200 && field(run->body, "records") > 20);
  CHECK(run->body.find(R"("match":true)") != std::string::npos);
  CHECK(c.ask(request("GET", "/replay"))->body == R"({"runs":[)" + run->body + "]}");
  // The rest that lob_core has between two replays.
  std::this_thread::sleep_for(1s + 21 * std::chrono::microseconds(field(run->body, "duration_us")));
  CHECK(c.send(request("POST", "/replay")));
  CHECK(core.stop(SIGTERM) == 0);
  const auto last = c.answer();  // none, if the stop came before the server read the request
  CHECK(!last || last->status == 200 || last->status == 503);
}

// A power cut can leave a command's first record without its last one. The start cuts it off, so
// GET /events does not have it, and the next order takes its record number.
void a_cut_command_leaves_no_event() {
  const std::filesystem::path dir = tmp.path / "cut", log = dir / "DEMO.log";
  ::setenv("LOB_LOG_DIR", dir.c_str(), 1);
  std::string before;
  {
    Process core;
    CHECK(ask(core.port(), request("POST", "/orders", order_body(1, 1))).status == 200);
    before = ask(core.port(), request("GET", "/events")).body;
    CHECK(ask(core.port(), request("POST", "/orders", order_body(2, 1, "sell"))).status == 200);
    CHECK(core.stop(SIGKILL) == 128 + SIGKILL);
  }
  CHECK(eventlog::scan(log).records == 3);  // accept; accept, trade
  std::filesystem::resize_file(log, eventlog::scan(log, {}, 2).valid_bytes);
  Process core;
  CHECK(field(core.logged("recovered"), "records") == 1);
  CHECK(ask(core.port(), request("GET", "/events")).body == before);
  CHECK(ask(core.port(), request("POST", "/orders", order_body(3, 1))).status == 200);
  CHECK(field(ask(core.port(), request("GET", "/events?account=3")).body, "record") == 2);
  ::setenv("LOB_LOG_DIR", tmp.path.c_str(), 1);
}

// A replay of a long log can take minutes, and the server waits for its answer. So a stop ends the
// replay, and its client gets 503.
void a_stop_ends_a_replay() {
  const std::filesystem::path dir = tmp.path / "long";
  ::setenv("LOB_LOG_DIR", dir.c_str(), 1);
  {
    eventlog::Writer log(dir / "DEMO.log", "DEMO");
    MapBook book;
    std::vector<Event> events;
    for (OrderId id = 1; id <= 300'000; ++id) {  // about 0.2 seconds of replay in a Release build
      events.clear();
      match(book,
            NewOrder{id, 0, id, 1, Side::Buy, OrderType::Limit, TimeInForce::ImmediateOrCancel, 100,
                     1},
            id, events);
      log.append(events);
    }
    log.commit();
  }
  Process core;
  const std::uint16_t port = core.port();
  Client a(port), b(port);
  CHECK(a.send(request("POST", "/replay")) && b.send(request("POST", "/replay")));
  // One of them runs it. The other one gets 409 at once, so the replay runs now.
  while (!a.ready() && !b.ready()) std::this_thread::sleep_for(1ms);
  const bool a_runs = !a.ready();
  CHECK((a_runs ? b : a).answer()->status == 409);
  CHECK(core.stop(SIGTERM) == 0);
  const auto last = (a_runs ? a : b).answer();
  if (last && last->status != 503) std::cerr << last->status << " " << last->body << "\n";
  CHECK(last && last->status == 503 && last->body.starts_with(R"({"error":"stopping")"));
  std::filesystem::remove_all(dir);
  ::setenv("LOB_LOG_DIR", tmp.path.c_str(), 1);
}

// GET /benchmarks: the bytes of LOB_BENCHMARKS_FILE, read at the start. Without a usable file the
// core starts all the same, says why in its log, and answers 404.
void a_benchmarks_file_is_served_unchanged() {
  const std::filesystem::path file = tmp.path / "summary.json";
  ::setenv("LOB_BENCHMARKS_FILE", file.c_str(), 1);
  {
    Process core;
    CHECK(ask(core.port(), request("GET", "/benchmarks")).status == 404);
    CHECK(core.logged("no_benchmarks").find("summary.json is not a file") != std::string::npos);
  }
  std::string bytes = "{\n  \"runs\": [\n";
  while (bytes.size() < 60'000) bytes += "    {\"p99_ns\": " + std::to_string(bytes.size()) + "},\r\n";
  bytes += "    null ]\n}\n";
  std::ofstream(file, std::ios::binary) << bytes;
  Process core;
  const test::Answer a = ask(core.port(), request("GET", "/benchmarks"));
  CHECK(a.status == 200 && a.body == bytes);
  CHECK(a.head.find("Content-Type: application/json\r\n") != std::string::npos);
}

void arguments_and_addresses() {
  Process core;
  const std::string at = "127.0.0.1:" + std::to_string(core.port()), url = "http://" + at;
  CHECK(run({"--probe", url + "/health"}) == 0);
  CHECK(run({"--probe", url + "/nope"}) == 1);
  CHECK(run({"--probe", "health"}) == 1);
  CHECK(run({"--probe"}) == 2);
  CHECK(run({"--help"}) == 2);
  // Pages of LOB_DOMAIN may use the core. Orders from any other site use up nobody's limit.
  CHECK(ask(core.port(), request("GET", "/health", {}, "Origin: https://lob.example.org\r\n"))
            .status == 200);
  Client page(core.port());
  for (ClientOrderId i = 0; i < 2 * api::kOrdersPerSecond; ++i)
    CHECK(page.ask(request("POST", "/orders", order_body(1, i), "Origin: https://evil.example\r\n"))
              ->status == 403);
  CHECK(prom::value(prom::parse(ask(core.port(), request("GET", "/metrics")).body),
                    "lob_rate_limited_total") == 0);
  // Another log, so the lock is free. A domain that no page can have ends the start before that log
  // exists.
  ::setenv("LOB_LOG_DIR", (tmp.path / "other").c_str(), 1);
  ::setenv("LOB_DOMAIN", "lob.example.org:443", 1);
  {
    Process refused;
    CHECK(refused.logged("fatal").find("LOB_DOMAIN must be one host name") != std::string::npos);
    CHECK(refused.wait() == 1);
    CHECK(!std::filesystem::exists(tmp.path / "other"));
  }
  ::setenv("LOB_DOMAIN", "", 1);  // as not set: then the address decides
  ::setenv("LOB_LISTEN", at.c_str(), 1);
  CHECK(run({}) == 1);  // in use
  ::setenv("LOB_LISTEN", "localhost", 1);
  CHECK(run({}) == 1);
  CHECK(core.stop(SIGTERM) == 0);
  CHECK(run({"--probe", url + "/health"}) == 1);  // nobody listens
}
}  // namespace

int main() {
  std::signal(SIGPIPE, SIG_IGN);  // a write after the server closed is an error here
  ::setenv("LOB_LOG_DIR", tmp.path.c_str(), 1);
  ::setenv("LOB_SNAPSHOT_DIR", tmp.path.c_str(), 1);
  ::setenv("LOB_LISTEN", "127.0.0.1:0", 1);
  ::setenv("LOB_DOMAIN", "lob.example.org", 1);
  a_killed_core_goes_on();
  a_locked_log_is_not_recovered();
  the_snapshot_of_another_core_is_refused();
  a_failed_snapshot_is_logged();
  a_failed_log_write_ends_the_core();
  sigterm_loses_no_order();
  a_replay_of_the_running_core();
  a_cut_command_leaves_no_event();
  a_stop_ends_a_replay();
  a_benchmarks_file_is_served_unchanged();
  arguments_and_addresses();
  return 0;
}
