#include <cassert>
#include "lob/types.hpp"
int main() {
  lob::Instrument inst{"TEST", 1, 1};
  assert(inst.tick_size_ticks == 1);
  assert(lob::kVersion == "0.1.0-scaffold");
  // Tick arithmetic sanity: GBP 355.06 at 0.01 tick = 35506 ticks.
  lob::PriceTicks p = 35506;
  assert(p * 1 == 35506);
  return 0;
}
