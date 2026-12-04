#include "query_consumption_census.h"
#include <cassert>
#include <iostream>
#include <string_view>
#include <type_traits>

using namespace thps8::query_consumption;
Identity identity() {
  Identity id;
  id.origin.identity = {1, 2, 3, 0x90000000, 0x90002000, 0x90004000,
                        0x82002A10, 0x5BD63B29, 0x82004FD0};
  id.origin.query_id = 4; id.origin.child_visit = 5; id.origin.object_visit = 6;
  id.origin.query = 0x900000C0; id.origin.cache = 0x90006000;
  id.core_entry = 7; id.body_token = 8; id.entry_sp = 0x70002000;
  return id;
}
Collector collector() {
  Collector c;
  c.normal = {0x7FC12345, 0xFFFFFFFF, 0x80000000, 0xDEADBEEF};
  c.context = 0x7000A000;
  c.published_fraction = 0x3F000000; c.scratch_fraction = 0x3E800000;
  c.controls = {0x1F80, 0x1F80, true};
  c.scalar_one_f64 = 0x3FF0000000000000;
  return c;
}
Final result() {
  Final f;
  f.normal = {0x7FC99999, 0xFFFFFFFF, 0x80000001, 0xDEADBEEF};
  f.fraction = 0x7FC12345; f.fraction_mirror = 0xFFFFFFFF;
  f.hit = 7; f.result = 9; // Deliberate raw anomalies, not admission failures.
  f.controls = {0x9FE0, 0x9FC0, true};
  return f;
}
int main() {
  static_assert(std::is_trivially_copyable_v<Record>);
  static_assert(sizeof(Record) < 512);
  const auto id = identity();
  const auto c = collector();
  const auto f = result();
  assert(ValidIdentity(id));
  for (unsigned field = 0; field < 7; ++field) {
    auto bad = id;
    if (field == 0) bad.body_token = UINT64_MAX;
    if (field == 1) bad.core_entry = 0;
    if (field == 2) bad.origin.query_id = UINT64_MAX;
    if (field == 3) bad.origin.cache = 0xFFFFFFFC;
    if (field == 4) bad.entry_sp = 1568;
    if (field == 5) bad.entry_sp += 4;
    if (field == 6) bad.origin.query += 16;
    assert(!ValidIdentity(bad));
  }
  auto max_sp = id; max_sp.entry_sp = 0xFFFFFFF0;
  assert(ValidIdentity(max_sp)); // Only the allocated frame BELOW entry is read.
  assert(EntryMatches(id, kReturnLr, id.entry_sp, id.origin.query, 1, 0, 0,
                      id.origin.query, id.origin.identity.component));
  assert(!EntryMatches(id, kReturnLr, id.entry_sp, id.origin.query, 1, 1, 0,
                       id.origin.query, id.origin.identity.component));
  assert(!EntryMatches(id, kReturnLr, id.entry_sp, id.origin.query, 0, 0, 0,
                       id.origin.query, id.origin.identity.component));
  assert(ConsumedMatches(id, 0x8221B6D4, id.entry_sp - 1568, id.origin.query, id.origin.cache));
  assert(!ConsumedMatches(id, 0x8221B6D8, id.entry_sp - 1568, id.origin.query, id.origin.cache));
  assert(!ConsumedMatches(id, 0x8221B6D4, id.entry_sp, id.origin.query, id.origin.cache));
  assert(!ConsumedMatches(id, 0x8221B6D4, id.entry_sp - 1568, id.origin.query, 0));
  assert(ReturnMatches(id, kReturnLr, id.entry_sp, id.origin.query, id.origin.identity.component));
  assert(!ReturnMatches(id, 0x820E50B8, id.entry_sp, id.origin.query, id.origin.identity.component));

  Record r;
  assert(r.Begin(id, 1, 1) && r.CaptureCollector(id, c));
  assert(!r.QualifiedPair(true));
  r.Complete();
  assert(r.CaptureFinal(id, f));
  assert(r.QualifiedPair(true) && r.QualifiedFreshHit(true));
  assert(!r.QualifiedPair(false));
  assert(r.final == f && r.collector == c); // No FP decoding/equality censorship.
  assert(std::string_view(r.Outcome(true)) == "fresh_hit");
  r.Invalidate();
  assert(r.normal_return && r.final_seen && r.consumed_seen && !r.QualifiedPair(true));

  Record miss;
  auto empty = c; empty.context = 0;
  assert(miss.Begin(id, 2, 2) && miss.CaptureCollector(id, empty));
  miss.Complete(); assert(miss.CaptureFinal(id, f));
  assert(miss.QualifiedPair(true) && !miss.QualifiedFreshHit(true));
  assert(std::string_view(miss.Outcome(true)) == "miss_stale_surface");
  assert(miss.final.normal == f.normal); // Stale/uninitialized-looking bits kept.

  Record absent;
  assert(absent.Begin(id, 3, 3)); absent.Complete();
  assert(absent.CaptureFinal(id, f) && !absent.QualifiedPair(true));
  assert(std::string_view(absent.Outcome(true)) == "cached_route_unobserved");
  Record missing_final;
  assert(missing_final.Begin(id, 4, 4) && missing_final.CaptureCollector(id, c));
  missing_final.Complete();
  assert(std::string_view(missing_final.Outcome(true)) == "missing_final");
  Record unwind;
  assert(unwind.Begin(id, 5, 5) && unwind.CaptureCollector(id, c));
  assert(std::string_view(unwind.Outcome(true)) == "unwind");
  unwind.Invalidate(true);
  assert(std::string_view(unwind.Outcome(true)) == "nested");
  assert(!unwind.Begin(id, 6, 6)); // No revival or record reuse.

  Record duplicate;
  assert(duplicate.Begin(id, 6, 6) && duplicate.CaptureCollector(id, c));
  assert(!duplicate.CaptureCollector(id, empty) && duplicate.collector == c);
  duplicate.Complete(); assert(duplicate.normal_return);
  Record duplicate_final;
  assert(duplicate_final.Begin(id, 7, 7) && duplicate_final.CaptureCollector(id, c));
  duplicate_final.Complete(); assert(duplicate_final.CaptureFinal(id, f));
  auto changed_final = f; changed_final.result = 0;
  assert(!duplicate_final.CaptureFinal(id, changed_final) && duplicate_final.final == f);
  assert(!duplicate_final.QualifiedPair(true));
  Record early;
  assert(early.Begin(id, 8, 8)); assert(!early.CaptureFinal(id, f));
  assert(!early.CaptureCollector(id, c));
  Record wrong;
  auto other = id; ++other.origin.object_visit;
  assert(wrong.Begin(id, 9, 9));
  assert(!wrong.CaptureCollector(other, c) && wrong.consumed_seen);
  wrong.Complete(); assert(wrong.normal_return && wrong.invalidated);
  Record wrong_final;
  assert(wrong_final.Begin(id, 10, 10) && wrong_final.CaptureCollector(id, c));
  wrong_final.Complete();
  assert(!wrong_final.CaptureFinal(other, f) && wrong_final.final_seen);
  Record double_return;
  assert(double_return.Begin(id, 11, 11)); double_return.Complete(); double_return.Complete();
  assert(double_return.invalidated && double_return.normal_return);
  Record unsampled;
  assert(unsampled.Begin(id, 12, 0) && unsampled.CaptureCollector(id, c));
  unsampled.Complete(); assert(unsampled.CaptureFinal(id, f));
  assert(!unsampled.QualifiedPair(true));
  Record over_cap; assert(!over_cap.Begin(id, 13, 129));

  Gate gate;
  const auto token = gate.Enter(); assert(gate.Matches(token));
  assert(!gate.Enter()); gate.Exit(); assert(!gate.Matches(token)); gate.Exit();
  const auto next = gate.Enter(); assert(next > token && gate.Matches(next)); gate.Exit();
  gate.generation = UINT64_MAX - 1;
  assert(!gate.Enter() && gate.saturated); gate.Exit();
  Budget budget;
  for (unsigned i = 1; i <= 8; ++i) assert(budget.Next(256).publication == i);
  for (unsigned i = 9; i < 256; ++i) assert(!budget.Next(256).publication);
  assert(budget.Next(256).publication == 9);
  assert(budget.admitted == 256 && budget.selected == 9 && budget.skipped == 247);
  Budget full;
  for (unsigned i = 1; i <= kLimit; ++i) assert(full.Next(1).publication == i);
  assert(!full.Next(1).publication && full.reserved == 128 && full.suppressed == 1);
  const auto old = full.admitted;
  assert(!full.Next(0).invocation && !full.Next(1025).invocation && full.admitted == old);
  full.admitted = UINT64_MAX - 1; assert(!full.Next(1).invocation && full.saturated);
  std::cout << "query consumption value-only contracts: pass\n";
}
