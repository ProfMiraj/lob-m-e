#pragma once
// Snapshot and restore (T10, design-doc/02 6.3): one instrument book's core state at log record N,
// written atomically and CRC-checked, validated before use; and the replay that rebuilds that
// state from the log's events, so a snapshot plus the records after N equals a full replay.
#include <cstdint>
#include <deque>
#include <filesystem>
#include <stdexcept>
#include "lob/risk.hpp"
#include "log/event_log.hpp"
namespace lob::snapshot {
// Bump when the snapshot layout changes. A snapshot also records lob::kEventSchemaVersion.
inline constexpr std::uint16_t kFormatVersion = 1;

// One instrument book's core state after log record `record`.
struct State {
  MapBook book;
  RiskState risk;
  OrderId last_id{0};       // ids 1..last_id were issued (dense, design-doc/01 6)
  std::uint64_t record{0};  // the last log record this state covers
  Sequence sequence{0};     // that record's gateway sequence

  // Applies the log's next record. The first event of a command re-runs that command through the
  // matching code (match, amend_order, cancel_order; an expiry takes the order off the book), and
  // each later event of the command must equal the next one that code emitted. Throws
  // std::runtime_error if r is not record + 1 or disagrees with the code; the state is then
  // unusable.
  void apply(const eventlog::Record& r);
  // True between commands: the only place a snapshot may be written.
  bool between_commands() const { return expected_.empty(); }

 private:
  std::deque<Event> expected_;  // the current command's events not yet seen in the log
};

// A snapshot that must not be used: wrong version or length, bad hash, or content that breaks
// the book or risk invariants. what() names the reason.
struct Invalid : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// Writes s to file atomically: a temp file next to it, fsync, rename, fsync of the directory.
// config_version is the caller's instrument config version, stored as given. Throws
// std::logic_error if s is inside a command or covers records log has not committed (a crash could
// lose them, leaving a snapshot ahead of the log), std::system_error on an I/O error.
void write(const std::filesystem::path& file, const State& s, const eventlog::Writer& log,
           std::uint64_t config_version);

struct Loaded {
  State state;
  std::uint64_t config_version;
};
// Reads file and checks, in order: format and event schema versions, length, CRC-32, then the
// content (each order can rest and has an issued id, no id twice, book not crossed, each
// account's open lots equal its resting orders). Throws Invalid on the first failure, or
// std::runtime_error if the file cannot be opened: a snapshot is used only if it passes all.
Loaded read(const std::filesystem::path& file);

// $LOB_SNAPSHOT_DIR, or ./snapshots when it is not set.
std::filesystem::path default_dir();
}  // namespace lob::snapshot
