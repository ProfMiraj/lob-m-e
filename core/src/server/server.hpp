#pragma once
// The server of lob_core (T17, design-doc/02 7.1): sockets, threads and time around the parsers
// (http.hpp, websocket.hpp), api::Api::handle and the read model. One thread accepts, and each
// connection has a thread of its own. None of them can hold up the matching thread, which only
// hands its batches to api::Feed.
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>
#include <utility>
#include "api/api.hpp"
namespace lob::server {
// What one client, or all of them, can take from the process. Tests use shorter times.
struct Limits {
  std::size_t connections = 128;  // one thread each; one more gets 503 and is closed
  std::size_t websockets = 64;    // of these: they alone cannot take every place
  std::chrono::milliseconds request{10'000};   // from a request's first byte to its last
  std::chrono::milliseconds idle{60'000};      // between two requests
  std::chrono::milliseconds write{10'000};     // for one answer, or one tick's frames
  std::chrono::milliseconds tick{50};          // a WebSocket reads and writes once in each
  std::chrono::milliseconds snapshot{1'000};   // between two snapshots to one WebSocket
  std::chrono::milliseconds ping{20'000};      // a WebSocket silent for 2 to 3 of these is closed
};

// A file descriptor with one owner.
class Fd {
 public:
  explicit Fd(int fd = -1) : fd_(fd) {}
  ~Fd();
  Fd(Fd&& o) noexcept : fd_(std::exchange(o.fd_, -1)) {}
  Fd& operator=(Fd&& o) noexcept {
    std::swap(fd_, o.fd_);
    return *this;
  }
  int get() const { return fd_; }

 private:
  int fd_;
};

class Connection;  // server.cpp

class Server {
 public:
  // Answers from here on. address: "127.0.0.1:8080"; port 0 takes a free one. shortcut: IPv4 only,
  // which is what the compose network and a local run use; parse "[::1]:8080" when one needs it.
  // domain: the host whose web pages may use the core, beside this machine's (origin_allowed).
  // Throws std::runtime_error if it cannot listen there. The rest must outlive the server.
  Server(const std::string& address, api::Api& api, const api::ReadModel& model,
         Instrument instrument, Limits limits = {}, std::string domain = {});
  ~Server() { stop(); }
  std::uint16_t port() const { return port_; }
  // Takes no new connection and no new request, answers the requests that it has, and returns when
  // every thread has ended. Then nothing pushes to the ring any more, so the engine can stop after
  // it without losing a command. Takes at most the report timeout and two seconds: one to send an
  // answer that is on its way, and one to read what the client still sends (Connection::finish).
  void stop();

 private:
  void accept_all();
  void requests(Connection& c);
  void websocket(Connection& c);

  api::Api& api_;
  const api::ReadModel& model_;
  Instrument instrument_;
  Limits limits_;
  std::string domain_;
  Fd listen_;
  std::uint16_t port_{0};
  Fd stop_read_, stop_write_;  // stop() closes the write end, which every poll() then sees
  std::atomic<std::size_t> websockets_{0};
  std::thread accept_;
};

// The container's health check: does GET url answer 200? url: http://<IPv4 address>:<port>/<path>.
// Throws std::runtime_error for another URL.
bool probe(const std::string& url, std::chrono::milliseconds timeout);
}  // namespace lob::server
