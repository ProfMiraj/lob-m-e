// Sockets, threads and time (T17). What bytes mean is in http.cpp and websocket.cpp; what a client
// sees of the limits is in docs/api.md.
#include "server/server.hpp"
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <list>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <vector>
#include "server/http.hpp"
#include "server/websocket.hpp"
namespace lob::server {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
namespace {
sockaddr_in ipv4(const std::string& address) {
  const auto colon = address.find(':');
  sockaddr_in at{};
  at.sin_family = AF_INET;
  const auto port = colon == std::string::npos
                        ? std::nullopt
                        : api::parse_uint(std::string_view(address).substr(colon + 1));
  if (!port || *port > 65535 ||
      ::inet_pton(AF_INET, address.substr(0, colon).c_str(), &at.sin_addr) != 1)
    throw std::runtime_error("not an <IPv4 address>:<port>: \"" + address + "\"");
  at.sin_port = htons(static_cast<std::uint16_t>(*port));
  return at;
}
// The BSD socket calls take the general type.
sockaddr* general(sockaddr_in& at) { return reinterpret_cast<sockaddr*>(&at); }

void do_not_block(int fd) { ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK); }

// Until one of the two is ready or the time is over; revents then says which. A signal can end it
// early, with none ready. poll() ignores a negative descriptor.
void wait(pollfd (&p)[2], Clock::time_point until) {
  const auto left = std::chrono::ceil<milliseconds>(until - Clock::now()).count();
  if (::poll(p, 2, static_cast<int>(std::max<milliseconds::rep>(left, 0))) <= 0)
    p[0].revents = p[1].revents = 0;
}

api::Response too_many(const char* what) {
  return api::error_response({503, "too_many_connections", what});
}
}  // namespace

Fd::~Fd() {
  if (fd_ >= 0) ::close(fd_);
}

// ---- One connection: every wait in it has an end, and stop() ends it earlier, but not finish().

enum class Got { Data, Closed, Timeout, Stop };

class Connection {
 public:
  std::string in;  // received and not yet used

  Connection(Fd fd, int stop) : fd_(std::move(fd)), stop_(stop) {
    do_not_block(fd_.get());
    const int on = 1;  // an answer must not wait for the client's ACK of the last one
    ::setsockopt(fd_.get(), IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
  }

  // Adds what has arrived, at most one buffer, to `in`; waits for it until then.
  Got receive(Clock::time_point until) {
    for (;;) {
      pollfd p[2] = {{fd_.get(), POLLIN, 0}, {stop_, POLLIN, 0}};
      wait(p, until);
      if (p[1].revents) return Got::Stop;
      if (p[0].revents) {
        char buffer[4096];
        const ssize_t n = ::recv(fd_.get(), buffer, sizeof buffer, 0);
        if (n > 0) {
          in.append(buffer, static_cast<std::size_t>(n));
          return Got::Data;
        }
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
          return Got::Closed;
      }
      if (Clock::now() >= until) return Got::Timeout;
    }
  }

  // All of it, or false: the client went away or read too slowly. An answer that is on its way when
  // the server stops still has a second.
  bool send(std::string_view bytes, milliseconds timeout) {
    auto until = Clock::now() + timeout;
    int stop = stop_;
    while (!bytes.empty()) {
      const ssize_t n = ::send(fd_.get(), bytes.data(), bytes.size(), 0);
      if (n >= 0) {
        bytes.remove_prefix(static_cast<std::size_t>(n));
        continue;
      }
      if (errno == EINTR) continue;
      if (errno != EAGAIN && errno != EWOULDBLOCK) return false;
      pollfd p[2] = {{fd_.get(), POLLOUT, 0}, {stop, POLLIN, 0}};
      wait(p, until);
      if (p[1].revents) {
        stop = -1;
        until = std::min(until, Clock::now() + 1s);
      }
      if (Clock::now() >= until) return false;
    }
    return true;
  }

  // Has the server been told to stop? Waits for that until then.
  bool stopped(Clock::time_point until = {}) {
    pollfd p[2] = {{-1, 0, 0}, {stop_, POLLIN, 0}};
    wait(p, until);
    return p[1].revents != 0;
  }

  // Before close(): a close with unread input makes the kernel reset the connection, and that can
  // destroy the last answer before the client reads it. So send the end, then read until the
  // client ends too, or for that long.
  void finish(milliseconds patience) {
    stop_ = -1;  // a stop must not end this reading: the close would then be that reset
    ::shutdown(fd_.get(), SHUT_WR);
    const auto until = Clock::now() + patience;
    while (receive(until) == Got::Data && Clock::now() < until) in.clear();
  }

 private:
  Fd fd_;
  int stop_;  // readable once the server stops; -1: never
};

// ---- Server

Server::Server(const std::string& address, api::Api& api, const api::ReadModel& model,
               Instrument instrument, Limits limits, std::string domain)
    : api_(api),
      model_(model),
      instrument_(std::move(instrument)),
      limits_(limits),
      domain_(std::move(domain)) {
  std::signal(SIGPIPE, SIG_IGN);  // a client that went away is an error of send(), no signal
  int ends[2];
  if (::pipe(ends) != 0) throw std::system_error(errno, std::generic_category(), "pipe");
  stop_read_ = Fd(ends[0]);
  stop_write_ = Fd(ends[1]);
  sockaddr_in at = ipv4(address);
  socklen_t size = sizeof at;
  listen_ = Fd(::socket(AF_INET, SOCK_STREAM, 0));
  const int on = 1;  // a restart need not wait for the old connections of the port to time out
  ::setsockopt(listen_.get(), SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
  if (::bind(listen_.get(), general(at), size) != 0 || ::listen(listen_.get(), 128) != 0 ||
      ::getsockname(listen_.get(), general(at), &size) != 0)
    throw std::system_error(errno, std::generic_category(), "cannot listen on " + address);
  port_ = ntohs(at.sin_port);
  do_not_block(listen_.get());  // the client can be gone between poll() and accept()
  accept_ = std::thread([this] { accept_all(); });
}

void Server::stop() {
  if (!accept_.joinable()) return;
  stop_write_ = Fd();
  accept_.join();
}

void Server::accept_all() {
  struct Worker {
    std::atomic<bool> done{false};
    std::thread thread;
  };
  std::list<Worker> workers;
  for (;;) {
    pollfd p[2] = {{listen_.get(), POLLIN, 0}, {stop_read_.get(), POLLIN, 0}};
    wait(p, Clock::now() + 1h);
    if (p[1].revents) break;
    if (!p[0].revents) continue;
    Fd fd(::accept(listen_.get(), nullptr, nullptr));
    if (fd.get() < 0) {  // the client is gone, or no descriptor is free: do not spin on the second
      p[0].fd = -1;
      wait(p, Clock::now() + 50ms);
      continue;
    }
    std::erase_if(workers, [](Worker& w) {
      if (!w.done) return false;
      w.thread.join();
      return true;
    });
    try {
      Connection c(std::move(fd), stop_read_.get());
      if (workers.size() >= limits_.connections) {
        // Best effort: this thread cannot wait until the client has read it.
        c.send(encode_response(too_many("too many connections; try again later"), false), 0ms);
        c.finish(0ms);
        continue;
      }
      Worker& w = workers.emplace_back();
      w.thread = std::thread([this, &w, c = std::move(c)]() mutable {
        try {
          requests(c);
          c.finish(1s);
        } catch (const std::exception&) {  // no memory: it ends this connection and no other
        }
        w.done = true;
      });
    } catch (const std::exception&) {  // no thread or no memory: the client sees the close
      if (!workers.empty() && !workers.back().thread.joinable()) workers.pop_back();
    }
  }
  listen_ = Fd();
  for (Worker& w : workers) w.thread.join();
}

// Returns when the connection must close. One request at a time: the next one waits in `in` or in
// the kernel, so a client cannot make the server keep more than one answer.
void Server::requests(Connection& c) {
  for (bool first = true;; first = false) {
    bool started = !c.in.empty();
    auto until = Clock::now() + (first || started ? limits_.request : limits_.idle);
    std::optional<HttpRequest> r;
    try {
      while (!(r = parse_request(c.in))) {
        const Got got = c.receive(until);
        if (got == Got::Timeout && !c.in.empty())
          throw api::Error(408, "request_timeout", "the request did not arrive in time");
        if (got != Got::Data) return;
        if (!started) until = Clock::now() + limits_.request;
        started = true;
      }
    } catch (const api::Error& e) {  // where the next request starts is not known
      c.send(encode_response(api::error_response(e), false), limits_.write);
      return;
    }
    if (c.stopped()) return;  // the client gets no answer, and nothing happened
    api::Response answer;
    if (!origin_allowed(*r, domain_)) {
      answer = api::error_response({403, "forbidden_origin", "this web page may not use the core"});
    } else if (r->api.path == "/ws/") {
      struct Slot {
        std::atomic<std::size_t>& used;
        std::size_t number = ++used;
        ~Slot() { --used; }
      } slot{websockets_};
      try {
        answer = websocket_handshake(*r);
      } catch (const api::Error& e) {
        answer = api::error_response(e);
      }
      if (answer.status == 101 && slot.number > limits_.websockets)
        answer = too_many("too many WebSockets; try again later");
      if (answer.status == 101) {
        c.in.erase(0, r->size);
        if (c.send(encode_response(answer, true), limits_.write)) websocket(c);
        return;
      }
    } else {
      answer = api_.handle(r->api);
    }
    const bool keep = r->keep_alive && !c.stopped();
    if (!c.send(encode_response(answer, keep, r->api.method == "HEAD"), limits_.write) || !keep)
      return;
    c.in.erase(0, r->size);  // not earlier: the request's views point into it
  }
}

// Once each tick: at most one buffer of the client's frames, then what the market did. So a client
// that floods the server gets no more of it than one that is silent.
void Server::websocket(Connection& c) {
  const auto text = [](const std::string& message) { return encode_frame(Opcode::Text, message); };
  Sequence sent = 0;  // the client has the market up to here
  bool stale = true;  // or not: it needs a snapshot
  int silent = 0;     // pings since the client sent anything
  auto snapshot_at = Clock::now();
  auto ping_at = snapshot_at + limits_.ping;
  for (;;) {
    std::string out;
    bool closing = false;
    try {
      while (const auto f = parse_frame(c.in)) {
        c.in.erase(0, f->size);
        if (f->opcode == Opcode::Ping) out += encode_frame(Opcode::Pong, f->payload);
        if (f->opcode == Opcode::Text) {
          api::parse_ws_request(f->payload);
          stale = true;
        }
        if (f->opcode == Opcode::Close) {
          out += close_reply(f->payload);
          closing = true;
          break;
        }
      }
    } catch (const Refused& e) {
      out += close_frame(e.code);
      closing = true;
    } catch (const api::Error&) {  // a text that is no request of the contract
      out += close_frame(1008);
      closing = true;
    }
    if (const auto now = Clock::now(); !closing) {
      const auto diffs = stale ? std::nullopt : model_.diffs_after(sent);
      stale = !diffs;
      if (diffs) {
        for (const md::Diff& d : *diffs) {
          out += text(api::ws_diff(instrument_, d));
          sent = d.sequence;
        }
      } else if (now >= snapshot_at) {
        out += text(model_.read_book([&](const md::Snapshot& s) {
          sent = s.sequence;
          return api::ws_snapshot(instrument_, s);
        }));
        stale = false;
        snapshot_at = now + limits_.snapshot;
      }
      if (now >= ping_at) {
        if (++silent == 3) return;
        out += encode_frame(Opcode::Ping, {});
        ping_at = now + limits_.ping;
      }
    }
    if (!c.send(out, limits_.write) || closing) return;
    if (c.stopped(Clock::now() + limits_.tick)) {
      c.send(close_frame(1001), 0ms);
      return;
    }
    const Got got = c.receive({});
    if (got == Got::Closed) return;
    if (got == Got::Data) silent = 0;
  }
}

bool probe(const std::string& url, milliseconds timeout) {
  constexpr std::string_view scheme = "http://";
  const auto slash = url.find('/', scheme.size());
  if (!url.starts_with(scheme) || slash == std::string::npos)
    throw std::runtime_error("not an http://<IPv4 address>:<port>/<path>: \"" + url + "\"");
  sockaddr_in at = ipv4(url.substr(scheme.size(), slash - scheme.size()));
  std::signal(SIGPIPE, SIG_IGN);
  Fd fd(::socket(AF_INET, SOCK_STREAM, 0));
  if (::connect(fd.get(), general(at), sizeof at) != 0) return false;
  Connection c(std::move(fd), -1);
  const std::string want = "HTTP/1.1 200 ";
  if (!c.send("GET " + url.substr(slash) + " HTTP/1.1\r\nHost: probe\r\nConnection: close\r\n\r\n",
              timeout))
    return false;
  const auto until = Clock::now() + timeout;
  while (c.in.size() < want.size() && c.receive(until) == Got::Data) {
  }
  return c.in.starts_with(want);
}
}  // namespace lob::server
