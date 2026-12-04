#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "task_dispatch_census.h"
#include "fixed_iteration_runtime.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/memory.h>
#include <rex/system/thread_state.h>

REXCVAR_DEFINE_BOOL(task_dispatch_census, false, "Guest",
    "Observe actual Main task vtable selections and literal returns; no scheduling authority")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(task_dispatch_census_stride, 120, "Guest",
    "First8 admitted lists then per-list visit modulo stride1..1024; max32 windows/list,256 events/window")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::task_dispatch::runtime {
struct FpGuard {
  std::uint32_t saved = PPCFPSCRRegister::Platform::getcsr();
  ~FpGuard() { PPCFPSCRRegister::Platform::setcsr(saved); }
};
class ListScope;
class TraversalScope;
inline bool ParentFrameMatches(const TraversalScope*, const ListScope*) noexcept;
inline bool CanDelegate(const TraversalScope*, const ListScope*) noexcept;
struct Totals {
  Budget budget;
  std::uint64_t windows = 0, published = 0, qualified = 0, invalid = 0,
                normal = 0, lost = 0, selected = 0, returned = 0;
};
struct State {
  ListScope* list = nullptr;
  TraversalScope* traversal = nullptr;
  Record record; // One bounded buffer per thread. Nested lists never reset it.
  std::array<Totals, 2> totals{};
  std::uint64_t entries = 0, rejected = 0, unmatched = 0, errors = 0;
  bool saturated = false;
};
inline thread_local State state;
inline bool Enabled() noexcept { return REXCVAR_GET(task_dispatch_census); }
inline void Count(std::uint64_t& n) noexcept { Inc(n, state.saturated); }
inline bool Read(std::uint32_t address, std::uint32_t& value, bool byte = false) {
  const std::uint32_t size = byte ? 1 : 4;
  if (!Range(address, size, byte ? 1 : 4)) return false;
  const auto* thread = rex::runtime::ThreadState::Get();
  auto* memory = thread ? thread->memory() : nullptr;
  auto* heap = memory ? memory->LookupHeap(address) : nullptr;
  if (!heap || heap->QueryRangeAccess(address, address + size - 1) == rex::memory::PageAccess::kNoAccess)
    return false;
  const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
  if (!p) return false;
  value = byte ? p[0] : (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
      (std::uint32_t(p[2]) << 8) | p[3];
  return true;
}
inline bool Offset(std::uint32_t address, std::uint32_t offset, std::uint32_t& value,
                   bool byte = false) {
  return address && address <= UINT32_MAX - offset && Read(address + offset, value, byte);
}
inline bool Certificate(Identity& id) {
  const auto& pacing = fixed_iteration::state;
  auto* thread = rex::system::XThread::IsInThread() ? rex::system::XThread::GetCurrentThread() : nullptr;
  if (!REXCVAR_GET(fixed_iteration_pacing) || !thread || !thread->is_guest_thread() ||
      pacing.disabled || pacing.depth || !pacing.coordinator || !Serial(pacing.ticket.serial) ||
      !Serial(pacing.ticket.iteration)) return false;
  const auto owner = reinterpret_cast<std::uintptr_t>(thread);
  const auto snapshot = pacing.coordinator->Snapshot(); // Read-only; never Begin/Complete/Observe.
  if (fixed_iteration::owner.load() != owner || snapshot.status != scheduler::BeginStatus::Busy ||
      snapshot.ticket != pacing.ticket || !Read(0x827502F4, id.main)) return false;
  id.thread = owner; id.iteration = pacing.ticket.iteration; id.ticket = pacing.ticket.serial;
  return Range(id.main, 204);
}

class ListScope {
 public:
  ListScope(std::uint64_t caller, const PPCContext& ctx) noexcept {
    if (!Enabled()) return;
    enabled_ = true; FpGuard fp;
    previous_ = state.list;
    Count(state.entries);
    if (previous_) {
      root_ = previous_->root_ ? previous_->root_ : previous_;
      parent_traversal_ = state.traversal;
      try { StartDelegate(caller, ctx, fp.saved); }
      catch (...) { root_->Invalidate(true); Count(state.errors); }
      state.list = this; return;
    }
    state.list = this;
    try {
      index_ = ListIndex(caller);
      if (previous_ || state.traversal || !index_ || !Certificate(identity_)) { Count(state.rejected); return; }
      identity_.caller = static_cast<std::uint32_t>(caller); identity_.entry_sp = ctx.r1.u32;
      identity_.list = ctx.r3.u32; identity_.list_index = index_;
      identity_.visit = 1; // Validate geometry before reserving an admitted visit.
      if (ctx.lr != caller || ctx.r31.u32 != identity_.main || !Valid(identity_) ||
          !Offset(identity_.list, 48, inner_) || !Range(inner_, 32) ||
          !Offset(identity_.list, 4, mask_)) { Count(state.rejected); return; }
      auto& totals = state.totals[index_ - 1];
      const auto slot = totals.budget.Next(REXCVAR_GET(task_dispatch_census_stride));
      state.saturated |= totals.budget.saturated;
      identity_.visit = totals.budget.visits;
      if (!slot) return;
      state.record = {};
      record_ = &state.record;
      if (!record_->Begin(identity_, slot, {fp.saved, ctx.fpscr.csr}) || !Live()) Invalidate();
    } catch (...) { Error(); }
  }
  ListScope(const ListScope&) = delete;
  ListScope& operator=(const ListScope&) = delete;
  ~ListScope() {
    if (!enabled_) return;
    FpGuard fp;
    if (delegated_ && !completed_) {
      delegate_.invalidated = true;
      root_->record_->EndDelegate(delegate_, false, false, {fp.saved, 0});
    }
    if (record_) {
      bool live = false;
      // A propagated guest exception may leave a retail critical section held.
      // Retire/account cached state only on that path; never query Main/heap or
      // acquire a logger lock. A later normal summary exposes the lost window.
      if (completed_) {
        try { live = Live(false); } catch (...) { Error(); }
      } else Invalidate();
      auto& totals = state.totals[index_ - 1];
      Count(totals.windows); Count(record_->list_normal ? totals.normal : totals.lost);
      Count(record_->Qualified(live) ? totals.qualified : totals.invalid);
      // Counts cover finalized reserved windows, including censored/log-failed ones.
      Add(totals.selected, record_->selected, state.saturated);
      Add(totals.returned, record_->returned, state.saturated);
      if (completed_)
        try { Publish(live); Count(totals.published); } catch (...) { Count(state.errors); }
    }
    state.list = previous_;
    if (completed_ && !previous_ && (record_ || state.entries <= 8 || state.entries % 120 == 0))
      try { Summary(); } catch (...) { Count(state.errors); }
  }
  void Complete(const PPCContext& ctx) noexcept {
    if (delegated_) {
      FpGuard fp;
      try {
        const bool valid = !completed_ && Live() && state.traversal == parent_traversal_ &&
            ctx.lr == delegate_.caller && ctx.r1.u32 == delegate_.entry_sp &&
            ctx.r31.u32 == delegate_.channel_state;
        root_->record_->EndDelegate(delegate_, true, valid, {fp.saved, ctx.fpscr.csr});
      } catch (...) {
        root_->Error(); root_->record_->EndDelegate(delegate_, true, false, {fp.saved, ctx.fpscr.csr});
      }
      completed_ = true; return;
    }
    if (!record_) { completed_ = true; return; }
    FpGuard fp;
    record_->Complete({fp.saved, ctx.fpscr.csr});
    try {
      if (completed_ || !Live(false) || state.traversal || ctx.lr != identity_.caller ||
          ctx.r1.u32 != identity_.entry_sp || ctx.r31.u32 != identity_.main) Invalidate();
    } catch (...) { Error(); }
    completed_ = true;
  }
  bool Live(bool require_open = true) const {
    if (delegated_) return state.list == this && (!require_open || !completed_) &&
        previous_ == root_ && root_->SameCertificate() &&
        ParentFrameMatches(parent_traversal_, root_) && root_->record_->DelegateActive(delegate_);
    return state.list == this && (!require_open || !completed_) && SameCertificate();
  }
  bool SameCertificate() const {
    Identity now;
    return record_ && Certificate(now) &&
        now.thread == identity_.thread && now.iteration == identity_.iteration &&
        now.ticket == identity_.ticket && now.main == identity_.main;
  }
  Record* Get() noexcept { return record_; }
  const Record* Get() const noexcept { return record_; }
  const Identity& Id() const noexcept { return identity_; }
  std::uint32_t Inner() const noexcept { return inner_; }
  std::uint32_t Mask() const noexcept { return mask_; }
  bool IsDelegate() const noexcept { return delegated_; }
  Delegate& Delegation() noexcept { return delegate_; }
  TraversalScope* ParentTraversal() const noexcept { return parent_traversal_; }
  void UpdateDelegation() noexcept { if (delegated_) root_->record_->UpdateDelegate(delegate_); }
  void Invalidate(bool nested = false) noexcept {
    if (record_) record_->Invalidate(nested);
    else if (root_) {
      if (delegated_) delegate_.invalidated = true;
      root_->Invalidate(nested); UpdateDelegation();
    }
  }
  void Error() noexcept { Invalidate(); Count(state.errors); }
 private:
  void StartDelegate(std::uint64_t caller, const PPCContext& ctx, std::uint32_t host) {
    if (previous_ != root_ || previous_->IsDelegate() || !root_->record_ ||
        !CanDelegate(parent_traversal_, root_) || !root_->Live() ||
        (caller != 0x8222A3DC && caller != 0x8222A6B8) || ctx.lr != caller || ctx.r4.u32 != 0) {
      root_->Invalidate(true); return;
    }
    auto& record = *root_->record_;
    if (!record.PendingParent(record.selected)) { root_->Invalidate(true); return; }
    const auto& event = record.events[record.pending_slot];
    const auto input_owner = event.selected.input_owner;
    if (!Range(input_owner, 612) || ctx.r31.u32 < input_owner + 4 ||
        (ctx.r31.u32 - input_owner - 4) % 152) { root_->Invalidate(true); return; }
    delegate_.parent_ordinal = event.ordinal;
    delegate_.channel = (ctx.r31.u32 - input_owner - 4) / 152;
    delegate_.caller = static_cast<std::uint32_t>(caller);
    delegate_.channel_state = ctx.r31.u32; delegate_.list = ctx.r3.u32;
    delegate_.entry_sp = ctx.r1.u32; delegate_.before = {host, ctx.fpscr.csr};
    if (!Offset(delegate_.list, 48, delegate_.inner) || !Offset(delegate_.list, 4, delegate_.mask) ||
        !root_->Live() || !CanDelegate(parent_traversal_, root_)) { root_->Invalidate(true); return; }
    if (!record.BeginDelegate(delegate_)) return; // Failed source certificate counts unknown nesting itself.
    delegated_ = true;
    identity_ = root_->identity_; inner_ = delegate_.inner; mask_ = delegate_.mask;
  }
  void Publish(bool live) {
    const auto& r = *record_; const auto& id = r.identity;
    REXLOG_INFO("task-dispatch-list: schema=2 thread={:016X} iteration={} ticket={} visit={} publication={} "
      "list_index={} main={:08X} list={:08X} caller={:08X} entry_sp={:08X} owner={:08X} mask={:08X} "
      "traversal_sp={:08X} owner_disabled={:08X} epoch_before={:08X} epoch_after={:08X} restart_after={:08X} "
      "selected={} returned={} unwind={} nested={} unknown_nested={} delegates={} delegate_returns={} "
      "delegate_unwind={} delegate_lost={} delegate_stored={} delegate_pending={} "
      "restart_requests={} lost_events={} unreadable={} "
      "unknown_targets={} traversals={} traversal_returns={} stored={} pending={} list_normal={} "
      "invalidated={} saturated={} identity_live={} qualified={} outcome={} stride={} "
      "before_host_csr={:08X} before_guest_csr={:08X} after_host_csr={:08X} after_guest_csr={:08X} "
      "restart_backedges_unobserved=1 delegated_task_coverage=0 "
      "contract=direct_Main_dispatches_with_certified_input_delegation_excluded",
      id.thread, id.iteration, id.ticket, id.visit, r.publication, id.list_index, id.main, id.list,
      id.caller, id.entry_sp, r.owner, r.mask, r.traversal_entry_sp, r.owner_disabled, r.epoch_before,
      r.epoch_after, r.restart_after, r.selected, r.returned, r.unwind, r.nested, r.unknown_nested,
      r.delegates, r.delegate_returns, r.delegate_unwind, r.delegate_lost, r.delegate_stored,
      r.active_delegate != 0, r.restart_requests,
      r.lost_events, r.unreadable, r.unknown_targets, r.traversals, r.traversal_returns, r.stored,
      r.pending, r.list_normal, r.invalidated, r.saturated, live, r.Qualified(live), r.Outcome(live),
      REXCVAR_GET(task_dispatch_census_stride), r.before.host, r.before.guest, r.after.host, r.after.guest);
    for (std::uint32_t slot = 0; slot < r.stored; ++slot) {
      const auto& e = r.events[slot]; const auto& s = e.selected;
      REXLOG_INFO("task-dispatch-event: schema=2 thread={:016X} iteration={} ticket={} visit={} publication={} "
        "list_index={} slot={} ordinal={} task={:08X} vtable={:08X} target={:08X} loaded_slot={:08X} "
        "callback={:08X} callback_kind={} readable={} input_owner={:08X} delegate_mask={:08X} "
        "next_task={:08X} mask={:08X} epoch={:08X} "
        "task_disabled={:08X} task_epoch={:08X} task_mask={:08X} returned={} return_next={:08X} "
        "restart={:08X} return_epoch={:08X} selected_host_csr={:08X} selected_guest_csr={:08X} "
        "after_host_csr={:08X} after_guest_csr={:08X}",
        id.thread, id.iteration, id.ticket, id.visit, r.publication, id.list_index, slot + 1, e.ordinal,
        s.task, s.vtable, s.target, s.loaded_slot, s.callback, static_cast<std::uint32_t>(s.kind),
        s.readable, s.input_owner, e.delegate_mask, s.next_task, s.mask, s.epoch,
        s.task_disabled, s.task_epoch, s.task_mask, e.returned,
        e.return_next, e.restart, e.return_epoch, s.controls.host, s.controls.guest, e.after.host, e.after.guest);
    }
    for (std::uint32_t slot = 0; slot < r.delegate_stored; ++slot) {
      const auto& d = r.delegate_events[slot];
      REXLOG_INFO("task-dispatch-delegate: schema=2 thread={:016X} iteration={} ticket={} visit={} publication={} "
        "list_index={} ordinal={} parent_ordinal={} channel={} caller={:08X} channel_state={:08X} "
        "list={:08X} entry_sp={:08X} inner={:08X} mask={:08X} traversal_sp={:08X} normal={} "
        "traversal_seen={} traversal_normal={} invalidated={} before_host_csr={:08X} before_guest_csr={:08X} "
        "after_host_csr={:08X} after_guest_csr={:08X}",
        id.thread, id.iteration, id.ticket, id.visit, r.publication, id.list_index, d.ordinal,
        d.parent_ordinal, d.channel, d.caller, d.channel_state, d.list, d.entry_sp, d.inner, d.mask,
        d.traversal_sp, d.normal, d.traversal_seen, d.traversal_normal, d.invalidated,
        d.before.host, d.before.guest, d.after.host, d.after.guest);
    }
    REXLOG_INFO("task-dispatch-end: schema=2 thread={:016X} iteration={} ticket={} visit={} publication={} "
      "list_index={} stored={} delegate_stored={} qualified={} list_normal={}", id.thread, id.iteration,
      id.ticket, id.visit, r.publication, id.list_index, r.stored, r.delegate_stored, r.Qualified(live), r.list_normal);
  }
  static void Summary() {
    for (std::uint32_t index = 0; index < 2; ++index) {
      const auto& t = state.totals[index];
      REXLOG_INFO("task-dispatch-summary: schema=2 list_index={} entries={} admitted={} reserved={} "
        "skipped={} suppressed={} windows={} published={} qualified={} invalid={} normal={} lost={} "
        "selected={} returned={} rejected={} unmatched={} errors={} saturated={} stride={} "
        "window_limit=32 event_limit=256 delegate_limit=64 contract=per_thread_finalized_reserved_windows",
        index + 1, state.entries, t.budget.visits, t.budget.reserved, t.budget.skipped, t.budget.suppressed,
        t.windows, t.published, t.qualified, t.invalid, t.normal, t.lost, t.selected, t.returned,
        state.rejected, state.unmatched, state.errors, state.saturated, REXCVAR_GET(task_dispatch_census_stride));
    }
  }
  ListScope* previous_ = nullptr;
  ListScope* root_ = nullptr;
  TraversalScope* parent_traversal_ = nullptr;
  Record* record_ = nullptr;
  Delegate delegate_{};
  Identity identity_{};
  std::uint32_t inner_ = 0, mask_ = 0, index_ = 0;
  bool enabled_ = false, completed_ = false, delegated_ = false;
};

class TraversalScope {
 public:
  explicit TraversalScope(const PPCContext& ctx) noexcept {
    if (!Enabled()) return;
    enabled_ = true; FpGuard fp;
    previous_ = state.traversal; owner_ = state.list; state.traversal = this;
    if (owner_ && owner_->IsDelegate()) {
      delegated_ = true;
      try {
        auto& d = owner_->Delegation(); std::uint32_t copied = 0;
        if (previous_ != owner_->ParentTraversal() || !owner_->Live() || d.traversal_seen ||
            ctx.lr != 0x821F0890 || ctx.r1.u32 != d.entry_sp - 96 || ctx.r31.u32 != d.list ||
            ctx.r3.u32 != d.inner || ctx.r5.u32 != d.mask ||
            !Offset(d.list, 52, copied) || copied != d.inner) { owner_->Invalidate(true); return; }
        d.traversal_seen = true; d.traversal_sp = ctx.r1.u32;
        entry_sp_ = ctx.r1.u32; entered_ = true; owner_->UpdateDelegation();
      } catch (...) { owner_->Invalidate(true); owner_->Error(); }
      return;
    }
    if (previous_ && owner_) owner_->Invalidate(true);
    if (!owner_ || !(record_ = owner_->Get())) return;
    try {
      std::uint32_t copied = 0, disabled = 0, epoch = 0;
      if (previous_ || !owner_->Live() || ctx.lr != 0x821F0890 ||
          ctx.r31.u32 != owner_->Id().list || ctx.r3.u32 != owner_->Inner() ||
          ctx.r5.u32 != owner_->Mask() || !Offset(owner_->Id().list, 52, copied) ||
          copied != ctx.r3.u32 || !Offset(copied, 0, disabled) || !Offset(copied, 24, epoch)) {
        owner_->Invalidate(); return;
      }
      entry_sp_ = ctx.r1.u32;
      entered_ = record_->EnterTraversal(entry_sp_, copied, ctx.r5.u32, disabled, epoch);
    } catch (...) { owner_->Error(); }
  }
  TraversalScope(const TraversalScope&) = delete;
  TraversalScope& operator=(const TraversalScope&) = delete;
  ~TraversalScope() {
    if (!enabled_) return;
    FpGuard fp;
    if (entered_ && !completed_) {
      if (delegated_) { owner_->Invalidate(); owner_->UpdateDelegation(); }
      else record_->EndTraversal(false, 0, 0);
    }
    state.traversal = previous_;
  }
  void Complete(const PPCContext& ctx) noexcept {
    if (!entered_) return;
    FpGuard fp;
    if (delegated_) {
      try {
        auto& d = owner_->Delegation();
        const bool valid = !completed_ && state.traversal == this && state.list == owner_ &&
            owner_->Live() && ctx.lr == 0x821F0890 && ctx.r1.u32 == entry_sp_ && ctx.r31.u32 == d.list;
        d.traversal_normal = true; // Literal nested original return, not the outer callback return.
        if (!valid) owner_->Invalidate();
        owner_->UpdateDelegation();
      } catch (...) { owner_->Error(); }
      completed_ = true; return;
    }
    try {
      std::uint32_t epoch = 0, restart = 0;
      const bool valid = !completed_ && Live() && ctx.lr == 0x821F0890 && ctx.r1.u32 == entry_sp_ &&
          ctx.r31.u32 == owner_->Id().list && Offset(record_->owner, 24, epoch) &&
          Offset(record_->owner, 28, restart, true) && Live();
      if (!valid) owner_->Invalidate();
      // Literal original return is separate from identity validity.
      record_->EndTraversal(true, epoch, restart);
    } catch (...) { owner_->Error(); record_->EndTraversal(true, 0, 0); }
    completed_ = true;
  }
  void Selected(std::uint32_t sp, std::uint32_t task, std::uint32_t target, std::uint32_t mask,
                std::uint32_t inner, std::uint32_t next, std::uint32_t guest) noexcept {
    if (!entered_ || delegated_) return; // Explicitly excluded delegated tasks, not unobserved direct calls.
    FpGuard fp;
    Selection s; s.task = task; s.target = target; s.mask = mask; s.next_task = next;
    s.kind = Kind(target); s.controls = {fp.saved, guest};
    bool seam_seen = false, captured = false;
    try {
      if (!Live() || !record_->Seam(sp, inner, mask)) { FailedSeam(); Count(state.unmatched); return; }
      seam_seen = true;
      s.readable = Range(task, 24) && Read(task, s.vtable) && Read(s.vtable, s.loaded_slot) &&
          Offset(task, 4, s.task_disabled) && Offset(task, 16, s.task_epoch) &&
          Offset(task, 20, s.task_mask) && Offset(inner, 24, s.epoch);
      if (s.kind != CallbackKind::Unknown)
        s.readable = s.readable && Offset(task, s.kind == CallbackKind::Offset24 ? 24 : 36, s.callback);
      if (s.target == 0x82141998 && s.callback == 0x82229C18)
        s.readable = s.readable && Offset(task, 28, s.input_owner);
      record_->Select(s); captured = true;
      if (!Live()) FailedSeam();
    } catch (...) {
      if (seam_seen && !captured) { s.readable = false; record_->Select(s); }
      FailedSeam(); owner_->Error();
    }
  }
  void Returned(std::uint32_t sp, std::uint32_t inner, std::uint32_t mask,
                std::uint32_t next, std::uint32_t guest) noexcept {
    if (!entered_ || delegated_) return;
    FpGuard fp;
    try {
      // No read of the selected task, its vtable, callback or next-task memory:
      // retail callbacks may delete or mutate those objects before returning.
      std::uint32_t restart = 0, epoch = 0;
      if (!Live() || !record_->Seam(sp, inner, mask)) { FailedSeam(); Count(state.unmatched); return; }
      if (!Offset(inner, 28, restart, true) || !Offset(inner, 24, epoch)) owner_->Invalidate();
      if (!record_->Returned(next, restart, epoch, {fp.saved, guest})) Count(state.unmatched);
      if (!Live()) FailedSeam();
    } catch (...) { FailedSeam(); owner_->Error(); }
  }
  bool MatchesParent(const ListScope* list) const noexcept {
    return entered_ && !delegated_ && !completed_ && owner_ == list && record_ == list->Get() &&
        record_ && record_->traversal_open && !record_->list_normal;
  }
 private:
  void FailedSeam() noexcept {
    // A failed return/selection must not leave a borrowable previous pending
    // ordinal. "unwind" counts retired selections without a matched return,
    // including identity/read exceptions; it does not assert a guest unwind.
    record_->RetirePending(); owner_->Invalidate();
  }
  bool Live() const { return entered_ && !completed_ && state.traversal == this &&
      state.list == owner_ && owner_->Live(); }
  TraversalScope* previous_ = nullptr;
  ListScope* owner_ = nullptr;
  Record* record_ = nullptr;
  std::uint32_t entry_sp_ = 0;
  bool enabled_ = false, entered_ = false, completed_ = false, delegated_ = false;
};
inline bool ParentFrameMatches(const TraversalScope* frame, const ListScope* list) noexcept {
  return frame && list && frame->MatchesParent(list);
}
inline bool CanDelegate(const TraversalScope* frame, const ListScope* list) noexcept {
  return state.traversal == frame && state.list == list && ParentFrameMatches(frame, list);
}
// Read-only certificate for a currently selected, direct Main+4 callback. Copies
// already observed task values; a failed lookup must not alter parent accounting.
inline bool CopyPending(Identity& origin, Event& event, std::uint32_t& publication) noexcept {
  FpGuard fp;
  try {
    auto* list = state.list;
    auto* traversal = state.traversal;
    if (!Enabled() || state.saturated || !list || list->IsDelegate() ||
        !CanDelegate(traversal, list) || !list->Live()) return false;
    const auto* record = list->Get();
    if (!record || record->identity != list->Id() || record->identity.list_index != 2 ||
        !Valid(record->identity) || record->invalidated || record->saturated ||
        record->active_delegate || !record->publication || record->publication > kWindowLimit ||
        record->stored > kEventLimit || !record->PendingParent(record->selected)) return false;
    const auto slot = record->pending_slot;
    const auto copied_origin = record->identity;
    const auto copied_event = record->events[slot];
    const auto copied_publication = record->publication;
    if (!copied_event.selected.readable || copied_event.returned || !Serial(copied_event.ordinal) ||
        !list->Live() || !CanDelegate(traversal, list) || list->Get() != record ||
        record->invalidated || record->saturated || state.saturated || record->active_delegate ||
        record->identity != copied_origin || record->publication != copied_publication ||
        record->pending_slot != slot || !record->PendingParent(copied_event.ordinal)) return false;
    origin = copied_origin; event = copied_event; publication = copied_publication;
    return true;
  } catch (...) { return false; }
}
// Physical hooks are AFTER0438 mtctr and AFTERactual043C bctrl. BEFORE0440
// would also receive skipped tasks and is intentionally not used.
inline void Selected(std::uint32_t sp, std::uint32_t task, std::uint32_t target,
                     std::uint32_t mask, std::uint32_t owner, std::uint32_t next,
                     std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  FpGuard fp;
  if (state.traversal) state.traversal->Selected(sp, task, target, mask, owner, next, guest);
  else if (state.list && state.list->Get()) { state.list->Invalidate(); Count(state.unmatched); }
}
inline void Returned(std::uint32_t sp, std::uint32_t owner, std::uint32_t mask,
                     std::uint32_t next, std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  FpGuard fp;
  if (state.traversal) state.traversal->Returned(sp, owner, mask, next, guest);
  else if (state.list && state.list->Get()) { state.list->Invalidate(); Count(state.unmatched); }
}
} // namespace thps8::task_dispatch::runtime
#endif
