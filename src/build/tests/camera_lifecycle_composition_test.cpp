#include "camera_lifecycle_composition.h"
#include <cstdlib>
#include <iostream>
#include <type_traits>
#include <vector>
using namespace thps8::camera_lifecycle;
namespace {
void Check(bool c, const char *m) {
  if (!c) {
    std::cerr << m << '\n';
    std::exit(1);
  }
}
struct Sink {
  std::vector<Observation> values;
};
void Publish(void *c, Observation o, std::uint32_t) {
  static_cast<Sink *>(c)->values.push_back(o);
}
Composer Ops(Sink &s) { return {&s, &Publish}; }
void Finish(ScopeHandle h, Sink &s) {
  FinishScope(h, Ops(s), true, true, true, true);
}
void TestClosureAndOrphans() {
  Sink s;
  const auto orphan = Ops(s);
  const std::uint32_t lrs[] = {0x82323758, 0x82323810, 0x823240C4, 0x82291C18,
                               0x823223F0, 0x82323D90, 0x8232411C, 0x8235C704,
                               0x82396CBC, 0x823231E8};
  for (auto lr : lrs) {
    Check(ClassifyClearCaller(lr) != ClearRole::Unknown, "exact LR");
    Check(ClassifyClearCaller(lr + 4) == ClearRole::Unknown, "adjacent LR");
    const auto result = NoteNestedClear(1, lr, &orphan);
    Check(result.orphan &&
              result.observation.status == CompositionStatus::OrphanClear,
          "orphan result is explicit");
  }
  Check(s.values.size() == 10, "all standalone roles publish orphan");
  for (auto o : s.values)
    Check(o.status == CompositionStatus::OrphanClear, "orphan dirty evidence");
  static_assert(std::is_standard_layout_v<Observation>);
  static_assert(std::is_trivially_copyable_v<Observation>);
}
void TestErrorsAndAdoption() {
  ResetScopesForTest();
  Sink s;
  auto a = BeginScope(OuterKind::Assignment, CallerRole::RoleA, 1);
  (void)NoteNestedClear(1, 0x82291C18);
  Finish(a, s);
  Check(s.values.back().status == CompositionStatus::Complete,
        "assignment complete");
  auto missing = BeginScope(OuterKind::Assignment, CallerRole::RoleA, 1);
  Finish(missing, s);
  Check(s.values.back().status == CompositionStatus::MissingNestedClear,
        "missing");
  auto wrong = BeginScope(OuterKind::LogicalRetire, CallerRole::RoleB, 0);
  (void)NoteNestedClear(9, 0x82291C18);
  Finish(wrong, s);
  Check(s.values.back().status == CompositionStatus::WrongNestedLr &&
            !s.values.back().owner_present,
        "wrong LR cannot adopt owner");
  auto duplicate = BeginScope(OuterKind::Assignment, CallerRole::RoleA, 1);
  (void)NoteNestedClear(1, 0x82291C18);
  (void)NoteNestedClear(1, 0x82291C18);
  Finish(duplicate, s);
  Check(s.values.back().status == CompositionStatus::DuplicateNestedClear,
        "duplicate");
}
void TestNestedOverflowAndNull() {
  ResetScopesForTest();
  Sink s;
  auto parent = BeginScope(OuterKind::Create, CallerRole::RoleA, 1);
  auto child = BeginScope(OuterKind::Assignment, CallerRole::RoleB, 2);
  (void)NoteNestedClear(2, 0x82291C18);
  Finish(child, s);
  Finish(parent, s);
  Check(s.values.size() == 2 && s.values[0].kind == OuterKind::Assignment &&
            s.values[1].kind == OuterKind::Create,
        "nested LIFO");
  ResetScopesForTest();
  ScopeHandle handles[8];
  for (auto &i : handles)
    i = BeginScope(OuterKind::Create, CallerRole::RoleA, 1);
  auto overflow = BeginScope(OuterKind::Assignment, CallerRole::RoleA, 9);
  const auto suppressed = NoteNestedClear(9, 0x82291C18);
  Check(suppressed.orphan &&
            suppressed.observation.status == CompositionStatus::ScopeOverflow &&
            suppressed.observation.kind == OuterKind::StandaloneClear,
        "overflow nested clear is suppressed from parent");
  Finish(overflow, s);
  Check(s.values.back().status == CompositionStatus::ScopeOverflow,
        "overflow handle");
  Finish(handles[7], s);
  Check(s.values.back().status == CompositionStatus::Complete,
        "overflow clear and finish did not mutate parent");
  auto null_scope = BeginScope(OuterKind::Create, CallerRole::RoleA, 1);
  FinishScope(null_scope, {}, false, false, false, false);
}
} // namespace
int main() {
  TestClosureAndOrphans();
  TestErrorsAndAdoption();
  TestNestedOverflowAndNull();
}
