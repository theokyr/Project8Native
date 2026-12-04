#pragma once

// Authored observation model. All guest addresses are copied numeric values;
// no memory access, execution, scheduling, lifetime or replay permission.
#include "task_dispatch_census.h"
#include <array>
#include <cstdint>

namespace thps8::main_owner_callback {
inline constexpr std::uint32_t kRecordLimit = 128, kChildLimit = 64;
inline constexpr std::uint32_t kDispatch = 0x822367D8, kStatistics = 0x82237818;
using Controls = task_dispatch::Controls;
struct SelectionCertificate {
  task_dispatch::Identity origin{};
  task_dispatch::Selection selected{};
  std::uint32_t publication = 0;
  std::uint64_t ordinal = 0;
  bool current = false;
};
inline bool Valid(const SelectionCertificate& c) noexcept {
  const auto& s = c.selected;
  return c.current && task_dispatch::Valid(c.origin) && c.origin.list_index == 2 &&
      c.publication && c.publication <= task_dispatch::kWindowLimit &&
      task_dispatch::Serial(c.ordinal) && s.readable &&
      task_dispatch::Range(s.task, 32) && task_dispatch::Range(s.vtable, 4) &&
      s.target == 0x82141998 && s.loaded_slot == s.target &&
      s.kind == task_dispatch::CallbackKind::Offset24 &&
      (s.callback == kDispatch || s.callback == kStatistics) &&
      !s.task_disabled && s.task_epoch == s.epoch && !(s.task_mask & s.mask);
}
// Only selection identity/admission is compared. FP controls and scheduler
// next pointers are observations, not a lease to reread tasks after callbacks.
inline bool SameSelection(const SelectionCertificate& a,
                          const SelectionCertificate& b) noexcept {
  const auto& x = a.selected; const auto& y = b.selected;
  return a.origin == b.origin && a.publication == b.publication && a.ordinal == b.ordinal &&
      x.task == y.task && x.vtable == y.vtable && x.target == y.target &&
      x.loaded_slot == y.loaded_slot && x.callback == y.callback && x.kind == y.kind &&
      x.mask == y.mask && x.epoch == y.epoch && x.task_disabled == y.task_disabled &&
      x.task_epoch == y.task_epoch && x.task_mask == y.task_mask;
}
inline bool After(const SelectionCertificate& next, const SelectionCertificate& previous) noexcept {
  return next.origin.thread == previous.origin.thread && next.origin.main == previous.origin.main &&
      next.origin.iteration >= previous.origin.iteration && next.origin.ticket >= previous.origin.ticket &&
      next.origin.visit >= previous.origin.visit && next.publication >= previous.publication &&
      (next.origin.visit > previous.origin.visit || next.ordinal > previous.ordinal);
}
struct OwnerSnapshot {
  std::uint32_t address = 0, vtable = 0, task_field = 0, head = 0, clock = 0;
  bool readable = false;
};
struct Buffer {
  std::uint32_t begin = 0, end = 0;
};
struct PeerSnapshot {
  std::uint32_t address = 0, owner = 0;
  Buffer outgoing{};
  bool readable = false;
};
struct ChildSnapshot {
  std::uint32_t address = 0, owner = 0, flags = 0;
  Buffer input{};
  std::array<PeerSnapshot, 2> peers{};
  bool readable = false;
};
struct Token {
  std::uint64_t generation = 0;
  explicit operator bool() const noexcept { return generation != 0; }
  bool operator==(const Token&) const = default;
};
struct ChildToken {
  Token scope{};
  std::uint32_t ordinal = 0;
  explicit operator bool() const noexcept { return bool(scope) && ordinal; }
  bool operator==(const ChildToken&) const = default;
};
struct ChildEvent {
  ChildSnapshot before{};
  std::uint32_t ordinal = 0, caller = 0, entry_sp = 0, input_bytes = 0, result = 0;
  std::array<std::uint32_t, 2> peer_bytes{};
  std::array<bool, 2> peer_cross_owner{}, peer_self{}, peer_positive{};
  Controls entry_controls{}, return_controls{};
  bool owner_equal = false, values_valid = false, repeated_child = false,
       peer_alias = false, input_positive = false, normal_return = false;
};
struct Record {
  SelectionCertificate selection{};
  OwnerSnapshot owner{};
  Token token{};
  std::uint32_t callback = 0, entry_sp = 0, entry_lr = 0;
  std::uint32_t target_site = 0, target_owner = 0, target = 0, stored = 0, result = 0;
  std::array<ChildEvent, kChildLimit> children{};
  Controls entry_controls{}, target_controls{}, return_controls{};
  std::uint64_t child_entries = 0, child_returns = 0, child_unwinds = 0,
                child_missing = 0, child_lost = 0, aliases = 0, cross_owner_peers = 0;
  std::uint64_t nested = 0, unreadable = 0, unknown_targets = 0, identity_loss = 0;
  bool active = false, target_seen = false, normal_return = false,
       invalidated = false, saturated = false;
  ChildToken pending_child{};
  bool CompleteObservation() const noexcept {
    return token && !active && normal_return && !invalidated && !saturated &&
        !pending_child && !child_missing && !child_lost && !child_unwinds &&
        child_entries == child_returns && child_entries == stored &&
        (callback == kStatistics || target_seen);
  }
  // CompleteObservation is only complete instrumentation accounting. It does
  // not prove full child-list membership, including for the statistics route.
};
struct Counters {
  std::uint64_t entries = 0, reserved = 0, skipped = 0, suppressed = 0,
                rejected = 0, normal_returns = 0, unwinds = 0, errors = 0;
  bool saturated = false;
};
struct Limits {
  std::uint32_t records = kRecordLimit, children = kChildLimit;
  std::uint64_t generations = UINT64_MAX - 1;
};

class Census {
 public:
  explicit Census(Limits limits = {}) noexcept : limits_(limits) {
    poisoned_ = !limits.records || limits.records > kRecordLimit ||
        !limits.children || limits.children > kChildLimit ||
        !task_dispatch::Serial(limits.generations);
  }
  const Record& record() const noexcept { return record_; }
  const Counters& counters() const noexcept { return counters_; }
  bool poisoned() const noexcept { return poisoned_; }

  Token Begin(const SelectionCertificate& selection, std::uint32_t callback,
              std::uint32_t task, OwnerSnapshot owner, std::uint32_t sp,
              std::uint32_t lr, Controls fp, std::uint32_t stride = 1) noexcept {
    Count(counters_.entries);
    if (record_.active) { Count(record_.nested); Fail(); return {}; }
    if (poisoned_ || !stride || stride > 1024 || !Valid(selection) ||
        callback != selection.selected.callback || task != selection.selected.task ||
        lr != 0x821F0440 || sp != selection.origin.entry_sp - 240 ||
        sp <= (callback == kDispatch ? 224u : 128u) ||
        (have_previous_ && !After(selection, previous_))) {
      Count(counters_.rejected); return {};
    }
    // A certificate is consumed even when this observer skips its sample.
    previous_ = selection; have_previous_ = true;
    if (counters_.entries > 8 && counters_.entries % stride) {
      Count(counters_.skipped); return {};
    }
    if (counters_.reserved >= limits_.records) { Count(counters_.suppressed); return {}; }
    if (generation_ >= limits_.generations) { poisoned_ = true; Count(counters_.errors); return {}; }
    record_ = {}; record_.token = {++generation_}; record_.selection = selection;
    record_.callback = callback; record_.owner = owner; record_.entry_sp = sp;
    record_.entry_lr = lr; record_.entry_controls = fp; record_.active = true;
    Count(counters_.reserved);
    if (!owner.readable) { Count(record_.unreadable); record_.invalidated = true; }
    if (owner.vtable != 0x82011B64 && owner.vtable != 0x82011BE8) {
      Count(record_.unknown_targets); record_.invalidated = true;
    }
    if (!task_dispatch::Range(owner.address, 7680) || !task_dispatch::Range(owner.vtable, 64) ||
        owner.task_field != task || (owner.head && !task_dispatch::Range(owner.head, 20))) {
      Count(record_.identity_loss); record_.invalidated = true;
    }
    return record_.token;
  }

  bool Target(Token token, std::uint32_t site, std::uint32_t owner,
              std::uint32_t target, Controls fp) noexcept {
    if (!Match(token)) return false;
    if (record_.target_seen || record_.callback != kDispatch || site != 0x822367E8 ||
        owner != record_.owner.address) { Count(record_.identity_loss); Fail(); return false; }
    record_.target_seen = true; record_.target_site = site; record_.target_owner = owner;
    record_.target = target; record_.target_controls = fp;
    if (target != 0x822FCC98) { Count(record_.unknown_targets); record_.invalidated = true; }
    return true;
  }

  ChildToken BeginChild(Token token, std::uint32_t caller, std::uint32_t sp,
                        ChildSnapshot value, Controls fp) noexcept {
    if (!Match(token)) return {};
    Count(record_.child_entries);
    if (record_.pending_child) {
      Count(record_.nested); Count(record_.child_missing); record_.pending_child = {};
      Fail(); return {};
    }
    if (record_.callback != kDispatch || !record_.target_seen ||
        record_.target != 0x822FCC98 || caller != 0x82237AF4 ||
        record_.entry_sp <= 224 || sp != record_.entry_sp - 112) {
      Count(record_.identity_loss); Fail(); return {};
    }
    if (record_.stored >= limits_.children) { Count(record_.child_lost); Fail(); return {}; }
    auto& event = record_.children[record_.stored++];
    event.before = value; event.ordinal = record_.stored; event.caller = caller;
    event.entry_sp = sp; event.entry_controls = fp;
    event.owner_equal = value.owner == record_.owner.address;
    event.values_valid = value.readable && task_dispatch::Range(value.address, 4464) &&
        task_dispatch::Range(value.owner, 7680);
    // Preserve the retail u32 subtraction followed by a signed-positive test.
    // This is not a validated allocation extent and is never dereferenced.
    event.input_bytes = value.input.end - value.input.begin;
    event.input_positive = event.input_bytes && event.input_bytes < 0x80000000u;
    for (std::uint32_t i = 0; i < 2; ++i) {
      const auto& peer = value.peers[i];
      if (!peer.address) continue;
      const bool valid = peer.readable && task_dispatch::Range(peer.address, 4464) &&
          task_dispatch::Range(peer.owner, 7680);
      event.values_valid &= valid;
      if (valid) {
        event.peer_bytes[i] = peer.outgoing.end - peer.outgoing.begin;
        event.peer_positive[i] = event.peer_bytes[i] && event.peer_bytes[i] < 0x80000000u;
        event.peer_cross_owner[i] = peer.owner != value.owner;
        event.peer_self[i] = peer.address == value.address;
        if (event.peer_cross_owner[i]) Count(record_.cross_owner_peers);
      }
    }
    event.peer_alias = value.peers[0].address && value.peers[0].address == value.peers[1].address;
    for (std::uint32_t i = 0; i + 1 < record_.stored; ++i)
      event.repeated_child |= record_.children[i].before.address == value.address;
    if (event.peer_alias || event.repeated_child || event.peer_self[0] || event.peer_self[1])
      Count(record_.aliases); // Numeric equality is evidence, not an error or lifetime proof.
    if (!event.owner_equal) { Count(record_.identity_loss); record_.invalidated = true; }
    if (!event.values_valid) { Count(record_.unreadable); record_.invalidated = true; }
    record_.pending_child = {token, event.ordinal};
    return record_.pending_child;
  }

  bool EndChild(ChildToken token, bool normal, Controls fp, std::uint32_t result = 0) noexcept {
    if (!Match(token.scope)) return false;
    if (!token || token != record_.pending_child || token.ordinal > record_.stored) {
      Fail(); return false;
    }
    auto& event = record_.children[token.ordinal - 1];
    event.return_controls = fp; event.normal_return = normal; event.result = result;
    if (normal) Count(record_.child_returns);
    else { Count(record_.child_unwinds); record_.invalidated = true; }
    record_.pending_child = {};
    return true;
  }

  bool Finish(Token token, const SelectionCertificate& live, bool normal, Controls fp,
              std::uint32_t result = 0) noexcept {
    if (!Match(token)) return false;
    if (!Valid(live) || !SameSelection(record_.selection, live)) {
      Count(record_.identity_loss); record_.invalidated = true;
    }
    if (record_.pending_child) {
      Count(record_.child_missing); record_.pending_child = {}; record_.invalidated = true;
    }
    record_.return_controls = fp; record_.normal_return = normal; record_.active = false;
    record_.result = result;
    if (normal) Count(counters_.normal_returns);
    else { Count(counters_.unwinds); record_.invalidated = true; }
    if (record_.callback == kDispatch && !record_.target_seen) record_.invalidated = true;
    return true;
  }
  // Runtime uses this for deeper/unknown nesting or a lost seam without
  // pretending the original guest callback has returned.
  void Invalidate(Token token, bool nested = false) noexcept {
    if (Match(token)) { if (nested) Count(record_.nested); Fail(); }
  }

 private:
  void Count(std::uint64_t& value) noexcept {
    task_dispatch::Inc(value, counters_.saturated);
    if (counters_.saturated) { poisoned_ = true; record_.saturated = true; record_.invalidated = true; }
  }
  void Fail() noexcept { record_.invalidated = true; Count(counters_.errors); }
  bool Match(Token token) noexcept {
    if (!token || !record_.active || token != record_.token || poisoned_) { Fail(); return false; }
    return true;
  }
  Limits limits_{};
  Record record_{};
  Counters counters_{};
  SelectionCertificate previous_{};
  std::uint64_t generation_ = 0;
  bool poisoned_ = false, have_previous_ = false;
};
} // namespace thps8::main_owner_callback
