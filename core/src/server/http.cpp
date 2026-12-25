// HTTP/1.1 subset (T17). Grammar: RFC 9112. What is refused and with which code: docs/api.md.
#include "server/http.hpp"
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include "api/json.hpp"
namespace lob::server {
namespace {
using api::Error;
Error bad(const char* why) { return Error(400, "bad_request", why); }

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }
bool same(std::string_view a, std::string_view b) {
  return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                    [](char x, char y) { return lower(x) == lower(y); });
}
bool is_digit(char c) { return c >= '0' && c <= '9'; }
// RFC 9110 5.6.2: the characters of a header name.
bool is_token(char c) {
  return is_digit(c) || (lower(c) >= 'a' && lower(c) <= 'z') ||
         std::string_view("!#$%&'*+-.^_`|~").find(c) != std::string_view::npos;
}
std::string_view trim(std::string_view s) {
  const auto space = [](char c) { return c == ' ' || c == '\t'; };
  while (!s.empty() && space(s.front())) s.remove_prefix(1);
  while (!s.empty() && space(s.back())) s.remove_suffix(1);
  return s;
}

// The line that starts at `at`, without its CR LF; `at` moves past it. nullopt: it has not all
// arrived. Only CR LF ends a line, and no other control character than a tab may be in it, so a CR
// or an LF alone is refused.
std::optional<std::string_view> next_line(std::string_view in, std::size_t& at) {
  const std::string_view head = in.substr(0, kMaxHead);
  const auto lf = head.find('\n', at);
  if (lf == std::string_view::npos) {
    if (in.size() >= kMaxHead)
      throw Error(431, "headers_too_large", "the request line and the headers are over 8192 bytes");
    return std::nullopt;
  }
  if (lf == at || head[lf - 1] != '\r') throw bad("a line must end with CR LF");
  const std::string_view line = head.substr(at, lf - 1 - at);
  for (const char c : line)
    if ((static_cast<unsigned char>(c) < 0x20 && c != '\t') || c == 0x7f)
      throw bad("a control character in the request line or a header");
  at = lf + 1;
  return line;
}

// METHOD SP /path[?query] SP HTTP/1.1, one space each. The target is not decoded.
void request_line(std::string_view line, api::Request& r) {
  const auto a = line.find(' ');
  const auto b = a == std::string_view::npos ? a : line.find(' ', a + 1);
  if (b == std::string_view::npos) throw bad("the request line must be: METHOD /path HTTP/1.1");
  r.method = line.substr(0, a);
  std::string_view target = line.substr(a + 1, b - a - 1);
  const std::string_view version = line.substr(b + 1);
  if (r.method.empty() ||
      !std::all_of(r.method.begin(), r.method.end(), [](char c) { return c >= 'A' && c <= 'Z'; }))
    throw bad("the method must be upper-case letters");
  if (!target.starts_with('/') || !std::all_of(target.begin(), target.end(), [](char c) {
        return c > ' ' && c < 0x7f && c != '#';
      }))
    throw bad("the target must be a path of printable ASCII");
  if (version != "HTTP/1.1") {
    if (version.size() == 8 && version.starts_with("HTTP/") && is_digit(version[5]) &&
        version[6] == '.' && is_digit(version[7]))
      throw Error(505, "version_not_supported", "only HTTP/1.1 is supported");
    throw bad("the request line must be: METHOD /path HTTP/1.1");
  }
  const auto q = target.find('?');
  r.path = target.substr(0, q);
  if (q != std::string_view::npos) r.query = target.substr(q + 1);
}
}  // namespace

std::optional<std::string_view> HttpRequest::header(std::string_view name) const {
  std::optional<std::string_view> out;
  for (const auto& [n, value] : headers) {
    if (!same(n, name)) continue;
    if (out) throw bad("a header that may come once came twice");
    out = value;
  }
  return out;
}

bool HttpRequest::has_token(std::string_view name, std::string_view token) const {
  for (auto [n, list] : headers) {
    if (!same(n, name)) continue;
    for (;;) {
      const auto comma = list.find(',');
      if (same(trim(list.substr(0, comma)), token)) return true;
      if (comma == std::string_view::npos) break;
      list.remove_prefix(comma + 1);
    }
  }
  return false;
}

// Every check on a line comes when the line is whole, and every check on the headers together when
// the head is whole. So a refusal does not depend on how the bytes were split.
std::optional<HttpRequest> parse_request(std::string_view in) {
  HttpRequest r{};
  std::size_t at = 0;
  auto line = next_line(in, at);
  if (!line) return std::nullopt;
  request_line(*line, r.api);
  for (;;) {
    line = next_line(in, at);
    if (!line) return std::nullopt;
    if (line->empty()) break;
    if (r.headers.size() == kMaxHeaders)
      throw Error(431, "headers_too_large", "more than 64 headers");
    // The name ends at the colon with no space before it, and starts the line: a folded header
    // starts with a space.
    const auto colon = line->find(':');
    const std::string_view name = line->substr(0, colon);
    if (colon == std::string_view::npos || name.empty() ||
        !std::all_of(name.begin(), name.end(), is_token))
      throw bad("a header must be: Name: value");
    r.headers.emplace_back(name, trim(line->substr(colon + 1)));
  }
  if (!r.header("Host")) throw bad("the Host header is missing");
  if (r.header("Transfer-Encoding"))
    throw Error(411, "length_required", "a body needs a Content-Length; no Transfer-Encoding");
  if (r.header("Expect")) throw Error(417, "expectation_failed", "Expect is not supported");
  std::size_t length = 0;
  if (const auto v = r.header("Content-Length")) {
    if (v->empty() || !std::all_of(v->begin(), v->end(), is_digit))
      throw bad("Content-Length must be one number");
    const auto n = api::parse_uint(*v);  // nullopt: over 16 digits or 2^53 - 1
    if (!n || *n > api::kMaxBody)
      throw Error(413, "body_too_large", "the body is over 4096 bytes");
    length = static_cast<std::size_t>(*n);
  }
  if (in.size() - at < length) return std::nullopt;
  r.api.body = in.substr(at, length);
  r.size = at + length;
  r.keep_alive = !r.has_token("Connection", "close");
  return r;
}

// RFC 6454 7: scheme "://" host [":" port], and nothing behind it: a browser sends no more.
bool origin_allowed(const HttpRequest& r, std::string_view domain) {
  std::optional<std::string_view> origin;
  for (const auto& [name, value] : r.headers) {
    if (!same(name, "Origin")) continue;
    if (origin) return false;
    origin = value;
  }
  if (!origin) return true;
  for (const std::string_view scheme : {"http://", "https://"}) {
    if (!origin->starts_with(scheme)) continue;
    const std::string_view rest = origin->substr(scheme.size());
    const auto colon = rest.find(':');
    if (colon != std::string_view::npos && !api::parse_uint(rest.substr(colon + 1))) return false;
    const std::string_view host = rest.substr(0, colon);
    return host == "localhost" || host == "127.0.0.1" || (!domain.empty() && same(host, domain));
  }
  return false;
}

std::string checked_domain(std::string value) {
  const auto of_a_name = [](char c) {
    return is_digit(c) || (lower(c) >= 'a' && lower(c) <= 'z') || c == '-' || c == '.';
  };
  if (!std::all_of(value.begin(), value.end(), of_a_name) || value.ends_with('.'))
    throw std::runtime_error("LOB_DOMAIN must be one host name, for example lob.example.org, "
                             "without a scheme, a port or a dot at the end: \"" + value + "\"");
  return value;
}

// The reason phrase is empty, which RFC 9112 4 allows: clients read the number.
std::string encode_response(const api::Response& r, bool keep_alive, bool without_body) {
  // nosniff: a browser must take a body as the type it is sent as, never guess a page in it.
  std::string out = "HTTP/1.1 " + std::to_string(r.status) +
                    " \r\nX-Content-Type-Options: nosniff\r\n";
  for (const auto& [name, value] : r.headers) out += name + ": " + value + "\r\n";
  if (r.status != 101) {  // an upgrade has no body, and the connection goes on as a WebSocket
    out += "Content-Length: " + std::to_string(r.body.size()) + "\r\n";
    if (!keep_alive) out += "Connection: close\r\n";
  }
  out += "\r\n";
  if (!without_body) out += r.body;
  return out;
}
}  // namespace lob::server
