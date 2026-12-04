#include "rotation_matrix_census.h"
#include <cassert>
#include <bit>
#include <iostream>
#include <string_view>
#include <type_traits>

using namespace thps8::rotation_matrix;
Identity IdentityFixture() {
  Identity id;
  id.sibling.core = {1, 2, 3, 0x90000000, 0x90002000, 0x90004000,
                     0x82002A10, 0x5BD63B29, 0x82004FD0};
  id.sibling.component = 0x90006000;
  id.sibling.vtable = 0x82003034;
  id.sibling.type = 0x52D61A0D;
  id.sibling.object = id.sibling.core.object;
  id.object_visit = 4; id.core_entry = 5; id.sibling_entry = 6;
  id.entry_sp = 0x70001000;
  return id;
}
Record Started() {
  Record record;
  Axes axes; axes.active = 2;
  assert(record.Begin(IdentityFixture(), {1, 1}, axes, {0x1F80, 0x1F80, true}));
  return record;
}
Scalar ScalarFixture() {
  Scalar scalar;
  scalar.axes.active = 2;
  scalar.exact = true;
  return scalar;
}
Before BeforeFixture() { Before value; value.axes.active = 2; return value; }
After AfterFixture() { After value; value.axes.active = 2; return value; }

int main() {
  static_assert(std::is_trivially_copyable_v<Identity>);
  static_assert(std::is_trivially_copyable_v<Record>);
  static_assert(sizeof(Record) < 1024);
  const auto id = IdentityFixture();
  assert(ValidIdentity(id));
  for (unsigned field = 0; field < 3; ++field) {
    for (auto value : {std::uint64_t(0), UINT64_MAX}) {
      auto changed = id;
      if (field == 0) changed.object_visit = value;
      if (field == 1) changed.core_entry = value;
      if (field == 2) changed.sibling_entry = value;
      assert(!ValidIdentity(changed));
    }
  }
  auto changed = id; changed.entry_sp = 224;
  assert(!ValidIdentity(changed));
  changed = id; changed.entry_sp += 4;
  assert(!ValidIdentity(changed));
  changed = id; changed.sibling.component = 0xFFFFFFD0;
  assert(!ValidIdentity(changed));
  changed = id; changed.sibling.object += 4; changed.sibling.core.object += 4;
  assert(!ValidIdentity(changed));
  changed = id; changed.sibling.vtable = 0;
  assert(!ValidIdentity(changed));
  changed = id; changed.sibling.core.ticket = UINT64_MAX;
  assert(!ValidIdentity(changed));
  assert(Range(0xFFFFFFF0, 16, 16));
  assert(!Range(0xFFFFFFF0, 17, 16));
  assert(!Range(16, 16, 3) && !Range(16, 16, 0));
  assert(SeamMatches(id, id.entry_sp - 224, id.sibling.component, 1, id.sibling.component + 60));
  assert(!SeamMatches(id, id.entry_sp, id.sibling.component, 1, id.sibling.component + 60));
  assert(!SeamMatches(id, id.entry_sp - 224, id.sibling.component, 0, id.sibling.component + 40));
  assert(!SeamMatches(id, id.entry_sp - 224, id.sibling.component, 2, id.sibling.component + 80));
  assert(!SeamMatches(id, id.entry_sp - 224, id.sibling.component + 16, 1, id.sibling.component + 76));

  for (std::uint32_t bits : {0u, 0x80000000u, 1u, 0x80000001u, 0x007FFFFFu,
                             0x00800000u, 0x3C888889u, 0x3F800000u, 0xBF800000u,
                             0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u,
                             0x7FC01234u, 0xFFC01234u}) {
    const auto raw = std::bit_cast<std::uint64_t>(double(std::bit_cast<float>(bits)));
    std::uint32_t decoded = 0xDEADBEEF;
    assert(PromotedBinary32(raw, decoded) && decoded == bits);
  }
  std::uint32_t decoded = 0xDEADBEEF;
  for (auto raw : std::array<std::uint64_t, 5>{1, 0x3FF0000000000001ull, 0x47F0000000000000ull,
                   0x3690000000000000ull, 0x7FF0000000000001ull}) {
    assert(!PromotedBinary32(raw, decoded));
    assert(decoded == 0xDEADBEEF);
  }
  // Explicit exponent/rounding boundaries: no host conversion in the decoder.
  assert(PromotedBinary32(0x36A0000000000000ull, decoded) && decoded == 1);
  assert(PromotedBinary32(0x380FFFFFC0000000ull, decoded) && decoded == 0x007FFFFF);
  assert(PromotedBinary32(0x3810000000000000ull, decoded) && decoded == 0x00800000);
  assert(PromotedBinary32(0x47EFFFFFE0000000ull, decoded) && decoded == 0x7F7FFFFF);

  auto record = Started();
  assert(!record.Qualified(true));
  assert(record.ScalarInput(ScalarFixture()));
  assert(record.MatrixInput(BeforeFixture()));
  auto after = AfterFixture(); after.owner[3] = 0x7FC01234; after.core[10] = 0xDEADBEEF;
  assert(record.MatrixOutput(after));
  record.Complete();
  assert(record.Qualified(true) && !record.Qualified(false));
  assert(std::string_view(record.Outcome(true)) == "normal");
  assert(record.after.owner[3] == 0x7FC01234 && record.after.core[10] == 0xDEADBEEF);
  // Raw arithmetic anomalies are retained and not classified by this value layer.
  assert(record.scalar.exact);
  record.Complete();
  assert(record.invalidated && !record.Qualified(true));

  record = Started();
  auto scalar = ScalarFixture(); scalar.exact = false; scalar.delta64 = UINT64_MAX;
  assert(record.ScalarInput(scalar));
  assert(record.MatrixInput(BeforeFixture()));
  assert(record.MatrixOutput(AfterFixture()));
  record.Complete();
  assert(record.Qualified(true) && !record.scalar.exact); // Separate conversion qualification.
  record = Started();
  assert(record.ScalarInput(ScalarFixture()));
  assert(record.MatrixInput(BeforeFixture()));
  after = AfterFixture(); after.axes.active = 0; after.axes.accumulator[1] = 0xFFFFFFFF;
  assert(record.MatrixOutput(after)); record.Complete();
  assert(!record.invalidated && !record.Qualified(true));
  assert(record.after.axes.accumulator[1] == 0xFFFFFFFF);
  assert(std::string_view(record.Outcome(true)) == "active_axis_changed");

  for (unsigned stage = 0; stage < 3; ++stage) {
    record = Started();
    if (stage > 0) assert(record.ScalarInput(ScalarFixture()));
    if (stage > 1) assert(record.MatrixInput(BeforeFixture()));
    record.Complete();
    if (stage == 0) assert(!record.ScalarInput(ScalarFixture()));
    if (stage == 1) assert(!record.MatrixInput(BeforeFixture()));
    if (stage == 2) assert(!record.MatrixOutput(AfterFixture()));
    assert(record.invalidated && !record.Qualified(true));
  }
  for (unsigned stage = 0; stage < 3; ++stage) {
    record = Started();
    assert(record.ScalarInput(ScalarFixture()));
    if (stage > 0) assert(record.MatrixInput(BeforeFixture()));
    if (stage > 1) assert(record.MatrixOutput(AfterFixture()));
    if (stage == 0) { scalar = ScalarFixture(); scalar.angle64 = 99; assert(!record.ScalarInput(scalar)); }
    if (stage == 1) { auto before = BeforeFixture(); before.rotation[0] = 99; assert(!record.MatrixInput(before)); }
    if (stage == 2) { after = AfterFixture(); after.owner[0] = 99; assert(!record.MatrixOutput(after)); }
    assert(record.invalidated && record.scalar.angle64 == 0 && record.before.rotation[0] == 0 && record.after.owner[0] == 0);
  }
  record = Started();
  assert(!record.MatrixInput(BeforeFixture()) && record.invalidated && !record.before_seen);
  record = Started();
  assert(!record.MatrixOutput(AfterFixture()) && record.invalidated && !record.after_seen);
  record = {}; record.Invalidate(true);
  Axes axes; axes.active = 2;
  assert(!record.Begin(id, {1, 1}, axes, {}));
  record = {}; record.Complete();
  assert(!record.Begin(id, {1, 1}, axes, {}));
  record = {}; axes.active = 1;
  assert(!record.Begin(id, {1, 1}, axes, {}));
  axes.active = 2;
  assert(!record.Begin(id, {1, 129}, axes, {}));
  assert(record.Begin(id, {1, 0}, axes, {})); // Unsampled value record is permitted.

  Gate gate;
  auto first = gate.Enter(); assert(gate.Matches(first));
  assert(!gate.Enter() && !gate.Matches(first));
  gate.Exit(); assert(!gate.Matches(first));
  gate.Exit();
  auto next = gate.Enter(); assert(next > first && gate.Matches(next));
  gate.Exit();
  gate.generation = UINT64_MAX - 1;
  assert(!gate.Enter() && gate.saturated); gate.Exit();
  assert(!gate.Enter()); gate.Exit();
  Gate underflow; underflow.Exit(); assert(underflow.saturated);
  Budget budget;
  assert(!budget.Next(0).id && !budget.Next(1025).id && budget.admitted == 0);
  for (unsigned i = 1; i <= 8; ++i) assert(budget.Next(256).publication == i);
  for (unsigned i = 9; i < 256; ++i) assert(!budget.Next(256).publication);
  assert(budget.Next(256).publication == 9);
  assert(budget.skipped == 247 && budget.selected == 9);
  Budget full;
  for (unsigned i = 1; i <= 128; ++i) assert(full.Next(1).publication == i);
  assert(!full.Next(1).publication && full.reserved == 128 && full.suppressed == 1);
  full.reserved = 129;
  assert(!full.Next(1).publication && full.suppressed == 2);
  full.admitted = UINT64_MAX - 1;
  assert(!full.Next(1).id && full.saturated);
  full.suppressed = UINT64_MAX; Inc(full.suppressed, full.saturated);
  assert(full.suppressed == UINT64_MAX);
  std::cout << "rotation_matrix_census_test: PASS\n";
}
