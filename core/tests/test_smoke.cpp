#include "check.hpp"
#include "lob/types.hpp"
int main() {
  const lob::Instrument inst{.symbol = "TEST", .tick = {1, 2}, .band = {1, 1'000'000}};
  CHECK(inst.symbol == "TEST");
  CHECK(inst.tick.units == 1 && inst.tick.scale == 2);
  CHECK(inst.lot_size == 1);
  CHECK(inst.stp == lob::StpMode::CancelNewest);
  CHECK(lob::kVersion == "0.1.0-scaffold");
  return 0;
}
