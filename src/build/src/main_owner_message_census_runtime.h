#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "main_owner_message_census.h"
#include "main_owner_callback_census_runtime.h"

REXCVAR_DEFINE_BOOL(main_owner_message_census, false, "Guest",
    "Observe peer copy/store and register-only handler returns inside qualified Main child scopes")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(main_owner_message_census_stride, 1, "Guest",
    "First8 qualified children then modulo stride1..1024; max128 scopes; no metadata or payload coverage")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::main_owner_message::runtime {
namespace parent = main_owner_callback::runtime;
using parent::FpGuard;
class ChildRun;
class DispatchRun;
enum class Phase { Selected, Prepared, Returned, Reset, Advance };
struct State {
  ChildRun* current = nullptr;
  DispatchRun* dispatch = nullptr;
  Census census;
  std::uint64_t published = 0, complete = 0, invalid = 0, errors = 0,
                unpublished_unwind = 0, nested = 0;
  bool saturated = false, suppression_reported = false;
};
inline thread_local State state;
inline void Count(std::uint64_t& value) noexcept { task_dispatch::Inc(value, state.saturated); }
inline ChildCertificate Convert(const parent::CachedChild& c) noexcept {
  return {c.selection, c.token.scope, c.token.ordinal, c.owner, c.child, c.entry_sp, true};
}

class ChildRun {
 public:
  explicit ChildRun(const PPCContext& ctx) noexcept {
    FpGuard fp;
    previous_ = state.current;
    if (previous_) {
      state.current = this; installed_ = true;
      previous_->Fail(true); Count(state.nested); return;
    }
    parent::CachedChild cached;
    if (!parent::CopyCachedChild(cached) || !REXCVAR_GET(main_owner_message_census)) return;
    state.current = this; installed_ = true;
    parent::CachedChild live;
    if (!parent::CopyLiveChild(live) || !Same(Convert(cached), Convert(live)) ||
        ctx.lr != 0x82237AF4 || ctx.r1.u32 != live.entry_sp || ctx.r3.u32 != live.child) return;
    stride_ = REXCVAR_GET(main_owner_message_census_stride);
    token_ = state.census.Begin(Convert(live), {fp.saved, ctx.fpscr.csr}, stride_, true);
    context_ = &ctx; entry_lr_ = ctx.lr; saved_r31_ = ctx.r31.u32;
  }
  ChildRun(const ChildRun&) = delete;
  ChildRun& operator=(const ChildRun&) = delete;
  ~ChildRun() {
    if (!installed_) return;
    FpGuard fp;
    // An unwound guest body may not have released its retail critical section.
    // Retire with cached integers only; never log or revalidate live here.
    if (token_ && !completed_) {
      state.census.Finish(token_, {}, false, 0, {fp.saved, 0});
      Count(state.unpublished_unwind);
    }
    state.current = previous_;
  }
  void Fail(bool nested = false) noexcept {
    if (token_) state.census.Invalidate(token_, nested);
  }
  Token GetToken() const noexcept { return token_; }
  bool Cached(const PPCContext* context = nullptr) const noexcept {
    parent::CachedChild cached;
    return token_ && !completed_ && state.current == this &&
        (!context || context_ == context) && state.census.record().active &&
        state.census.record().token == token_ && parent::CopyCachedChild(cached) &&
        Same(state.census.record().parent, Convert(cached));
  }
  // Physical hooks: copied CPU registers and bounded cached TLS only. No cvar,
  // heap query, Main authority refresh, allocation, logger or guest payload.
  void Observe(Phase phase, std::uint32_t path, std::uint32_t sp, std::uint32_t child,
               std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d,
               std::uint32_t guest) noexcept {
    if (!token_) return;
    FpGuard fp;
    parent::CachedChild cached;
    if (state.current != this || completed_ || !parent::CopyCachedChild(cached) ||
        !Same(state.census.record().parent, Convert(cached))) { Fail(); return; }
    const BodySeam at{sp, child, {fp.saved, guest}};
    switch (phase) {
      case Phase::Selected: state.census.PeerSelected(token_, path, at, a); break;
      case Phase::Prepared: state.census.CopyPrepared(token_, path, at, {a, b, c, d}); break;
      case Phase::Returned:
        // context_ is the bound host CPU context, not a guest-memory pointer.
        // LR is read raw after the literal copier return, not synthesized.
        if (!context_ || context_->lr > UINT32_MAX) { Fail(); return; }
        state.census.CopyReturned(token_, path, at,
            {static_cast<std::uint32_t>(context_->lr), b, a}); break;
      case Phase::Reset: state.census.ResetStored(token_, path, at, a, b); break;
      case Phase::Advance: state.census.AdvanceStored(token_, path, at, a, b); break;
    }
  }
  // Called only after the original child returns normally (retail locks exited),
  // before parent ChildScope retires. No child/peer/task/owner rereads at return.
  void Complete(const PPCContext& ctx) noexcept {
    if (!installed_ || completed_) return;
    FpGuard fp;
    completed_ = true;
    if (token_) {
      parent::CachedChild cached;
      const bool live = state.current == this && parent::CopyLiveChild(cached) &&
          Same(state.census.record().parent, Convert(cached));
      if (!live || state.dispatch || ctx.lr != entry_lr_ || ctx.r1.u32 != state.census.record().parent.entry_sp ||
          ctx.r31.u32 != saved_r31_ || context_ != &ctx) Fail();
      state.census.Finish(token_, live ? Convert(cached) : ChildCertificate{}, true,
          ctx.r3.u32, {fp.saved, ctx.fpscr.csr});
      const bool complete = live && !state.saturated && state.census.record().CompleteObservation();
      Count(complete ? state.complete : state.invalid);
      try { Publish(live, complete); Count(state.published); } catch (...) { Count(state.errors); }
    }
    if (!previous_) {
      try {
        const auto& c = state.census.counters();
        if (c.suppressed && !state.suppression_reported) {
          state.suppression_reported = true;
          REXLOG_INFO("main-owner-message-saturated: schema=4 limit=128 reserved={} published={} suppressed={}",
              c.reserved, state.published, c.suppressed);
        }
        if (token_ || c.entries <= 8 || c.entries % 120 == 0) Summary();
      } catch (...) { Count(state.errors); }
    }
  }
 private:
  void Publish(bool live, bool complete) {
    const auto& r = state.census.record(); const auto& p = r.parent;
    const auto& s = p.selection; const auto& id = s.origin;
    REXLOG_INFO("main-owner-message-census: schema=4 id={} publication={} token={} thread={:016X} "
      "iteration={} ticket={} visit={} parent_publication={} parent_ordinal={} callback_token={} child_ordinal={} "
      "task={:08X} owner={:08X} child={:08X} entry_sp={:08X} entry_lr={:08X} entry_r31={:08X} "
      "selected_peers={} prepared_copies={} copy_returns={} resets={} advances={} missing={} lost={} nested={} "
      "dispatch_stored={} handler_stored={} dispatch_entries={} dispatch_returns={} dispatch_unwinds={} "
      "nested_dispatches={} max_dispatch_depth={} depth_limit=4 "
      "candidate_stored={} candidate_entries={} candidate_admitted={} candidate_rejected={} candidate_closed={} "
      "userdata_stores={} candidate_linked={} candidate_lost={} pending_candidate={} candidate_limit=128 predicate_coverage=1 "
      "handler_entries={} handler_returns={} handler_unwinds={} pending_dispatch={} pending_handler={} "
      "unreadable={} identity_loss={} raw_mismatches={} normal_return={} result={:08X} invalidated={} saturated={} "
      "identity_live={} complete_observation={} raw_matches={} entry_host_csr={:08X} entry_guest_csr={:08X} "
      "return_host_csr={:08X} return_guest_csr={:08X} stride={} peer_paths=2 dispatch_limit=32 handler_limit=64 "
      "handler_coverage=1 metadata_coverage=0 payload_coverage=0 register_only=true "
      "contract=source_seam_copy_store_nested_handler_predicate_userdata_not_payload_lifetime_or_message_success",
      r.invocation, r.publication, r.token.generation, id.thread, id.iteration, id.ticket, id.visit,
      s.publication, s.ordinal, p.callback_token.generation, p.child_ordinal, s.selected.task,
      p.owner, p.child, p.entry_sp, static_cast<std::uint32_t>(entry_lr_), saved_r31_, r.selected_peers,
      r.prepared_copies, r.copy_returns, r.resets, r.advances, r.missing, r.lost, r.nested,
      r.dispatch_stored, r.handler_stored, r.dispatch_entries, r.dispatch_returns, r.dispatch_unwinds,
      r.nested_dispatches, r.max_dispatch_depth,
      r.candidate_stored, r.candidate_entries, r.candidate_admitted, r.candidate_rejected, r.candidate_closed,
      r.userdata_stores, r.candidate_linked, r.candidate_lost, bool(r.pending_candidate),
      r.handler_entries, r.handler_returns, r.handler_unwinds, bool(r.pending_dispatch), bool(r.pending_handler),
      r.unreadable, r.identity_loss, r.raw_mismatches, r.normal_return, r.result, r.invalidated,
      r.saturated || state.saturated, live, complete, r.RawMatches(), r.entry_controls.host,
      r.entry_controls.guest, r.return_controls.host, r.return_controls.guest, stride_);
    for (std::uint32_t path = 0; path < 2; ++path) {
      const auto& e = r.peers[path];
      REXLOG_INFO("main-owner-message-peer: schema=4 thread={:016X} token={} publication={} path={} "
        "selected={} prepared={} returned={} reset={} advanced={} peer={:08X} destination={:08X} source={:08X} "
        "size={:08X} size_register={:08X} return_size={:08X} reset_peer={:08X} stored_peer={:08X} "
        "reset_base={:08X} new_cursor={:08X} advance_size={:08X} return_lr={:08X} copy_target={:08X} "
        "positive_size={} size_matches={} branch_matches={} peer_matches={} reset_matches={} cursor_matches={} "
        "selected_host_csr={:08X} selected_guest_csr={:08X} prepared_host_csr={:08X} prepared_guest_csr={:08X} "
        "returned_host_csr={:08X} returned_guest_csr={:08X} reset_host_csr={:08X} reset_guest_csr={:08X} "
        "advance_host_csr={:08X} advance_guest_csr={:08X}",
        id.thread, r.token.generation, r.publication, path, e.selected, e.prepared, e.returned, e.reset, e.advanced,
        e.peer, e.arguments.destination, e.arguments.source, e.arguments.size, e.arguments.size_register,
        e.return_size, e.reset_peer, e.stored_peer, e.reset_base, e.new_cursor, e.advance_size,
        e.return_lr, e.copy_target, e.positive_size, e.size_matches, e.branch_matches, e.peer_matches,
        e.reset_matches, e.cursor_matches, e.selected_controls.host, e.selected_controls.guest,
        e.prepared_controls.host, e.prepared_controls.guest, e.returned_controls.host, e.returned_controls.guest,
        e.reset_controls.host, e.reset_controls.guest, e.advance_controls.host, e.advance_controls.guest);
    }
    for (std::uint32_t index = 0; index < r.candidate_stored; ++index) {
      const auto& e = r.candidates[index]; const auto& b = e.before; const auto& u = e.userdata;
      REXLOG_INFO("main-owner-message-candidate: schema=4 thread={:016X} token={} publication={} ordinal={} dispatch_ordinal={} "
        "entry_sp={:08X} mask={:08X} flags={:08X} handler={:08X} message={:08X} next={:08X} "
        "admitted={} userdata_seen={} closed={} handler_ordinal={} "
        "userdata_sp={:08X} userdata={:08X} userdata_handler={:08X} userdata_message={:08X} userdata_next={:08X} "
        "entry_host_csr={:08X} entry_guest_csr={:08X} userdata_host_csr={:08X} userdata_guest_csr={:08X} "
        "metadata_coverage=0 payload_coverage=0",
        id.thread, r.token.generation, r.publication, e.token.ordinal, e.token.dispatch.ordinal,
        b.sp, b.mask, b.flags, b.handler, b.message, b.next, e.admitted, e.userdata_seen, e.closed, e.handler_ordinal,
        u.sp, u.userdata, u.handler, u.message, u.next, b.controls.host, b.controls.guest,
        u.controls.host, u.controls.guest);
    }
    for (std::uint32_t index = 0; index < r.dispatch_stored; ++index) {
      const auto& e = r.dispatches[index];
      const auto& nb = e.nested_entry; const auto& na = e.nested_after;
      const auto b = e.depth ? RegisterDispatchEntry{nb.caller, nb.sp, nb.owner_table, 0,
          nb.saved_r31, nb.message, nb.controls} : e.register_entry;
      const auto a = e.depth ? DispatchReturn{na.lr, na.sp, 0, na.saved_r31,
          na.result, na.normal, na.controls} : e.after;
      REXLOG_INFO("main-owner-message-dispatch: schema=4 thread={:016X} token={} publication={} ordinal={} "
        "parent_dispatch_ordinal={} parent_handler_ordinal={} depth={} parent_message={:08X} "
        "return_parent_message={:08X} "
        "register_only={} caller={:08X} entry_sp={:08X} owner_table={:08X} child_register={:08X} "
        "entry_r31={:08X} message={:08X} handlers={} returns={} candidates={} last_candidate={} finished={} normal_return={} "
        "return_lr={:08X} return_sp={:08X} return_child={:08X} return_r31={:08X} result={:08X} "
        "entry_host_csr={:08X} entry_guest_csr={:08X} return_host_csr={:08X} return_guest_csr={:08X} "
        "metadata_coverage=0 payload_coverage=0",
        id.thread, r.token.generation, r.publication, e.token.ordinal,
        e.parent_dispatch.ordinal, e.parent_handler.ordinal, e.depth,
        e.depth ? nb.parent_message : 0, e.depth ? na.parent_message : 0, e.register_only,
        b.caller, b.sp, b.owner_table, b.child_register, b.saved_r31, b.message, e.handlers, e.returns,
        e.candidates, e.last_candidate,
        e.finished, a.normal, a.lr, a.sp, a.child_register, a.saved_r31, a.result,
        b.controls.host, b.controls.guest, a.controls.host, a.controls.guest);
    }
    for (std::uint32_t index = 0; index < r.handler_stored; ++index) {
      const auto& e = r.handlers[index]; const auto& b = e.register_before; const auto& a = e.after;
      REXLOG_INFO("main-owner-message-handler: schema=4 thread={:016X} token={} publication={} ordinal={} dispatch_ordinal={} "
        "nested_dispatch_ordinal={} candidate_ordinal={} "
        "register_only={} entry_sp={:08X} argument={:08X} message_register={:08X} handler={:08X} target={:08X} "
        "next={:08X} message_matches={} finished={} normal_return={} return_sp={:08X} return_lr={:08X} "
        "return_message={:08X} return_next={:08X} result={:08X} "
        "entry_host_csr={:08X} entry_guest_csr={:08X} return_host_csr={:08X} return_guest_csr={:08X} "
        "metadata_coverage=0 payload_coverage=0",
        id.thread, r.token.generation, r.publication, e.token.ordinal, e.token.dispatch.ordinal,
        e.nested_dispatch_ordinal, e.candidate_ordinal,
        e.register_only, b.sp, b.argument, b.message_register, b.handler, b.target, b.next,
        e.message_matches, e.finished, a.normal, a.sp, a.lr, a.message_register, a.next, a.result,
        b.controls.host, b.controls.guest, a.controls.host, a.controls.guest);
    }
    REXLOG_INFO("main-owner-message-end: schema=4 thread={:016X} token={} publication={} stored=2 "
        "dispatch_stored={} handler_stored={} candidate_stored={} nested_dispatches={} max_dispatch_depth={} "
        "complete_observation={} raw_matches={}",
        id.thread, r.token.generation, r.publication, r.dispatch_stored, r.handler_stored, r.candidate_stored,
        r.nested_dispatches, r.max_dispatch_depth, complete, r.RawMatches());
  }
  void Summary() {
    const auto& c = state.census.counters();
    REXLOG_INFO("main-owner-message-summary: schema=4 entries={} reserved={} skipped={} suppressed={} rejected={} "
      "published={} complete={} invalid={} normal={} unwind={} unpublished_unwind={} nested={} errors={} model_errors={} "
      "stride={} record_limit=128 depth_limit=4 candidate_limit=128 predicate_coverage=1 saturated={} handler_coverage=1 metadata_coverage=0 payload_coverage=0 "
      "register_only=true sampling=first8_then_qualified_child_mod_stride",
      c.entries, c.reserved, c.skipped, c.suppressed, c.rejected, state.published, state.complete, state.invalid,
      c.normal, c.unwind, state.unpublished_unwind, state.nested, state.errors, c.errors, stride_,
      c.saturated || state.saturated);
  }
  ChildRun* previous_ = nullptr;
  const PPCContext* context_ = nullptr;
  Token token_{};
  std::uint64_t entry_lr_ = 0;
  std::uint32_t saved_r31_ = 0, stride_ = 1;
  bool installed_ = false, completed_ = false;
};
// Dispatcher entry, physical handler seams and exit can all run under the
// retail child critical section. This entire scope is cached/register-only.
class DispatchRun {
 public:
  explicit DispatchRun(const PPCContext& ctx) noexcept {
    owner_ = state.current;
    if (!owner_) return;
    FpGuard fp;
    previous_ = state.dispatch;
    if (previous_) {
      // Inspect the suspended parent BEFORE installing this scope. This is a
      // cached CPU-context/token certificate, never a guest-message read.
      const bool parent_live = previous_->owner_ == owner_ && previous_->context_ == &ctx &&
          previous_->Cached() && bool(previous_->handler_);
      state.dispatch = this; installed_ = true;
      if (!parent_live || ctx.lr > UINT32_MAX) { owner_->Fail(true); Count(state.nested); return; }
      caller_ = static_cast<std::uint32_t>(ctx.lr);
      token_ = state.census.BeginNestedRegisterDispatch(previous_->handler_,
          {caller_, ctx.r1.u32, ctx.r3.u32, ctx.r28.u32, ctx.r31.u32, ctx.r4.u32,
           {fp.saved, ctx.fpscr.csr}});
      if (!token_) { Count(state.nested); return; }
      nested_ = true; context_ = &ctx; return;
    }
    state.dispatch = this; installed_ = true;
    if (!owner_->Cached(&ctx) || ctx.lr > UINT32_MAX) { owner_->Fail(); return; }
    caller_ = static_cast<std::uint32_t>(ctx.lr);
    const auto child_register = caller_ == 0x82231D74 ? ctx.r28.u32 : ctx.r26.u32;
    token_ = state.census.BeginRegisterDispatch(owner_->GetToken(),
        {caller_, ctx.r1.u32, ctx.r3.u32, child_register, ctx.r31.u32, ctx.r4.u32,
         {fp.saved, ctx.fpscr.csr}});
    context_ = &ctx;
  }
  DispatchRun(const DispatchRun&) = delete;
  DispatchRun& operator=(const DispatchRun&) = delete;
  ~DispatchRun() {
    if (!installed_) return;
    FpGuard fp;
    if (token_ && !completed_) {
      if (handler_) state.census.ReturnHandler(handler_, {0, 0, 0, 0, 0, false, {fp.saved, 0}});
      if (nested_) state.census.FinishNestedDispatch(token_, {0, 0, 0, 0, 0, false, {fp.saved, 0}});
      else state.census.FinishDispatch(token_, {0, 0, 0, 0, 0, false, {fp.saved, 0}});
    }
    state.dispatch = previous_;
  }
  void Predicate(std::uint32_t sp, std::uint32_t mask, std::uint32_t flags,
                 std::uint32_t handler, std::uint32_t message, std::uint32_t next,
                 std::uint32_t guest) noexcept {
    if (!token_) return;
    FpGuard fp;
    if (!Cached()) { Abandon(); owner_->Fail(); return; }
    if (handler_) { AbandonPending(); owner_->Fail(true); return; }
    state.census.Predicate(token_, {sp, mask, flags, handler, message, next, {fp.saved, guest}});
  }
  void Userdata(std::uint32_t sp, std::uint32_t userdata, std::uint32_t handler,
                std::uint32_t message, std::uint32_t next, std::uint32_t guest) noexcept {
    if (!token_) return;
    FpGuard fp;
    if (!Cached()) { Abandon(); owner_->Fail(); return; }
    if (handler_) { AbandonPending(); owner_->Fail(true); return; }
    state.census.UserdataStored(token_, {sp, userdata, handler, message, next, {fp.saved, guest}});
  }
  void Selected(std::uint32_t sp, std::uint32_t argument, std::uint32_t handler,
                std::uint32_t target, std::uint32_t message, std::uint32_t next,
                std::uint32_t guest) noexcept {
    if (!token_) return;
    FpGuard fp;
    if (!Cached()) { Abandon(); owner_->Fail(); return; }
    if (handler_) { AbandonPending(); owner_->Fail(true); return; }
    handler_ = state.census.SelectRegisterHandler(token_,
        {sp, argument, message, handler, target, next, {fp.saved, guest}});
  }
  void Returned(std::uint32_t sp, std::uint32_t result, std::uint32_t message,
                std::uint32_t next, std::uint32_t guest) noexcept {
    if (!token_) return;
    FpGuard fp;
    if (!Cached()) { Abandon(); owner_->Fail(); return; }
    if (!handler_ || context_->lr > UINT32_MAX) { AbandonPending(); owner_->Fail(); return; }
    state.census.ReturnHandler(handler_, {sp, static_cast<std::uint32_t>(context_->lr),
        message, next, result, true, {fp.saved, guest}});
    handler_ = {};
  }
  void Complete(const PPCContext& ctx) noexcept {
    if (!installed_ || completed_) return;
    FpGuard fp;
    if (token_) {
      if (!Cached() || context_ != &ctx || ctx.lr > UINT32_MAX) {
        Abandon(); owner_->Fail(); completed_ = true; return;
      }
      if (nested_) {
        state.census.FinishNestedDispatch(token_, {static_cast<std::uint32_t>(ctx.lr), ctx.r1.u32,
            ctx.r28.u32, ctx.r31.u32, ctx.r3.u32, true, {fp.saved, ctx.fpscr.csr}});
      } else {
        const auto child_register = caller_ == 0x82231D74 ? ctx.r28.u32 : ctx.r26.u32;
        state.census.FinishDispatch(token_, {static_cast<std::uint32_t>(ctx.lr), ctx.r1.u32,
            child_register, ctx.r31.u32, ctx.r3.u32, true, {fp.saved, ctx.fpscr.csr}});
      }
      handler_ = {};
    }
    completed_ = true;
  }
 private:
  void AbandonPending() noexcept {
    if (handler_) state.census.AbandonHandler(handler_);
    handler_ = {};
  }
  void Abandon() noexcept {
    AbandonPending();
    if (token_) state.census.AbandonDispatch(token_);
    token_ = {};
  }
  bool Cached() const noexcept {
    return token_ && !completed_ && state.dispatch == this && owner_ && context_ &&
        owner_->Cached(context_) && state.census.record().pending_dispatch == token_;
  }
  ChildRun* owner_ = nullptr;
  DispatchRun* previous_ = nullptr;
  const PPCContext* context_ = nullptr;
  DispatchToken token_{};
  HandlerToken handler_{};
  std::uint32_t caller_ = 0;
  bool installed_ = false, completed_ = false, nested_ = false;
};
inline void HandlerPredicate(std::uint32_t sp, std::uint32_t mask, std::uint32_t flags,
                             std::uint32_t handler, std::uint32_t message, std::uint32_t next,
                             std::uint32_t guest) noexcept {
  if (state.dispatch) state.dispatch->Predicate(sp, mask, flags, handler, message, next, guest);
}
inline void HandlerUserdata(std::uint32_t sp, std::uint32_t userdata, std::uint32_t handler,
                            std::uint32_t message, std::uint32_t next, std::uint32_t guest) noexcept {
  if (state.dispatch) state.dispatch->Userdata(sp, userdata, handler, message, next, guest);
}
inline void HandlerSelected(std::uint32_t sp, std::uint32_t argument, std::uint32_t handler,
                            std::uint32_t target, std::uint32_t message, std::uint32_t next,
                            std::uint32_t guest) noexcept {
  if (state.dispatch) state.dispatch->Selected(sp, argument, handler, target, message, next, guest);
}
inline void HandlerReturned(std::uint32_t sp, std::uint32_t result, std::uint32_t message,
                            std::uint32_t next, std::uint32_t guest) noexcept {
  if (state.dispatch) state.dispatch->Returned(sp, result, message, next, guest);
}
inline void Observe(Phase phase, std::uint32_t path, std::uint32_t sp, std::uint32_t child,
                    std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d,
                    std::uint32_t guest) noexcept {
  if (state.current) state.current->Observe(phase, path, sp, child, a, b, c, d, guest);
}
} // namespace thps8::main_owner_message::runtime
#endif
