#include "main_owner_callback_census.h"
#include <cstdlib>
#include <iostream>
#include <type_traits>

namespace {
using namespace thps8::main_owner_callback;
constexpr std::uint32_t kOwner = 0x91000000, kChild = 0x92000000, kPeer = 0x92002000;
constexpr Controls kEntry{0x1FA0, 0x1FA0}, kReturn{0x1F80, 0x1F80};
void Check(bool value, const char* reason) {
  if (!value) { std::cerr << "main_owner_callback_census: " << reason << '\n'; std::exit(1); }
}
SelectionCertificate Selection(std::uint64_t ordinal = 1, std::uint32_t callback = kDispatch) {
  SelectionCertificate c;
  c.origin = {1, 1, 1, 1, 0x90000000, 0x90000004, 0x8222AACC, 0x94001000, 2};
  c.publication = 1; c.ordinal = ordinal; c.current = true;
  auto& s = c.selected;
  s.task = 0x93000000 + static_cast<std::uint32_t>(ordinal)*32;
  s.vtable = 0x8201D1A8; s.target = s.loaded_slot = 0x82141998;
  s.callback = callback; s.kind = thps8::task_dispatch::CallbackKind::Offset24;
  s.readable = true; s.epoch = s.task_epoch = 2;
  return c;
}
OwnerSnapshot Owner(const SelectionCertificate& c) {
  return {kOwner, 0x82011BE8, c.selected.task, kChild + 4300, 1000, true};
}
ChildSnapshot Child() {
  ChildSnapshot c;
  c.address = kChild; c.owner = kOwner; c.flags = 1; c.readable = true;
  c.input = {0x95000000, 0x95000010};
  c.peers[0] = {kPeer, kOwner + 0x10000, {0x95001000, 0x95001008}, true};
  return c;
}
Token Begin(Census& c, SelectionCertificate s = Selection()) {
  return c.Begin(s, s.selected.callback, s.selected.task, Owner(s),
                 s.origin.entry_sp - 240, 0x821F0440, kEntry);
}
void Target(Census& c, Token t) {
  Check(c.Target(t, 0x822367E8, kOwner, 0x822FCC98, kEntry), "exact tail witness");
}
ChildToken Enter(Census& c, Token t, ChildSnapshot child = Child()) {
  return c.BeginChild(t, 0x82237AF4, Selection().origin.entry_sp - 352, child, kEntry);
}
void Finish(Census& c, Token t, SelectionCertificate s = Selection(), bool normal = true) {
  Check(c.Finish(t, s, normal, kReturn), "literal outer completion accepted once");
}

void ExactOwnerChildAndControls() {
  Census c; const auto t = Begin(c); Check(bool(t), "selected task owns observation");
  Check(!c.record().CompleteObservation(), "entry is not completion"); Target(c, t);
  const auto child = Enter(c, t); Check(bool(child), "exact child seam");
  Check(c.EndChild(child, true, kReturn, 0xABCDEF00), "normal child return with low-byte stop");
  Check(c.Finish(t, Selection(), true, kReturn, 0), "normal outer return can be false");
  const auto& r = c.record(); const auto& e = r.children[0];
  Check(r.CompleteObservation() && r.child_entries == 1 && r.child_returns == 1,
        "one observed child invocation counted once");
  Check(e.owner_equal && e.peer_cross_owner[0] && r.cross_owner_peers == 1 &&
        e.input_bytes == 16 && e.peer_bytes[0] == 8, "copied owner equality and numeric buffer differences");
  Check(e.result == 0xABCDEF00 && r.result == 0,
        "raw results preserved; complete observation is not successful full traversal");
  Check(r.entry_controls == kEntry && r.return_controls == kReturn &&
        e.entry_controls == kEntry && e.return_controls == kReturn,
        "all exact control words retained without inferring observer mutation");
  Check(!c.EndChild(child, true, kReturn) && c.counters().normal_returns == 1,
        "late child completion cannot increment a return");
}

void CertificateAndGeometryAdmission() {
  for (unsigned mutation = 0; mutation < 16; ++mutation) {
    Census c; auto s = Selection(); auto sp = s.origin.entry_sp - 240;
    auto lr = 0x821F0440u; auto task = s.selected.task; auto callback = s.selected.callback;
    switch (mutation) {
      case 0: s.current = false; break;
      case 1: s.origin.list_index = 1; break;
      case 2: s.selected.readable = false; break;
      case 3: s.selected.target = 0x822DE9E8; break;
      case 4: s.selected.loaded_slot = 0; break;
      case 5: s.selected.task_disabled = 1; break;
      case 6: s.selected.task_epoch = 3; break;
      case 7: s.selected.mask = s.selected.task_mask = 4; break;
      case 8: s.ordinal = 0; break;
      case 9: s.publication = 33; break;
      case 10: s.origin.thread = 0; break;
      case 11: s.origin.entry_sp = 128; break;
      case 12: ++sp; break;
      case 13: lr = 0x82237AF4; break;
      case 14: task += 32; break;
      case 15: callback = kStatistics; break;
    }
    Check(!c.Begin(s, callback, task, Owner(s), sp, lr, kEntry), "bad selection or register geometry rejected");
    Check(c.counters().reserved == 0 && c.counters().rejected == 1, "rejection cannot reserve success");
  }
  auto s = Selection(); s.selected.mask = 4; s.selected.task_mask = 8;
  Census admitted; Check(bool(Begin(admitted, s)), "retail nonintersecting masks admitted");
}

void MissingTargetsUnknownOwnersAndBinding() {
  Census missing; auto t = Begin(missing); Finish(missing, t);
  Check(!missing.record().CompleteObservation(), "outer return cannot replace missing virtual seam");
  Census unknown; auto s = Selection(); auto owner = Owner(s); owner.vtable = 0x82011000;
  t = unknown.Begin(s, kDispatch, s.selected.task, owner, s.origin.entry_sp - 240, 0x821F0440, kEntry);
  Target(unknown, t); Finish(unknown, t);
  Check(unknown.record().unknown_targets == 1 && !unknown.record().CompleteObservation(),
        "source-unclosed owner virtual retains unknown even with familiar target");
  Census binding; owner = Owner(s); owner.task_field += 32;
  t = binding.Begin(s, kDispatch, s.selected.task, owner, s.origin.entry_sp - 240, 0x821F0440, kEntry);
  Target(binding, t); Finish(binding, t);
  Check(binding.record().identity_loss == 1 && !binding.record().CompleteObservation(),
        "owner task-field mismatch is retained but never qualified");
  Census statistics; s = Selection(1, kStatistics); t = Begin(statistics, s); Finish(statistics, t, s);
  Check(statistics.record().CompleteObservation() && !statistics.record().target_seen &&
        !statistics.record().child_entries, "statistics owner binding does not claim child-hook coverage");
}

void ChildLossAliasingAndNumericWrap() {
  Census c; auto t = Begin(c); Target(c, t); auto value = Child();
  value.peers[1] = value.peers[0]; value.input = {0xFFFFFFF0, 0x10};
  value.peers[0].outgoing = value.peers[1].outgoing = {100, 90};
  auto child = Enter(c, t, value); Check(c.EndChild(child, true, kReturn), "aliased peer child returns");
  child = Enter(c, t, value); Check(c.EndChild(child, true, kReturn), "repeated numeric child returns");
  Finish(c, t); const auto& e = c.record().children[1];
  Check(c.record().CompleteObservation() && e.repeated_child && e.peer_alias && c.record().aliases == 2,
        "numeric aliases are observations, not disjointness or lifetime claims");
  Check(e.input_bytes == 32 && e.input_positive && e.peer_bytes[0] == UINT32_MAX - 9 && !e.peer_positive[0],
        "u32 wrap and signed nonpositive source difference are retained without payload reads");
  for (unsigned mutation = 0; mutation < 3; ++mutation) {
    Census bad; t = Begin(bad); Target(bad, t); value = Child();
    if (mutation == 0) value.owner += 0x10000;
    if (mutation == 1) value.readable = false;
    if (mutation == 2) value.peers[0].readable = false;
    child = Enter(bad, t, value); Check(bool(child), "bad copied child is retained");
    Check(bad.EndChild(child, true, kReturn), "literal return survives invalid snapshot"); Finish(bad, t);
    Check(!bad.record().CompleteObservation(), "unreadable or wrong owner cannot qualify");
  }
}

void NestedMissingAndUnwind() {
  Census nested; auto t = Begin(nested); Target(nested, t);
  Check(!Begin(nested, Selection(2)), "nested owner entry cannot borrow parent token");
  Finish(nested, t); Check(nested.record().nested == 1 && !nested.record().CompleteObservation(), "nested loss sticky");
  Census children; t = Begin(children); Target(children, t); const auto first = Enter(children, t);
  Check(!Enter(children, t) && !children.EndChild(first, true, kReturn), "nested child retires parent child token");
  Finish(children, t); Check(children.record().child_missing == 1 && !children.record().CompleteObservation(), "nested child missing return retained");
  Census missing; t = Begin(missing); Target(missing, t); Enter(missing, t); Finish(missing, t);
  Check(missing.record().child_missing == 1 && !missing.record().CompleteObservation(), "outer return cannot synthesize child return");
  Census unwind; t = Begin(unwind); Target(unwind, t); auto child = Enter(unwind, t);
  Check(unwind.EndChild(child, false, kReturn), "child unwind retires scope"); Finish(unwind, t, Selection(), false);
  Check(unwind.record().child_unwinds == 1 && unwind.counters().unwinds == 1 &&
        !unwind.record().normal_return && !unwind.record().CompleteObservation(), "unwinds stay separate from normal returns");
}

void GenerationAndSelectionRetirement() {
  Census c; auto s = Selection(); const auto first = Begin(c, s); Target(c, first); Finish(c, first, s);
  Check(!Begin(c, s), "same pending selection cannot be sampled twice");
  s = Selection(2); const auto second = Begin(c, s); Check(second.generation > first.generation, "fresh scope generation");
  Check(!c.Target(first, 0x822367E8, kOwner, 0x822FCC98, kEntry), "stale generation cannot target new scope");
  Target(c, second); Finish(c, second, s); Check(!c.record().CompleteObservation(), "stale seam poisons active record");
  Check(!Begin(c, Selection(1)), "older selection cannot reappear after intervening selection");
  Census lost; auto token = Begin(lost); Target(lost, token); auto live = Selection(); live.current = false;
  Finish(lost, token, live); Check(lost.record().identity_loss == 1 && !lost.record().CompleteObservation(), "lost live certificate fails closed without guest reread");
}

void BoundedCapacityAndInvalidLimits() {
  Census child_limit({128, 1, UINT64_MAX - 1}); auto t = Begin(child_limit); Target(child_limit, t);
  auto child = Enter(child_limit, t); Check(child_limit.EndChild(child, true, kReturn), "first child fits");
  Check(!Enter(child_limit, t), "child capacity bounded"); Finish(child_limit, t);
  Check(child_limit.record().stored == 1 && child_limit.record().child_lost == 1 &&
        !child_limit.record().CompleteObservation(), "capacity loss is not an empty child list");
  Census records({1, 64, UINT64_MAX - 1}); t = Begin(records); Target(records, t); Finish(records, t);
  Check(!Begin(records, Selection(2)) && records.counters().suppressed == 1, "record budget explicit suppression");
  Census generations({128, 64, 1}); t = Begin(generations); Target(generations, t); Finish(generations, t);
  Check(!Begin(generations, Selection(2)) && generations.poisoned(), "generation exhaustion cannot wrap to an old token");
  for (auto limits : {Limits{0,64,1}, Limits{129,64,1}, Limits{1,0,1}, Limits{1,65,1}, Limits{1,1,0}, Limits{1,1,UINT64_MAX}}) {
    Census invalid(limits); Check(invalid.poisoned() && !Begin(invalid), "invalid capacity fails closed");
  }
  Census stride; auto s = Selection();
  Check(!stride.Begin(s,kDispatch,s.selected.task,Owner(s),s.origin.entry_sp-240,0x821F0440,kEntry,0), "zero stride rejected");
}

void WrongSeamsSamplingAndSelfAlias() {
  for (unsigned mutation = 0; mutation < 5; ++mutation) {
    Census c; auto t = Begin(c);
    if (mutation < 3) {
      c.Target(t, mutation == 0 ? 0x822367E4 : 0x822367E8,
               mutation == 1 ? kOwner + 4 : kOwner,
               mutation == 2 ? 0x82237A70 : 0x822FCC98, kEntry);
    } else {
      Target(c, t);
      Check(!c.BeginChild(t, mutation == 3 ? 0 : 0x82237AF4,
                          Selection().origin.entry_sp - (mutation == 4 ? 336 : 352), Child(), kEntry),
            "alternate child route or stack is excluded");
    }
    Finish(c, t); Check(!c.record().CompleteObservation(), "wrong seam cannot qualify");
  }
  Census self; auto t = Begin(self); Target(self, t); auto value = Child();
  value.peers[0].address = value.address; value.peers[0].owner = value.owner;
  auto child = Enter(self, t, value); self.EndChild(child, true, kReturn); Finish(self, t);
  Check(self.record().children[0].peer_self[0] && !self.record().children[0].peer_cross_owner[0] &&
        self.record().CompleteObservation(), "self alias is numeric evidence, not an independent peer");
  Census nested; t = Begin(nested); Target(nested, t); nested.Invalidate(t, true); Finish(nested, t);
  Check(nested.record().nested == 1 && !nested.record().CompleteObservation(), "runtime nested evidence retained");
  Census samples;
  for (std::uint64_t i = 1; i <= 10; ++i) {
    auto s = Selection(i, kStatistics);
    t = samples.Begin(s,kStatistics,s.selected.task,Owner(s),s.origin.entry_sp-240,0x821F0440,kEntry,2);
    if (t) Finish(samples, t, s);
    else Check(i == 9, "first eight then exact stride sampling");
  }
  Check(samples.counters().reserved == 9 && samples.counters().skipped == 1, "sampling loss remains explicit");
  for (auto callback : {kDispatch, kStatistics}) {
    Census tiny; auto s = Selection(1, callback); s.origin.entry_sp = callback == kDispatch ? 464 : 368;
    Check(!Begin(tiny, s), "entry cannot underflow either retail frame chain");
  }
}
} // namespace

int main() {
  static_assert(std::is_trivially_copyable_v<Record>);
  ExactOwnerChildAndControls(); CertificateAndGeometryAdmission();
  MissingTargetsUnknownOwnersAndBinding(); ChildLossAliasingAndNumericWrap();
  NestedMissingAndUnwind(); GenerationAndSelectionRetirement(); BoundedCapacityAndInvalidLimits();
  WrongSeamsSamplingAndSelfAlias();
  std::cout << "main_owner_callback_census: PASS\n";
}
