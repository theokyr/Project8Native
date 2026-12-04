#include "deterministic_guest_delta.h"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>

int main() {
  using namespace thps8::deterministic_delta;
  static_assert(kDeltaAddress == 0x826E6B98u);
  assert(std::bit_cast<std::uint32_t>(kFixedSeconds) == 0x3C888889u);

  // Disabled never publishes a decision.
  assert(Decide(false, 0.016666668f) == Decision::Disabled);
  assert(Decide(false, 0.0f) == Decision::Disabled);

  // The producer must have published a positive finite delta; anything else
  // leaves the retail value in place.
  assert(Decide(true, 0.0f) == Decision::Nonpositive);
  assert(Decide(true, -0.0f) == Decision::Nonpositive);
  assert(Decide(true, -1.0f) == Decision::Nonpositive);
  assert(Decide(true, std::numeric_limits<float>::infinity()) ==
         Decision::Nonpositive);
  assert(Decide(true, -std::numeric_limits<float>::infinity()) ==
         Decision::Nonpositive);
  assert(Decide(true, std::numeric_limits<float>::quiet_NaN()) ==
         Decision::Nonpositive);

  // Any positive finite sample is replaced by the fixed 1/60 s step, including
  // a sample that already equals it.
  assert(Decide(true, 0.016666668f) == Decision::Force);
  assert(Decide(true, 1.0f) == Decision::Force);
  assert(Decide(true, std::numeric_limits<float>::min()) == Decision::Force);

  Counters counters;
  Observe(Decision::Disabled, counters);
  assert(counters.updates == 0 && counters.nonpositive == 0);
  Observe(Decision::Nonpositive, counters);
  assert(counters.updates == 1 && counters.nonpositive == 1);
  Observe(Decision::Force, counters);
  Observe(Decision::Force, counters);
  assert(counters.updates == 3 && counters.nonpositive == 1 &&
         counters.forced == 0);
  counters.forced = 1;
  assert(counters.forced == 1);
  return 0;
}
