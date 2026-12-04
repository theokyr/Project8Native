#include "physics_sibling_clock.h"
#include <cassert>
#include <iostream>
#include <limits>

int main() {
  using namespace thps8::sibling_clock;
  // Active flags are the first bytes of big-endian guest words, not low bits.
  assert(ActiveAxisMask({0, 0, 0}) == 0);
  assert(ActiveAxisMask({0x01000000, 0, 0xFF000000}) == 5);
  assert(ActiveAxisMask({0x00FFFFFF, 0x01000000, 0}) == 2);
  assert(OwnInvocationLoad(Kind::Rotation, Kind::Rotation, 7, 7, 1));
  assert(!OwnInvocationLoad(Kind::Rotation, Kind::Adjustment, 7, 7, 1));
  assert(!OwnInvocationLoad(Kind::Rotation, Kind::Rotation, 7, 8, 1));
  assert(!OwnInvocationLoad(Kind::Rotation, Kind::Rotation, 7, 7, 2));
  LoadRecord observed;
  observed.Loaded(0x3D088889);
  assert(observed.loads == 1 && observed.applied == 0 &&
         observed.rejected == 0);
  assert(observed.original[0] == 0x3D088889 && observed.used[0] == 0x3D088889);
  observed.Applied(0x3C888889);
  observed.Loaded(0x3D088889);
  observed.Applied(0x3C888889);
  observed.Loaded(0x3D088889);
  observed.Applied(0x3C888889);
  assert(observed.loads == 3 && observed.applied == 3);
  for (unsigned axis = 0; axis < 3; ++axis) {
    assert(observed.original[axis] == 0x3D088889);
    assert(observed.used[axis] == 0x3C888889);
  }
  observed.Loaded(0xDEADBEEF); // Bounded slots; excess counts remain visible.
  observed.Rejected();
  assert(observed.loads == 4 && observed.rejected == 1);
  assert(observed.original[2] == 0x3D088889);
  CensusBudget budget;
  assert(budget.Admit(false) == CensusBudget::Decision::Skip);
  assert(budget.published == 0 && budget.suppressed == 0);
  for (unsigned record = 0; record < CensusBudget::kLimit; ++record)
    assert(budget.Admit(true) == CensusBudget::Decision::Publish);
  assert(budget.published == 256 && budget.suppressed == 0);
  assert(budget.Admit(true) == CensusBudget::Decision::Saturated);
  assert(budget.Admit(true) == CensusBudget::Decision::Skip);
  assert(budget.Admit(false) == CensusBudget::Decision::Skip);
  assert(budget.published == 256 && budget.suppressed == 2);
  budget.suppressed = std::numeric_limits<std::uint64_t>::max();
  budget.errors = std::numeric_limits<std::uint64_t>::max();
  assert(budget.Admit(true) == CensusBudget::Decision::Skip);
  IncrementSaturated(budget.errors);
  assert(budget.suppressed == std::numeric_limits<std::uint64_t>::max());
  assert(budget.errors == std::numeric_limits<std::uint64_t>::max());
  observed.loads = observed.applied = observed.rejected =
      std::numeric_limits<unsigned>::max();
  observed.Loaded(0);
  observed.Applied(0);
  observed.Rejected();
  assert(observed.loads == std::numeric_limits<unsigned>::max());
  assert(observed.applied == std::numeric_limits<unsigned>::max());
  assert(observed.rejected == std::numeric_limits<unsigned>::max());
  const thps8::core_clock::Identity core{7,          9,          11,
                                         0x90000000, 0x90010000, 0x90020000,
                                         0x82002A10, 0x5BD63B29, 0x82004FD0};
  const Identity adjust{core, 0x90030000, 0x82002794, 0x9F9CC949, core.object};
  const Identity rotate{core, 0x90040000, 0x82003034, 0x52D61A0D, core.object};
  const auto ambient = std::bit_cast<std::uint32_t>(0.01f);
  const auto scale = std::bit_cast<std::uint32_t>(0.5f);
  Certificate cert;
  assert(!cert.Matches(core));
  assert(!cert.Publish(core, ambient, scale, 0x3C888889));
  assert(cert.Publish(core, ambient, scale, 0x3C088889));
  assert(Qualified(Kind::Adjustment, adjust));
  assert(Qualified(Kind::Rotation, rotate));
  assert(!Qualified(Kind::Rotation, adjust));
  assert(
      EntryAllowed(Kind::Adjustment, adjust, cert, 0x8221E564, 1, true, true));
  assert(
      !EntryAllowed(Kind::Adjustment, adjust, cert, 0x8221E568, 1, true, true));
  assert(
      !EntryAllowed(Kind::Adjustment, adjust, cert, 0x8221E564, 2, true, true));
  assert(!EntryAllowed(Kind::Adjustment, adjust, cert, 0x8221E564, 1, false,
                       true));
  assert(!EntryAllowed(Kind::Adjustment, adjust, cert, 0x8221E564, 1, true,
                       false));
  assert(AdjustmentHelperAllowed(0x820CE498, adjust.component, adjust));
  assert(!AdjustmentHelperAllowed(0x820CE4E0, adjust.component, adjust));
  assert(!AdjustmentHelperAllowed(0x820CE498, rotate.component, adjust));
  assert(LoadAllowed(Kind::Adjustment, 0, 1, true));
  assert(!LoadAllowed(Kind::Adjustment, 1, 1, true));
  assert(!LoadAllowed(Kind::Adjustment, 0, 2, true));
  assert(!LoadAllowed(Kind::Adjustment, 0, 1, false));
  double output = 7;
  for (unsigned axis = 0; axis < 3; ++axis) {
    assert(LoadAllowed(Kind::Rotation, axis, 0, false));
    assert(cert.Replacement(core, double(0.01f), ambient, scale, output));
    assert(std::bit_cast<std::uint32_t>(float(output)) == 0x3C088889);
  }
  assert(!LoadAllowed(Kind::Rotation, 3, 0, false));
  for (double bad :
       {0.0, -0.01, std::numeric_limits<double>::infinity(),
        std::numeric_limits<double>::quiet_NaN(), 0.010000000001}) {
    output = 7;
    assert(!cert.Replacement(core, bad, ambient, scale, output));
    assert(output == 7);
  }
  assert(!cert.Replacement(core, double(0.01f), ambient + 1, scale, output));
  assert(!cert.Replacement(core, double(0.01f), ambient, scale + 1, output));
  for (unsigned field = 0; field < 9; ++field) {
    auto stale = core;
    switch (field) {
    case 0:
      ++stale.thread;
      break;
    case 1:
      ++stale.iteration;
      break;
    case 2:
      ++stale.ticket;
      break;
    case 3:
      ++stale.component;
      break;
    case 4:
      ++stale.object;
      break;
    case 5:
      ++stale.state;
      break;
    case 6:
      ++stale.vtable;
      break;
    case 7:
      ++stale.type;
      break;
    case 8:
      ++stale.object_vtable;
      break;
    }
    assert(!cert.Matches(stale));
  }
  cert.Invalidate();
  assert(!cert.Matches(core));
  assert(cert.Publish(core, ambient, scale, 0x3C088889));
  {
    ObjectUpdateBoundary visit(cert);
    assert(!cert.Matches(core));
    assert(cert.Publish(core, ambient, scale, 0x3C088889));
    {
      ObjectUpdateBoundary nested_visit(cert);
      assert(!cert.Matches(core));
      assert(cert.Publish(core, ambient, scale, 0x3C088889));
    }
    assert(!cert.Matches(core)); // Never restore the outer visit's value.
    assert(cert.Publish(core, ambient, scale, 0x3C088889));
  }
  assert(!cert.Matches(core)); // Normal return retires even identical identity.
  struct GuestExit {};
  try {
    ObjectUpdateBoundary visit(cert);
    assert(cert.Publish(core, ambient, scale, 0x3C088889));
    throw GuestExit{};
  } catch (const GuestExit &) {
  }
  assert(!cert.Matches(core)); // Guest unwind cannot leak publication.
  std::cout << "physics_sibling_clock_test: passed\n";
}
