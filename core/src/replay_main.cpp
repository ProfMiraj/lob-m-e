// lob_replay (T11): replays one instrument book's event log and writes the replay report.
//   lob_replay <log file> [--snapshot <file>] [--live-hash <16 hex digits>] [--report <out.json>]
// The report is JSON (to stdout without --report): log, snapshot, start_record, records,
// first_sequence, last_sequence, trades, replay_hash, live_hash, match, duration_us, git_sha.
// Hashes are 16 lowercase hex digits (lob/state_hash.hpp). Exit 0 when replayed and the live hash,
// if given, matches; 1 when it does not; 2 for a usage error or a log that cannot be replayed (no
// report is written then).
#include <chrono>
#include <cinttypes>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include "log/replay.hpp"
namespace {
std::string hex(std::uint64_t h) {
  char b[17];
  std::snprintf(b, sizeof b, "%016" PRIx64, h);
  return b;
}
// A JSON string: quotes, backslashes and control characters escaped.
std::string str(std::string_view s) {
  std::string out = "\"";
  for (const char c : s) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (static_cast<unsigned char>(c) < 0x20) {
      char b[7];
      std::snprintf(b, sizeof b, "\\u%04x", static_cast<unsigned>(c));
      out += b;
    } else {
      out += c;
    }
  }
  return out + '"';
}
int usage(const std::string& why) {
  std::cerr << "lob_replay: " << why
            << "\nusage: lob_replay <log file> [--snapshot <file>] [--live-hash <16 hex digits>]"
               " [--report <out.json>]\n";
  return 2;
}
}  // namespace

int main(int argc, char** argv) {
  std::string log, snapshot, report;
  std::optional<std::uint64_t> live;
  for (int i = 1; i < argc; ++i) {
    const std::string_view a = argv[i];
    if (a.starts_with("--")) {
      if (i + 1 == argc) return usage(std::string(a) + " needs a value");
      const std::string_view v = argv[++i];
      if (a == "--snapshot") {
        snapshot = v;
      } else if (a == "--report") {
        report = v;
      } else if (a == "--live-hash") {
        std::uint64_t h = 0;
        const auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), h, 16);
        if (v.size() != 16 || ec != std::errc{} || end != v.data() + v.size())
          return usage("--live-hash takes 16 hex digits");
        live = h;
      } else {
        return usage("unknown option " + std::string(a));
      }
    } else if (log.empty()) {
      log = a;
    } else {
      return usage("one log file only");
    }
  }
  if (log.empty()) return usage("no log file");

  lob::replay::Result r;
  const auto t0 = std::chrono::steady_clock::now();
  try {
    r = lob::replay::run(log, snapshot);
  } catch (const std::exception& e) {
    std::cerr << "lob_replay: " << e.what() << "\n";
    return 2;
  }
  const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now() - t0);
  const std::uint64_t h = lob::replay::hash(r);
  const std::optional<bool> match = live ? std::optional(*live == h) : std::nullopt;

  std::ostringstream j;
  j << "{\n  \"log\": " << str(log) << ",\n  \"snapshot\": "
    << (snapshot.empty() ? "null" : str(snapshot)) << ",\n  \"start_record\": " << r.start
    << ",\n  \"records\": " << r.records << ",\n  \"first_sequence\": " << r.first_sequence
    << ",\n  \"last_sequence\": " << r.last_sequence << ",\n  \"trades\": " << r.trades.size()
    << ",\n  \"replay_hash\": " << str(hex(h))
    << ",\n  \"live_hash\": " << (live ? str(hex(*live)) : "null")
    << ",\n  \"match\": " << (match ? (*match ? "true" : "false") : "null")
    << ",\n  \"duration_us\": " << us.count() << ",\n  \"git_sha\": " << str(LOB_GIT_SHA)
    << "\n}\n";
  if (report.empty()) {
    std::cout << j.str();
  } else {
    std::ofstream out(report, std::ios::trunc);
    out << j.str();
    if (!out.flush()) {
      std::cerr << "lob_replay: cannot write " << report << "\n";
      return 2;
    }
  }
  return match.value_or(true) ? 0 : 1;
}
