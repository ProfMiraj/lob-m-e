#pragma once
// A client of the server (T17) for test_server.cpp and test_process.cpp: one blocking socket on the
// loopback. A read that gets nothing for 30 seconds fails the test: a lost answer cannot hang it.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include "check.hpp"
namespace lob::test {
inline std::string request(std::string_view method, std::string_view target,
                           std::string_view body = {}, std::string_view headers = {}) {
  return std::string(method) + " " + std::string(target) + " HTTP/1.1\r\nHost: x\r\n" +
         std::string(headers) + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" +
         std::string(body);
}
// A client's WebSocket frame, masked: 0x81 text, 0x88 close, 0x89 ping, 0x8A pong.
inline std::string client_frame(int first, std::string payload) {
  const std::string mask = "\x01\x80\xff\x2a";
  for (std::size_t i = 0; i < payload.size(); ++i) payload[i] ^= mask[i % 4];
  return std::string{static_cast<char>(first), static_cast<char>(0x80 | payload.size())} + mask +
         payload;
}
// The number after "name": in some JSON.
inline std::uint64_t field(const std::string& json, const std::string& name) {
  const auto at = json.find("\"" + name + "\":");
  CHECK(at != std::string::npos);
  return std::stoull(json.substr(at + name.size() + 3));
}

struct Answer {
  int status;
  std::string head, body;
};
struct ServerFrame {
  int first;  // 0x81 text, 0x88 close, 0x89 ping, 0x8A pong
  std::string payload;
};

class Client {
 public:
  explicit Client(std::uint16_t port, int receive_buffer = 0)
      : fd_(::socket(AF_INET, SOCK_STREAM, 0)) {
    if (receive_buffer)
      ::setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &receive_buffer, sizeof receive_buffer);
    const timeval patience{30, 0};
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof patience);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_port = htons(port);
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    connected = ::connect(fd_, reinterpret_cast<sockaddr*>(&at), sizeof at) == 0;
    if (!connected && errno != ECONNREFUSED && errno != ECONNRESET) {
      if (errno == EADDRNOTAVAIL)
        std::fputs("no local port is free: wait until netstat -an shows less TIME_WAIT\n", stderr);
      std::perror("connect");
      CHECK(connected);
    }
  }
  ~Client() {
    if (fd_ >= 0) ::close(fd_);
  }
  Client(Client&& o) noexcept
      : connected(o.connected),
        reset(o.reset),
        fd_(std::exchange(o.fd_, -1)),
        in_(std::move(o.in_)) {}

  bool connected;     // false: nobody listens on the port
  bool reset{false};  // the connection ended with a reset, which can destroy answers on their way

  // The end of this connection is a reset, so that it leaves no port in TIME_WAIT.
  void end_with_reset() {
    const linger now{1, 0};
    ::setsockopt(fd_, SOL_SOCKET, SO_LINGER, &now, sizeof now);
  }

  // False once the server has closed the connection.
  bool send(std::string_view bytes) {
    CHECK(connected);
    while (!bytes.empty()) {
      const ssize_t n = ::send(fd_, bytes.data(), bytes.size(), 0);
      if (n < 0) return false;
      bytes.remove_prefix(static_cast<std::size_t>(n));
    }
    return true;
  }

  // Reads a few bytes and drops them; false once the server has closed the connection.
  bool sip() {
    char buffer[16];
    return ::recv(fd_, buffer, sizeof buffer, 0) > 0;
  }
  // Has the server sent something that nobody read yet?
  bool ready() const {
    pollfd p{fd_, POLLIN, 0};
    return !in_.empty() || ::poll(&p, 1, 0) > 0;
  }

  // The next answer; nullopt if the connection ends before it is whole. To HEAD: no body follows.
  std::optional<Answer> answer(bool to_head = false) {
    std::size_t end = 0;
    while ((end = in_.find("\r\n\r\n")) == std::string::npos)
      if (!more()) return std::nullopt;
    Answer a{std::stoi(in_.substr(9, 3)), in_.substr(0, end + 4), {}};
    const auto length = a.head.find("Content-Length: ");
    const std::size_t size =
        length == std::string::npos || to_head ? 0 : std::stoul(a.head.substr(length + 16));
    while (in_.size() < end + 4 + size)
      if (!more()) return std::nullopt;
    a.body = in_.substr(end + 4, size);
    in_.erase(0, end + 4 + size);
    return a;
  }
  std::optional<Answer> ask(std::string_view request) {
    return send(request) ? answer() : std::nullopt;
  }

  // The next WebSocket frame; nullopt if the connection ends before it is whole.
  std::optional<ServerFrame> frame() {
    const auto byte = [this](std::size_t i) { return static_cast<std::uint8_t>(in_[i]); };
    const auto have = [this](std::size_t n) {
      while (in_.size() < n)
        if (!more()) return false;
      return true;
    };
    if (!have(2)) return std::nullopt;
    CHECK(byte(1) < 0x80);  // a server does not mask
    const std::size_t head = byte(1) == 127 ? 10 : byte(1) == 126 ? 4 : 2;
    if (!have(head)) return std::nullopt;
    std::uint64_t size = head == 2 ? byte(1) : 0;
    for (std::size_t i = 2; i < head; ++i) size = size << 8 | byte(i);
    if (!have(head + size)) return std::nullopt;
    ServerFrame f{byte(0), in_.substr(head, size)};
    in_.erase(0, head + size);
    return f;
  }

  // The server closes the connection, and nothing else comes before that.
  bool ended() { return in_.empty() && !more(); }

 private:
  bool more() {
    char buffer[65536];
    const ssize_t n = ::recv(fd_, buffer, sizeof buffer, 0);
    CHECK(n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK));  // nothing for 30 seconds
    if (n < 0) reset = true;
    if (n <= 0) return false;
    in_.append(buffer, static_cast<std::size_t>(n));
    return true;
  }

  int fd_;
  std::string in_;
};

inline const std::string kHandshake =
    "GET /ws/ HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
inline Client websocket(std::uint16_t port, int receive_buffer = 0) {
  Client c(port, receive_buffer);
  const auto a = c.ask(kHandshake);
  CHECK(a && a->status == 101);
  return c;
}
}  // namespace lob::test
