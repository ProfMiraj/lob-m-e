#include "metrics/log.hpp"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
namespace lob::logjson {
namespace {
void quoted(std::string& out, std::string_view s) {
  out += '"';
  for (const char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(c));
          out += buf;
        } else {
          out += c;
        }
    }
  }
  out += '"';
}
}  // namespace

std::int64_t now_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string line(std::int64_t now_ns, std::string_view level, std::string_view event,
                 std::initializer_list<Field> fields) {
  const std::time_t secs = static_cast<std::time_t>(now_ns / 1'000'000'000);
  std::tm utc{};
  gmtime_r(&secs, &utc);
  char ts[32];
  const std::size_t n = std::strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%S", &utc);
  std::snprintf(ts + n, sizeof ts - n, ".%03dZ", static_cast<int>(now_ns / 1'000'000 % 1000));
  std::string out = "{\"ts\":";
  quoted(out, ts);
  out += ",\"level\":";
  quoted(out, level);
  out += ",\"event\":";
  quoted(out, event);
  for (const auto& f : fields) {
    out += ',';
    quoted(out, f.key);
    out += ':';
    if (const auto* i = std::get_if<std::int64_t>(&f.value))
      out += std::to_string(*i);
    else
      quoted(out, std::get<std::string_view>(f.value));
  }
  out += '}';
  return out;
}

void write(std::string_view level, std::string_view event, std::initializer_list<Field> fields) {
  static std::mutex m;
  const std::string s = line(now_ns(), level, event, fields) + "\n";
  const std::lock_guard<std::mutex> lock(m);
  std::fwrite(s.data(), 1, s.size(), stdout);
  std::fflush(stdout);
}
}  // namespace lob::logjson
