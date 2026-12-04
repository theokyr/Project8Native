#include "matrix_writer_window.h"
#include <cassert>
#include <iostream>
#include <string_view>
#include <type_traits>

using namespace thps8::matrix_writer_window;
Anchor Fixture() {
  return {{1, 2, 3, 0x90000000, 0x90002000, 0x90004000,
           0x82002A10, 0x5BD63B29, 0x82004FD0},
          4, 5, 0x90006000, 0x70001000};
}
Record Started() {
  Record r;
  assert(r.Begin(Fixture(), 1, 1));
  assert(r.Event());
  return r;
}
Dispatch Call(std::uint32_t target = 0x820FC990) {
  return {0, 0x90000000, 0x82002A10, 0x5BD63B29, target, 0x70001000};
}
Record Next() {
  auto r = Started();
  assert(r.AnchorReturned());
  assert(r.VisitReturned(4));
  assert(r.NextVisit(20, 3, 4));
  return r;
}
int main() {
  static_assert(std::is_trivially_copyable_v<Anchor>);
  static_assert(std::is_trivially_copyable_v<Record>);
  assert(ValidAnchor(Fixture()));
  for (unsigned which = 0; which != 10; ++which) {
    auto a = Fixture();
    if (which == 0) a.core.thread = 0;
    if (which == 1) a.core.iteration = UINT64_MAX - 1;
    if (which == 2) a.core.ticket = UINT64_MAX - 1;
    if (which == 3) a.object_visit = 0;
    if (which == 4) a.core_entry = UINT64_MAX;
    if (which == 5) a.finalizer = 0;
    if (which == 6) a.dispatch_sp = 0xFFFFFFF0;
    if (which == 7) a.core.vtable = 0;
    if (which == 8) a.core.component = 0xFFFFFFF0;
    if (which == 9) a.core.object = 0xFFFFFFF0;
    assert(!ValidAnchor(a));
  }
  {
    auto a = Fixture().core, b = a;
    ++b.iteration; ++b.ticket;
    assert(SameStorage(a, b));  // A diagnostic key, explicitly not lifetime.
    ++b.state; assert(!SameStorage(a, b));
  }
  {
    auto r = Next();
    assert(r.BeginDispatch(Call()));
    assert(r.dispatch.id == 1 && r.Event());
    assert(r.ReturnDispatch(0x70001000, 0x90000000));
    assert(r.BeginDispatch(Call(0x82113C28)));
    assert(r.dispatch.id == 2 && r.Event());
    assert(r.Rotation() && r.closed && r.rotation_seen && !r.invalidated);
    assert(r.dispatch.id == 2); // Endpoint is inside rotation, not normal return.
    assert(std::string_view(r.outcome) == "rotation_before_matrix");
    assert(!r.Event());
    assert(!r.Begin(Fixture(), 2, 2) && r.invalidated);
  }
  {
    auto r = Started();
    assert(!r.BeginDispatch(Call()) && r.invalidated);
    auto gap = Started();
    assert(gap.AnchorReturned() && gap.VisitReturned(4));
    assert(!gap.BeginDispatch(Call()) && gap.invalidated);
  }
  for (unsigned which = 0; which < 6; ++which) {
    auto r = Started();
    if (which != 0) assert(r.AnchorReturned());
    if (which > 1) assert(r.VisitReturned(4));
    const auto visit = which == 2 ? 4 : 20;
    const auto iteration = which == 3 ? 4 : 3;
    const auto ticket = which == 4 ? 5 : 4;
    if (which == 5) assert(r.NextVisit(20, 3, 4));
    assert(!r.NextVisit(visit, iteration, ticket));
    assert(r.closed && r.invalidated);
  }
  {
    auto r = Next();
    assert(r.BeginDispatch(Call()));
    assert(!r.BeginDispatch(Call()) && r.invalidated);
    auto wrong = Next();
    assert(wrong.BeginDispatch(Call()));
    assert(!wrong.ReturnDispatch(0x70001010, 0x90000000) && wrong.invalidated);
    auto missing = Next();
    assert(!missing.ReturnDispatch(0x70001000, 0x90000000) && missing.invalidated);
  }
  {
    auto r = Started();
    for (unsigned i = 1; i < kMaxEvents; ++i) assert(r.Event());
    assert(r.events == 128 && !r.Event() && r.event_overflow && r.invalidated);
    assert(r.events == 128 && !r.Event());
    auto invalid = Started(); invalid.events = 1000;
    assert(!invalid.Event() && invalid.event_overflow);
  }
  {
    auto r = Started();
    r.EndIteration(2); assert(!r.closed);
    r.EndIteration(3); assert(r.closed && r.timed_out && r.invalidated);
    auto nested = Next(); nested.Nested();
    assert(nested.closed && nested.nested && nested.invalidated);
    assert(!nested.NextVisit(30, 3, 4));
  }
  {
    auto r = Next();
    assert(!r.VisitReturned(20) && r.invalidated && !r.rotation_seen);
    auto missing = Started();
    assert(!missing.VisitReturned(4) && missing.invalidated);
    auto pending = Started();
    assert(pending.AnchorReturned() && pending.BeginDispatch(Call()));
    assert(!pending.VisitReturned(4) && pending.invalidated);
  }
  {
    Budget b;
    for (unsigned n = 1; n <= 8; ++n) assert(b.Next(32) == n);
    for (unsigned n = 9; n < 32; ++n) assert(b.Next(32) == 0);
    assert(b.Next(32) == 9 && b.skipped == 23);
    Budget all;
    for (unsigned n = 1; n <= 128; ++n) assert(all.Next(1) == n);
    assert(all.Next(1) == 0 && all.suppressed == 1 && all.reserved == 128);
    Budget invalid; invalid.reserved = 1000;
    assert(!invalid.Next(1) && invalid.suppressed == 1);
    Budget exhausted; exhausted.eligible = UINT64_MAX - 1;
    assert(!exhausted.Next(1) && exhausted.saturated);
    Budget stride; assert(!stride.Next(0) && stride.saturated);
    assert(!stride.Next(1));
  }
  std::cout << "matrix_writer_window_test: PASS\n";
}
