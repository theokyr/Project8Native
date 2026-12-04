#include "collision_query_census.h"
#include <cassert>
#include <iostream>
#include <string_view>

int main() {
  using namespace thps8::collision_query;
  for (auto caller : {0x820F7D8Cu, 0x820EBF24u, 0x820F13A0u})
    assert(QueryCaller(caller));
  assert(!QueryCaller(0x820FCCDC) && !QueryCaller(0));
  assert(QueryAddress(0x90000000));
  assert(QueryAddress(0xFFFFFE60));
  assert(!QueryAddress(0) && !QueryAddress(0x90000004));
  assert(!QueryAddress(0xFFFFFE70) && !QueryAddress(0xFFFFFFF0));
  assert(CoreEntryMatches(1, 1) &&
         CoreEntryMatches(UINT64_MAX - 1, UINT64_MAX - 1));
  assert(!CoreEntryMatches(0, 0) && !CoreEntryMatches(UINT64_MAX, UINT64_MAX));
  assert(!CoreEntryMatches(1, 2) && !CoreEntryMatches(1, 0));
  ObjectVisit visit;
  assert(!visit.Matches(0, 0x90000000));
  visit.Enter(0x82223B50, 0x90000000);
  const auto first = visit.generation;
  assert(visit.Matches(first, 0x90000000));
  visit.Enter(0x82223B50, 0x90000000);
  assert(!visit.Matches(first, 0x90000000));
  visit.Exit();
  assert(!visit.Matches(first, 0x90000000)); // Same pointer cannot recover.
  visit.Exit();
  visit.Enter(0x82223B50, 0x90000000);
  assert(visit.generation > first &&
         visit.Matches(visit.generation, 0x90000000));
  visit.Exit();
  visit.Enter(0, 0x90000000);
  assert(!visit.Matches(visit.generation, 0x90000000));
  visit.Exit();
  visit.generation = UINT64_MAX;
  visit.Enter(0x82223B50, 0x90000000);
  assert(visit.saturated && !visit.Matches(UINT64_MAX, 0x90000000));
  visit.Exit();
  for (auto route : {std::array<unsigned, 2>{0x8221B5C0, 384},
                     std::array<unsigned, 2>{0x8221B6D8, 256},
                     std::array<unsigned, 2>{0x8221B7D8, 512}}) {
    assert(ShapeArguments(route[0], 0x90000000, 0x90000090,
                          0x90000000 + route[1]));
    assert(!ShapeArguments(route[0], 0x90000000, 0x90000094,
                           0x90000000 + route[1]));
    assert(!ShapeArguments(route[0], 0x90000000, 0x90000090,
                           0x90000004 + route[1]));
  }
  assert(!ShapeArguments(0x8221B7D8, UINT32_MAX - 255, 0, 0));
  assert(!ShapeArguments(0x8221B7D8, 128, 272, 640));
  assert(!ShapeArguments(0, 0x90000000, 0x90000090, 0x90000200));
  Lifecycle life;
  assert(std::string_view(life.Outcome(true)) == "unwind");
  life.Complete(0x12345678);
  assert(life.returned && life.result == 0x12345678);
  assert(std::string_view(life.Outcome(true)) == "missing_input");
  life.input = true;
  assert(std::string_view(life.Outcome(true)) == "normal");
  assert(std::string_view(life.Outcome(false)) == "invalid_identity");
  life.Invalidate();
  assert(std::string_view(life.Outcome(true)) == "invalid_identity");
  assert(
      life.returned); // Literal retail return survives observer invalidation.
  Targets<unsigned> targets;
  for (unsigned i = 0; i < 11; ++i)
    targets.Add(i + 1);
  assert(targets.selected == 11 && targets.stored == 8 &&
         targets.overflow == 3);
  assert(targets.values[0] == 1 && targets.values[7] == 8);
  targets.selected = UINT64_MAX;
  targets.overflow = UINT64_MAX;
  targets.Add(99);
  assert(targets.saturated && targets.selected == UINT64_MAX &&
         targets.overflow == UINT64_MAX);
  Targets<Target> shapes;
  shapes.Add({1, 2, 3});
  assert(shapes.selected == 1 && shapes.values[0].target == 3);
  bool saturated = false;
  std::uint64_t value = UINT64_MAX;
  Increment(value, saturated);
  assert(saturated && value == UINT64_MAX);
  for (unsigned i = 1; i <= 8; ++i)
    assert(thps8::displacement::SelectedPair(i, 8));
  assert(!thps8::displacement::SelectedPair(9, 8));
  assert(thps8::displacement::SelectedPair(16, 8));
  {
    using namespace thps8::collision_query::traversal;
    bool serial_saturated = false;
    std::uint64_t serial = 0;
    assert(ReserveSerial(serial, serial_saturated) == 1 && !serial_saturated);
    serial = UINT64_MAX - 2;
    assert(ReserveSerial(serial, serial_saturated) == UINT64_MAX - 1);
    assert(!ReserveSerial(serial, serial_saturated) && serial_saturated &&
           serial == UINT64_MAX - 1);
    assert(!ReserveSerial(serial, serial_saturated) &&
           serial == UINT64_MAX - 1);
    serial = UINT64_MAX;
    assert(!ReserveSerial(serial, serial_saturated) && serial == UINT64_MAX);
    assert(ValidStride(1) && ValidStride(65536));
    assert(!ValidStride(0) && !ValidStride(65537));
    for (unsigned i = 1; i <= 8; ++i)
      assert(SampleLeaf(i, 256));
    assert(!SampleLeaf(9, 256) && SampleLeaf(256, 256));
    assert(!SampleLeaf(0, 256) && !SampleLeaf(256, 0));
    assert(FrameAddress(0x90000000, 1232));
    assert(!FrameAddress(0x90000004, 1232) && !FrameAddress(1024, 1232));
    assert(RecursiveNode(0x824A51B0, 105, 100, 10, 5));
    assert(RecursiveNode(0x824A51B0, 1, UINT32_MAX, 3, 1));
    assert(RecursiveNode(0x824A51B0, UINT32_MAX, 1, 0, 2));
    assert(!RecursiveNode(0x824A51B0, 100, 100, 10, 5));
    assert(RecursiveNode(0x824A52DC, 100, 100, 10, 5));
    assert(!RecursiveNode(0x824A52DC, 105, 100, 10, 5));
    assert(!RecursiveNode(0, 100, 100, 0, 0));
    LeafBudget budget;
    for (unsigned i = 0; i < 128; ++i)
      assert(budget.Admit());
    assert(!budget.Admit() && budget.published == 128 &&
           budget.suppressed == 1);
    budget.suppressed = UINT64_MAX;
    assert(!budget.Admit() && budget.saturated &&
           budget.suppressed == UINT64_MAX);
    Chain chain;
    assert(chain.Select(Kind::Filter, {1, 2, 3}));
    assert(
        chain.Returned(Kind::Filter, 0x90000050)); // Pointer, not a predicate.
    assert(chain.Select(Kind::Provider, {4, 5, 6}));
    assert(chain.Returned(Kind::Provider, 7));
    assert(chain.child == 7 && chain.link);
    assert(chain.Select(Kind::Child24, {7, 8, 9}));
    assert(chain.Returned(Kind::Child24, 0xDEADBEEF));
    assert(chain.Feedback(0x3F800000));
    assert(chain.selected == 11 && chain.returned == 11 && !chain.HasPending());
    assert(chain.return_r3[0] == 0x90000050 &&
           chain.return_r3[3] == 0xDEADBEEF);
    assert(!chain.Feedback(0) && chain.invalidated);
    Chain wrong_child;
    assert(wrong_child.Select(Kind::Provider, {1, 2, 3}));
    assert(wrong_child.Returned(Kind::Provider, 7));
    assert(!wrong_child.Select(Kind::Child24, {8, 9, 10}));
    assert(wrong_child.invalidated && !wrong_child.link &&
           wrong_child.retired_pending == 1);
    wrong_child.Retire();
    assert(wrong_child.retired_pending ==
           1); // Retirement/unwind never double counts.
    Chain recursive;
    assert(recursive.Select(Kind::Provider, {1, 2, 3}));
    recursive.Retire(); // Intervening frame invalidates pending provider.
    assert(!recursive.Returned(Kind::Provider, 7) && !recursive.link);
    assert(recursive.retired_pending == 1);
    Chain returned_then_recursive;
    assert(returned_then_recursive.Select(Kind::Provider, {1, 2, 3}));
    assert(returned_then_recursive.Returned(Kind::Provider, 7));
    returned_then_recursive.Retire();
    assert(!returned_then_recursive.Select(Kind::Child20, {7, 8, 9}));
    assert(returned_then_recursive.returned == 2 &&
           returned_then_recursive.retired_pending == 1);
    Chain no_provider;
    assert(!no_provider.Select(Kind::Child24, {1, 2, 3}));
    Chain mismatch_return;
    assert(mismatch_return.Select(Kind::Filter, {1, 2, 3}));
    assert(!mismatch_return.Returned(Kind::Provider, 7));
    assert(mismatch_return.retired_pending == 1);
    Chain zero_child;
    assert(zero_child.Select(Kind::Provider, {1, 2, 3}));
    assert(zero_child.Returned(Kind::Provider, 0));
    assert(!zero_child.Select(Kind::Child20, {0, 2, 3}));
    Chain child20;
    assert(child20.Select(Kind::Provider, {1, 2, 3}));
    assert(child20.Returned(Kind::Provider, 7));
    assert(child20.Select(Kind::Child20, {7, 8, 9}));
    assert(child20.Returned(Kind::Child20, 0x90000051));
    assert(!child20.Select(Kind::Child24, {7, 8, 9}));
    assert(child20.selected == 6 && child20.returned == 6);
  }
  std::cout << "collision_query_census_test: passed\n";
}
