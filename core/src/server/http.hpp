#pragma once
// The HTTP/1.1 subset that lob_core serves (T17, design-doc/02 7.1): pure functions of bytes, no
// socket. A request outside the subset is refused, never guessed at, because Caddy and this parser
// must agree on where each request ends.
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "api/api.hpp"
namespace lob::server {
inline constexpr std::size_t kMaxHead = 8192;   // bytes: request line, headers and the empty line
inline constexpr std::size_t kMaxHeaders = 64;  // the body's limit is api::kMaxBody

struct HttpRequest {
  api::Request api;
  std::vector<std::pair<std::string_view, std::string_view>> headers;  // values without the spaces
  bool keep_alive;
  std::size_t size;  // bytes of this request: the next one starts there

  // The header of this name, in any case. Throws api::Error 400 if there is more than one.
  std::optional<std::string_view> header(std::string_view name) const;
  // Is `token` in the comma-separated list of the headers of this name? Any case.
  bool has_token(std::string_view name, std::string_view token) const;
};

// The request at the start of `in`, as views into `in`. nullopt: valid so far, and it needs more
// bytes. Throws api::Error for a request outside the subset; its end is then not known, so the
// connection must close after the answer. A refusal does not depend on how the bytes arrive: a
// prefix gives the same one or nullopt.
std::optional<HttpRequest> parse_request(std::string_view in);

// May the web page that sent this request use the core? A browser names the page's site in Origin
// with each order command and each WebSocket, also after DNS rebinding, when Host has the page's
// name too: so never compare the two. Allowed: a page of localhost, of 127.0.0.1 or of `domain`, on
// any port, and a request without Origin, which no page can send for these two (curl, the ops
// service). Refused: any other text, "null", and two of them.
bool origin_allowed(const HttpRequest& r, std::string_view domain);

// The value of LOB_DOMAIN, as `domain` above, or an empty one for no domain. Throws
// std::runtime_error unless it is one host name of letters, digits, "-" and ".", without a dot at
// the end. With a scheme, a port or a list in it, no page would ever match, and the core would
// refuse its own site without a word in the log.
std::string checked_domain(std::string value);

// The bytes of an answer. without_body: for HEAD, whose answer has the length but no body.
std::string encode_response(const api::Response& r, bool keep_alive, bool without_body = false);
}  // namespace lob::server
