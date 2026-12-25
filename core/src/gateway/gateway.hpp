#pragma once
// T14 gateway: validate, convert decimal price to ticks, reject duplicates, stamp
// sequence and ingress time, push to the SPSC ring (design 02 section 4, steps 2-5).
// Single producer: one thread calls submit (design 02 section 5).
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include "lob/model.hpp"
#include "lob/spsc_ring.hpp"
#include "lob/types.hpp"
namespace lob::gateway {
// Requests as parsed from transport: price is still decimal text.
struct NewOrderRequest {
  std::string_view symbol;
  AccountId account;
  ClientOrderId client_id;
  Side side;
  OrderType type;
  TimeInForce tif;
  std::string_view price;  // ignored for Market
  Quantity quantity;
};
struct CancelRequest {
  std::string_view symbol;
  AccountId account;
  OrderId order_id;
};
struct AmendRequest {
  std::string_view symbol;
  AccountId account;
  OrderId order_id;
  std::string_view price;
  Quantity quantity;  // new total, as AmendOrder
};
// shortcut: fixed 4096 slots; size it from the T18 benchmark.
using CommandRing = SpscRing<Command, 4096>;
// Wall clock, ns since the Unix epoch: the clock of every command's ingress stamp.
TimestampNs now_ns();

// Where the gateway goes on after a restart (T12, recovery::Recovered); the defaults: a new log's.
struct Start {
  Sequence next_sequence{1};
  std::set<std::pair<AccountId, ClientOrderId>> client_ids{};  // the ones already used
};

class Gateway {
 public:
  // Throws std::invalid_argument for an invalid instrument tick (check_tick).
  Gateway(Instrument instrument, CommandRing& ring, Start start = {});
  // nullopt: the command is in the ring with the next sequence. A reason: nothing
  // reached core and no sequence was used (the reject is a response, not an event).
  [[nodiscard]] std::optional<RejectReason> submit(const NewOrderRequest& request);
  [[nodiscard]] std::optional<RejectReason> submit(const CancelRequest& request);
  [[nodiscard]] std::optional<RejectReason> submit(const AmendRequest& request);
  // The sequence the next successful submit takes (the API waits for that command's reports).
  Sequence next_sequence() const { return next_sequence_; }

 private:
  std::optional<RejectReason> push(const Command& command);
  Instrument instrument_;
  CommandRing& ring_;
  Sequence next_sequence_;
  // shortcut: std::set allocates per order and keeps every ID in the log;
  // swap for a preallocated hash set if T18 shows it on the latency path.
  std::set<std::pair<AccountId, ClientOrderId>> seen_;
};
}  // namespace lob::gateway
