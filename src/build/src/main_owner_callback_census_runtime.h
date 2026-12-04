#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "main_owner_callback_census.h"
#include "task_dispatch_census_runtime.h"

REXCVAR_DEFINE_BOOL(main_owner_callback_census, false, "Guest",
    "Copy selected Main task owner and actual child-entry metadata; no scheduling authority")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(main_owner_callback_census_stride, 256, "Guest",
    "First8 matching pending callbacks then modulo stride1..1024; max128 scopes and64 children/scope")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::main_owner_callback::runtime {
namespace parent = task_dispatch::runtime;
using parent::FpGuard;
class Scope;
class ChildScope;
// Value-only lineage for observers that may run under a guest lock. Copying
// this is not live memory authority; final live checks happen outside the body.
struct CachedChild {
  SelectionCertificate selection{};
  ChildToken token{};
  std::uint32_t child = 0, owner = 0, entry_sp = 0;
};
struct State {
  Scope* current = nullptr;
  ChildScope* child = nullptr;
  Census census;
  std::uint64_t entries = 0, published = 0, complete = 0, invalid = 0,
                rejected = 0, unmatched = 0, nested = 0, errors = 0, unpublished_unwind = 0;
  bool saturated = false, suppression_reported = false;
};
inline thread_local State state;
inline bool Enabled() noexcept {
  return REXCVAR_GET(main_owner_callback_census) && parent::Enabled();
}
inline void Count(std::uint64_t& value) noexcept { task_dispatch::Inc(value, state.saturated); }
inline bool CopyCertificate(SelectionCertificate& value) noexcept {
  task_dispatch::Event event;
  if (!parent::CopyPending(value.origin, event, value.publication)) return false;
  value.selected = event.selected; value.ordinal = event.ordinal; value.current = true;
  return Valid(value);
}
inline OwnerSnapshot ReadOwner(std::uint32_t task, std::uint32_t callback) {
  OwnerSnapshot value;
  value.readable = parent::Offset(task, 28, value.address) &&
      task_dispatch::Range(value.address, 7652) &&
      parent::Read(value.address, value.vtable) &&
      parent::Offset(value.address, callback == kDispatch ? 5140 : 5152, value.task_field) &&
      parent::Offset(value.address, 7648, value.head) && parent::Offset(value.address, 8, value.clock);
  return value;
}
inline ChildSnapshot ReadSnapshot(std::uint32_t address) {
  ChildSnapshot value; value.address = address;
  value.readable = task_dispatch::Range(address, 4464) &&
      parent::Offset(address, 4412, value.owner) && parent::Offset(address, 4408, value.flags) &&
      parent::Offset(address, 4456, value.input.begin) && parent::Offset(address, 4460, value.input.end) &&
      parent::Offset(address, 4320, value.peers[0].address) &&
      parent::Offset(address, 4324, value.peers[1].address);
  if (!value.readable) return value;
  for (auto& peer : value.peers) {
    if (!peer.address) continue;
    peer.readable = task_dispatch::Range(peer.address, 4464) &&
        parent::Offset(peer.address, 4412, peer.owner) &&
        parent::Offset(peer.address, 4448, peer.outgoing.begin) &&
        parent::Offset(peer.address, 4452, peer.outgoing.end);
  }
  return value;
}

class Scope {
 public:
  Scope(std::uint32_t callback, const PPCContext& ctx) noexcept {
    if (!Enabled()) return;
    enabled_ = true; FpGuard fp; Count(state.entries);
    previous_ = state.current; state.current = this;
    if (previous_ || state.child) {
      if (previous_) previous_->Fail(true);
      Count(state.nested); Count(state.rejected); return;
    }
    try {
      SelectionCertificate cert;
      if (!CopyCertificate(cert) || callback != cert.selected.callback ||
          ctx.r3.u32 != cert.selected.task || ctx.r31.u32 != cert.selected.next_task ||
          ctx.lr != 0x821F0440 || ctx.r1.u32 != cert.origin.entry_sp - 240) {
        Count(state.rejected); return;
      }
      const auto owner = ReadOwner(ctx.r3.u32, callback);
      SelectionCertificate current;
      if (!CopyCertificate(current) || !SameSelection(cert, current)) {
        Count(state.rejected); return;
      }
      token_ = state.census.Begin(cert, callback, ctx.r3.u32, owner, ctx.r1.u32,
          static_cast<std::uint32_t>(ctx.lr), {fp.saved, ctx.fpscr.csr},
          REXCVAR_GET(main_owner_callback_census_stride));
      if (token_) {
        invocation_ = state.census.counters().entries;
        publication_ = state.census.counters().reserved;
        saved_r31_ = ctx.r31.u32;
      }
      if (state.census.counters().suppressed && !state.suppression_reported) {
        state.suppression_reported = true;
        REXLOG_INFO("main-owner-callback-saturated: schema=1 limit=128 reserved={} published={} suppressed={}",
          state.census.counters().reserved, state.published, state.census.counters().suppressed);
      }
    } catch (...) { Error(); }
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;
  ~Scope() {
    if (!enabled_) return;
    FpGuard fp;
    // A child unwind may still carry a retail guest critical section. Retire
    // cached observer state only; publish loss on a later normal safe boundary.
    if (!completed_) {
      if (token_) {
        state.census.Finish(token_, {}, false, {fp.saved, 0});
        Count(state.unpublished_unwind); Count(state.invalid);
      }
      state.current = previous_;
      return;
    }
    if (token_) {
      SelectionCertificate cert;
      bool live = false;
      try { live = Live(cert, false); } catch (...) { Error(); }
      const bool complete = live && !state.saturated && state.census.record().CompleteObservation();
      Count(complete ? state.complete : state.invalid);
      try { Publish(live, complete); Count(state.published); } catch (...) { Count(state.errors); }
    }
    state.current = previous_;
    if (!previous_ && (token_ || state.entries <= 8 || state.entries % 120 == 0))
      try { Summary(); } catch (...) { Count(state.errors); }
  }
  Token GetToken() const noexcept { return token_; }
  bool CachedOpen(Token token) const noexcept {
    const auto& r = state.census.record();
    return token_ && token == token_ && state.current == this && !completed_ &&
        r.active && r.token == token_ && !r.invalidated && !r.saturated && !state.saturated;
  }
  bool Live(SelectionCertificate& copy, bool require_open = true) const noexcept {
    return token_ && state.current == this && (!require_open || !completed_) &&
        state.census.record().token == token_ && CopyCertificate(copy) &&
        SameSelection(state.census.record().selection, copy);
  }
  void Fail(bool nested = false) noexcept {
    if (token_) state.census.Invalidate(token_, nested);
    Count(state.rejected);
  }
  void Error() noexcept { Fail(); Count(state.errors); }
  void Virtual(std::uint32_t sp, std::uint32_t owner, std::uint32_t target,
               std::uint32_t guest) noexcept {
    if (!token_) return;
    FpGuard fp;
    SelectionCertificate cert;
    if (!Live(cert) || state.child || sp != state.census.record().entry_sp ||
        !state.census.Target(token_, 0x822367E8, owner, target, {fp.saved, guest})) {
      Fail(); Count(state.unmatched);
    }
  }
  void Complete(const PPCContext& ctx) noexcept {
    if (!token_) { completed_ = true; return; }
    FpGuard fp;
    SelectionCertificate cert;
    const auto& r = state.census.record();
    if (completed_ || !Live(cert) || state.child || ctx.r1.u32 != r.entry_sp ||
        ctx.lr != r.entry_lr || ctx.r31.u32 != saved_r31_) Fail();
    state.census.Finish(token_, cert, true, {fp.saved, ctx.fpscr.csr}, ctx.r3.u32);
    completed_ = true;
  }
 private:
  void Publish(bool live, bool complete) {
    const auto& r = state.census.record(); const auto& p = r.selection;
    const auto& id = p.origin; const auto& owner = r.owner;
    REXLOG_INFO("main-owner-callback-census: schema=1 id={} publication={} token={} "
      "thread={:016X} iteration={} ticket={} visit={} parent_publication={} parent_ordinal={} "
      "main={:08X} list={:08X} list_caller={:08X} list_sp={:08X} task={:08X} task_vtable={:08X} "
      "callback={:08X} entry_sp={:08X} entry_lr={:08X} owner={:08X} owner_vtable={:08X} "
      "owner_task={:08X} head={:08X} clock={:08X} owner_readable={} target_seen={} target_site={:08X} "
      "target_owner={:08X} target={:08X} stored={} child_entries={} child_returns={} child_unwinds={} "
      "child_missing={} child_lost={} aliases={} cross_owner_peers={} nested={} unreadable={} "
      "unknown_targets={} identity_loss={} pending_child={} normal_return={} result={:08X} invalidated={} saturated={} "
      "identity_live={} complete_observation={} entry_host_csr={:08X} entry_guest_csr={:08X} "
      "target_host_csr={:08X} target_guest_csr={:08X} return_host_csr={:08X} return_guest_csr={:08X} "
      "stride={} payload_coverage=0 statistics_child_coverage=0 "
      "contract=sampled_pending_Main_task_intersection_not_child_graph_or_lifetime_or_scheduling",
      invocation_, publication_, r.token.generation, id.thread, id.iteration, id.ticket, id.visit,
      p.publication, p.ordinal, id.main, id.list, id.caller, id.entry_sp, p.selected.task,
      p.selected.vtable, r.callback, r.entry_sp, r.entry_lr, owner.address, owner.vtable,
      owner.task_field, owner.head, owner.clock, owner.readable, r.target_seen, r.target_site,
      r.target_owner, r.target, r.stored, r.child_entries, r.child_returns, r.child_unwinds,
      r.child_missing, r.child_lost, r.aliases, r.cross_owner_peers, r.nested, r.unreadable,
      r.unknown_targets, r.identity_loss, bool(r.pending_child), r.normal_return, r.result, r.invalidated,
      r.saturated || state.saturated, live, complete, r.entry_controls.host, r.entry_controls.guest,
      r.target_controls.host, r.target_controls.guest, r.return_controls.host, r.return_controls.guest,
      REXCVAR_GET(main_owner_callback_census_stride));
    for (std::uint32_t index = 0; index < r.stored; ++index) {
      const auto& e = r.children[index]; const auto& child = e.before;
      const auto& a = child.peers[0]; const auto& b = child.peers[1];
      REXLOG_INFO("main-owner-callback-child: schema=1 thread={:016X} token={} publication={} ordinal={} "
        "caller={:08X} entry_sp={:08X} child={:08X} owner={:08X} flags={:08X} readable={} "
        "input_begin={:08X} input_end={:08X} input_bytes={:08X} input_positive={} "
        "peer0={:08X} peer0_owner={:08X} peer0_begin={:08X} peer0_end={:08X} peer0_bytes={:08X} peer0_readable={} "
        "peer1={:08X} peer1_owner={:08X} peer1_begin={:08X} peer1_end={:08X} peer1_bytes={:08X} peer1_readable={} "
        "owner_equal={} values_valid={} repeated_child={} peer_alias={} peer0_self={} peer1_self={} "
        "peer0_cross_owner={} peer1_cross_owner={} peer0_positive={} peer1_positive={} normal_return={} result={:08X} "
        "entry_host_csr={:08X} entry_guest_csr={:08X} return_host_csr={:08X} return_guest_csr={:08X}",
        id.thread, r.token.generation, publication_, e.ordinal, e.caller, e.entry_sp, child.address,
        child.owner, child.flags, child.readable, child.input.begin, child.input.end, e.input_bytes, e.input_positive,
        a.address, a.owner, a.outgoing.begin, a.outgoing.end, e.peer_bytes[0], a.readable,
        b.address, b.owner, b.outgoing.begin, b.outgoing.end, e.peer_bytes[1], b.readable,
        e.owner_equal, e.values_valid, e.repeated_child, e.peer_alias, e.peer_self[0], e.peer_self[1],
        e.peer_cross_owner[0], e.peer_cross_owner[1], e.peer_positive[0], e.peer_positive[1],
        e.normal_return, e.result, e.entry_controls.host,
        e.entry_controls.guest, e.return_controls.host, e.return_controls.guest);
    }
    REXLOG_INFO("main-owner-callback-end: schema=1 thread={:016X} token={} publication={} stored={} complete_observation={}",
      id.thread, r.token.generation, publication_, r.stored, complete);
  }
  static void Summary() {
    const auto& c = state.census.counters();
    REXLOG_INFO("main-owner-callback-summary: schema=1 entries={} admitted={} reserved={} skipped={} suppressed={} "
      "published={} complete={} invalid={} rejected={} unmatched={} nested={} errors={} "
      "model_rejected={} model_errors={} normal={} unwind={} unpublished_unwind={} stride={} record_limit=128 child_limit=64 saturated={} "
      "sampling=first8_then_matching_pending_callback_mod_stride contract=sampled_pending_Main_task_intersection",
      state.entries, c.entries, c.reserved, c.skipped, c.suppressed, state.published, state.complete,
      state.invalid, state.rejected, state.unmatched, state.nested, state.errors, c.rejected,
      c.errors, c.normal_returns, c.unwinds, state.unpublished_unwind, REXCVAR_GET(main_owner_callback_census_stride),
      c.saturated || state.saturated);
  }
  Scope* previous_ = nullptr;
  Token token_{};
  std::uint64_t invocation_ = 0, publication_ = 0;
  std::uint32_t saved_r31_ = 0;
  bool enabled_ = false, completed_ = false;
};

class ChildScope {
 public:
  explicit ChildScope(const PPCContext& ctx) noexcept {
    if (!Enabled()) return;
    enabled_ = true; FpGuard fp;
    previous_ = state.child; owner_ = state.current; state.child = this;
    if (!owner_ || !owner_->GetToken()) return;
    if (previous_) { owner_->Fail(true); Count(state.nested); return; }
    try {
      SelectionCertificate cert;
      if (!owner_->Live(cert)) { owner_->Fail(); return; }
      const auto& r = state.census.record();
      if (ctx.lr != 0x82237AF4 || r.entry_sp <= 224 || ctx.r1.u32 != r.entry_sp - 112 ||
          r.callback != kDispatch || !r.target_seen || r.target != 0x822FCC98 ||
          r.stored >= kChildLimit) {
        // Retain failure/cap accounting without following an unqualified or
        // unretained child pointer. No placeholder is claimed as guest data.
        state.census.BeginChild(owner_->GetToken(), static_cast<std::uint32_t>(ctx.lr),
            ctx.r1.u32, {}, {fp.saved, ctx.fpscr.csr});
        owner_->Fail(); return;
      }
      const auto snapshot = ReadSnapshot(ctx.r3.u32);
      if (!owner_->Live(cert)) { owner_->Fail(); return; }
      token_ = state.census.BeginChild(owner_->GetToken(), static_cast<std::uint32_t>(ctx.lr),
          ctx.r1.u32, snapshot, {fp.saved, ctx.fpscr.csr});
      entry_sp_ = ctx.r1.u32; caller_ = ctx.lr; saved_r31_ = ctx.r31.u32;
    } catch (...) { owner_->Error(); }
  }
  ChildScope(const ChildScope&) = delete;
  ChildScope& operator=(const ChildScope&) = delete;
  bool CopyCached(CachedChild& value) const noexcept {
    const auto& r = state.census.record();
    if (!token_ || completed_ || state.child != this || state.current != owner_ ||
        !owner_ || !owner_->CachedOpen(token_.scope) || r.pending_child != token_ ||
        !token_.ordinal || token_.ordinal > r.stored) return false;
    const auto& e = r.children[token_.ordinal - 1];
    if (!e.values_valid || !e.owner_equal || e.normal_return) return false;
    value = {r.selection, token_, e.before.address, e.before.owner, entry_sp_};
    return true;
  }
  // Only outer child entry/normal return may call this. Physical hooks use
  // CopyCached exclusively: no Main read or heap query while guest locks hold.
  bool CopyLive(CachedChild& value) const noexcept {
    SelectionCertificate live;
    return CopyCached(value) && owner_->Live(live) &&
        SameSelection(value.selection, live) && CopyCached(value);
  }
  ~ChildScope() {
    if (!enabled_) return;
    FpGuard fp;
    if (token_ && !completed_) state.census.EndChild(token_, false, {fp.saved, 0});
    state.child = previous_;
  }
  void Complete(const PPCContext& ctx) noexcept {
    if (!token_) return;
    FpGuard fp;
    SelectionCertificate cert;
    if (completed_ || state.child != this || state.current != owner_ || !owner_->Live(cert) ||
        ctx.lr != caller_ || ctx.r1.u32 != entry_sp_ || ctx.r31.u32 != saved_r31_) owner_->Fail();
    state.census.EndChild(token_, true, {fp.saved, ctx.fpscr.csr}, ctx.r3.u32);
    completed_ = true;
  }
 private:
  ChildScope* previous_ = nullptr;
  Scope* owner_ = nullptr;
  ChildToken token_{};
  std::uint64_t caller_ = 0;
  std::uint32_t entry_sp_ = 0, saved_r31_ = 0;
  bool enabled_ = false, completed_ = false;
};

inline bool CopyCachedChild(CachedChild& value) noexcept {
  return state.child && state.child->CopyCached(value);
}
inline bool CopyLiveChild(CachedChild& value) noexcept {
  return state.child && state.child->CopyLive(value);
}

// AFTER822367E4 (7D6903A6 mtctr r11), immediately before the original tail
// bctr at822367E8. It changes neither guest LR nor call/return behavior.
inline void Virtual(std::uint32_t sp, std::uint32_t owner, std::uint32_t target,
                    std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  FpGuard fp;
  if (state.current) state.current->Virtual(sp, owner, target, guest);
  else Count(state.unmatched);
}
} // namespace thps8::main_owner_callback::runtime
#endif
