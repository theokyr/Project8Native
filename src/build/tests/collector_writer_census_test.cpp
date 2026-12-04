#include "collector_writer_census.h"
#include <cassert>
#include <iostream>
#include <string_view>
#include <type_traits>
using namespace thps8::collector_writer;

Identity identity() {
  Identity id;
  id.origin.identity = {1, 2, 3, 0x90000000, 0x90002000, 0x90004000,
                        0x82002A10, 0x5BD63B29, 0x82004FD0};
  id.origin.query_id = 4; id.origin.child_visit = 5; id.origin.object_visit = 6;
  id.origin.query = 0x900000C0; id.origin.cache = 0x90006000;
  id.core_entry = 7; id.body_token = 8; id.entry_sp = 0x70002000;
  return id;
}
Snapshot snapshot(std::uint32_t fraction) {
  Snapshot s;
  s.vtable = kVtable; s.published_fraction = s.scratch_fraction = fraction;
  s.normal = {0x7FC12345, 0xFFFFFFFF, 0x80000000, 0xDEADBEEF};
  s.opaque_id = 0xFFFFFFFF; s.controls = {0x9FC0, 0x9FC0, true};
  return s;
}
Callback callback(const Identity& id) {
  Callback c;
  c.caller = 0x8245E354; c.entry_sp = id.entry_sp - 4096;
  c.record = 0x70008004; c.hit_address = c.entry_sp + 96;
  c.entered_target = kCallback; c.entry_ctr = kCallback;
  c.before = snapshot(0x3F800000); c.hit.normal = c.before.normal;
  c.hit.fraction = 0x3F000000; c.hit.opaque_id = 0xFFFFFFFF;
  return c;
}
Record opened() {
  Record r;
  assert(r.Begin(identity(), 1, 1)); assert(r.Open(identity(), snapshot(0x3F800000)));
  return r;
}
void finish(Record& r, Snapshot s) {
  const auto id = identity();
  assert(r.Consume(id, s)); r.Complete();
  thps8::query_consumption::Final f;
  f.normal = {0xFFFFFFFF, 0x7FC00001, 0x80000001, 0};
  f.fraction = 0x7FC12345; f.hit = 9; f.result = 17;
  assert(r.Final(id, f)); // All raw anomalies remain qualified, not hidden.
}
int main() {
  static_assert(std::is_trivially_copyable_v<Record>);
  static_assert(sizeof(Record) < 2304); // Constant storage, no callback vector or pointers.
  const auto id = identity(); const auto c = callback(id);
  assert(ValidIdentity(id) && CallbackMatches(id, c));
  assert(ArmMatches(id, id.entry_sp - 1568, id.origin.query, id.origin.cache,
                    id.entry_sp - 1424, CollectorAddress(id)));
  assert(!ArmMatches(id, id.entry_sp - 1568, id.origin.query, 0,
                     id.entry_sp - 1424, CollectorAddress(id)));
  assert(StoreMatches(id, c, c.entry_sp - 688, CollectorAddress(id), c.hit_address + 16, c.hit_address));
  assert(!StoreMatches(id, c, c.entry_sp, CollectorAddress(id), c.hit_address + 16, c.hit_address));
  auto direct = c; direct.caller = 0x8248D840; direct.entry_ctr = 0xDEADBEEF;
  assert(CallbackMatches(id, direct)); // Literal wrapper authority, NOT borrowed CTR.
  auto bad = c; bad.entered_target = 0; assert(!CallbackMatches(id, bad));
  bad = c; bad.entry_sp = 688; assert(!CallbackMatches(id, bad));
  bad = c; bad.hit_address = 0xFFFFFFF0; assert(!CallbackMatches(id, bad));
  bad = c; bad.record = 0xFFFFFFFC; assert(!CallbackMatches(id, bad));

  auto r = opened();
  auto first = snapshot(0x3F000000); first.context = 0x70005000;
  assert(r.Select(id, kCallback));
  const auto a = r.EnterCallback(id, c); assert(a == 1);
  assert(r.Scratch(id, a, first)); assert(r.Publish(id, a, first, first.context));
  r.ExitCallback(a, true, true, &first);
  auto second = first; second.scratch_fraction = 0x3E800000; second.opaque_id = 9;
  auto cb2 = c; cb2.before = first; cb2.hit.fraction = second.scratch_fraction;
  const auto b = r.EnterCallback(id, cb2); assert(b == 2);
  assert(r.Scratch(id, b, second)); r.ExitCallback(b, true, true, &second);
  assert(r.callbacks == 2 && r.normal_callbacks == 2 && r.scratch_only == 1);
  assert(r.last_callback.ordinal == 2 && r.last_scratch.ordinal == 2 && r.last_publication.ordinal == 1);
  assert(r.last_scratch.scratch.scratch_fraction != r.last_publication.publication.published_fraction);
  finish(r, second);
  assert(r.Qualified(true) && !r.Qualified(false));
  assert(r.final.hit == 9 && r.final.fraction == 0x7FC12345);
  assert(r.selections == 1 && r.callbacks == 2); // Proven-site telemetry, not all-caller coverage.
  assert(std::string_view(r.Outcome(true)) == "known_callback_interval");

  auto no_write = opened();
  auto ordinal = no_write.EnterCallback(id, c);
  auto unchanged = c.before;
  no_write.ExitCallback(ordinal, true, true, &unchanged); finish(no_write, unchanged);
  assert(no_write.Qualified(true) && no_write.no_scratch == 1 && !no_write.last_scratch.ordinal);
  auto empty = opened(); finish(empty, unchanged);
  assert(empty.Qualified(true) && !empty.callbacks); // Does not claim zero arbitrary writes.

  auto late = opened(); ordinal = late.EnterCallback(id, c);
  late.ExitCallback(ordinal, true, true, &unchanged);
  assert(!late.Scratch(id, ordinal, first) && late.invalidated);
  auto nested = opened(); ordinal = nested.EnterCallback(id, c);
  assert(!nested.EnterCallback(id, c) && nested.nested);
  nested.ExitCallback(ordinal, true, false);
  assert(nested.normal_callbacks == 1 && nested.last_callback.normal_return && !nested.Qualified(true));
  auto unwind = opened(); ordinal = unwind.EnterCallback(id, c);
  assert(unwind.Scratch(id, ordinal, first)); unwind.ExitCallback(ordinal, false, false);
  assert(unwind.lost_callbacks == 1 && unwind.last_scratch.lost && unwind.invalidated);
  auto changed = opened(); auto other = id; ++other.core_entry;
  assert(!changed.EnterCallback(other, c) && changed.invalidated);
  auto missing = opened(); ordinal = missing.EnterCallback(id, c);
  assert(!missing.Publish(id, ordinal, first, 0) && missing.invalidated);
  auto duplicate = opened(); ordinal = duplicate.EnterCallback(id, c);
  assert(duplicate.Scratch(id, ordinal, first)); assert(!duplicate.Scratch(id, ordinal, unchanged));
  assert(duplicate.last_scratch.scratch == first);
  auto unknown = opened(); assert(!unknown.Select(id, 0x82201270));
  assert(unknown.unknown_targets == 1 && unknown.last_selected_target == 0x82201270);
  assert(std::string_view(unknown.Outcome(true)) == "unknown_dispatch_target");
  assert(!unknown.EnterCallback(id, c));
  auto overflow = opened(); overflow.callbacks = UINT64_MAX - 1;
  assert(!overflow.EnterCallback(id, c) && overflow.saturated && overflow.invalidated);
  auto live_at_consume = opened(); ordinal = live_at_consume.EnterCallback(id, c);
  assert(!live_at_consume.Consume(id, unchanged));
  auto after_consume = opened(); assert(after_consume.Consume(id, unchanged));
  assert(!after_consume.EnterCallback(id, c));
  auto not_armed = Record{}; assert(not_armed.Begin(id, 2, 2));
  not_armed.Complete(); assert(not_armed.Final(id, {}));
  assert(!not_armed.Qualified(true));
  assert(std::string_view(not_armed.Outcome(true)) == "cached_route_unobserved");
  auto unsampled = Record{}; assert(unsampled.Begin(id, 3, 0));
  assert(unsampled.Open(id, unchanged)); finish(unsampled, unchanged); assert(!unsampled.Qualified(true));
  auto slot = Record{}; assert(!slot.Begin(id, 4, 129));
  auto repeat = opened(); assert(!repeat.Open(id, unchanged));
  assert(!repeat.Begin(id, 2, 2));
  std::cout << "collector writer value tests PASS\n";
}
