#include "core_displacement_census.h"
#include <bit>
#include <cassert>
#include <cfenv>
#include <iostream>

int main() {
  using namespace thps8::displacement;
  assert((GuestLanes({0x40800000, 0x40400000, 0x40000000, 0x3F800000}) ==
          Words{0x3F800000, 0x40000000, 0x40400000, 0x40800000}));
  assert(RoundEven(9, 1) == 4);
  assert(RoundEven(11, 1) == 6);
  assert(RoundEven(13, 2) == 3);
  assert(RoundEven(15, 2) == 4);
  assert(RoundEven(9, 0) == 9 && RoundEven(9, 64) == 0);
  for (auto values : {Words{0x3F800000, 0x3C888889, 0x3C888889, 0},
                      Words{0x3FC00000, 0x40200000, 0x40700000, 0},
                      Words{0x3F800001, 0x3F800001, 0x3F800002, 0},
                      Words{0x3FFFFFFF, 0x3F800001, 0x40000000, 0},
                      Words{0x7F7FFFFF, 0x3F800001, 0x7F800000, 0},
                      Words{0, 0xBF800000, 0x80000000, 0},
                      Words{0x80000000, 0xBF800000, 0, 0},
                      Words{0x80000001, 0xBF800000, 0, 0},
                      Words{0x00800000, 0x3F800000, 0x00800000, 0},
                      Words{0x7F7FFFFF, 0x40000000, 0x7F800000, 0}}) {
    const auto result = Verify(values[0], values[1], values[2], true);
    assert(result.verdict == Verdict::Match && result.expected == values[2]);
    assert(Verify(values[0], values[1], values[2] ^ 1, true).verdict ==
           Verdict::Mismatch);
  }
  assert(Verify(0x00800000, 0x3F000000, 0, true).verdict ==
         Verdict::UnderflowExcluded);
  // Even a tiny exact product rounding back to min-normal is conservatively
  // excluded; it must not be misreported as a mismatch or assumed FTZ zero.
  assert(Verify(0x00800000, 0x3F7FFFFF, 0x00800000, true).verdict ==
         Verdict::UnderflowExcluded);
  assert(Verify(0x3F800000, 0x3F800000, 0x3F800000, false).verdict ==
         Verdict::UnsupportedMode);
  for (auto nonfinite : {0x7F800000u, 0xFF800000u, 0x7FC00001u, 0x7F800001u}) {
    assert(Verify(nonfinite, 0x3F800000, 0, true).verdict ==
           Verdict::Nonfinite);
    assert(Verify(0x3F800000, nonfinite, 0, true).verdict ==
           Verdict::Nonfinite);
  }
  // Independent host reference in this test process only. The production
  // verifier itself uses no floating-point operations or environment writes.
  assert(std::fesetround(FE_TONEAREST) == 0);
  std::uint32_t seed = 0x7134AC9;
  for (unsigned sample = 0; sample < 4096; ++sample) {
    seed = seed * 1664525u + 1013904223u;
    const auto a = (seed & 0x807FFFFFu) | (((seed >> 24) % 128 + 64) << 23);
    seed = seed * 1664525u + 1013904223u;
    const auto b = (seed & 0x807FFFFFu) | (((seed >> 24) % 128 + 64) << 23);
    volatile float product = std::bit_cast<float>(a) * std::bit_cast<float>(b);
    const auto result =
        Verify(a, b, std::bit_cast<std::uint32_t>(float(product)), true);
    assert(result.verdict == Verdict::Match);
  }
  const thps8::core_clock::Identity identity{
      7,          9,          11,         0x90000000, 0x90010000,
      0x90020000, 0x82002A10, 0x5BD63B29, 0x82004FD0};
  auto stale = identity;
  ++stale.ticket;
  assert(ChildAdmitted(0x820FCCDC, 1, identity, identity, true));
  assert(!ChildAdmitted(0x820FCC84, 1, identity, identity, true));
  assert(!ChildAdmitted(0x820FCCDC, 2, identity, identity, true));
  assert(!ChildAdmitted(0x820FCCDC, 1, identity, stale, true));
  assert(!ChildAdmitted(0x820FCCDC, 1, identity, identity, false));
  Pair pair;
  assert(!pair.End(identity));
  assert(pair.Begin(identity, {1, 2, 3, 4}, {5, 5, 5, 5}));
  assert(!pair.Begin(identity, {}, {})); // Duplicate retires the stale input.
  assert(!pair.pending && !pair.End(identity));
  assert(pair.Begin(identity, {1, 2, 3, 4}, {5, 5, 5, 5}));
  assert(!pair.End(stale) && !pair.pending);
  assert(pair.Begin(identity, {1, 2, 3, 4}, {5, 5, 5, 5}));
  assert(pair.End(identity) && !pair.pending && pair.velocity[3] == 4);
  assert(pair.Begin(identity, {1, 2, 3, 4}, {5, 5, 5, 5}));
  assert(pair.Retire()); // Host rejection/exception retires before recovery.
  assert(!pair.Retire() &&
         !pair.End(identity)); // No double-count or stale pair.
  assert(!ValidStride(0) && !ValidStride(1025));
  assert(ValidStride(1) && ValidStride(1024));
  assert(!SelectedPair(0, 8));
  for (unsigned i = 1; i <= 8; ++i)
    assert(SelectedPair(i, 8));
  assert(!SelectedPair(9, 8) && SelectedPair(16, 8) && SelectedPair(24, 8));
  assert(SelectedPair(9, 1) && !SelectedPair(16, 0));
  Budget budget;
  for (unsigned i = 0; i < 256; ++i)
    assert(budget.Next() == Budget::Decision::Publish);
  assert(budget.Next() == Budget::Decision::Saturated);
  assert(budget.Next() == Budget::Decision::Skip);
  budget.suppressed = UINT64_MAX;
  assert(budget.Next() == Budget::Decision::Skip &&
         budget.suppressed == UINT64_MAX);
  std::cout << "core_displacement_census_test: passed\n";
}
