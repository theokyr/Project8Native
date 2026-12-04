#include "finalizer_matrix_census.h"
#include <cassert>
#include <iostream>
#include <string_view>
#include <type_traits>

using namespace thps8::finalizer_matrix;

Identity IdentityFixture() {
  Identity id;
  id.core = {1, 2, 3, 0x90000000, 0x90002000, 0x90004000,
             0x82002A10, 0x5BD63B29, 0x82004FD0};
  id.object_visit = 4; id.core_entry = 5;
  id.component = 0x90006000; id.vtable = 0x82002B70;
  id.type = 0x9B373E58; id.state_link = id.core.state;
  id.entry_sp = 0x70001000;
  return id;
}

Snapshot SnapshotFixture(std::uint32_t marker) {
  Snapshot value;
  value.owner[0] = marker;
  value.core[5] = marker;
  value.published[15] = marker;
  value.controls = {0x1FA1, 0x9FE1, true};
  return value;
}

Record Started(bool entry = true) {
  Record record;
  assert(record.Begin(IdentityFixture(), {1, 1}));
  if (entry) assert(record.Entry(SnapshotFixture(1)));
  return record;
}

void Fill(Record &record, unsigned stages = 4, std::uint32_t predicate = 0) {
  const Stage order[] = {Stage::Before, Stage::Normalized, Stage::Repaired,
                         Stage::Published};
  for (unsigned i = 0; i < stages; ++i)
    assert(record.Capture(order[i], SnapshotFixture(i+2),
                          i == 2 ? predicate : 0));
}

int main() {
  static_assert(std::is_trivially_copyable_v<Identity>);
  static_assert(std::is_trivially_copyable_v<Snapshot>);
  static_assert(std::is_trivially_copyable_v<Record>);
  const auto id = IdentityFixture();
  assert(ValidIdentity(id));
  assert(SeamMatches(id, id.entry_sp-112, id.component));
  assert(!SeamMatches(id, id.entry_sp, id.component));
  assert(!SeamMatches(id, id.entry_sp-112, id.component+4));
  for (unsigned field = 0; field < 15; ++field) {
    auto bad = id;
    if (field == 0) bad.object_visit = 0;
    if (field == 1) bad.core_entry = UINT64_MAX;
    if (field == 2) bad.vtable = 0;
    if (field == 3) bad.type = 0;
    if (field == 4) bad.state_link += 4;
    if (field == 5) bad.component += 1;
    if (field == 6) bad.entry_sp += 4;
    if (field == 7) bad.core.component += 4;
    if (field == 8) bad.core.object += 4;
    if (field == 9) bad.core.thread = 0;
    if (field == 10) bad.core.iteration = UINT64_MAX;
    if (field == 11) bad.core.ticket = 0;
    if (field == 12) bad.core.object_vtable = 0;
    if (field == 13) bad.core.vtable = 0;
    if (field == 14) { bad.core.state += 1; bad.state_link += 1; }
    assert(!ValidIdentity(bad));
    Record record;
    assert(!record.Begin(bad, {1, 1}));
  }
  auto bad = id; bad.entry_sp = 112;
  assert(!ValidIdentity(bad));
  bad = id; bad.component = 0xFFFFFFF0;
  assert(!ValidIdentity(bad));
  bad = id; bad.core.component = 0xFFFFFF00;
  assert(!ValidIdentity(bad));
  bad = id; bad.core.object = 0xFFFFFF00;
  assert(!ValidIdentity(bad));
  bad = id; bad.core.state = bad.state_link = 0xFFFFFFF0;
  assert(!ValidIdentity(bad));

  auto record = Started();
  Fill(record, 4, 0x12345600);
  record.Complete();
  assert(record.Qualified(true) && !record.Qualified(false));
  assert(std::string_view(record.Outcome(true)) == "normal");
  assert(record.predicate == 0x12345600); // Branch low byte is zero.
  assert(record.entry.owner[0] == 1 && record.before.owner[0] == 2);
  assert(record.normalized.core[5] == 3 && record.repaired.core[5] == 4);
  assert(record.published.published[15] == 5);
  assert(record.entry.controls.host == 0x1FA1 && record.entry.controls.guest == 0x9FE1);
  // Numeric anomalies and noncanonical predicate registers are raw evidence,
  // not a value-layer arithmetic or actual-repair verdict.
  for (auto predicate : {0u, 1u, 0x100u, 0x101u, UINT32_MAX}) {
    record = Started();
    assert(record.Capture(Stage::Before, SnapshotFixture(0x80000000)));
    assert(record.Capture(Stage::Normalized, SnapshotFixture(0x7FC01234)));
    assert(record.Capture(Stage::Repaired, SnapshotFixture(0x7F800000), predicate));
    assert(record.Capture(Stage::Published, SnapshotFixture(0xDEADBEEF)));
    record.Complete();
    assert(record.Qualified(true) && record.predicate == predicate);
    assert(record.before.owner[0] == 0x80000000);
    assert(record.normalized.core[5] == 0x7FC01234);
    assert(record.repaired.core[5] == 0x7F800000);
    assert(record.published.published[15] == 0xDEADBEEF);
  }

  const char *missing[] = {"missing_before", "missing_normalized",
                           "missing_repaired", "missing_published"};
  for (unsigned count = 0; count < 4; ++count) {
    record = Started(); Fill(record, count); record.Complete();
    assert(!record.Qualified(true));
    assert(std::string_view(record.Outcome(true)) == missing[count]);
    const Stage stage[] = {Stage::Before, Stage::Normalized, Stage::Repaired,
                            Stage::Published};
    assert(!record.Capture(stage[count], SnapshotFixture(99)));
    assert(record.invalidated && !record.Qualified(true));
  }
  record = Started(false); record.Complete();
  assert(std::string_view(record.Outcome(true)) == "missing_entry");
  assert(!record.Entry(SnapshotFixture(99)) && record.invalidated);
  record = Started(); Fill(record);
  assert(std::string_view(record.Outcome(true)) == "unwind");
  assert(!record.Qualified(true));

  for (unsigned duplicate = 0; duplicate < 5; ++duplicate) {
    record = Started(); Fill(record);
    bool accepted = false;
    if (duplicate == 0) accepted = record.Entry(SnapshotFixture(99));
    else {
      const Stage stage[] = {Stage::Before, Stage::Normalized, Stage::Repaired,
                              Stage::Published};
      accepted = record.Capture(stage[duplicate-1], SnapshotFixture(99), 99);
    }
    assert(!accepted && record.invalidated);
    assert(record.entry.owner[0] == 1 && record.before.owner[0] == 2);
    assert(record.normalized.owner[0] == 3 && record.repaired.owner[0] == 4);
    assert(record.published.owner[0] == 5 && record.predicate == 0);
    record.Complete(); assert(!record.Qualified(true));
  }
  record = Started(false);
  assert(!record.Capture(Stage::Before, SnapshotFixture(99)) && record.invalidated);
  record = Started();
  assert(!record.Capture(Stage::Repaired, SnapshotFixture(99), 99));
  assert(record.invalidated && !record.repaired_seen);
  record = Started();
  assert(!record.Capture(static_cast<Stage>(99), SnapshotFixture(99)));
  assert(record.invalidated && !record.before_seen);
  // Ordered raw observations can be retained after invalidation, but there is
  // never qualification recovery or restoration of an old lifetime token.
  record = Started(); record.Invalidate(); Fill(record); record.Complete();
  assert(record.published_seen && !record.Qualified(true));
  assert(std::string_view(record.Outcome(true)) == "invalid_identity");
  record.Invalidate(true);
  assert(std::string_view(record.Outcome(true)) == "nested");
  record = Started(); Fill(record); record.Complete(); record.Complete();
  assert(record.invalidated && !record.Qualified(true));
  record = {}; record.Invalidate(true);
  assert(!record.Begin(id, {1, 1}));
  record = {}; record.Complete();
  assert(!record.Begin(id, {1, 1}));
  record = {}; assert(!record.Begin(id, {1, 129}));
  record = {}; assert(!record.Begin(id, {0, 1}));
  record = {}; assert(!record.Begin(id, {UINT64_MAX, 1}));
  record = {}; assert(record.Begin(id, {1, 0})); // Unsampled value scope.
  assert(record.Entry(SnapshotFixture(1))); Fill(record); record.Complete();
  assert(!record.Qualified(true));
  record = Started(); Fill(record); record.Complete();
  assert(record.Qualified(true));
  assert(!record.Begin(id, {2, 2}));
  assert(record.invalidated && !record.Qualified(true));

  Gate gate;
  const auto token = gate.Enter(); assert(gate.Matches(token));
  assert(!gate.Enter() && !gate.Matches(token));
  gate.Exit(); assert(!gate.Matches(token)); gate.Exit();
  assert(gate.Enter() > token); gate.Exit();
  gate.generation = UINT64_MAX-1;
  assert(!gate.Enter() && gate.saturated); gate.Exit();
  Budget budget;
  assert(!budget.Next(0).id && !budget.Next(1025).id);
  for (unsigned i = 1; i <= 129; ++i) {
    const auto decision = budget.Next(1);
    assert(decision.id == i && decision.publication == (i <= 128 ? i : 0));
  }
  assert(budget.reserved == 128 && budget.suppressed == 1);
  std::cout << "finalizer matrix census lifecycle tests passed\n";
}
