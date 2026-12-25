// T17: the WebSocket handshake and frames (core/src/server/websocket.hpp) on bytes that nobody can
// trust, like test_http.cpp: tables, every split, seeded random bytes. No socket here.
#include <cstdint>
#include <iostream>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include "check.hpp"
#include "server/websocket.hpp"
using namespace lob;
using namespace std::string_literals;
using server::Frame;
using server::Opcode;
namespace {
// A client frame: first byte, length byte without the mask bit, masked payload.
std::string client(int first, std::string payload, int length = -1) {
  const std::string mask = "\x01\x80\xff\x2a";
  if (length < 0) length = static_cast<int>(payload.size());
  std::string out{static_cast<char>(first), static_cast<char>(0x80 | length)};
  for (std::size_t i = 0; i < payload.size(); ++i) payload[i] ^= mask[i % 4];
  return out + mask + payload;
}

struct Verdict {
  int close{0};  // the close code of a refusal
  std::optional<Opcode> opcode;
  std::string payload;
  std::size_t size{0};
  bool operator==(const Verdict&) const = default;
};
Verdict verdict(std::string_view in) {
  try {
    const std::optional<Frame> f = server::parse_frame(in);
    return f ? Verdict{0, f->opcode, f->payload, f->size} : Verdict{};
  } catch (const server::Refused& e) {
    return {e.code, {}, {}, 0};
  }
}
// As in test_http.cpp: a prefix needs more bytes or gives the verdict of the whole.
Verdict checked(std::string_view in) {
  const Verdict whole = verdict(in);
  for (std::size_t n = 0; n < in.size(); ++n) {
    const Verdict part = verdict(in.substr(0, n));
    if (whole.opcode && n >= whole.size) CHECK(part == whole);
    else CHECK(part == Verdict{} || (part == whole && !whole.opcode));
  }
  return whole;
}

void handshake() {
  // The example of RFC 6455 section 1.3.
  CHECK(server::accept_key("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
  const auto answer = [](const std::string& in) {
    return server::websocket_handshake(*server::parse_request(in));
  };
  const std::string get = "GET /ws/ HTTP/1.1\r\nHost: x\r\n", up = "Upgrade: websocket\r\n",
                    con = "Connection: keep-alive, Upgrade\r\n",
                    key = "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n",
                    ver = "Sec-WebSocket-Version: 13\r\n", end = "\r\n";
  const api::Response ok = answer(get + up + con + key + ver + end);
  CHECK(ok.status == 101 && ok.body.empty());
  CHECK(server::encode_response(ok, true) ==
        "HTTP/1.1 101 \r\nX-Content-Type-Options: nosniff\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n");
  for (const std::string& in :
       {get + end, get + con + key + ver + end, get + up + key + ver + end,
        get + up + con + ver + end, get + up + con + key + end,
        get + up + con + key + "Sec-WebSocket-Version: 8\r\n" + end,
        get + up + con + ver + "Sec-WebSocket-Key: short\r\n" + end,
        get + up + con + ver + "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ=A\r\n" + end,
        get + up + con + ver + "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZ===\r\n" + end,
        get + "Upgrade: h2c\r\n" + con + key + ver + end,
        get + up + con + key + ver + "Content-Length: 2\r\n" + end + "{}"}) {
    const api::Response r = answer(in);
    CHECK(r.status == 400 && r.body.starts_with(R"({"error":"bad_request")"));
    CHECK(r.headers.back() == std::pair("Sec-WebSocket-Version"s, "13"s));
  }
  const api::Response post = answer("POST /ws/ HTTP/1.1\r\nHost: x\r\n\r\n");
  CHECK(post.status == 405 && post.headers.back() == std::pair("Allow"s, "GET"s));
}

void frames() {
  const std::string text = R"({"type":"resnapshot"})";
  const std::string in = client(0x81, text);
  CHECK((checked(in) == Verdict{0, Opcode::Text, text, in.size()}));
  CHECK(checked(in + in).size == in.size());  // two frames in one read
  CHECK(checked(client(0x81, std::string(125, 'x'))).payload.size() == 125);
  CHECK(checked(client(0x81, "")).opcode == Opcode::Text);
  CHECK(checked(client(0x89, "p")).opcode == Opcode::Ping);
  CHECK(checked(client(0x8A, "")).opcode == Opcode::Pong);
  CHECK(checked(client(0x88, "\x03\xe8")).opcode == Opcode::Close);

  const struct {
    std::string in;
    int close;
  } refused[] = {
      {"\x81\x05hello", 1002},                    // not masked
      {client(0xC1, "x"), 1002},                  // a reserved bit
      {client(0x91, "x"), 1002},
      {client(0xA1, "x"), 1002},
      {client(0x83, "x"), 1002},                  // unknown opcodes
      {client(0x87, "x"), 1002},
      {client(0x8B, "x"), 1002},
      {client(0x8F, "x"), 1002},
      {client(0x82, "x"), 1003},                  // binary
      {client(0x02, "x"), 1003},
      {client(0x01, "x"), 1008},                  // the first part of a message
      {client(0x80, "x"), 1008},                  // a later part
      {client(0x00, "x"), 1008},
      {client(0x09, "x"), 1002},                  // a control frame in parts
      {client(0x81, "", 126), 1009},              // a 16-bit length, then a 64-bit one
      {client(0x81, "", 127), 1009},
      {"\x81\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF"s, 1009},
      {client(0x89, "", 126), 1002},              // a long control frame
  };
  for (const auto& [bytes, close] : refused) {
    const Verdict got = checked(bytes);
    if (got.close != close) std::cerr << "want " << close << ", got " << got.close << "\n";
    CHECK(got.close == close);
    CHECK(verdict(std::string_view(bytes).substr(0, 2)).close == close);  // the payload never waits
  }
}

void server_frames() {
  CHECK(server::encode_frame(Opcode::Text, "hi") == "\x81\x02hi");
  CHECK(server::encode_frame(Opcode::Ping, "") == "\x89\x00"s);
  const auto head = [](std::size_t n) {
    const std::string f = server::encode_frame(Opcode::Text, std::string(n, 'x'));
    return f.substr(0, f.size() - n);
  };
  CHECK(head(125) == "\x81\x7D");
  CHECK(head(126) == "\x81\x7E\x00\x7E"s);
  CHECK(head(65535) == "\x81\x7E\xFF\xFF");
  CHECK(head(65536) == "\x81\x7F\x00\x00\x00\x00\x00\x01\x00\x00"s);
  const auto close = [](std::uint16_t code) { return server::close_frame(code); };
  CHECK(close(1001) == "\x88\x02\x03\xE9");
  CHECK(server::close_reply("") == close(1000));
  CHECK(server::close_reply("\x03\xE8 bye") == close(1000));
  CHECK(server::close_reply("\x0F\xA0") == close(4000));
  for (const std::string& bad : {"\x03"s, "\x03\xEC"s, "\x03\xED"s, "\x03\xEE"s, "\x03\xF7"s,
                                 "\0\0"s, "\xFF\xFF"s, "\x03\xE7"s})  // 1004 to 1006, 1015 ...
    CHECK(server::close_reply(bad) == close(1002));
}

void random_bytes() {
  std::mt19937_64 rng(17);
  int frames = 0, refused = 0;
  for (int i = 0; i < 10'000; ++i) {
    std::string in(rng() % 150, '\0');
    for (char& c : in) c = static_cast<char>(rng());
    if (i % 2 && in.size() > 1) {  // a good first byte, so the length is reached often
      in[0] = static_cast<char>(i % 4 == 1 ? 0x81 : 0x89);
      in[1] = static_cast<char>(in[1] | 0x80);
    }
    const Verdict v = checked(in);
    if (v.opcode) {
      CHECK(v.payload.size() <= server::kMaxFrame && v.size == v.payload.size() + 6);
      CHECK(v.size <= in.size());
      if (v.opcode == Opcode::Close) (void)server::close_reply(v.payload);
      ++frames;
    }
    refused += v.close != 0;
  }
  CHECK(frames > 1000 && refused > 1000);
}
}  // namespace

int main() {
  handshake();
  frames();
  server_frames();
  random_bytes();
  return 0;
}
