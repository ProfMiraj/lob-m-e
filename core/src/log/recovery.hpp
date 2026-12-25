#pragma once
// Crash recovery (T12, design-doc/02 6.4): rebuilds the state a restarted core takes up from the
// snapshot and the event log, and checks it. The gateway opens only after recover() returns.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "log/snapshot.hpp"
namespace lob::recovery {
struct Recovered {
  snapshot::State state;             // after the log's last record; empty for a new log
  std::vector<Trade> last_trades;    // the log's last trades, oldest first, at most md::kTapeLength
  // Of every new order in the log, accepted or rejected: the gateway refuses them (T14).
  std::set<std::pair<AccountId, ClientOrderId>> client_ids;
  std::uint64_t records{0};          // records in the log
  Sequence last_sequence{0};         // the gateway resumes at the next one
  std::uint64_t snapshot_record{0};  // the state started from this record's snapshot; 0: from none
  std::uint64_t cut_bytes{0};        // the torn tail removed from the log
  std::string state_hash;            // replay::hash as 16 hex digits, as lob_replay prints it
  std::string snapshot_refused;      // why the snapshot was not used; empty if it was, or none is
};

// Loads the snapshot, applies the log's records after it, and cuts a torn tail off the log: bytes
// after the last whole command come from a commit that did not finish, so they were never
// acknowledged. An invalid snapshot, or one of another log, is not used: the log holds every record,
// so it is replayed from record 1. Throws std::runtime_error, leaving both files as they were, if
// acknowledged records may be gone: the log is damaged before its end, disagrees with the matching
// code, or ends before the snapshot's record (snapshot::write takes committed records only).
// The caller holds the log's eventlog::Lock: the cut must not meet another process's write.
// shortcut: reads the whole log twice, and the Writer reads it again: start-up grows with the log.
// Start from the snapshot's byte offset if the measured recovery time gets too long.
// on_record gets each record that the log keeps, from record 1.
Recovered recover(const std::filesystem::path& log, const std::filesystem::path& snapshot_file,
                  const std::function<void(const eventlog::Record&)>& on_record = {});
}  // namespace lob::recovery
