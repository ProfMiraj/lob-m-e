#pragma once
// Structured logs (T28): one JSON object per line on stdout. Values are numbers, strings the core
// itself chooses (event names, symbol), the file paths it was given, and the text of an exception
// from the start, which can name a file or an account id. Never pass in a request's bytes or an
// environment value other than those paths. A path must be UTF-8, or its line is not valid JSON.
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <variant>
namespace lob::logjson {
struct Field {
  std::string_view key;
  std::variant<std::int64_t, std::string_view> value;
};
// UTC in ISO 8601 with milliseconds: 2026-12-25T09:30:00.000Z.
std::string utc(std::int64_t ns);
// {"ts":"<utc(now_ns)>","level":...,"event":...,<fields in order>}
std::string line(std::int64_t now_ns, std::string_view level, std::string_view event,
                 std::initializer_list<Field> fields);
// Writes line(...) and a newline to stdout in one call, flushed; safe from any thread.
void write(std::string_view level, std::string_view event, std::initializer_list<Field> fields);
}  // namespace lob::logjson
