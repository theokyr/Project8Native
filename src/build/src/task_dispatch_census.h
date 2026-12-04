#pragma once
// Authored value-only dispatch accounting. Addresses are copied numeric tokens;
// no guest memory, scheduler mutation, callback execution or purity inference.
#include <array>
#include <cstdint>
#include <limits>

namespace thps8::task_dispatch {
inline constexpr std::uint32_t kEventLimit = 256, kWindowLimit = 32;
inline constexpr std::uint32_t kDelegateLimit = 64;
inline constexpr std::uint32_t kDefaultStride = 120;
inline bool Range(std::uint32_t a, std::uint32_t n, std::uint32_t align = 4) noexcept {
  return a && n && align && !(align & (align - 1)) && !(a & (align - 1)) &&
         a <= UINT32_MAX - (n - 1);
}
inline bool Serial(std::uint64_t n) noexcept { return n && n < UINT64_MAX; }
inline void Inc(std::uint64_t& n, bool& saturated) noexcept {
  if (n == UINT64_MAX) saturated = true; else ++n;
}
inline void Add(std::uint64_t& n, std::uint64_t amount, bool& saturated) noexcept {
  if (amount > UINT64_MAX - n) { n = UINT64_MAX; saturated = true; }
  else n += amount;
}
inline std::uint32_t ListIndex(std::uint64_t caller) noexcept {
  return caller == 0x8222A9E0 ? 1 : caller == 0x8222AACC ? 2 : 0;
}
struct Budget {
  std::uint64_t visits = 0, reserved = 0, skipped = 0, suppressed = 0;
  bool saturated = false;
  std::uint32_t Next(std::uint32_t stride) noexcept {
    if (!stride || stride > 1024 || visits >= UINT64_MAX - 1) {
      saturated = true; return 0;
    }
    ++visits;
    if (visits > 8 && visits % stride) { Inc(skipped, saturated); return 0; }
    if (reserved >= kWindowLimit) { Inc(suppressed, saturated); return 0; }
    return static_cast<std::uint32_t>(++reserved);
  }
};
struct Identity {
  std::uint64_t thread = 0, iteration = 0, ticket = 0, visit = 0;
  std::uint32_t main = 0, list = 0, caller = 0, entry_sp = 0, list_index = 0;
  bool operator==(const Identity&) const = default;
};
inline bool Valid(const Identity& id) noexcept {
  return Serial(id.thread) && Serial(id.iteration) && Serial(id.ticket) && Serial(id.visit) &&
      Range(id.main, 204) && Range(id.list, 60) && Range(id.entry_sp, 16, 16) &&
      id.entry_sp > 240 && ListIndex(id.caller) == id.list_index &&
      (id.list_index == 1 || id.list_index == 2) &&
      id.list == id.main + (id.list_index == 1 ? 124 : 4);
}
struct Controls {
  std::uint32_t host = 0, guest = 0;
  bool operator==(const Controls&) const = default;
};
enum class CallbackKind : std::uint32_t { Unknown = 0, Offset24 = 1, Offset36 = 2 };
inline CallbackKind Kind(std::uint32_t target) noexcept {
  return target == 0x82141998 ? CallbackKind::Offset24 :
         target == 0x822DE9E8 ? CallbackKind::Offset36 : CallbackKind::Unknown;
}
struct Selection {
  std::uint32_t task = 0, vtable = 0, target = 0, loaded_slot = 0, callback = 0;
  std::uint32_t next_task = 0, mask = 0, epoch = 0, task_disabled = 0,
                task_epoch = 0, task_mask = 0, input_owner = 0;
  CallbackKind kind = CallbackKind::Unknown;
  bool readable = false;
  Controls controls{};
};
struct Event {
  Selection selected{};
  std::uint64_t ordinal = 0;
  std::uint32_t return_next = 0, restart = 0, return_epoch = 0, delegate_mask = 0;
  Controls after{};
  bool returned = false;
};
struct Delegate {
  std::uint64_t ordinal = 0, parent_ordinal = 0;
  std::uint32_t channel = 0, caller = 0, channel_state = 0, list = 0,
                entry_sp = 0, inner = 0, mask = 0, traversal_sp = 0;
  bool normal = false, traversal_seen = false, traversal_normal = false, invalidated = false;
  Controls before{}, after{};
};
struct Record {
  Identity identity{};
  std::array<Event, kEventLimit> events{};
  std::array<Delegate, kDelegateLimit> delegate_events{};
  std::uint32_t publication = 0, stored = 0, owner = 0, mask = 0,
                traversal_entry_sp = 0, owner_disabled = 0, epoch_before = 0,
                epoch_after = 0, restart_after = 0;
  std::uint64_t selected = 0, returned = 0, unwind = 0, nested = 0,
                restart_requests = 0, lost_events = 0, unreadable = 0,
                unknown_targets = 0, traversals = 0, traversal_returns = 0,
                unknown_nested = 0, delegates = 0, delegate_returns = 0,
                delegate_unwind = 0, delegate_lost = 0, active_delegate = 0;
  std::uint32_t delegate_stored = 0;
  Controls before{}, after{};
  bool begun = false, invalidated = false, saturated = false, pending = false,
       list_normal = false, traversal_open = false;
  std::uint32_t pending_slot = kEventLimit;

  bool Begin(const Identity& id, std::uint32_t slot, Controls fp) noexcept {
    if (begun || !Valid(id) || !slot || slot > kWindowLimit) { Invalidate(); return false; }
    identity = id; publication = slot; before = fp; begun = true; return true;
  }
  void Invalidate(bool reentry = false) noexcept {
    invalidated = true;
    if (reentry) { Inc(nested, saturated); Inc(unknown_nested, saturated); }
  }
  bool PendingParent(std::uint64_t ordinal) const noexcept {
    return begun && traversal_open && !list_normal && pending && pending_slot < stored &&
        pending_slot < kEventLimit && events[pending_slot].ordinal == ordinal && !events[pending_slot].returned;
  }
  bool DelegateGeometry(const Delegate& d) const noexcept {
    if (!PendingParent(d.parent_ordinal) || d.channel > 3 || identity.list_index != 2 ||
        (d.caller != 0x8222A3DC && d.caller != 0x8222A6B8) || identity.entry_sp <= 736)
      return false;
    const auto& e = events[pending_slot]; const auto& s = e.selected;
    if (!s.readable || s.kind != CallbackKind::Offset24 || s.target != 0x82141998 ||
        s.callback != 0x82229C18 || !Range(s.input_owner, 612)) return false;
    return d.channel_state == s.input_owner + 4 + 152 * d.channel && d.list == d.channel_state + 4 &&
        Range(d.list, 60) && Range(d.inner, 32) && d.list != identity.list && d.inner != owner &&
        d.entry_sp == identity.entry_sp - 496;
  }
  bool BeginDelegate(Delegate& d) noexcept {
    if (invalidated || saturated || active_delegate || !DelegateGeometry(d)) {
      Invalidate(true); return false;
    }
    auto& e = events[pending_slot]; const auto bit = 1u << d.channel;
    // Exact four-channel source loop: skipped channels are fine; repeats or
    // reverse-order delegation are not this certified route.
    if (e.delegate_mask >= bit) { Invalidate(true); return false; }
    e.delegate_mask |= bit;
    Inc(nested, saturated); Inc(delegates, saturated); d.ordinal = delegates;
    active_delegate = d.ordinal;
    if (delegate_stored >= kDelegateLimit) { Inc(delegate_lost, saturated); Invalidate(); }
    else { delegate_events[delegate_stored++] = d; }
    return true;
  }
  bool DelegateActive(const Delegate& d) const noexcept {
    return d.ordinal && active_delegate == d.ordinal && PendingParent(d.parent_ordinal) &&
        DelegateGeometry(d);
  }
  void UpdateDelegate(const Delegate& d) noexcept {
    if (d.ordinal && d.ordinal <= delegate_stored) delegate_events[d.ordinal - 1] = d;
  }
  void EndDelegate(Delegate& d, bool normal, bool live, Controls fp) noexcept {
    const bool valid = DelegateActive(d) && !d.invalidated && d.traversal_seen && d.traversal_normal;
    if (!d.ordinal || active_delegate != d.ordinal) { Invalidate(); return; }
    d.normal = normal; d.after = fp;
    d.invalidated |= !live || !valid || !normal;
    if (normal) Inc(delegate_returns, saturated); else Inc(delegate_unwind, saturated);
    if (d.invalidated) Invalidate();
    UpdateDelegate(d); active_delegate = 0;
  }
  bool EnterTraversal(std::uint32_t sp, std::uint32_t inner, std::uint32_t filter,
                      std::uint32_t disabled, std::uint32_t epoch) noexcept {
    if (!begun || list_normal || traversal_open || traversals ||
        sp != identity.entry_sp - 96 || !Range(inner, 32)) {
      Invalidate(true); return false;
    }
    ++traversals; traversal_open = true; owner = inner; mask = filter;
    traversal_entry_sp = sp; owner_disabled = disabled; epoch_before = epoch;
    return !invalidated;
  }
  bool Seam(std::uint32_t sp, std::uint32_t inner, std::uint32_t filter) const noexcept {
    return begun && traversal_open && !list_normal && sp == traversal_entry_sp - 144 &&
           inner == owner && filter == mask;
  }
  void RetirePending() noexcept {
    if (pending) { Inc(unwind, saturated); pending = false; pending_slot = kEventLimit; }
  }
  void Select(const Selection& value) noexcept {
    if (!begun || !traversal_open || list_normal) { Invalidate(); return; }
    if (pending) { Invalidate(true); RetirePending(); }
    Inc(selected, saturated);
    if (!value.readable) { Inc(unreadable, saturated); Invalidate(); }
    if (value.kind == CallbackKind::Unknown) Inc(unknown_targets, saturated);
    pending = true; pending_slot = kEventLimit;
    if (stored >= kEventLimit) { Inc(lost_events, saturated); Invalidate(); return; }
    pending_slot = stored++;
    events[pending_slot].selected = value; events[pending_slot].ordinal = selected;
  }
  bool Returned(std::uint32_t next, std::uint32_t restart, std::uint32_t epoch,
                Controls fp) noexcept {
    if (active_delegate) { Invalidate(); RetirePending(); return false; }
    if (!begun || !traversal_open || list_normal || !pending) { Invalidate(); return false; }
    Inc(returned, saturated);
    if (restart) Inc(restart_requests, saturated);
    if (pending_slot < kEventLimit) {
      auto& event = events[pending_slot]; event.returned = true;
      event.return_next = next; event.restart = restart; event.return_epoch = epoch; event.after = fp;
    }
    pending = false; pending_slot = kEventLimit; return true;
  }
  void EndTraversal(bool normal, std::uint32_t epoch, std::uint32_t restart) noexcept {
    if (!traversal_open) { Invalidate(); return; }
    if (normal) Inc(traversal_returns, saturated); else Invalidate();
    if (pending) { RetirePending(); Invalidate(); }
    epoch_after = epoch; restart_after = restart; traversal_open = false;
  }
  void Complete(Controls fp) noexcept {
    if (!begun || list_normal) { Invalidate(); return; }
    list_normal = true; after = fp;
    if (traversal_open || pending) Invalidate();
  }
  bool Qualified(bool live) const noexcept {
    return begun && live && !invalidated && !saturated && !unknown_nested && !lost_events &&
        !unreadable && list_normal && traversals == 1 && traversal_returns == 1 &&
        !traversal_open && !pending && selected == returned && !unwind && stored == selected &&
        !active_delegate && !delegate_lost && !delegate_unwind && delegates == delegate_returns &&
        delegates == delegate_stored && nested == delegates;
  }
  const char* Outcome(bool live) const noexcept {
    return unknown_nested ? "nested" : delegate_lost ? "delegate_capacity" :
      lost_events ? "event_capacity" : unreadable ? "unreadable" :
      !live || invalidated || saturated ? "invalid_identity" : !list_normal ? "list_unwind" :
      traversals != 1 || traversal_returns != 1 ? "incomplete_traversal" :
      pending || selected != returned || unwind ? "missing_return" : "complete_dispatches";
  }
};
} // namespace thps8::task_dispatch
