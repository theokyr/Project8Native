#include "core_physics_clock.h"
#include <cassert>
#include <iostream>
#include <limits>

int main() {
  using namespace thps8::core_clock;
  const Identity identity{7,          9,          11,
                          0x90000000, 0x90010000, 0x90020000,
                          0x82002A10, 0x5BD63B29, 0x82004FD0};
  const auto original = std::bit_cast<std::uint32_t>(0.01f);
  assert(SelectorAdmitted(identity, identity, identity.component, 1, true, true,
                          false));
  assert(!SelectorAdmitted(identity, identity, identity.component, 2, true,
                           true, false));
  assert(!SelectorAdmitted(identity, identity, identity.component + 4, 1, true,
                           true, false));
  assert(!SelectorAdmitted(identity, identity, identity.component, 1, false,
                           true, false));
  assert(!SelectorAdmitted(identity, identity, identity.component, 1, true,
                           false, false));
  assert(!SelectorAdmitted(identity, identity, identity.component, 1, true,
                           true, true));
  auto old_selector_owner = identity;
  ++old_selector_owner.ticket;
  assert(!SelectorAdmitted(identity, old_selector_owner, identity.component, 1,
                           true, true, false));
  SelectorCensus census;
  for (std::uint32_t selector = 0; selector < 10; ++selector) {
    assert(census.Observe(true, selector) == (selector < 4));
    assert(census.selected[selector] == 1);
  }
  assert(!census.Observe(true, 10));
  assert(!census.Observe(true, UINT32_MAX));
  assert(!census.Observe(false, 0));
  assert(census.attempts == 13 && census.admitted == 12 &&
         census.unknown == 2 && census.rejected == 1);
  while (census.attempts < 119)
    assert(!census.Observe(true, 0));
  assert(census.Observe(true, 0));
  assert(census.attempts == 120);
  census.attempts = census.admitted = census.selected[0] = UINT64_MAX;
  assert(census.Observe(true, 0)); // Explicit first saturation publication.
  assert(census.saturated && census.attempts == UINT64_MAX &&
         census.selected[0] == UINT64_MAX);
  assert(!census.Observe(true, 0)); // No repeated saturation hot log.
  census.errors = UINT64_MAX;
  census.Increment(census.errors);
  assert(census.errors == UINT64_MAX);
  Patch patch;
  assert(Qualified(identity));
  assert(patch.Begin(identity, original, original, 1.0f));
  assert(patch.replacement() == 0x3C888889);
  assert(!patch.Begin(identity, original, original, 1.0f));
  std::uint32_t restored = 0;
  assert(patch.Restore(identity, 0x3C888889, &restored) &&
         restored == original);
  assert(!patch.Restore(identity, 0x3C888889, &restored));
  assert(patch.Begin(identity, original, original, 0.5f));
  assert(patch.replacement() == 0x3C088889);
  auto stale = identity;
  ++stale.iteration;
  restored = 0x12345678;
  assert(!patch.Restore(stale, patch.replacement(), &restored));
  assert(restored == 0x12345678);
  assert(patch.Begin(identity, original, original, 1.0f));
  assert(!patch.Restore(identity, original, &restored)); // Retail changed it.
  assert(patch.Begin(identity, original, original, 1.0f));
  stale = identity;
  ++stale.object;
  assert(!patch.Restore(stale, patch.replacement(), &restored));
  assert(!patch.Begin(identity, original, original + 1, 1.0f));
  assert(!patch.Begin(identity, 0, 0, 1.0f));
  assert(!patch.Begin(identity, original, original, 0.0f));
  assert(!patch.Begin(identity, original, original, -1.0f));
  assert(!patch.Begin(identity, original, original,
                      std::numeric_limits<float>::infinity()));
  assert(!patch.Begin(identity, original, original,
                      std::numeric_limits<float>::quiet_NaN()));
  for (unsigned field = 0; field < 9; ++field) {
    auto bad = identity;
    switch (field) {
    case 0:
      bad.thread = 0;
      break;
    case 1:
      bad.iteration = 0;
      break;
    case 2:
      bad.ticket = 0;
      break;
    case 3:
      bad.component = 0;
      break;
    case 4:
      bad.object = 0;
      break;
    case 5:
      bad.state = 0;
      break;
    case 6:
      ++bad.vtable;
      break;
    case 7:
      ++bad.type;
      break;
    case 8:
      ++bad.object_vtable;
      break;
    }
    assert(!Qualified(bad));
    assert(!patch.Begin(bad, original, original, 1.0f));
  }
  std::cout << "core_physics_clock_test: passed\n";
}
