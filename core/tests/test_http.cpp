// T17: the HTTP parser (core/src/server/http.hpp) on bytes that nobody can trust: a table of
// malformed requests, every input split at every position, and seeded random bytes. Its point is
// the sanitizer builds. No socket here: test_server.cpp has those.
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include "check.hpp"
#include "server/http.hpp"
using namespace lob;
using namespace std::string_literals;
using server::HttpRequest;
namespace {
// What the parser says about some bytes, as one value to compare.
struct Verdict {
  int status{0};  // 0: needs more bytes; 200: a request; else the refusal's status
  std::string code, method, path, query, body;
  std::size_t size{0};
  bool keep_alive{false};
  bool operator==(const Verdict&) const = default;
};
Verdict verdict(std::string_view in) {
  try {
    const std::optional<HttpRequest> r = server::parse_request(in);
    if (!r) return {};
    return {200,
            {},
            std::string(r->api.method),
            std::string(r->api.path),
            std::string(r->api.query),
            std::string(r->api.body),
            r->size,
            r->keep_alive};
  } catch (const api::Error& e) {
    return {e.status, e.code, {}, {}, {}, {}, 0, false};
  }
}

std::string show(std::string_view in) {
  std::string out;
  for (const char c : in.substr(0, 200)) {
    if (c == '\r') out += "\\r";
    else if (c == '\n') out += "\\n";
    else if (c < ' ' || c == 0x7f) out += "\\?";
    else out += c;
  }
  return out;
}
void expect(bool ok, std::string_view in, const Verdict& got) {
  if (ok) return;
  std::cerr << show(in) << "\n  got " << got.status << " " << got.code << " " << got.size << "\n";
  CHECK(false);
}

// The verdict on `in`, checked at every split: however the bytes arrive, a prefix either needs more
// or gives the verdict of the whole, and a request is complete at its own last byte, no earlier.
Verdict checked(std::string_view in) {
  const Verdict whole = verdict(in);
  for (std::size_t n = 0; n < in.size(); ++n) {
    const Verdict part = verdict(in.substr(0, n));
    const bool complete = whole.status == 200 && n >= whole.size;
    expect(complete ? part == whole : part.status == 0 || (part == whole && whole.status != 200),
           in.substr(0, n), part);
  }
  return whole;
}

const std::string kHost = "Host: x\r\n";
std::string get(const std::string& headers) { return "GET / HTTP/1.1\r\n" + headers + "\r\n"; }

void valid_requests() {
  const std::string body = R"({"a":1})";
  const std::string post =
      "POST /orders?x=1&y=? HTTP/1.1\r\nhost: core:8080\r\nContent-Length:  7 \t\r\n"
      "X-Empty:\r\nX-Text: caf\xc3\xa9, \"q\"\r\n\r\n" + body;
  const Verdict v = checked(post);
  CHECK((v == Verdict{200, "", "POST", "/orders", "x=1&y=?", body, post.size(), true}));

  // The largest head (its empty line counts) and body, the largest number of headers, and one more of
  // each.
  const auto head = [](std::size_t size) {
    const std::size_t rest = get(kHost + "X: \r\n").size();
    return get(kHost + "X: " + std::string(size - rest, 'a') + "\r\n");
  };
  CHECK(verdict(head(server::kMaxHead)).size == server::kMaxHead);
  const Verdict over = verdict(head(server::kMaxHead + 1));
  CHECK(over.status == 431 && over.code == "headers_too_large");
  std::string many = kHost;
  for (std::size_t i = 1; i < server::kMaxHeaders; ++i) many += "A: b\r\n";
  CHECK(checked(get(many)).status == 200);
  CHECK(checked(get(many + "A: b\r\n")).status == 431);
  const auto length = [](const std::string& n) {
    return get(kHost + "Content-Length: " + n + "\r\n");
  };
  CHECK(verdict(length("4096") + std::string(4096, ' ')).body.size() == 4096);
  CHECK(verdict(length("4096") + std::string(4095, ' ')).status == 0);
  // 413 comes with the head: the body need not arrive.
  CHECK(checked(length("4097")).status == 413 && checked(length("4097")).code == "body_too_large");
  CHECK(checked(length("0")).status == 200 && checked(length("0004") + "body").body == "body");
  CHECK(checked(length("0000000000000004") + "body").body == "body");  // 16 digits; 17 are refused

  // Connection: a list, any case, more than one header.
  CHECK(checked(get(kHost)).keep_alive);
  CHECK(checked(get(kHost + "Connection: keep-alive\r\n")).keep_alive);
  CHECK(!checked(get(kHost + "connection: Close\r\n")).keep_alive);
  CHECK(!checked(get(kHost + "Connection: a\r\nConnection: b ,\tCLOSE\r\n")).keep_alive);
  CHECK(checked(get(kHost + "Connection: closed, x-close\r\n")).keep_alive);
}

// Each of these could mean one request to Caddy and another one to the core (request smuggling), or
// is no HTTP/1.1 at all. The parser refuses it, and the server then closes the connection.
void malformed_requests() {
  const struct {
    std::string in;
    int status;
  } table[] = {
      // Lines: only CR LF ends one, and there is no other control character.
      {"GET / HTTP/1.1\nHost: x\n\n", 400},
      {"GET / HTTP/1.1\r\nHost: x\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: x\r\n\n", 400},
      {"GET / HTTP/1.1\r\nHost: x\r\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: x\rX: y\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: x\0y\r\n\r\n"s, 400},
      {"GET / HTTP/1.1\r\nHost: x\x7f\r\n\r\n", 400},
      {"\n", 400},
      {"\r\nGET / HTTP/1.1\r\nHost: x\r\n\r\n", 400},
      // The request line.
      {"\r\n\r\n", 400},
      {"GET\r\n", 400},
      {"GET /\r\n", 400},
      {"GET  / HTTP/1.1\r\n", 400},
      {"GET /  HTTP/1.1\r\n", 400},
      {"GET / HTTP/1.1 \r\n", 400},
      {"GET\t/ HTTP/1.1\r\n", 400},
      {" GET / HTTP/1.1\r\n", 400},
      {"get / HTTP/1.1\r\n", 400},
      {"G(T / HTTP/1.1\r\n", 400},
      {"GET x HTTP/1.1\r\n", 400},
      {"GET * HTTP/1.1\r\n", 400},
      {"GET http://core/health HTTP/1.1\r\n", 400},
      {"CONNECT core:8080 HTTP/1.1\r\n", 400},
      {"GET /a#b HTTP/1.1\r\n", 400},
      {"GET /caf\xc3\xa9 HTTP/1.1\r\n", 400},
      {"GET /a b HTTP/1.1\r\n", 400},
      {"GET / http/1.1\r\n", 400},
      {"GET / HTTP/1.10\r\n", 400},
      {"GET / HTTP/1.0\r\n", 505},
      {"GET / HTTP/2.0\r\n", 505},
      {"PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n", 400},
      // Header names: no space before the colon, no folded line, no empty name.
      {get("Host : x\r\n"), 400},
      {get("Host\t: x\r\n"), 400},
      {get(kHost + "Content-Length : 5\r\n") + "hello", 400},
      {get(kHost + "X: a\r\n b\r\n"), 400},
      {get(kHost + "X: a\r\n\tContent-Length: 5\r\n") + "hello", 400},
      {get(" Host: x\r\n"), 400},
      {get(kHost + ": x\r\n"), 400},
      {get(kHost + "no colon\r\n"), 400},
      {get(kHost + "X(: y\r\n"), 400},
      {get(kHost + "X\xc3\xa9: y\r\n"), 400},
      // Host: one.
      {get(""), 400},
      {get(kHost + "hOST: y\r\n"), 400},
      // The length: digits, once, also when the values are equal.
      {get(kHost + "Content-Length: +5\r\n") + "hello", 400},
      {get(kHost + "Content-Length: -5\r\n") + "hello", 400},
      {get(kHost + "Content-Length: 5, 5\r\n") + "hello", 400},
      {get(kHost + "Content-Length: 5,\r\n") + "hello", 400},
      {get(kHost + "Content-Length: 0x5\r\n") + "hello", 400},
      {get(kHost + "Content-Length: 5 5\r\n") + "hello", 400},
      {get(kHost + "Content-Length: 5.0\r\n") + "hello", 400},
      {get(kHost + "Content-Length: \r\n") + "hello", 400},
      {get(kHost + "Content-Length: five\r\n") + "hello", 400},
      {get(kHost + "Content-Length: 5\r\nContent-Length: 5\r\n") + "hello", 400},
      {get(kHost + "Content-Length: 5\r\ncontent-length: 6\r\n") + "hello!", 400},
      {get(kHost + "Content-Length: 18446744073709551621\r\n") + "hello", 413},  // 2^64 + 5
      {get(kHost + "Content-Length: 99999999999999999999999999999999\r\n"), 413},
      {get(kHost + "Content-Length: 00000000000000005\r\n") + "hello", 413},  // 17 digits
      // No other way to give the length of a body.
      {get(kHost + "Transfer-Encoding: chunked\r\n") + "0\r\n\r\n", 411},
      {get(kHost + "Transfer-Encoding: identity\r\n"), 411},
      {get(kHost + "Transfer-Encoding:\r\n"), 411},
      {get(kHost + "Content-Length: 5\r\ntransfer-ENCODING: chunked\r\n") + "0\r\n\r\n", 411},
      {get(kHost + "Transfer-Encoding: chunked\r\nTransfer-Encoding: x\r\n"), 400},
      {get(kHost + "Content-Length: 5\r\nExpect: 100-continue\r\n") + "hello", 417},
      {get(kHost + "Expect: 100-continue\r\nExpect: x\r\n"), 400},
  };
  for (const auto& [in, status] : table) {
    const Verdict got = checked(in);
    expect(got.status == status && !got.code.empty(), in, got);
    // What follows does not make it valid.
    expect(verdict(in + get(kHost)).status == status, in, got);
  }
  CHECK(checked("GET " + std::string(9000, '/')).status == 431);  // a line without an end
  for (char c = 0; c < ' '; ++c) {  // in the value of a header: of the control characters only a tab
    const std::string in = get(kHost + "X: a" + c + "b\r\n");
    const Verdict got = checked(in);
    expect(got.status == (c == '\t' ? 200 : 400), in, got);
  }
}

// Requests in one read come out one by one, whole, and a body never becomes the next request.
void several_requests_in_one_read() {
  const std::string hidden = "DELETE /orders/1 HTTP/1.1\r\nHost: x\r\n\r\n";
  const std::string first = "GET /health HTTP/1.1\r\nHost: x\r\nContent-Length: " +
                            std::to_string(hidden.size()) + "\r\n\r\n" + hidden;
  const std::string second = "POST /orders HTTP/1.1\r\nHost: x\r\nContent-Length: 2\r\n\r\n{}";
  const std::string all = first + second + get(kHost);
  Verdict v = checked(all);
  CHECK(v.status == 200 && v.path == "/health" && v.body == hidden && v.size == first.size());
  v = checked(std::string_view(all).substr(v.size));
  CHECK(v.status == 200 && v.path == "/orders" && v.body == "{}" && v.size == second.size());
  v = checked(std::string_view(all).substr(first.size() + v.size));
  CHECK(v.status == 200 && v.path == "/" && v.size == get(kHost).size());
  // A body without a length is not a body: the parser reads it as the next request and refuses it.
  const std::string no_length = "POST /orders HTTP/1.1\r\nHost: x\r\n\r\n{}\r\n";
  v = verdict(no_length);
  CHECK(v.status == 200 && v.body.empty());
  CHECK(verdict(std::string_view(no_length).substr(v.size)).status == 400);
}

// A plain second reading of an accepted head, to compare with: what must hold for any request that
// the parser takes, whatever the bytes were.
void sound(std::string_view in, const Verdict& v) {
  CHECK(v.size <= in.size() && v.body.size() <= api::kMaxBody);
  const std::string_view head = in.substr(0, v.size - v.body.size());
  CHECK(head.size() <= server::kMaxHead && head.ends_with("\r\n\r\n"));
  CHECK(head.find("\r\n\r\n") == head.size() - 4);  // the first empty line ends it
  CHECK(std::count(head.begin(), head.end(), '\r') == std::count(head.begin(), head.end(), '\n'));
  std::string low(head);
  for (char& c : low) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
  const auto count = [&](const std::string& name) {
    int n = 0;
    for (auto i = low.find("\n" + name + ":"); i != std::string::npos;
         i = low.find("\n" + name + ":", i + 1))
      ++n;
    return n;
  };
  CHECK(count("transfer-encoding") == 0 && count("host") == 1 && count("content-length") <= 1);
  if (count("content-length") == 0) CHECK(v.body.empty());
}

void random_bytes() {
  std::mt19937_64 rng(17);
  const auto pick = [&](std::size_t n) { return static_cast<std::size_t>(rng() % n); };
  // Pieces that make the parser go deep, and any byte.
  const std::vector<std::string> pieces{
      "GET ", "POST ", "/", "/orders", "?a=b", " HTTP/1.1", " HTTP/1.0", "\r\n", "\r\n", "\r\n\r\n",
      "\n", "\r", " ", "\t", ":", ": ", ",", "Host: x\r\n", "Host: x\r\n", "Content-Length: ",
      "Content-Length: 3\r\n", "Transfer-Encoding: chunked\r\n", "Connection: close\r\n", "3", "0",
      "-", "+", "{}", "abc", "\0"s};
  int accepted = 0, refused = 0, open = 0;
  const auto run = [&](const std::string& in) {
    const Verdict v = checked(in);
    if (v.status == 200) sound(in, v);
    ++(v.status == 200 ? accepted : v.status == 0 ? open : refused);
  };
  for (int i = 0; i < 20'000; ++i) {  // from the pieces
    std::string in;
    for (std::size_t n = pick(12); n > 0; --n)
      in += pick(10) ? pieces[pick(pieces.size())] : std::string(1, static_cast<char>(pick(256)));
    run(in);
  }
  const std::string good =
      "POST /orders HTTP/1.1\r\nHost: core\r\nContent-Length: 5\r\nX: y\r\n\r\nhello";
  for (int i = 0; i < 20'000; ++i) {  // a good request with a few bytes changed, added or removed
    std::string in = good;
    for (std::size_t n = pick(4); n > 0; --n) {
      const std::size_t at = pick(in.size());
      const char c = pick(2) ? static_cast<char>(pick(256)) : good[pick(good.size())];
      if (const auto what = pick(3); what == 0) in[at] = c;
      else if (what == 1) in.insert(at, 1, c);
      else in.erase(at, 1);
    }
    run(in);
  }
  for (int i = 0; i < 200; ++i) {  // no structure at all, longer than the limits
    std::string in(pick(3 * server::kMaxHead), '\0');
    for (char& c : in) c = static_cast<char>(pick(256));
    const Verdict v = verdict(in);
    CHECK(v.status != 200);
  }
  CHECK(accepted > 1000 && refused > 1000 && open > 1000);  // so each path was taken often
}

// With one of the refused values, the server would answer 403 to the pages of its own site, and
// nothing would say why.
void domains() {
  for (const std::string good : {"", "localhost", "lob.example.org", "LOB-2.Example.ORG",
                                 "192.0.2.7", "xn--bcher-kva.example"})
    CHECK(server::checked_domain(good) == good);
  for (const std::string bad :
       {"https://lob.example.org", "lob.example.org:443", "lob.example.org/", "*.example.org",
        "a.example,b.example", "a.example b.example", " lob.example.org", "lob.example.org\n",
        "lob.example.org.", ".", "b\xC3\xBC" "cher.example", "[::1]", "user@lob.example.org"}) {
    std::string why;
    try {
      (void)server::checked_domain(bad);
    } catch (const std::runtime_error& e) {
      why = e.what();
    }
    if (why.empty()) std::cerr << "not refused: " << bad << "\n";
    CHECK(why.starts_with("LOB_DOMAIN must be one host name"));
    CHECK(why.find(bad) != std::string::npos);
  }
}

void responses() {
  const api::Response ok{200, {{"Content-Type", "application/json"}}, "{}"};
  CHECK(server::encode_response(ok, true) ==
        "HTTP/1.1 200 \r\nX-Content-Type-Options: nosniff\r\nContent-Type: application/json\r\n"
        "Content-Length: 2\r\n\r\n{}");
  CHECK(server::encode_response(ok, false).find("\r\nConnection: close\r\n") != std::string::npos);
  // The answer to HEAD has the length but no body: a body would be read as the next answer.
  CHECK(server::encode_response(ok, true, true).ends_with("Content-Length: 2\r\n\r\n"));
  CHECK(server::encode_response({101, {{"Upgrade", "websocket"}}, {}}, true) ==
        "HTTP/1.1 101 \r\nX-Content-Type-Options: nosniff\r\nUpgrade: websocket\r\n\r\n");
}
}  // namespace

int main() {
  valid_requests();
  malformed_requests();
  several_requests_in_one_read();
  random_bytes();
  domains();
  responses();
  return 0;
}
