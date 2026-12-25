#pragma once
// Replay (T11): an instrument book's event log fed into a fresh core state through the matching
// code (snapshot::State::apply, T10), from record 1 or from a snapshot, and the state hash
// (lob/state_hash.hpp) to compare with the live run's.
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <functional>
#include <string>
#include "lob/state_hash.hpp"
#include "log/snapshot.hpp"
namespace lob::replay {
struct Result {
  snapshot::State state;      // after the log's last record
  TradeHash trades;           // of every Trade record of the log, in order
  // The last of them, at most md::kTapeLength: all trades of a long log would fill the memory.
  std::deque<Trade> last_trades;
  std::uint64_t start{0};     // records 1..start came from the snapshot; 0: replayed from record 1
  std::uint64_t records{0};   // records in the log
  Sequence first_sequence{0};  // of record 1; 0 for an empty log
  Sequence last_sequence{0};   // of the last record
};

// Replays log from record 1, or from snapshot (checked by snapshot::read) and the records after
// it. Every record after the start is re-run through the matching code and must agree with it;
// trades up to the snapshot's record are read from the log as written (CRC-checked). Throws
// snapshot::Invalid for a bad snapshot or one of another log, std::runtime_error if the log cannot
// be read, is not Clean (recovery decides, T12), ends inside a command or before the snapshot's
// record, or disagrees with the matching code.
// on_record gets each record of the log, from record 1.
Result run(const std::filesystem::path& log, const std::filesystem::path& snapshot = {},
           const std::function<void(const eventlog::Record&)>& on_record = {});

inline std::uint64_t hash(const Result& r) {
  return state_hash(r.state.book, r.state.risk, r.state.last_id, r.trades);
}
// A hash as each report shows it: 16 lowercase hex digits.
inline std::string hex(std::uint64_t h) {
  char b[17];
  std::snprintf(b, sizeof b, "%016" PRIx64, h);
  return b;
}
}  // namespace lob::replay
