#include "task_dispatch_census.h"
#include <cassert>
#include <cstdint>

namespace td = thps8::task_dispatch;
namespace {
td::Identity Id(std::uint32_t list = 1) {
  return {0x12340, 7, 9, 1, 0x90000000,
      0x90000000u + (list == 1 ? 124u : 4u),
      list == 1 ? 0x8222A9E0u : 0x8222AACCu, 0x10000, list};
}
td::Record Started() {
  td::Record r;
  assert(r.Begin(Id(), 1, {0x1F80, 0x9FC0}));
  assert(r.EnterTraversal(0x10000 - 96, 0x20000, 4, 0, 12));
  return r;
}
td::Selection Selected(std::uint32_t target = 0x82141998) {
  td::Selection s;
  s.task = 0x30000; s.vtable = 0x8201D1A8; s.target = target;
  s.loaded_slot = target; s.callback = target == 0x82141998 ? 0x82223D50 : 0;
  s.kind = td::Kind(target); s.mask = 4; s.epoch = s.task_epoch = 13;
  s.next_task = 0x40000; s.readable = true; s.controls = {0x9FC0, 0x9FC0};
  return s;
}
void Finish(td::Record& r) {
  r.EndTraversal(true, 13, 0); r.Complete({0x1F80, 0x1F80});
}
void IdentityTests() {
  assert(td::Valid(Id())); assert(td::Valid(Id(2)));
  assert(td::ListIndex(0x8222A9E0) == 1 && td::ListIndex(0x8222AACC) == 2);
  assert(td::ListIndex(0x18222AACCull) == 0 && td::ListIndex(0) == 0);
  for (unsigned field = 0; field < 9; ++field) {
    auto id = Id();
    switch (field) {
      case 0: id.thread = 0; break;
      case 1: id.iteration = UINT64_MAX; break;
      case 2: id.ticket = 0; break;
      case 3: id.visit = 0; break;
      case 4: id.main = UINT32_MAX - 100; break;
      case 5: id.list += 4; break;
      case 6: id.caller = 0x821F0890; break;
      case 7: id.entry_sp = 240; break;
      case 8: id.list_index = 3; break;
    }
    assert(!td::Valid(id));
  }
  assert(!td::Range(0, 4)); assert(!td::Range(4, 0));
  assert(!td::Range(4, 4, 3)); assert(!td::Range(UINT32_MAX - 1, 4, 1));
  assert(td::Range(UINT32_MAX - 3, 4));
}
void BudgetTests() {
  td::Budget b;
  for (unsigned i = 1; i <= 8; ++i) assert(b.Next(120) == i);
  for (unsigned i = 9; i < 120; ++i) assert(b.Next(120) == 0);
  assert(b.Next(120) == 9 && b.visits == 120 && b.skipped == 111);
  td::Budget first, second;
  for (unsigned i = 1; i <= td::kWindowLimit; ++i) {
    assert(first.Next(1) == i); assert(second.Next(1) == i);
  }
  assert(first.Next(1) == 0 && first.suppressed == 1 && first.reserved == 32);
  first.reserved = 100; assert(first.Next(1) == 0);
  td::Budget invalid; assert(!invalid.Next(0) && invalid.saturated && !invalid.visits);
  td::Budget large; assert(!large.Next(1025) && large.saturated);
  td::Budget exhausted; exhausted.visits = UINT64_MAX - 1;
  assert(!exhausted.Next(1) && exhausted.saturated && exhausted.visits == UINT64_MAX - 1);
  std::uint64_t sum = 2; bool saturated = false;
  td::Add(sum, 5, saturated); assert(sum == 7 && !saturated);
  td::Add(sum, UINT64_MAX, saturated); assert(sum == UINT64_MAX && saturated);
  td::Inc(sum, saturated); assert(sum == UINT64_MAX);
}
void EmptyAndNormalTests() {
  auto empty = Started(); Finish(empty);
  assert(empty.Qualified(true) && !empty.Qualified(false));
  assert(empty.selected == 0 && empty.stored == 0);
  auto disabled = Started(); disabled.owner_disabled = 1; Finish(disabled);
  assert(disabled.Qualified(true)); // No selected call is a valid observation.
  auto r = Started();
  assert(r.Seam(0x10000 - 240, 0x20000, 4));
  assert(!r.Seam(0x10000 - 96, 0x20000, 4));
  assert(!r.Seam(0x10000 - 240, 0x20004, 4));
  assert(!r.Seam(0x10000 - 240, 0x20000, 8));
  r.Select(Selected()); assert(r.pending && r.selected == 1 && r.stored == 1);
  assert(r.Returned(0x40000, 0, 13, {0x1F80, 0x1F80})); Finish(r);
  assert(r.Qualified(true) && r.returned == 1 && r.unwind == 0);
  assert(r.events[0].returned && r.events[0].ordinal == 1);
  assert(r.events[0].selected.task == 0x30000 && r.events[0].return_next == 0x40000);
}
void RawAndUnknownTests() {
  auto r = Started(); auto s = Selected(0x82300000);
  assert(s.kind == td::CallbackKind::Unknown && s.callback == 0);
  s.loaded_slot = 0; s.task_disabled = 7; s.task_epoch = 0; s.task_mask = s.mask;
  r.Select(s); assert(r.Returned(0, 255, 0xFFFFFFFF, {0, 0xFFFFFFFF})); Finish(r);
  assert(r.Qualified(true) && r.unknown_targets == 1 && r.restart_requests == 1);
  assert(r.events[0].selected.loaded_slot == 0 && r.events[0].selected.task_disabled == 7);
  assert(r.events[0].after.guest == UINT32_MAX); // FP words are opaque metadata.
  assert(td::Kind(0x822DE9E8) == td::CallbackKind::Offset36);
  assert(td::Kind(0x82141998) == td::CallbackKind::Offset24);
  auto unreadable = Started(); s.readable = false;
  unreadable.Select(s); assert(unreadable.Returned(0, 0, 13, {})); Finish(unreadable);
  assert(!unreadable.Qualified(true) && unreadable.unreadable == 1 && unreadable.returned == 1);
}
void RepeatAndCapacityTests() {
  auto r = Started();
  for (unsigned i = 0; i < 3; ++i) {
    r.Select(Selected()); assert(r.Returned(0x40000, i == 0 ? 1 : 0, 13, {}));
  }
  Finish(r);
  assert(r.Qualified(true) && r.stored == 3 && r.restart_requests == 1);
  for (unsigned i = 0; i < 3; ++i) {
    assert(r.events[i].ordinal == i + 1 && r.events[i].selected.task == 0x30000);
  }
  auto full = Started();
  for (unsigned i = 0; i < td::kEventLimit + 3; ++i) {
    full.Select(Selected()); assert(full.Returned(0, i == 258 ? 1 : 0, 13, {}));
  }
  Finish(full);
  assert(!full.Qualified(true) && full.stored == 256 && full.lost_events == 3);
  assert(full.selected == 259 && full.returned == 259 && full.unwind == 0);
  assert(full.restart_requests == 1 && full.events[255].ordinal == 256);
  auto corrupt = Started(); corrupt.stored = 257; corrupt.Select(Selected());
  assert(corrupt.lost_events == 1 && corrupt.invalidated);
}
void LossAndNoRevivalTests() {
  auto unwind = Started(); unwind.Select(Selected()); unwind.EndTraversal(false, 0, 0);
  assert(unwind.unwind == 1 && !unwind.pending && !unwind.Qualified(true));
  assert(unwind.selected == unwind.returned + unwind.unwind);
  auto missing = Started(); missing.Select(Selected()); Finish(missing);
  assert(missing.list_normal && missing.unwind == 1 && !missing.Qualified(true));
  auto duplicate = Started(); duplicate.Select(Selected()); duplicate.Select(Selected());
  assert(duplicate.nested == 1 && duplicate.unwind == 1 && duplicate.pending);
  assert(duplicate.Returned(0, 0, 13, {})); Finish(duplicate);
  assert(duplicate.selected == duplicate.returned + duplicate.unwind && !duplicate.Qualified(true));
  auto orphan = Started(); assert(!orphan.Returned(0, 0, 13, {})); Finish(orphan);
  assert(!orphan.Qualified(true));
  auto rejected_seam = Started(); rejected_seam.Select(Selected());
  rejected_seam.RetirePending(); rejected_seam.Invalidate();
  assert(!rejected_seam.Returned(0, 0, 13, {}));
  assert(!rejected_seam.events[0].returned && rejected_seam.unwind == 1);
  rejected_seam.Select(Selected()); assert(rejected_seam.Returned(0, 0, 13, {}));
  Finish(rejected_seam);
  assert(!rejected_seam.events[0].returned && rejected_seam.events[1].returned);
  assert(!rejected_seam.Qualified(true));
  auto nested = Started(); nested.Invalidate(true);
  nested.Select(Selected()); assert(nested.Returned(0, 0, 13, {})); Finish(nested);
  assert(nested.nested == 1 && nested.list_normal && !nested.Qualified(true));
  auto late = Started(); Finish(late); late.Select(Selected());
  assert(late.invalidated && late.selected == 0 && !late.Qualified(true));
  auto repeat = Started(); Finish(repeat); repeat.Complete({}); assert(repeat.invalidated);
  td::Record retired; retired.Invalidate(); assert(retired.Begin(Id(), 1, {}));
  assert(retired.invalidated && !retired.Qualified(true));
  auto two = Started(); assert(!two.EnterTraversal(0xFFA0, 0x20000, 4, 0, 13));
  assert(two.nested && two.invalidated);
}
td::Record InputStarted() {
  td::Record r;
  assert(r.Begin(Id(2), 1, {}));
  assert(r.EnterTraversal(0x10000 - 96, 0x20000, 4, 0, 12));
  auto s = Selected(); s.callback = 0x82229C18; s.input_owner = 0x50000;
  r.Select(s);
  // The local input fixture can disappear/change after selection. The model
  // retains only the value copy; it never follows the receiver address.
  s.task = s.input_owner = s.callback = 0;
  assert(r.events[0].selected.input_owner == 0x50000);
  return r;
}
td::Delegate Delegation(unsigned channel = 0) {
  td::Delegate d;
  d.parent_ordinal = 1; d.channel = channel;
  d.caller = channel & 1 ? 0x8222A3DC : 0x8222A6B8;
  d.channel_state = 0x50004 + 152 * channel; d.list = d.channel_state + 4;
  d.entry_sp = 0x10000 - 496; d.inner = 0x60000 + 64 * channel;
  d.mask = 0; d.before = {0x1F80, 0x9FC0}; return d;
}
void CompleteDelegate(td::Record& r, td::Delegate& d, bool live = true) {
  d.traversal_seen = d.traversal_normal = true; d.traversal_sp = d.entry_sp - 96;
  r.UpdateDelegate(d); r.EndDelegate(d, true, live, {0x1F80, 0x1F80});
}
void CertifiedDelegateTests() {
  auto r = InputStarted();
  for (unsigned channel = 0; channel < 4; ++channel) {
    auto d = Delegation(channel); assert(r.BeginDelegate(d));
    assert(r.active_delegate == channel + 1 && r.pending && r.returned == 0);
    assert(r.DelegateActive(d)); CompleteDelegate(r, d);
    assert(r.pending && r.returned == 0 && !r.Qualified(true));
  }
  assert(r.nested == 4 && r.unknown_nested == 0 && r.delegates == 4 && r.delegate_returns == 4);
  assert(r.events[0].delegate_mask == 15 && r.delegate_stored == 4);
  assert(r.Returned(0, 0, 13, {})); Finish(r);
  assert(r.Qualified(true));
  for (unsigned i = 0; i < 4; ++i) {
    const auto& d = r.delegate_events[i];
    assert(d.ordinal == i + 1 && d.parent_ordinal == 1 && d.channel == i);
    assert(d.normal && d.traversal_seen && d.traversal_normal && !d.invalidated);
  }
  auto skipped_channels = InputStarted(); auto d = Delegation(3);
  assert(skipped_channels.BeginDelegate(d)); CompleteDelegate(skipped_channels, d);
  assert(skipped_channels.Returned(0, 0, 13, {})); Finish(skipped_channels);
  assert(skipped_channels.Qualified(true) && skipped_channels.events[0].delegate_mask == 8);
}
void DelegateHostileGeometryTests() {
  for (unsigned field = 0; field < 14; ++field) {
    auto r = InputStarted(); auto d = Delegation();
    switch (field) {
      case 0: d.parent_ordinal = 2; break;
      case 1: d.channel = 4; break;
      case 2: d.caller = 0x8222AACC; break;
      case 3: d.channel_state += 4; break;
      case 4: d.list += 4; break;
      case 5: d.entry_sp -= 16; break;
      case 6: d.inner = r.owner; break;
      case 7: d.inner = UINT32_MAX - 3; break;
      case 8: r.events[0].selected.input_owner = 0; break;
      case 9: r.events[0].selected.callback = 0x82223D50; break;
      case 10: r.events[0].selected.target = 0x822DE9E8; break;
      case 11: r.events[0].selected.readable = false; break;
      case 12: r.identity.list_index = 1; break;
      case 13: r.identity.entry_sp = 736; break;
    }
    assert(!r.BeginDelegate(d));
    assert(r.invalidated && r.unknown_nested == 1 && r.nested == 1 && r.delegates == 0);
  }
  auto repeat = InputStarted(); auto d = Delegation(2);
  assert(repeat.BeginDelegate(d)); CompleteDelegate(repeat, d);
  auto again = Delegation(2); assert(!repeat.BeginDelegate(again));
  assert(repeat.unknown_nested == 1 && repeat.delegates == 1);
  auto reverse = InputStarted(); d = Delegation(2);
  assert(reverse.BeginDelegate(d)); CompleteDelegate(reverse, d);
  auto earlier = Delegation(1); assert(!reverse.BeginDelegate(earlier));
}
void DelegateLifetimeTests() {
  auto deeper = InputStarted(); auto d = Delegation();
  assert(deeper.BeginDelegate(d)); auto child = Delegation(1);
  assert(!deeper.BeginDelegate(child)); CompleteDelegate(deeper, d);
  assert(deeper.Returned(0, 0, 13, {})); Finish(deeper);
  assert(!deeper.Qualified(true) && deeper.unknown_nested == 1 && deeper.delegate_returns == 1);

  auto unwind = InputStarted(); d = Delegation(); assert(unwind.BeginDelegate(d));
  unwind.EndDelegate(d, false, false, {0x9FC0, 0});
  assert(unwind.delegate_unwind == 1 && unwind.delegate_returns == 0 && unwind.pending);
  assert(unwind.Returned(0, 0, 13, {})); Finish(unwind);
  assert(!unwind.Qualified(true) && unwind.delegate_events[0].invalidated);

  auto missing_traversal = InputStarted(); d = Delegation(); assert(missing_traversal.BeginDelegate(d));
  missing_traversal.EndDelegate(d, true, true, {});
  assert(missing_traversal.delegate_returns == 1 && missing_traversal.invalidated);
  assert(missing_traversal.delegate_events[0].normal && !missing_traversal.delegate_events[0].traversal_normal);

  auto stale = InputStarted(); d = Delegation(); assert(stale.BeginDelegate(d));
  CompleteDelegate(stale, d, false); // Full runtime certificate no longer matches.
  auto fresh = Delegation(1); assert(!stale.BeginDelegate(fresh));
  assert(stale.invalidated && stale.delegate_returns == 1 && stale.unknown_nested == 1);

  auto lost_parent = InputStarted(); d = Delegation(); assert(lost_parent.BeginDelegate(d));
  lost_parent.RetirePending(); CompleteDelegate(lost_parent, d);
  assert(lost_parent.invalidated && !lost_parent.Returned(0, 0, 13, {}));
  assert(!lost_parent.events[0].returned && lost_parent.unwind == 1);

  auto early_outer = InputStarted(); d = Delegation(); assert(early_outer.BeginDelegate(d));
  assert(!early_outer.Returned(0, 0, 13, {})); CompleteDelegate(early_outer, d);
  assert(early_outer.invalidated && !early_outer.events[0].returned);

  auto duplicate_end = InputStarted(); d = Delegation(); assert(duplicate_end.BeginDelegate(d));
  CompleteDelegate(duplicate_end, d); CompleteDelegate(duplicate_end, d);
  assert(duplicate_end.invalidated && duplicate_end.delegate_returns == 1);
}
void DelegateCapacityTests() {
  auto r = InputStarted();
  for (unsigned parent = 1; parent <= 17; ++parent) {
    if (parent > 1) {
      auto s = Selected(); s.callback = 0x82229C18; s.input_owner = 0x50000; r.Select(s);
    }
    for (unsigned channel = 0; channel < 4; ++channel) {
      auto d = Delegation(channel); d.parent_ordinal = parent;
      if (r.delegates < 65) { assert(r.BeginDelegate(d)); CompleteDelegate(r, d); }
      else assert(!r.BeginDelegate(d));
    }
    assert(r.Returned(0, 0, 13, {}));
  }
  Finish(r);
  assert(r.delegate_stored == 64 && r.delegates == 65 && r.delegate_lost == 1);
  assert(r.delegate_returns == 65 && r.unknown_nested == 3 && r.nested == 68);
  assert(r.events[16].delegate_mask == 1 && !r.Qualified(true));
  auto unretained = InputStarted(); unretained.pending_slot = td::kEventLimit;
  auto d = Delegation(); assert(!unretained.BeginDelegate(d) && !unretained.delegates);
}
} // namespace
int main() {
  IdentityTests(); BudgetTests(); EmptyAndNormalTests(); RawAndUnknownTests();
  RepeatAndCapacityTests(); LossAndNoRevivalTests();
  CertifiedDelegateTests(); DelegateHostileGeometryTests(); DelegateLifetimeTests(); DelegateCapacityTests();
}
