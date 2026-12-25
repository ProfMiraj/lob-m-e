#pragma once
// The WebSocket subset (RFC 6455) that lob_core serves (T17, design-doc/02 7.1): pure functions of
// bytes, no socket. A client sends whole text frames of at most 125 bytes, ping, pong and close;
// anything else ends the connection with a close code.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include "server/http.hpp"
namespace lob::server {
// Payload bytes. The one client message has 22 bytes, and a control frame may not have more.
inline constexpr std::size_t kMaxFrame = 125;
enum class Opcode : std::uint8_t { Text = 1, Binary = 2, Close = 8, Ping = 9, Pong = 10 };

// The answer to a request for the WebSocket path: 101 with the accept key, or an error.
api::Response websocket_handshake(const HttpRequest& r);
// Sec-WebSocket-Accept: base64 of the SHA-1 of key + the RFC's GUID. No secret depends on it.
std::string accept_key(std::string_view key);

struct Frame {
  Opcode opcode;        // Text, Close, Ping or Pong
  std::string payload;  // unmasked
  std::size_t size;     // bytes of this frame: the next one starts there
};
// A client broke the subset: close the connection with this code (RFC 6455 7.4.1).
struct Refused {
  std::uint16_t code;
};
// The client frame at the start of `in`; nullopt if it needs more bytes. Throws Refused, as soon as
// the first two bytes show it: a large length is refused before its payload arrives.
std::optional<Frame> parse_frame(std::string_view in);

// Server frames: whole and not masked.
std::string encode_frame(Opcode opcode, std::string_view payload);
std::string close_frame(std::uint16_t code);
// The answer to a client's close: its code again, 1000 if it gave none, 1002 for a bad payload.
std::string close_reply(std::string_view payload);
}  // namespace lob::server
