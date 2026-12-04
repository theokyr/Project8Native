#include "collector_orientation_census.h"
#include <cassert>
#include <iostream>
#include <string_view>
#include <type_traits>
using namespace thps8::collector_orientation;
Identity identity() {
  Identity id;
  auto& p = id.parent;
  p.origin.identity = {1, 2, 3, 0x90000000, 0x90002000, 0x90004000,
                        0x82002A10, 0x5BD63B29, 0x82004FD0};
  p.origin.query_id = 4; p.origin.child_visit = 5; p.origin.object_visit = 6;
  p.origin.query = 0x900000C0; p.origin.cache = 0x90006000;
  p.core_entry = 7; p.body_token = 8; p.entry_sp = 0x70002000;
  id.callback_ordinal = 9; id.token = 10;
  return id;
}
Callback callback() {
  Callback c;
  c.ordinal = 9; c.caller = 0x8245E354; c.entry_sp = 0x70001000;
  c.record = 0x70002000; c.hit_address = c.entry_sp + 96;
  c.entered_target = thps8::collector_writer::kCallback;
  c.entry_ctr = 0xDEADBEEF; // Actual wrapper authority; CTR is opaque.
  c.before.vtable = thps8::collector_writer::kVtable;
  c.before.published_fraction = c.before.scratch_fraction = 0x3F800000;
  c.before.normal = {0x7FC12345, 0xFFFFFFFF, 0x80000000, 0xDEADBEEF};
  c.hit.normal = {0x80000000, 0x80000000, 0xBF800000, 0x80000000};
  c.hit.fraction = 0x3F000000; c.hit.opaque_id = 0xFFFFFFFF;
  return c;
}
Record started() {
  Record r;
  assert(r.Begin(identity(), callback(), {0x80001000, 2, 0x70003000, 0}, 1, 1));
  return r;
}
Snapshot changed() {
  auto s = callback().before;
  s.normal = callback().hit.normal; s.scratch_fraction = 0x3F000000;
  return s;
}
void finish(Record& r, const Snapshot& value) {
  r.Complete(); assert(r.After(identity(), value));
}
int main() {
  static_assert(std::is_trivially_copyable_v<Record>);
  static_assert(sizeof(Record) < 1024);
  const auto id = identity(); const auto cb = callback(); const auto s = changed();
  const Controls controls{0x1F80, 0x1F80, true};
  assert(ValidIdentity(id, cb));
  for (unsigned field = 0; field < 4; ++field) {
    auto bad = id;
    if (!field) bad.token = 0;
    if (field == 1) bad.callback_ordinal = UINT64_MAX;
    if (field == 2) ++bad.callback_ordinal;
    if (field == 3) bad.parent.body_token = 0;
    assert(!ValidIdentity(bad, cb));
  }
  auto negative = started();
  assert(negative.Scratch(id, s)); assert(negative.Type(id, 6, controls));
  assert(negative.Decision(id, {0xBFF0000000000000, 0, 8, controls}));
  finish(negative, s);
  assert(negative.Qualified(true) && negative.Less() && !negative.publication_seen);
  assert(negative.after.published_fraction != negative.after.scratch_fraction);
  assert(std::string_view(negative.Outcome(true)) == "orientation_comparison_observed");
  assert(!negative.Qualified(false));

  for (std::uint32_t cr : {1u, 2u, 4u}) { // Unordered/equal/greater all do not branch LT.
    auto positive = started(); assert(positive.Scratch(id, s)); assert(positive.Type(id, 6, controls));
    assert(positive.Decision(id, {0x7FF8000000000001, 0, cr, controls}));
    assert(positive.Published(id, s, 0xDEADBEEF)); finish(positive, s);
    assert(positive.Qualified(true) && !positive.Less()); // No arithmetic-domain censorship here.
  }
  auto impossible_raw = started(); assert(impossible_raw.Scratch(id, s));
  assert(impossible_raw.Type(id, 17, controls));
  assert(impossible_raw.Decision(id, {0, 0xFFFFFFFFFFFFFFFF, 0xFFFFFFFF, controls}));
  assert(impossible_raw.Published(id, s, 0)); finish(impossible_raw, s);
  assert(impossible_raw.Qualified(true) && impossible_raw.Less()); // Offline raw mismatch, not hidden.

  auto no_scratch = started(); finish(no_scratch, cb.before);
  assert(no_scratch.Qualified(true));
  assert(std::string_view(no_scratch.Outcome(true)) == "no_scratch_returned");
  auto other_type = started(); assert(other_type.Scratch(id, s));
  assert(other_type.Type(id, 24, controls)); assert(other_type.Published(id, s, 0)); finish(other_type, s);
  assert(other_type.Qualified(true));
  assert(std::string_view(other_type.Outcome(true)) == "non_orientation_type_returned");

  auto missing_type = started(); assert(missing_type.Scratch(id, s)); finish(missing_type, s);
  assert(!missing_type.Qualified(true));
  auto missing_decision = started(); assert(missing_decision.Scratch(id, s));
  assert(missing_decision.Type(id, 6, controls)); finish(missing_decision, s);
  assert(!missing_decision.Qualified(true));
  assert(std::string_view(missing_decision.Outcome(true)) == "missing_stage");
  auto missed_publication = started(); assert(missed_publication.Scratch(id, s));
  assert(missed_publication.Type(id, 6, controls));
  assert(missed_publication.Decision(id, {0x3FF0000000000000, 0, 4, controls}));
  finish(missed_publication, s);
  assert(missed_publication.Qualified(true)); // Publication outcome disagreement belongs to reporter.

  auto duplicate = started(); assert(duplicate.Scratch(id, s));
  assert(!duplicate.Scratch(id, cb.before) && duplicate.scratch == s);
  auto wrong_order = started(); assert(!wrong_order.Type(id, 6, controls));
  auto wrong_id = started(); auto other = id; ++other.parent.core_entry;
  assert(!wrong_id.Scratch(other, s));
  auto nested = started(); nested.Invalidate(true); nested.Complete();
  assert(!nested.After(id, s) && nested.normal_return && nested.nested);
  assert(!nested.Begin(id, cb, {}, 2, 2));
  auto unwind = started(); assert(unwind.Scratch(id, s));
  assert(std::string_view(unwind.Outcome(true)) == "callback_unwind");
  auto late = started(); finish(late, s); assert(!late.Scratch(id, s));
  auto duplicate_after = started(); finish(duplicate_after, s);
  assert(!duplicate_after.After(id, cb.before) && duplicate_after.after == s);
  auto unsampled = Record{}; assert(unsampled.Begin(id, cb, {}, 2, 0)); finish(unsampled, s);
  assert(!unsampled.Qualified(true));
  auto over_cap = Record{}; assert(!over_cap.Begin(id, cb, {}, 3, 129));
  Gate gate; const auto token = gate.Enter(); assert(gate.Matches(token));
  assert(!gate.Enter()); gate.Exit(); assert(!gate.Matches(token)); gate.Exit();
  Budget budget;
  for (unsigned i = 1; i <= 128; ++i) assert(budget.Next(1).publication == i);
  assert(!budget.Next(1).publication && budget.suppressed == 1);
  std::cout << "collector orientation value tests PASS\n";
}
