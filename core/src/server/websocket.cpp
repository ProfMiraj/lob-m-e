// WebSocket subset (T17, RFC 6455).
#include "server/websocket.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include "api/json.hpp"
namespace lob::server {
namespace {
// FIPS 180-4. SHA-1 is broken for signatures; the handshake uses it only to show that the server
// read the request.
std::array<std::uint8_t, 20> sha1(std::string text) {
  const std::uint64_t bits = text.size() * 8;
  text += '\x80';
  while (text.size() % 64 != 56) text += '\0';
  for (int shift = 56; shift >= 0; shift -= 8) text += static_cast<char>(bits >> shift);

  std::array<std::uint32_t, 5> h{0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  for (std::size_t block = 0; block < text.size(); block += 64) {
    std::array<std::uint32_t, 80> w{};
    for (std::size_t i = 0; i < 64; ++i)
      w[i / 4] = w[i / 4] << 8 | static_cast<std::uint8_t>(text[block + i]);
    for (std::size_t i = 16; i < 80; ++i)
      w[i] = std::rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    auto [a, b, c, d, e] = h;
    for (std::size_t i = 0; i < 80; ++i) {
      std::uint32_t f = 0, k = 0;
      if (i < 20) {
        f = (b & c) | (~b & d);
        k = 0x5A827999;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ED9EBA1;
      } else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8F1BBCDC;
      } else {
        f = b ^ c ^ d;
        k = 0xCA62C1D6;
      }
      const std::uint32_t t = std::rotl(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = std::rotl(b, 30);
      b = a;
      a = t;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
  }
  std::array<std::uint8_t, 20> out{};
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = static_cast<std::uint8_t>(h[i / 4] >> (24 - 8 * (i % 4)));
  return out;
}

constexpr std::string_view kBase64 =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string base64(const std::array<std::uint8_t, 20>& in) {
  std::string out;
  for (std::size_t i = 0; i < in.size(); i += 3) {
    const std::size_t n = std::min<std::size_t>(3, in.size() - i);
    std::uint32_t v = 0;
    for (std::size_t k = 0; k < 3; ++k) v = v << 8 | (k < n ? in[i + k] : 0u);
    for (std::size_t k = 0; k < 4; ++k) out += k <= n ? kBase64[v >> (18 - 6 * k) & 63] : '=';
  }
  return out;
}
// 16 bytes in base64: 22 characters and "==".
bool is_key(std::string_view key) {
  return key.size() == 24 && key.ends_with("==") &&
         key.substr(0, 22).find_first_not_of(kBase64) == std::string_view::npos;
}
std::uint8_t byte(std::string_view in, std::size_t i) { return static_cast<std::uint8_t>(in[i]); }
}  // namespace

std::string accept_key(std::string_view key) {
  return base64(sha1(std::string(key) + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
}

api::Response websocket_handshake(const HttpRequest& r) {
  if (r.api.method != "GET") {
    api::Response res = api::error_response(
        {405, "method_not_allowed", "the route does not take this method; see the Allow header"});
    res.headers.emplace_back("Allow", "GET");
    return res;
  }
  api::parse_query(r.api.query, {});  // throws: the path takes no parameters
  const auto key = r.header("Sec-WebSocket-Key");
  if (!r.api.body.empty() || !r.has_token("Connection", "upgrade") ||
      !r.has_token("Upgrade", "websocket") || r.header("Sec-WebSocket-Version") != "13" || !key ||
      !is_key(*key)) {
    api::Response res = api::error_response(
        {400, "bad_request", "this path takes a WebSocket handshake of version 13"});
    res.headers.emplace_back("Sec-WebSocket-Version", "13");
    return res;
  }
  return {101,
          {{"Upgrade", "websocket"},
           {"Connection", "Upgrade"},
           {"Sec-WebSocket-Accept", accept_key(*key)}},
          {}};
}

std::optional<Frame> parse_frame(std::string_view in) {
  if (in.empty()) return std::nullopt;
  const std::uint8_t first = byte(in, 0), opcode = first & 0x0F;
  const bool whole = first & 0x80, control = opcode >= 8;
  if (first & 0x70) throw Refused{1002};  // a reserved bit: no extension was agreed
  if ((opcode > 2 && opcode < 8) || opcode > 10) throw Refused{1002};
  if (opcode == 2) throw Refused{1003};  // binary
  // Messages in parts are legal, but no client of this contract needs them.
  if (!whole || opcode == 0) throw Refused{static_cast<std::uint16_t>(control ? 1002 : 1008)};
  if (in.size() < 2) return std::nullopt;
  if (!(byte(in, 1) & 0x80)) throw Refused{1002};  // a client must mask
  const std::size_t length = byte(in, 1) & 0x7F;   // 126 and 127: a longer length follows
  if (length > kMaxFrame) throw Refused{static_cast<std::uint16_t>(control ? 1002 : 1009)};
  constexpr std::size_t kHead = 6;  // two bytes and the mask
  if (in.size() < kHead + length) return std::nullopt;
  Frame f{static_cast<Opcode>(opcode), std::string(in.substr(kHead, length)), kHead + length};
  for (std::size_t i = 0; i < length; ++i)
    f.payload[i] = static_cast<char>(byte(f.payload, i) ^ byte(in, 2 + i % 4));
  return f;
}

std::string encode_frame(Opcode opcode, std::string_view payload) {
  std::string out(1, static_cast<char>(0x80 | static_cast<std::uint8_t>(opcode)));
  const std::uint64_t n = payload.size();
  int more = 0;  // bytes of a longer length
  if (n <= 125) {
    out += static_cast<char>(n);
  } else if (n <= 0xFFFF) {
    out += static_cast<char>(126);
    more = 2;
  } else {
    out += static_cast<char>(127);
    more = 8;
  }
  for (int i = more - 1; i >= 0; --i) out += static_cast<char>(n >> (8 * i));
  return out.append(payload);
}

std::string close_frame(std::uint16_t code) {
  return encode_frame(Opcode::Close, std::string{static_cast<char>(code >> 8),
                                                 static_cast<char>(code & 0xFF)});
}

std::string close_reply(std::string_view payload) {
  if (payload.empty()) return close_frame(1000);
  if (payload.size() == 1) return close_frame(1002);
  const auto code = static_cast<std::uint16_t>(byte(payload, 0) << 8 | byte(payload, 1));
  const bool valid = (code >= 1000 && code <= 1003) || (code >= 1007 && code <= 1014) ||
                     (code >= 3000 && code <= 4999);
  return close_frame(valid ? code : 1002);
}
}  // namespace lob::server
