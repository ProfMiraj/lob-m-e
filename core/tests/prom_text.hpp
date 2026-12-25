#pragma once
// A strict reader of the Prometheus text format 0.0.4, for tests of what lob_core exposes. It
// refuses what the format forbids, and more: each metric needs one HELP and one TYPE line before
// its samples, its lines stand together, and there are no other comments, blank lines or
// timestamps.
#include <cmath>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
namespace lob::test::prom {
using Labels = std::map<std::string, std::string>;
struct Sample {
  std::string name;
  Labels labels;
  double value;
};
struct Metric {
  std::string help, type;
  std::vector<Sample> samples;
};
using Text = std::map<std::string, Metric>;

namespace detail {
[[noreturn]] inline void bad(std::string_view why, std::string_view line) {
  throw std::runtime_error(std::string(why) + ": " + std::string(line));
}
// Takes a name off the front of s. Only metric names may hold a colon.
inline std::string name(std::string_view& s, bool colon, std::string_view line) {
  std::size_t n = 0;
  for (; n < s.size(); ++n) {
    const char c = s[n];
    const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    if (!letter && !(colon && c == ':') && !(n > 0 && c >= '0' && c <= '9')) break;
  }
  if (n == 0) bad("no name", line);
  const std::string out(s.substr(0, n));
  s.remove_prefix(n);
  return out;
}
inline void take(std::string_view& s, char want, std::string_view line) {
  if (s.empty() || s.front() != want) bad(std::string("no '") + want + "'", line);
  s.remove_prefix(1);
}
// The character that a backslash escape stands for: \\ and \n, and \" in a label value.
inline char unescape(char c, bool label, std::string_view line) {
  if (c == '\\') return '\\';
  if (c == 'n') return '\n';
  if (c == '"' && label) return '"';
  bad("bad escape", line);
}
inline double number(std::string_view s, std::string_view line) {
  if (s == "NaN") return std::nan("");
  if (s == "+Inf") return HUGE_VAL;
  if (s == "-Inf") return -HUGE_VAL;
  const std::string t(s);
  char* end = nullptr;
  const double v = std::strtod(t.c_str(), &end);
  if (t.empty() || t.find_first_not_of("0123456789+-.eE") != std::string::npos ||
      end != t.c_str() + t.size())
    bad("bad number", line);
  return v;
}
inline Sample sample(std::string_view line) {
  Sample out{};
  std::string_view s = line;
  out.name = name(s, true, line);
  if (!s.empty() && s.front() == '{') {
    s.remove_prefix(1);
    while (true) {
      const std::string key = name(s, false, line);
      take(s, '=', line);
      take(s, '"', line);
      std::string value;
      for (; !s.empty() && s.front() != '"'; s.remove_prefix(1)) {
        if (s.front() != '\\') {
          value += s.front();
          continue;
        }
        s.remove_prefix(1);
        if (s.empty()) bad("bad escape", line);
        value += unescape(s.front(), true, line);
      }
      take(s, '"', line);
      if (!out.labels.emplace(key, value).second) bad("label given twice", line);
      if (s.empty() || s.front() != ',') break;
      s.remove_prefix(1);
    }
    take(s, '}', line);
  }
  take(s, ' ', line);
  out.value = number(s, line);
  return out;
}
// The rules of the types that lob_core uses.
inline void check(const std::string& name, const Metric& m) {
  if (m.type.empty()) bad("no TYPE", name);
  if (m.samples.empty()) bad("no samples", name);
  std::map<std::string, std::map<Labels, double>> series;
  for (const Sample& s : m.samples)
    if (!series[s.name].emplace(s.labels, s.value).second) bad("series given twice", s.name);
  if (m.type == "counter") {
    if (!name.ends_with("_total")) bad("counter without _total", name);
    for (const Sample& s : m.samples)
      if (!(s.value >= 0) || std::isinf(s.value)) bad("bad counter value", name);
  } else if (m.type == "summary") {
    const auto& sum = series[name + "_sum"];
    const auto& count = series[name + "_count"];
    // shortcut: a summary with labels of its own has no use here yet, so it is refused.
    if (sum.size() != 1 || count.size() != 1 || !sum.begin()->first.empty() ||
        !count.begin()->first.empty() || !(count.begin()->second >= 0))
      bad("a summary needs one _sum and one _count", name);
    double last_q = -1, last_value = 0;
    for (const Sample& s : m.samples) {
      if (s.name != name) continue;
      if (s.labels.size() != 1 || !s.labels.contains("quantile")) bad("no quantile label", name);
      const double q = number(s.labels.at("quantile"), name);
      if (!(q > last_q && q >= 0 && q <= 1)) bad("quantiles out of order", name);
      if (std::isnan(s.value) != (count.begin()->second == 0)) bad("NaN is for no values", name);
      if (s.value < last_value) bad("quantile values go down", name);
      last_q = q;
      last_value = std::isnan(s.value) ? 0 : s.value;
    }
  } else if (m.type != "gauge") {
    bad("unexpected type " + m.type, name);
  }
}
}  // namespace detail

// Throws std::runtime_error with the line it refuses.
inline Text parse(std::string_view text) {
  using namespace detail;
  if (text.empty() || text.back() != '\n') throw std::runtime_error("no newline at the end");
  Text out;
  std::string current;  // the metric whose lines these are
  while (!text.empty()) {
    const std::string_view line = text.substr(0, text.find('\n'));
    text.remove_prefix(line.size() + 1);
    if (line.starts_with("# HELP ")) {
      std::string_view s = line.substr(7);
      current = name(s, true, line);
      take(s, ' ', line);
      if (out.contains(current)) bad("metric given twice", line);
      std::string& help = out[current].help;
      for (; !s.empty(); s.remove_prefix(1)) {
        if (s.front() != '\\') {
          help += s.front();
          continue;
        }
        s.remove_prefix(1);
        if (s.empty()) bad("bad escape", line);
        help += unescape(s.front(), false, line);
      }
      if (help.empty()) bad("empty HELP", line);
    } else if (line.starts_with("# TYPE ")) {
      std::string_view s = line.substr(7);
      if (name(s, true, line) != current) bad("TYPE of another metric", line);
      take(s, ' ', line);
      Metric& m = out[current];
      if (!m.type.empty() || !m.samples.empty()) bad("TYPE too late", line);
      m.type = s;
    } else {
      const Sample s = sample(line);  // a comment or a blank line has no name, so it is refused
      if (current.empty()) bad("sample without HELP", line);
      Metric& m = out[current];
      if (m.type.empty()) bad("sample without TYPE", line);
      if (s.name != current && !(m.type == "summary" && (s.name == current + "_sum" ||
                                                         s.name == current + "_count")))
        bad("sample of another metric", line);
      m.samples.push_back(s);
    }
  }
  for (const auto& [n, m] : out) check(n, m);
  return out;
}

// The one value of a metric's sample with these labels.
inline double value(const Text& t, const std::string& metric, const Labels& labels = {},
                    const std::string& suffix = "") {
  for (const Sample& s : t.at(metric).samples)
    if (s.name == metric + suffix && s.labels == labels) return s.value;
  throw std::runtime_error("no such sample of " + metric);
}
}  // namespace lob::test::prom
