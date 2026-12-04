#include "collector_publication_census.h"
#include <cassert>
#include <iostream>
#include <string_view>
#include <type_traits>

namespace cp = thps8::collector_publication;
namespace tp = thps8::triangle_primitive;

tp::Identity parent_identity() {
  tp::Identity id;
  id.origin.identity = {1, 2, 3, 0x90000000, 0x90002000, 0x90004000,
                        0x82002A10, 0x5BD63B29, 0x82004FD0};
  id.origin.query_id = 4; id.origin.child_visit = 5; id.origin.object_visit = 6;
  id.origin.query = 0x900000C0; id.origin.cache = 0x90006000;
  id.core_entry = 7; id.leaf_id = 8; id.frame_id = 9; id.chain_id = 10;
  id.frame_depth = 1; id.frame_sp = 0x70001000;
  id.t = 0x70002000; id.k = 0x70001FF0; id.record = id.frame_sp + 224;
  id.leaf = 0x90008000; id.child = id.frame_sp + 544;
  id.collector = 0x70002200; id.metadata = 0;
  id.resource16 = 0x9000A000; id.resource20 = 0x9000B000;
  return id;
}
tp::Record accepted() {
  tp::Record record;
  const auto id = parent_identity();
  tp::Input input;
  input.initial.fraction = 0x3F800000;
  tp::Output output;
  output.result = {{0, 0x3F800000, 0, 0}, 0x3E800000, 0xFFFFFFFF};
  output.predicate = 1;
  assert(record.Begin(id, 12, 3));
  assert(record.CaptureInput(id, input));
  assert(record.CaptureOutput(id, output));
  record.Complete();
  assert(record.Qualified(true));
  return record;
}
cp::Identity identity() {
  cp::Identity id;
  const auto primitive = accepted();
  assert(cp::BindPrimitive(id, primitive, primitive.identity, 13, 14, true));
  return id;
}
cp::Dispatch dispatch() {
  cp::Dispatch value;
  value.target = cp::kCollectorTarget;
  value.primitive = accepted().output;
  value.hit = {{0x3F800000, 0, 0, 0}, 0x3E800000, 0x12345678, 0xFFFFFFFF};
  value.collector_fraction = 0x3F800000;
  value.controls = {0x9FC0, 0x9FE1, true};
  return value;
}
cp::Store store() {
  return {{0x7FC01234, 0xFFFFFFFF, 0x80000000, 0xDEADBEEF},
          0x3D800000, 0x3E000000, 0x87654321, 0x9000C000, 0x3D800000, 0x9000D000,
          {0x1F80, 0x1FA1, true}};
}
bool entry(cp::Record& record, const cp::Identity& id, std::uint64_t token = 21) {
  return record.CallbackEntry(token, id, cp::kDispatchReturn, record.dispatch.target,
                              id.parent.frame_sp - 208, id.parent.collector,
                              id.parent.record, id.parent.frame_sp - 112);
}
bool publish(cp::Record& record, const cp::Identity& id, std::uint64_t token = 21,
             std::uint32_t pc = cp::kStorePc) {
  return record.CaptureStore(token, id, store(), pc, id.parent.frame_sp - 896,
                             id.parent.collector, id.parent.frame_sp - 96,
                             id.parent.frame_sp - 112);
}
cp::Record started(const cp::Identity& id) {
  cp::Record record;
  assert(record.Begin(id, 15, 1, 21, dispatch()));
  return record;
}
void complete(cp::Record& record, const cp::Identity& id) {
  record.CallbackComplete(21, id);
  record.DispatchComplete(21, id);
  record.ChildComplete(21, id);
}

int main() {
  static_assert(std::is_trivially_copyable_v<cp::Identity>);
  static_assert(std::is_trivially_copyable_v<cp::Record>);
  static_assert(sizeof(cp::Record) < 640);
  const auto id = identity();
  assert(cp::ValidIdentity(id));
  auto bad = id;
  bad.child_token = 0; assert(!cp::ValidIdentity(bad));
  bad = id; bad.primitive_generation = UINT64_MAX; assert(!cp::ValidIdentity(bad));
  bad = id; bad.parent.frame_sp = 896; assert(!cp::ValidIdentity(bad));
  bad = id; bad.parent.collector = 0xFFFFFFFC; assert(!cp::ValidIdentity(bad));
  bad = id; bad.parent.collector += 4; assert(cp::ValidIdentity(bad));
  assert(!cp::StoreMatches(bad, cp::kStorePc, bad.parent.frame_sp - 896,
         bad.parent.collector, bad.parent.frame_sp - 96, bad.parent.frame_sp - 112));
  bad = id; bad.parent.collector = 0xFFFFFFF0; assert(cp::ValidIdentity(bad));
  assert(!cp::StoreMatches(bad, cp::kStorePc, bad.parent.frame_sp - 896,
         bad.parent.collector, bad.parent.frame_sp - 96, bad.parent.frame_sp - 112));

  auto primitive = accepted();
  cp::Identity bound;
  assert(!cp::BindPrimitive(bound, primitive, primitive.identity, 13, 14, false));
  auto other_parent = primitive.identity; ++other_parent.origin.object_visit;
  assert(!cp::BindPrimitive(bound, primitive, other_parent, 13, 14, true));
  primitive.output.predicate = 256; // Actual byte is zero: branch does not dispatch.
  assert(!cp::BindPrimitive(bound, primitive, primitive.identity, 13, 14, true));
  primitive.output.predicate = 258; primitive.output.depth = 99;
  assert(cp::BindPrimitive(bound, primitive, primitive.identity, 13, 14, true));
  primitive.Invalidate();
  const auto preserved = bound;
  assert(!cp::BindPrimitive(bound, primitive, primitive.identity, 13, 14, true));
  assert(bound == preserved);

  assert(cp::DispatchMatches(id, cp::kDispatchPc, id.parent.frame_sp - 208,
         id.parent.collector, id.parent.record, id.parent.frame_sp - 112, cp::kCollectorTarget));
  assert(!cp::DispatchMatches(id, cp::kDispatchReturn, id.parent.frame_sp - 208,
         id.parent.collector, id.parent.record, id.parent.frame_sp - 112, cp::kCollectorTarget));
  assert(cp::StoreMatches(id, cp::kStorePc, id.parent.frame_sp - 896,
         id.parent.collector, id.parent.frame_sp - 96, id.parent.frame_sp - 112));
  assert(!cp::StoreMatches(id, 0x82201260, id.parent.frame_sp - 896,
         id.parent.collector, id.parent.frame_sp - 96, id.parent.frame_sp - 112));
  assert(!cp::StoreMatches(id, cp::kStorePc, id.parent.frame_sp - 208,
         id.parent.collector, id.parent.frame_sp - 96, id.parent.frame_sp - 112));

  auto good = started(id);
  assert(entry(good, id) && publish(good, id));
  assert(!good.QualifiedPublication(true));
  good.CallbackComplete(21, id); good.DispatchComplete(21, id);
  assert(!good.QualifiedPublication(true)); // Child latch must also complete.
  good.ChildComplete(21, id);
  assert(good.QualifiedPublication(true) && !good.QualifiedPublication(false));
  assert(std::string_view(good.Outcome(true)) == "published");
  assert(good.store == store()); // All anomalous/raw bits preserved, no oracle.
  assert(good.dispatch.hit.opaque_id != good.dispatch.hit.primitive_index);
  assert(good.store.published_fraction != good.store.scratch_fraction);
  assert(good.store.ultimate_context != good.store.ultimate_context_register);
  assert(good.dispatch.primitive.result.normal != good.dispatch.hit.normal);
  good.Invalidate(); assert(!good.QualifiedPublication(true));

  auto no_store = started(id);
  assert(entry(no_store, id)); complete(no_store, id);
  assert(!no_store.QualifiedPublication(true));
  assert(std::string_view(no_store.Outcome(true)) == "no_publication_store");

  cp::Record missing;
  assert(missing.BeginAcceptance(id, 1, 1, 21, accepted().output));
  assert(std::string_view(missing.Outcome(true)) == "child_unwind");
  missing.ChildComplete(21, id);
  assert(missing.primitive_output == accepted().output);
  assert(std::string_view(missing.Outcome(true)) == "missing_dispatch");
  assert(!missing.CaptureDispatch(21, id, dispatch(), cp::kDispatchPc,
         id.parent.frame_sp - 208, id.parent.collector, id.parent.record, id.parent.frame_sp - 112));
  assert(missing.invalidated && !missing.dispatch_seen); // No late resurrection.

  cp::Record unsupported;
  auto unknown = dispatch(); unknown.target += 4;
  assert(unsupported.Begin(id, 2, 2, 21, unknown));
  unsupported.DispatchComplete(21, id); unsupported.ChildComplete(21, id);
  assert(std::string_view(unsupported.Outcome(true)) == "unsupported_target");
  assert(!unsupported.QualifiedPublication(true));
  auto wrong_target = started(id);
  assert(!wrong_target.CallbackEntry(21, id, cp::kDispatchReturn, cp::kCollectorTarget + 4,
         id.parent.frame_sp - 208, id.parent.collector, id.parent.record, id.parent.frame_sp - 112));

  auto no_entry = started(id); assert(!publish(no_entry, id));
  auto wrong_token = started(id); assert(!entry(wrong_token, id, 22));
  assert(!entry(wrong_token, id)); // Correct token cannot recover invalidation.
  auto wrong_live = started(id); bad = id; ++bad.parent.origin.query_id;
  assert(!entry(wrong_live, bad));
  auto shared_label = started(id); assert(entry(shared_label, id));
  assert(!publish(shared_label, id, 21, 0x82201260));
  auto duplicate_entry = started(id); assert(entry(duplicate_entry, id));
  assert(!entry(duplicate_entry, id));
  auto duplicate_store = started(id); assert(entry(duplicate_store, id));
  assert(publish(duplicate_store, id));
  const auto historic_store = duplicate_store.store;
  assert(!publish(duplicate_store, id));
  assert(duplicate_store.store == historic_store);
  auto late = started(id); assert(entry(late, id)); late.CallbackComplete(21, id);
  assert(!publish(late, id));

  for (unsigned phase = 0; phase < 3; ++phase) {
    auto duplicate_complete = started(id);
    assert(entry(duplicate_complete, id) && publish(duplicate_complete, id));
    complete(duplicate_complete, id);
    if (phase == 0) duplicate_complete.CallbackComplete(21, id);
    if (phase == 1) duplicate_complete.DispatchComplete(21, id);
    if (phase == 2) duplicate_complete.ChildComplete(21, id);
    assert(duplicate_complete.invalidated && !duplicate_complete.QualifiedPublication(true));
    assert(!duplicate_complete.Begin(id, 30, 2, 22, dispatch()));
  }
  auto nested = started(id); nested.Invalidate(true);
  assert(!entry(nested, id) && !nested.Begin(id, 31, 2, 22, dispatch()));
  assert(std::string_view(nested.Outcome(true)) == "nested");
  auto lost = started(id); assert(entry(lost, id) && publish(lost, id));
  bad = id; ++bad.child_token;
  lost.CallbackComplete(21, bad); lost.DispatchComplete(21, bad); lost.ChildComplete(21, bad);
  assert(lost.callback_normal && lost.dispatch_normal && lost.child_normal && lost.store_seen);
  assert(!lost.QualifiedPublication(true));

  cp::Gate gate;
  const auto token = gate.Enter(); assert(gate.Matches(token));
  assert(!gate.Enter()); gate.Exit(); assert(!gate.Matches(token));
  gate.Exit(); const auto next = gate.Enter(); assert(next != token && gate.Matches(next));
  gate.Exit(); gate.Exit(); assert(!gate.Enter()); // Underflow permanently saturates.
  cp::Budget budget;
  for (unsigned i = 1; i <= cp::kLimit; ++i) assert(budget.Next(1).publication == i);
  assert(!budget.Next(1).publication && budget.reserved == cp::kLimit && budget.suppressed == 1);
  cp::Budget sparse;
  for (unsigned i = 1; i <= 256; ++i) sparse.Next(256);
  assert(sparse.admitted == 256 && sparse.reserved == 9 && sparse.skipped == 247);
  cp::Budget overflow; overflow.admitted = UINT64_MAX - 1;
  assert(!overflow.Next(1).invocation && overflow.saturated);
  cp::Record invalid;
  assert(!invalid.Begin(id, 1, cp::kLimit + 1, 21, dispatch()));
  assert(!invalid.Begin(id, 1, 1, 21, dispatch()));
  cp::Record unsampled;
  assert(unsampled.Begin(id, 1, 0, 21, dispatch()));
  assert(entry(unsampled, id) && publish(unsampled, id)); complete(unsampled, id);
  assert(!unsampled.QualifiedPublication(true)); // No forged reserved publication.
  std::cout << "collector publication value-state tests passed (synthetic only)\n";
}
