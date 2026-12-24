// lob_bench (T18): one seeded benchmark run. Writes the JSON result (method, counts, core and
// end-to-end latency) to --json and prints a short summary. How to run: core/bench/README.md.
#include <charconv>
#include <cstdio>
#include <exception>
#include <fstream>
#include <string>
#include <string_view>
#include "bench/bench.hpp"
namespace {
int usage() {
  std::fputs(
      "usage: lob_bench [--mix balanced|aggressive|cancel-heavy] [--seed N] [--commands N]\n"
      "                 [--warmup N] [--reps N] [--rate commands/s, 0 = unpaced]\n"
      "                 [--log-dir DIR (default $LOB_LOG_DIR or ./event-log)]\n"
      "                 [--json FILE (default lob-bench.json)]\n",
      stderr);
  return 2;
}
template <class T>
bool parse(std::string_view text, T& out) {
  const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
  return ec == std::errc{} && end == text.data() + text.size();
}
}  // namespace

int main(int argc, char** argv) {
  lob::bench::Config c;
  std::string json = "lob-bench.json";
  for (int i = 1; i < argc; i += 2) {
    const std::string_view flag = argv[i];
    if (i + 1 >= argc) return usage();
    const std::string_view v = argv[i + 1];
    bool ok = true;
    if (flag == "--mix") c.mix = v;
    else if (flag == "--seed") ok = parse(v, c.seed);
    else if (flag == "--commands") ok = parse(v, c.commands);
    else if (flag == "--warmup") ok = parse(v, c.warmup);
    else if (flag == "--reps") ok = parse(v, c.reps);
    else if (flag == "--rate") ok = parse(v, c.rate);
    else if (flag == "--log-dir") c.log_dir = v;
    else if (flag == "--json") json = v;
    else ok = false;
    if (!ok) return usage();
  }
  try {
    const auto r = lob::bench::run(c);
    std::ofstream out(json);
    out << lob::bench::to_json(r);
    out.close();
    if (!out) throw std::runtime_error("cannot write " + json);
    std::fputs(lob::bench::summary(r).c_str(), stdout);
    std::printf("json: %s\n", json.c_str());
  } catch (const std::exception& e) {
    std::fprintf(stderr, "lob_bench: %s\n", e.what());
    return 1;
  }
  return 0;
}
