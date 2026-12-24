// Gateway integration tests (T14): request in, ring out, as the matching thread sees it.
#include <memory>
#include <optional>
#include <stdexcept>
#include <variant>
#include <vector>
#include "check.hpp"
#include "gateway/gateway.hpp"
using lob::AmendOrder;
using lob::CancelOrder;
using lob::Command;
using lob::NewOrder;
using lob::RejectReason;
using lob::gateway::AmendRequest;
using lob::gateway::CancelRequest;
using lob::gateway::CommandRing;
using lob::gateway::Gateway;
using lob::gateway::NewOrderRequest;
namespace {
constexpr std::nullopt_t kAccepted = std::nullopt;
lob::Instrument vod() {
  lob::Instrument i;
  i.symbol = "VOD";
  i.tick = {1, 2};  // 0.01
  return i;
}
NewOrderRequest limit(lob::AccountId account, lob::ClientOrderId id, const char* price,
                      lob::Quantity qty = 10) {
  return {"VOD", account, id, lob::Side::Buy, lob::OrderType::Limit,
          lob::TimeInForce::GoodTillCancelled, price, qty};
}
std::vector<Command> drain(CommandRing& ring) {
  std::vector<Command> out;
  while (const auto cmd = ring.try_pop()) out.push_back(*cmd);
  return out;
}
lob::Sequence seq(const Command& c) {
  return std::visit([](const auto& x) { return x.sequence; }, c);
}
}  // namespace
int main() {
  auto ring = std::make_unique<CommandRing>();  // slots are inline: heap, not stack
  // A bad instrument tick ({0, 0} by default) fails construction, not a later submit.
  bool threw = false;
  try {
    static_cast<void>(Gateway(lob::Instrument{}, *ring));
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
  Gateway gw(vod(), *ring);

  // Clause 1: off-tick or invalid input is rejected before core: nothing reaches the ring.
  CHECK(gw.submit(limit(1, 1, "100.005")) == RejectReason::InvalidTick);  // half tick (design 01)
  CHECK(gw.submit(limit(1, 2, "abc")) == RejectReason::InvalidTick);
  CHECK(gw.submit(limit(1, 3, "99999999999999999999")) == RejectReason::InvalidTick);
  CHECK(gw.submit(limit(1, 4, "355.06", 0)) == RejectReason::InvalidQuantity);
  CHECK(gw.submit(limit(1, 5, "355.06", -1)) == RejectReason::InvalidQuantity);
  NewOrderRequest other = limit(1, 6, "355.06");
  other.symbol = "BARC";
  CHECK(gw.submit(other) == RejectReason::InvalidInstrument);
  CHECK(gw.submit(AmendRequest{"VOD", 1, 9, "355.065", 10}) == RejectReason::InvalidTick);
  CHECK(gw.submit(AmendRequest{"VOD", 1, 9, "355.06", 0}) == RejectReason::InvalidQuantity);
  CHECK(gw.submit(CancelRequest{"BARC", 1, 9}) == RejectReason::InvalidInstrument);
  CHECK(drain(*ring).empty());

  // Clause 2: a duplicate client order ID (per account) is rejected; the first stays.
  CHECK(gw.submit(limit(1, 7, "355.06")) == kAccepted);
  CHECK(gw.submit(limit(1, 7, "355.07")) == RejectReason::DuplicateClientOrderId);
  CHECK(gw.submit(limit(2, 7, "355.06")) == kAccepted);  // same ID, other account
  auto got = drain(*ring);
  CHECK(got.size() == 2);
  CHECK(std::get<NewOrder>(got[0]).account == 1 && std::get<NewOrder>(got[0]).price == 35506);
  CHECK(std::get<NewOrder>(got[1]).account == 2);

  // Clause 3: sequence is the fairness order into core: every command type is stamped
  // in submit order, strictly increasing and gap-free; rejects use no sequence.
  CHECK(gw.submit(limit(3, 1, "355.06")) == kAccepted);
  CHECK(gw.submit(limit(4, 1, "355.061")) == RejectReason::InvalidTick);
  CHECK(gw.submit(CancelRequest{"VOD", 5, 9}) == kAccepted);
  CHECK(gw.submit(AmendRequest{"VOD", 6, 9, "355.10", 20}) == kAccepted);
  CHECK(gw.submit({"VOD", 7, 1, lob::Side::Sell, lob::OrderType::Market,
                   lob::TimeInForce::ImmediateOrCancel, "", 5}) == kAccepted);
  got = drain(*ring);
  CHECK(got.size() == 4);
  CHECK(std::get<NewOrder>(got[0]).account == 3);
  CHECK(std::get<CancelOrder>(got[1]).account == 5 && std::get<CancelOrder>(got[1]).order_id == 9);
  CHECK(std::get<AmendOrder>(got[2]).price == 35510 && std::get<AmendOrder>(got[2]).quantity == 20);
  CHECK(std::get<NewOrder>(got[3]).account == 7);
  for (std::size_t i = 0; i < got.size(); ++i) CHECK(seq(got[i]) == 3 + i);
  for (const auto& c : got) CHECK(std::visit([](const auto& x) { return x.ingress_ns > 0; }, c));

  // Overload: a full ring rejects, never drops; the client may retry the same ID.
  lob::ClientOrderId id = 100;
  while (gw.submit(limit(8, id, "1.00")) == kAccepted) ++id;
  CHECK(id - 100 == CommandRing::capacity());
  CHECK(gw.submit(limit(8, id, "1.00")) == RejectReason::Overload);
  CHECK(ring->try_pop().has_value());
  CHECK(gw.submit(limit(8, id, "1.00")) == kAccepted);
  got = drain(*ring);  // the overload burned no sequence: the retry follows directly
  CHECK(got.size() == CommandRing::capacity());
  CHECK(seq(got.back()) == seq(got[got.size() - 2]) + 1);
  return 0;
}
