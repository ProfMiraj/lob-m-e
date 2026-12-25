#include "api/json.hpp"
#include <algorithm>
#include <cstdio>
namespace lob::api {
namespace {
std::string names(std::initializer_list<std::string_view> allowed) {
  std::string s;
  for (const std::string_view n : allowed) s += (s.empty() ? "" : ", ") + std::string(n);
  return s;
}
bool digit(char c) { return c >= '0' && c <= '9'; }

struct Parser {
  std::string_view s;
  std::size_t i = 0;

  [[noreturn]] static void fail(const char* message) { throw Error(400, "invalid_json", message); }
  void space() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
  }
  bool eat(char c) {
    space();
    if (i == s.size() || s[i] != c) return false;
    ++i;
    return true;
  }
  std::size_t digits() {
    const std::size_t from = i;
    while (i < s.size() && digit(s[i])) ++i;
    return i - from;
  }
  std::string_view string() {
    if (!eat('"')) fail("expected a string");
    const std::size_t from = i;
    for (; i < s.size() && s[i] != '"'; ++i)
      if (s[i] < 0x20 || s[i] > 0x7e || s[i] == '\\')
        fail("strings must be printable ASCII without escapes");
    if (i == s.size()) fail("unterminated string");
    return s.substr(from, i++ - from);
  }
  // -?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)?, then only integers in the safe range.
  Value number() {
    const std::size_t from = i;
    const bool minus = i < s.size() && s[i] == '-';
    if (minus) ++i;
    const std::size_t lead = i, n = digits();
    if (n == 0) fail("expected a value");
    if (s[lead] == '0' && n > 1) fail("leading zero in a number");
    bool integer = true;
    if (i < s.size() && s[i] == '.') {
      ++i;
      if (digits() == 0) fail("expected a digit after the point");
      integer = false;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
      ++i;
      if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
      if (digits() == 0) fail("expected a digit in the exponent");
      integer = false;
    }
    const auto magnitude = parse_uint(s.substr(lead, n));
    if (!integer || !magnitude)
      throw Error(400, "invalid_number",
                  "numbers must be integers from -9007199254740991 to 9007199254740991");
    const auto v = static_cast<std::int64_t>(*magnitude);
    return {false, s.substr(from, i - from), minus ? -v : v};
  }
  Value value() {
    space();
    if (i < s.size() && s[i] == '"') return {true, string(), 0};
    const std::string_view rest = s.substr(i);
    if (rest.starts_with('{') || rest.starts_with('[') || rest.starts_with("true") ||
        rest.starts_with("false") || rest.starts_with("null"))
      throw Error(400, "wrong_type", "fields are strings or integers");
    return number();
  }
};
}  // namespace

std::string quote(std::string_view s) {
  std::string out = "\"";
  for (const char c : s) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (static_cast<unsigned char>(c) < 0x20) {
      char u[7];
      std::snprintf(u, sizeof u, "\\u%04x", static_cast<unsigned>(c));
      out += u;
    } else {
      out += c;
    }
  }
  return out + '"';
}

std::string array(const std::vector<std::string>& items) {
  std::string out = "[";
  for (const std::string& x : items) out += (out.size() > 1 ? "," : "") + x;
  return out + ']';
}

Object& Object::raw(std::string_view key, std::string_view json) {
  if (out_.size() > 1) out_ += ',';
  out_ += quote(key);
  out_ += ':';
  out_ += json;
  return *this;
}

std::string_view Fields::text(std::string_view name) const {
  const auto it = values.find(name);
  if (it == values.end()) throw Error(400, "missing_field", "missing field: " + std::string(name));
  if (!it->second.is_string) throw Error(400, "wrong_type", std::string(name) + " must be a string");
  return it->second.text;
}

std::int64_t Fields::integer(std::string_view name) const {
  const auto it = values.find(name);
  if (it == values.end()) throw Error(400, "missing_field", "missing field: " + std::string(name));
  if (it->second.is_string) throw Error(400, "wrong_type", std::string(name) + " must be an integer");
  return it->second.integer;
}

Fields parse(std::string_view body, std::initializer_list<std::string_view> allowed) {
  Parser p{body};
  if (!p.eat('{')) Parser::fail("expected an object");
  Fields f;
  bool unknown = false;  // reported once the whole body is known to be valid JSON
  if (!p.eat('}')) {
    do {
      const std::string_view name = p.string();
      if (!p.eat(':')) Parser::fail("expected ':'");
      const Value v = p.value();
      unknown = unknown || std::find(allowed.begin(), allowed.end(), name) == allowed.end();
      if (!f.values.emplace(name, v).second) Parser::fail("duplicate field");
    } while (p.eat(','));
    if (!p.eat('}')) Parser::fail("expected ',' or '}'");
  }
  p.space();
  if (p.i != body.size()) Parser::fail("text after the object");
  if (unknown) throw Error(400, "unknown_field", "accepted fields: " + names(allowed));
  return f;
}

std::map<std::string_view, std::string_view> parse_query(
    std::string_view query, std::initializer_list<std::string_view> allowed) {
  std::map<std::string_view, std::string_view> out;
  while (!query.empty()) {
    const std::size_t amp = query.find('&');
    const std::string_view pair = query.substr(0, amp);
    query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1);
    const std::size_t eq = pair.find('=');
    const std::string_view name = pair.substr(0, eq);
    if (std::find(allowed.begin(), allowed.end(), name) == allowed.end())
      throw Error(400, "unknown_field",
                  allowed.size() ? "accepted query parameters: " + names(allowed)
                                 : std::string("this route takes no query parameters"));
    if (!out.emplace(name, eq == std::string_view::npos ? "" : pair.substr(eq + 1)).second)
      throw Error(400, "invalid_value", "repeated query parameter: " + std::string(name));
  }
  return out;
}

std::optional<std::uint64_t> parse_uint(std::string_view text) {
  if (text.empty() || text.size() > 16) return std::nullopt;  // 2^53 - 1 has 16 digits
  std::uint64_t v = 0;
  for (const char c : text) {
    if (!digit(c)) return std::nullopt;
    v = v * 10 + static_cast<std::uint64_t>(c - '0');
  }
  if (v > static_cast<std::uint64_t>(kMaxSafeInteger)) return std::nullopt;
  return v;
}
}  // namespace lob::api
