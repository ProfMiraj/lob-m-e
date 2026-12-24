#pragma once
// In-house JSON for the API edge (T17, contract docs/api.md): a compact writer and a strict parser
// for the fixed request shapes, one flat object of strings and integers. No JSON library.
#include <concepts>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace lob::api {
// 2^53 - 1: the largest integer a JavaScript number holds exactly.
inline constexpr std::int64_t kMaxSafeInteger = 9'007'199'254'740'991;

// A refused request: the HTTP status, the error code and a fixed message. The message never holds
// request bytes or exception text (contract: Errors, rule 3).
struct Error : std::runtime_error {
  Error(int status, std::string code, const std::string& message)
      : std::runtime_error(message), status(status), code(std::move(code)) {}
  int status;
  std::string code;
};

// A string in quotes, with ", \ and control characters escaped.
std::string quote(std::string_view s);
// "[a,b]" from encoded values.
std::string array(const std::vector<std::string>& items);
// Builds one object, members in call order: Object().str("a", "x").num("b", 1).done().
class Object {
 public:
  Object& str(std::string_view key, std::string_view value) { return raw(key, quote(value)); }
  template <std::integral T>
  Object& num(std::string_view key, T value) {
    return raw(key, std::to_string(value));
  }
  Object& raw(std::string_view key, std::string_view json);  // an encoded value
  std::string done() { return std::move(out_) + '}'; }

 private:
  std::string out_ = "{";
};

struct Value {
  bool is_string;
  std::string_view text;  // the string's characters, or the number as written
  std::int64_t integer;   // for a number
};
// A parsed object. The getters throw Error 400 missing_field or wrong_type.
struct Fields {
  std::map<std::string_view, Value> values;
  bool has(std::string_view name) const { return values.contains(name); }
  std::string_view text(std::string_view name) const;
  std::int64_t integer(std::string_view name) const;
};
// One flat object whose names are all in `allowed`. Strings: printable ASCII, no escapes. Numbers:
// integers within +-kMaxSafeInteger. Throws Error 400: invalid_json, unknown_field, wrong_type
// (true, false, null, an object or an array) or invalid_number.
Fields parse(std::string_view body, std::initializer_list<std::string_view> allowed);
// A query string "a=1&b=x": each name in `allowed`, at most once. Values are not decoded. Throws
// Error 400 unknown_field or invalid_value.
std::map<std::string_view, std::string_view> parse_query(
    std::string_view query, std::initializer_list<std::string_view> allowed);
// Decimal digits only, at most kMaxSafeInteger; nullopt otherwise.
std::optional<std::uint64_t> parse_uint(std::string_view digits);
}  // namespace lob::api
