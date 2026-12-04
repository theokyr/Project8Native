#include "triangle_primitive_census.h"
#include <cassert>
#include <iostream>
#include <string_view>
#include <type_traits>

using namespace thps8::triangle_primitive;

Identity identity() {
  Identity id;
  id.origin.identity = {1, 2, 3, 0x90000000, 0x90002000, 0x90004000,
                        0x82002A10, 0x5BD63B29, 0x82004FD0};
  id.origin.query_id = 4; id.origin.child_visit = 5; id.origin.object_visit = 6;
  id.origin.query = 0x900000C0; id.origin.cache = 0x90006000;
  id.core_entry = 7; id.leaf_id = 8; id.frame_id = 9; id.chain_id = 10;
  id.frame_depth = 1; id.frame_sp = 0x70001000;
  id.t = 0x70002000; id.k = 0x70001FF0; id.record = id.frame_sp + 224;
  id.leaf = 0x90008000; id.child = id.frame_sp + 544;
  id.collector = 0x70002200; id.metadata = 0x90009000;
  id.resource16 = 0x9000A000; id.resource20 = 0x9000B000;
  return id;
}
Input input() {
  Input value;
  value.initial = {{0x7FC01234, 0xFFFFFFFF, 0x80000001, 0xDEADBEEF},
                   0x3F800000, 0x12345678};
  value.controls = {0x1F80, 0x1F80, true};
  return value;
}
Output output(const Input& initial, unsigned predicate = 0) {
  Output value;
  value.result = initial.initial; value.predicate = predicate;
  value.controls = {0x9FE0, 0x9FC0, true};
  return value;
}

int main() {
  static_assert(std::is_trivially_copyable_v<Identity>);
  static_assert(std::is_trivially_copyable_v<Record>);
  static_assert(sizeof(Record) < 512); // One bounded value record, no heap owners.
  const auto id = identity();
  assert(ValidIdentity(id));
  auto recursive = id;
  recursive.frame_depth = 2; recursive.parent_frame_id = 1;
  assert(ValidIdentity(recursive));
  recursive.parent_frame_id = recursive.frame_id;
  assert(!ValidIdentity(recursive));
  recursive.parent_frame_id = 0;
  assert(!ValidIdentity(recursive));
  auto changed = id;
  changed.origin.query_id = UINT64_MAX;
  assert(!ValidIdentity(changed));
  changed = id; changed.origin.query += 16;
  assert(!ValidIdentity(changed));
  changed = id; changed.frame_sp = UINT32_MAX - 15; changed.record = 208;
  assert(!ValidIdentity(changed));
  changed = id; changed.t = 0xFFFFFFF0;
  assert(!ValidIdentity(changed));
  changed = id; changed.child += 4;
  assert(!ValidIdentity(changed));
  changed = id; changed.leaf += 4;
  assert(ValidIdentity(changed)); // Only word reads require alignment here.
  changed = id; changed.metadata = 0;
  assert(ValidIdentity(changed)); // Opaque metadata need not be an address.
  changed = id; changed.metadata = UINT32_MAX;
  assert(ValidIdentity(changed));
  changed = id; changed.resource16 = 0;
  assert(!ValidIdentity(changed));
  changed = id; changed.resource16 = 0xFFFFFFF4;
  assert(!ValidIdentity(changed));
  changed = id; changed.resource20 = 0xFFFFFFE0;
  assert(!ValidIdentity(changed));
  changed = id; changed.frame_depth = 65;
  assert(!ValidIdentity(changed));
  assert(Range(UINT32_MAX, 1));
  assert(!Range(UINT32_MAX, 2) && !Range(0, 1));
  assert(!Range(16, 0) && !Range(16, 1, 3) && !Range(16, 1, 0));
  assert(Range(0xFFFFFFF0, 16, 16) && !Range(0xFFFFFFF0, 17, 16));
  assert(Range(16, UINT32_MAX - 15));
  assert(!Range(17, UINT32_MAX - 15));

  const auto sp = id.frame_sp - 208;
  assert(EntryMatches(id, 0x8245E2DC, 0x82453BE0, sp, sp + 80,
                      id.child, id.t + 32, sp + 96, id.t, id.record, id.collector));
  assert(!EntryMatches(id, 0x824A5ACC, 0x82453BE0, sp, sp + 80,
                       id.child, id.t + 32, sp + 96, id.t, id.record, id.collector));
  assert(!EntryMatches(id, 0x8245E2DC, 0x8245E280, sp, sp + 80,
                       id.child, id.t + 32, sp + 96, id.t, id.record, id.collector));
  assert(SeamMatches(id, sp - 160, sp + 80, id.t + 32, id.child, sp + 96));
  assert(!SeamMatches(id, sp, sp + 80, id.t + 32, id.child, sp + 96));
  assert(!SeamMatches(id, sp - 160, sp + 81, id.t + 32, id.child, sp + 96));

  const auto before = input();
  const auto after = output(before);
  assert(SupportedControls(before.controls) && SupportedControls(after.controls));
  assert(before.controls != after.controls); // Scalar→vector flush is expected.
  for (auto controls : {Controls{0x1F80, 0x1F80, false},
                        Controls{0x3F80, 0x3F80, true},
                        Controls{0x1F00, 0x1F80, true},
                        Controls{0x1F80, 0x1F00, true},
                        Controls{0x9FC0, 0x1F80, true},
                        Controls{0x80001F80, 0x80001F80, true}})
    assert(!SupportedControls(controls));

  Record record;
  assert(record.Begin(id, 1, 1));
  assert(record.CaptureInput(id, before));
  assert(record.CaptureOutput(id, after));
  assert(!record.Qualified(true));
  record.Complete();
  assert(record.Qualified(true) && !record.Qualified(false));
  assert(record.output.result == before.initial); // Arbitrary bits preserved.
  assert(std::string_view(record.Outcome(true)) == "normal");
  record.Invalidate();
  assert(record.normal_return && record.output_seen && !record.Qualified(true));

  Record mismatch;
  assert(mismatch.Begin(id, 2, 2) && mismatch.CaptureInput(id, before));
  auto bad_result = after; bad_result.result.normal[0] ^= 1;
  assert(mismatch.CaptureOutput(id, bad_result));
  mismatch.Complete();
  assert(mismatch.Qualified(true)); // Arithmetic mismatch is NOT hidden as censor.

  Record wrong_identity;
  assert(wrong_identity.Begin(id, 3, 3));
  changed = id; ++changed.origin.object_visit;
  assert(!wrong_identity.CaptureInput(changed, before));
  assert(wrong_identity.input_seen && wrong_identity.invalidated);
  assert(!wrong_identity.CaptureOutput(id, after));
  wrong_identity.Complete();
  assert(wrong_identity.normal_return && !wrong_identity.Qualified(true));

  Record duplicate;
  assert(duplicate.Begin(id, 4, 4) && duplicate.CaptureInput(id, before));
  auto different = before; different.initial.fraction = 1;
  assert(!duplicate.CaptureInput(id, different));
  assert(duplicate.input == before);
  Record output_duplicate;
  assert(output_duplicate.Begin(id, 5, 5) && output_duplicate.CaptureInput(id, before));
  assert(output_duplicate.CaptureOutput(id, after));
  assert(!output_duplicate.CaptureOutput(id, bad_result));
  assert(output_duplicate.output == after);

  Record no_input;
  assert(no_input.Begin(id, 6, 6)); no_input.Complete();
  assert(std::string_view(no_input.Outcome(true)) == "missing_input");
  Record no_output;
  assert(no_output.Begin(id, 7, 7) && no_output.CaptureInput(id, before));
  no_output.Complete();
  assert(std::string_view(no_output.Outcome(true)) == "missing_output");
  Record unwind;
  assert(unwind.Begin(id, 8, 8) && unwind.CaptureInput(id, before));
  assert(std::string_view(unwind.Outcome(true)) == "unwind");
  unwind.Invalidate(true);
  assert(std::string_view(unwind.Outcome(true)) == "nested");
  assert(!unwind.Begin(id, 9, 9)); // Same object cannot be recycled into recovery.
  Record bad_depth;
  assert(bad_depth.Begin(id, 10, 10));
  different = before; different.depth = 1;
  assert(!bad_depth.CaptureInput(id, different) && bad_depth.input_seen);
  Record bad_predicate;
  assert(bad_predicate.Begin(id, 11, 11) && bad_predicate.CaptureInput(id, before));
  auto anomalous = output(before, 2); anomalous.depth = 1;
  assert(bad_predicate.CaptureOutput(id, anomalous));
  bad_predicate.Complete();
  assert(bad_predicate.output_seen && bad_predicate.Qualified(true));
  assert(bad_predicate.output.predicate == 2 && bad_predicate.output.depth == 1);
  Record unsampled;
  assert(unsampled.Begin(id, 12, 0)); // No publication slot, still a valid identity.
  Record bad_slot;
  assert(!bad_slot.Begin(id, 13, 129));

  Gate gate;
  const auto first = gate.Enter();
  assert(first && gate.Matches(first));
  assert(!gate.Enter() && !gate.Matches(first));
  gate.Exit();
  assert(!gate.Matches(first)); // Unwinding nested entry cannot recover outer.
  gate.Exit();
  const auto next = gate.Enter();
  assert(next > first && gate.Matches(next)); gate.Exit();
  gate.generation = UINT64_MAX - 1;
  assert(!gate.Enter() && gate.saturated && !gate.Matches(UINT64_MAX - 1));
  gate.Exit();
  Gate unbalanced; unbalanced.Exit();
  assert(unbalanced.saturated && !unbalanced.Enter());

  assert(ValidStride(1) && ValidStride(1024));
  assert(!ValidStride(0) && !ValidStride(1025));
  assert(!Selected(0, 256) && !Selected(UINT64_MAX, 256));
  Budget budget;
  for (unsigned i = 1; i <= 8; ++i) {
    const auto result = budget.Next(256);
    assert(result.kind == Kind::Publish && result.invocation == i && result.publication == i);
  }
  for (unsigned i = 9; i < 256; ++i) assert(budget.Next(256).kind == Kind::Skip);
  assert(budget.Next(256).publication == 9);
  assert(budget.admitted == 256 && budget.selected == 9 && budget.skipped == 247);
  Budget full;
  for (unsigned i = 1; i <= kLimit; ++i) assert(full.Next(1).publication == i);
  assert(full.Next(1).kind == Kind::Suppressed);
  assert(full.reserved == kLimit && full.suppressed == 1 && full.selected == 129);
  const auto admitted = full.admitted;
  assert(full.Next(0).kind == Kind::Invalid && full.admitted == admitted);
  full.admitted = UINT64_MAX - 1;
  assert(full.Next(1).kind == Kind::Invalid && full.saturated);
  Budget saturated_count;
  saturated_count.reserved = kLimit; saturated_count.suppressed = UINT64_MAX;
  assert(saturated_count.Next(1).kind == Kind::Suppressed && saturated_count.saturated);
  std::cout << "triangle primitive value-only contracts: pass\n";
}
