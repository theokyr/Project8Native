#include "core_reconstruction_census.h"
#include <cassert>
#include <iostream>
#include <string_view>
#include <type_traits>

using namespace thps8::core_reconstruction;

Identity IdentityFixture() {
  Identity id;
  id.core = {1, 2, 3, 0x90000000, 0x90002000, 0x90004000,
             0x82002A10, 0x5BD63B29, 0x82004FD0};
  id.object_visit = 4; id.core_entry = 5;
  id.caller = 0x820F19F8; id.entry_sp = 0x70001000;
  return id;
}
Snapshot SnapshotFixture(std::uint32_t marker) {
  Snapshot value;
  value.owner.fill(marker); value.core.fill(marker+1);
  value.up96.fill(marker+2); value.target112.fill(marker+3);
  value.previous128.fill(marker+4); value.blend160 = marker+5;
  value.delta164 = marker+6; value.state_id = marker+7;
  value.controls = {0x1FA1, 0x9FE1, true};
  return value;
}
Record Started(bool entry = true, std::uint64_t publication = 1) {
  Record record;
  assert(record.Begin(IdentityFixture(), {1, publication}));
  if (entry) assert(record.Entry(SnapshotFixture(1)));
  return record;
}
void Fill(Record &record) {
  assert(record.Capture(Stage::Seed, SnapshotFixture(2)));
  assert(record.Capture(Stage::Copied, SnapshotFixture(3)));
  assert(record.Return(SnapshotFixture(4)));
}
int main() {
  static_assert(std::is_trivially_copyable_v<Identity>);
  static_assert(std::is_trivially_copyable_v<Snapshot>);
  static_assert(std::is_trivially_copyable_v<Record>);
  auto id = IdentityFixture();
  assert(ValidIdentity(id));
  for (auto caller : {0x820F19F8u, 0x820F2168u, 0x820F3058u}) {
    id.caller = caller; assert(CallerAllowed(caller) && ValidIdentity(id));
  }
  id = IdentityFixture();
  for (Stage stage : {Stage::Seed, Stage::Copied}) {
    const auto dst = id.core.component + (stage == Stage::Seed ? 48 : 64);
    assert(SeamMatches(id, stage, id.entry_sp-192, id.core.component, dst, id.core.component+32));
    assert(!SeamMatches(id, stage, id.entry_sp, id.core.component, dst, id.core.component+32));
    assert(!SeamMatches(id, stage, id.entry_sp-192, id.core.component+16, dst, id.core.component+32));
    assert(!SeamMatches(id, stage, id.entry_sp-192, id.core.component, dst+16, id.core.component+32));
    assert(!SeamMatches(id, stage, id.entry_sp-192, id.core.component, dst, id.core.component+48));
  }
  assert(!SeamMatches(id, static_cast<Stage>(99), id.entry_sp-192, id.core.component, id.core.component+64, id.core.component+32));
  for (unsigned field = 0; field < 16; ++field) {
    auto bad = id;
    if (field == 0) bad.caller = 0x820F19F4;
    if (field == 1) bad.object_visit = 0;
    if (field == 2) bad.core_entry = UINT64_MAX;
    if (field == 3) bad.core.thread = 0;
    if (field == 4) bad.core.iteration = UINT64_MAX;
    if (field == 5) bad.core.ticket = 0;
    if (field == 6) bad.core.vtable = 0;
    if (field == 7) bad.core.type = 0;
    if (field == 8) bad.core.object_vtable = 0;
    if (field == 9) bad.core.component += 4;
    if (field == 10) bad.core.object += 4;
    if (field == 11) bad.core.state += 1;
    if (field == 12) bad.entry_sp += 4;
    if (field == 13) bad.entry_sp = 192;
    if (field == 14) bad.core.component = 0xFFFFFFF0;
    if (field == 15) bad.core.object = 0xFFFFFF00;
    assert(!ValidIdentity(bad));
    Record record; assert(!record.Begin(bad, {1, 1}));
    assert(record.invalidated && !record.Begin(id, {1, 1}));
  }
  auto record = Started(); Fill(record); record.Complete();
  assert(record.Qualified(true) && !record.Qualified(false));
  assert(std::string_view(record.Outcome(true)) == "normal");
  assert(record.entry.owner[0] == 1 && record.seed.core[5] == 3);
  assert(record.copied.up96[2] == 5 && record.returned.target112[3] == 7);
  assert(record.returned.previous128[0] == 8 && record.returned.blend160 == 9);
  assert(record.returned.delta164 == 10 && record.returned.state_id == 11);
  assert(record.entry.controls.host == 0x1FA1 && record.entry.controls.guest == 0x9FE1);
  // Arbitrary bits and mismatches remain evidence; runtime never evaluates math.
  record = Started();
  assert(record.Capture(Stage::Seed, SnapshotFixture(0x80000000)));
  assert(record.Capture(Stage::Copied, SnapshotFixture(0x7FC01234)));
  assert(record.Return(SnapshotFixture(0x7F800000)));
  record.Complete(); assert(record.Qualified(true));
  assert(record.seed.owner[0] == 0x80000000 && record.copied.owner[0] == 0x7FC01234);
  record = Started(); assert(record.Return(SnapshotFixture(4))); record.Complete();
  assert(record.return_seen && !record.Qualified(true));
  assert(std::string_view(record.Outcome(true)) == "seed_unobserved");
  record = Started(); assert(record.Capture(Stage::Seed, SnapshotFixture(2)));
  assert(record.Return(SnapshotFixture(4))); record.Complete();
  assert(std::string_view(record.Outcome(true)) == "missing_copied");
  record = Started();
  assert(record.Capture(Stage::Seed, SnapshotFixture(2)));
  assert(record.Capture(Stage::Copied, SnapshotFixture(3))); record.Complete();
  assert(std::string_view(record.Outcome(true)) == "missing_return");
  record = Started(false); record.Complete();
  assert(std::string_view(record.Outcome(true)) == "missing_entry");
  record = Started(); Fill(record);
  assert(std::string_view(record.Outcome(true)) == "unwind");
  for (unsigned duplicate = 0; duplicate < 4; ++duplicate) {
    record = Started(); Fill(record);
    bool accepted = duplicate == 0 ? record.Entry(SnapshotFixture(99)) :
                    duplicate == 1 ? record.Capture(Stage::Seed, SnapshotFixture(99)) :
                    duplicate == 2 ? record.Capture(Stage::Copied, SnapshotFixture(99)) :
                                     record.Return(SnapshotFixture(99));
    assert(!accepted && record.invalidated);
    assert(record.entry.owner[0] == 1 && record.seed.owner[0] == 2);
    assert(record.copied.owner[0] == 3 && record.returned.owner[0] == 4);
    record.Complete(); assert(!record.Qualified(true));
  }
  record = Started(); assert(!record.Capture(Stage::Copied, SnapshotFixture(99)));
  assert(record.invalidated && !record.copied_seen);
  record = Started(); assert(!record.Capture(static_cast<Stage>(99), SnapshotFixture(99)));
  assert(record.invalidated && !record.seed_seen);
  record = Started(false); assert(!record.Return(SnapshotFixture(99)));
  record = Started(false); assert(!record.Capture(Stage::Seed, SnapshotFixture(99)));
  record = Started(); record.Invalidate(); Fill(record); record.Complete();
  assert(record.return_seen && !record.Qualified(true));
  assert(std::string_view(record.Outcome(true)) == "invalid_identity");
  record.Invalidate(true); assert(std::string_view(record.Outcome(true)) == "nested");
  record = Started(); Fill(record); record.Complete(); record.Complete();
  assert(record.invalidated && !record.Qualified(true));
  record = Started(); Fill(record); record.Complete();
  assert(!record.Capture(Stage::Seed, SnapshotFixture(99)));
  assert(!record.Return(SnapshotFixture(99)));
  record = {}; record.Invalidate(true); assert(!record.Begin(id, {1, 1}));
  record = {}; record.Complete(); assert(!record.Begin(id, {1, 1}));
  record = {}; assert(!record.Begin(id, {1, 129}));
  record = {}; assert(!record.Begin(id, {0, 1}));
  record = {}; assert(!record.Begin(id, {UINT64_MAX, 1}));
  record = Started(true, 0); Fill(record); record.Complete();
  assert(!record.Qualified(true));
  record = Started(); Fill(record); record.Complete();
  assert(!record.Begin(id, {2, 2}) && !record.Qualified(true));
  Gate gate; const auto token = gate.Enter(); assert(gate.Matches(token));
  assert(!gate.Enter() && !gate.Matches(token)); gate.Exit();
  assert(!gate.Matches(token)); gate.Exit();
  assert(gate.Enter() > token); gate.Exit();
  gate.generation = UINT64_MAX-1;
  assert(!gate.Enter() && gate.saturated); gate.Exit();
  Budget budget; assert(!budget.Next(0).id && !budget.Next(1025).id);
  for (unsigned i = 1; i <= 129; ++i) {
    auto decision = budget.Next(1);
    assert(decision.id == i && decision.publication == (i <= 128 ? i : 0));
  }
  assert(budget.reserved == 128 && budget.suppressed == 1);
  std::cout << "core reconstruction census lifecycle tests passed\n";
}
