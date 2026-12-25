#include "gateway/gateway.hpp"
#include <chrono>
#include "gateway/price_convert.hpp"
namespace lob::gateway {
TimestampNs now_ns() {
  const auto t = std::chrono::system_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::nanoseconds>(t).count();
}
namespace {
// Malformed, out-of-range and off-tick text all map to InvalidTick (T02 reason codes).
std::optional<RejectReason> price_ticks(std::string_view text, TickSize tick, PriceTicks& out) {
  const PriceResult r = to_ticks(text, tick);
  if (r.error != PriceError::None) return RejectReason::InvalidTick;
  out = r.ticks;
  return std::nullopt;
}
}  // namespace

Gateway::Gateway(Instrument instrument, CommandRing& ring, Start start)
    : instrument_(std::move(instrument)),
      ring_(ring),
      next_sequence_(start.next_sequence),
      seen_(std::move(start.client_ids)) {
  check_tick(instrument_.tick);
}

std::optional<RejectReason> Gateway::submit(const NewOrderRequest& r) {
  const TimestampNs now = now_ns();
  if (r.symbol != instrument_.symbol) return RejectReason::InvalidInstrument;
  if (r.quantity <= 0) return RejectReason::InvalidQuantity;
  PriceTicks price = 0;
  if (r.type == OrderType::Limit) {
    if (const auto why = price_ticks(r.price, instrument_.tick, price)) return why;
  }
  const std::pair key{r.account, r.client_id};
  if (seen_.contains(key)) return RejectReason::DuplicateClientOrderId;
  const NewOrder cmd{next_sequence_, now,   r.client_id, r.account, r.side,
                     r.type,         r.tif, price,       r.quantity};
  if (const auto why = push(cmd)) return why;
  seen_.insert(key);  // only once pushed, so an overloaded client may retry the same ID
  return std::nullopt;
}

std::optional<RejectReason> Gateway::submit(const CancelRequest& r) {
  const TimestampNs now = now_ns();
  if (r.symbol != instrument_.symbol) return RejectReason::InvalidInstrument;
  return push(CancelOrder{next_sequence_, now, r.account, r.order_id});
}

std::optional<RejectReason> Gateway::submit(const AmendRequest& r) {
  const TimestampNs now = now_ns();
  if (r.symbol != instrument_.symbol) return RejectReason::InvalidInstrument;
  if (r.quantity <= 0) return RejectReason::InvalidQuantity;
  PriceTicks price = 0;
  if (const auto why = price_ticks(r.price, instrument_.tick, price)) return why;
  return push(AmendOrder{next_sequence_, now, r.account, r.order_id, price, r.quantity});
}

// The command carries next_sequence_; it is used up only when the push succeeds,
// so the ring sees a gap-free sequence.
std::optional<RejectReason> Gateway::push(const Command& command) {
  if (!ring_.try_push(command)) return RejectReason::Overload;
  ++next_sequence_;
  return std::nullopt;
}
}  // namespace lob::gateway
