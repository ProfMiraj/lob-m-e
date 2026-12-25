#pragma once
// The last records of the event log in memory, for GET /events (T17): a request never reads the
// file. One thread at a time (the read model locks it).
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <unordered_map>
#include <vector>
#include "lob/model.hpp"
namespace lob::api {
// About 1.5 MB, and so much for one request to look through at most.
inline constexpr std::size_t kEventsKept = 10'000;

// A log record, with the accounts that its event does not name.
struct LoggedEvent {
  std::uint64_t record;
  Event event;
  AccountId account;        // of the event's order; of a trade's aggressor
  ClientOrderId client_id;  // the same order's
  AccountId resting_account{0};  // of a trade's other order; else 0
  bool operator==(const LoggedEvent&) const = default;
};

// What to find. A trade is of two orders and two accounts, and matches either.
struct EventQuery {
  std::optional<OrderId> order_id;
  std::optional<AccountId> account;
  std::optional<std::size_t> type;  // Event::index()
  Sequence from{0}, to{std::numeric_limits<Sequence>::max()};
  std::size_t limit{100};
};

class EventTail {
 public:
  // The log's next record. It needs every one from record 1 on: an event can name an order that was
  // accepted long before.
  void add(const Event& e);

  struct Found {
    std::vector<LoggedEvent> events;  // the newest `limit` matches, oldest first
    bool more;                        // older matches are in memory too
    std::uint64_t oldest;             // the first record still in memory; 0 if there is none
  };
  Found find(const EventQuery& q) const;

 private:
  struct Owner {
    AccountId account;
    ClientOrderId client_id;
  };
  std::deque<LoggedEvent> events_;
  std::uint64_t last_{0};
  std::unordered_map<OrderId, Owner> owners_;  // open orders
};
}  // namespace lob::api
