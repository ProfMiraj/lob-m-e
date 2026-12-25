// Replay (T11): the log's records through snapshot::State::apply, the one path that snapshot
// plus delta and a full replay share (design-doc/02 6.3).
#include "log/replay.hpp"
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include "lob/market_data.hpp"
namespace lob::replay {
Result run(const std::filesystem::path& log, const std::filesystem::path& snapshot,
           const std::function<void(const eventlog::Record&)>& on_record) {
  Result out;
  std::uint64_t chain = 0;  // of the snapshot's log
  if (!snapshot.empty()) {
    auto loaded = snapshot::read(snapshot);
    out.state = std::move(loaded.state);
    chain = loaded.chain;
  }
  out.start = out.state.record;
  // scan reads every record from 1: the ones the snapshot covers give only their trades.
  const eventlog::Scan scan = eventlog::scan(log, [&](const eventlog::Record& r) {
    snapshot::check_log(r, out.start, chain);
    if (r.number == 1)
      out.first_sequence = std::visit([](const auto& e) { return e.header.sequence; }, r.event);
    if (const auto* t = std::get_if<Trade>(&r.event)) {
      out.trades.add(*t);
      out.last_trades.push_back(*t);
      if (out.last_trades.size() > md::kTapeLength) out.last_trades.pop_front();
    }
    if (r.number > out.state.record) out.state.apply(r);
    if (on_record) on_record(r);
  });
  const std::string at = log.string() + ": ";
  if (scan.status != eventlog::Status::Clean)
    throw std::runtime_error(at + "not clean after record " + std::to_string(scan.records));
  if (out.state.record != scan.records)
    throw std::runtime_error(at + "ends at record " + std::to_string(scan.records) +
                             ", before the snapshot's record " + std::to_string(out.start));
  if (!out.state.between_commands())
    throw std::runtime_error(at + "ends inside a command: the matching code emitted more events");
  out.records = scan.records;
  out.last_sequence = scan.last_sequence;
  return out;
}
}  // namespace lob::replay
