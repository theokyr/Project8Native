#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "collector_publication_census.h"
#include "triangle_primitive_census_runtime.h"

REXCVAR_DEFINE_BOOL(collector_publication_census, false, "Guest",
    "Observe collector dispatch/final store for sampled accepted primitives; no guest writes or replay")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(collector_publication_census_stride, 256, "Guest",
    "First8 bound accepted primitives then accepted-invocation multiples of stride1..1024")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::collector_publication::runtime {
namespace triangle = triangle_primitive::runtime;
namespace parent = collision_query::runtime;
namespace traversal = collision_query::traversal::runtime;
using parent::FpGuard;
using parent::ReadOffset;
class ChildScope;
class CallbackScope;
struct State {
  ChildScope *child = nullptr;
  CallbackScope *callback = nullptr;
  Gate children, callbacks;
  Budget budget;
  std::uint64_t entries = 0, primitive_entries = 0, bindings = 0,
                dispatches = 0, callback_entries = 0, stores = 0,
                qualified = 0, invalid = 0, published = 0,
                normal_children = 0, lost_children = 0,
                rejected = 0, unmatched = 0, errors = 0;
  bool saturated = false, suppression_reported = false;
};
inline thread_local State state;
inline bool Enabled() noexcept {
  return REXCVAR_GET(collector_publication_census) && triangle::Enabled();
}
inline void Inc(std::uint64_t &value) noexcept {
  collision_query::Increment(value, state.saturated);
}

class ChildScope {
 public:
  explicit ChildScope(const PPCContext &ctx) noexcept {
    if (!Enabled()) return;
    enabled_ = true;
    FpGuard fp;
    previous_ = state.child;
    if (previous_) previous_->Invalidate(true);
    state.child = this;
    token_ = state.children.Enter();
    state.saturated |= state.children.saturated;
    Inc(state.entries);
    try {
      frame_ = traversal::state.frame;
      if (!token_ || !ValidStride(REXCVAR_GET(collector_publication_census_stride)) ||
          !frame_ || !frame_->CopyTriangleIdentity(pending_) ||
          pending_.frame_sp <= 896 ||
          ctx.lr != 0x824A5ACC || ctx.ctr.u32 != 0x8245E280 ||
          ctx.r1.u32 != pending_.frame_sp || ctx.r3.u32 != pending_.child ||
          ctx.r4.u32 != pending_.t + 32 || ctx.r5.u32 != pending_.record ||
          ctx.r6.u32 != pending_.collector || ctx.r24.u32 != pending_.t) {
        Inc(state.rejected); return;
      }
      saved30_ = ctx.r30.u64; saved31_ = ctx.r31.u64;
      valid_ = true;
    } catch (...) { Invalidate(); Inc(state.errors); }
  }
  ChildScope(const ChildScope &) = delete;
  ChildScope &operator=(const ChildScope &) = delete;
  ~ChildScope() {
    if (!enabled_) return;
    FpGuard fp;
    latch_ = false;
    if (record_.begun && record_.publication) {
      bool live = false;
      try { live = Live(); }
      catch (...) { Invalidate(); Inc(state.errors); }
      Inc(record_.child_normal ? state.normal_children : state.lost_children);
      if (record_.QualifiedPublication(live)) Inc(state.qualified);
      else Inc(state.invalid);
      try { Publish(live); Inc(state.published); }
      catch (...) { Inc(state.errors); }
    }
    state.child = previous_;
    state.children.Exit();
    state.saturated |= state.children.saturated;
    if (!state.children.depth && (state.entries <= 4 || state.entries % 120 == 0))
      try { Summary(); } catch (...) { Inc(state.errors); }
  }
  void Invalidate(bool nested = false) noexcept {
    valid_ = false; latch_ = false; record_.Invalidate(nested);
  }
  bool Live(Identity *copy = nullptr) {
    primitive::Identity current;
    const bool live = valid_ && state.child == this && state.children.Matches(token_) &&
        frame_ && traversal::state.frame == frame_ &&
        frame_->CopyTriangleIdentity(current) && current == pending_;
    if (live && copy) *copy = record_.identity;
    return live;
  }
  void PrimitiveEntering() noexcept {
    FpGuard fp;
    Inc(state.primitive_entries);
    latch_ = false; // Clear first, including an entry which will fail admission.
    if (primitive_seen_) { Invalidate(true); return; }
    primitive_seen_ = true;
  }
  void AcceptPrimitive(triangle::Scope &scope) noexcept {
    FpGuard fp;
    try {
      primitive::Record copied;
      std::uint64_t generation = 0;
      Identity identity;
      if (!primitive_seen_ || bound_ || !Live() ||
          !scope.CopyAcceptance(copied, generation) ||
          !BindPrimitive(identity, copied, pending_, generation, token_, true)) {
        // A failed copy/bind is terminal for this child observer. A later
        // duplicate handoff cannot resurrect it after identity temporarily heals.
        Invalidate();
        Inc(state.rejected); return;
      }
      bound_ = true;
      const auto decision = state.budget.Next(REXCVAR_GET(collector_publication_census_stride));
      state.saturated |= state.budget.saturated;
      if (!decision.invocation ||
          !record_.BeginAcceptance(identity, decision.invocation, decision.publication,
                                   token_, copied.output)) {
        Invalidate(); Inc(state.rejected); return;
      }
      latch_ = true;
      Inc(state.bindings);
      if (state.budget.suppressed && !state.suppression_reported) {
        state.suppression_reported = true;
        REXLOG_INFO("collector-publication-saturated: schema=1 limit=128 reserved={} "
                    "published={} suppressed={} contract=sampled_accepted_primitive_intersection",
                    state.budget.reserved, state.published, state.budget.suppressed);
      }
    } catch (...) { Invalidate(); Inc(state.errors); }
  }
  void BeforeDispatch(std::uint32_t sp, std::uint32_t a3, std::uint32_t a4,
                      std::uint32_t a5, std::uint32_t r24, std::uint32_t r30,
                      std::uint32_t r31, std::uint32_t target,
                      std::uint32_t guest_csr) noexcept {
    FpGuard fp;
    const bool had_latch = latch_;
    latch_ = false; // One dispatch consumes the latch even if this seam fails.
    try {
      Identity live;
      Dispatch value;
      value.target = target;
      value.primitive = record_.primitive_output;
      value.controls = triangle::CaptureControls(fp.saved, guest_csr);
      std::uint32_t vtable = 0, actual_target = 0;
      if (!had_latch || dispatch_active_ || !Live(&live) ||
          !DispatchMatches(record_.identity, kDispatchPc, sp, a3, a4, a5, target) ||
          r24 != pending_.t || r30 != pending_.record || r31 != pending_.collector ||
          !ReadOffset(a3, 0, vtable) || !ReadOffset(vtable, 0, actual_target) ||
          actual_target != target || !triangle::ReadWords(a5, 0, value.hit.normal) ||
          !ReadOffset(a5, 16, value.hit.fraction) ||
          !ReadOffset(a5, 20, value.hit.opaque_id) ||
          !ReadOffset(a5, 32, value.hit.primitive_index) ||
          !ReadOffset(a3, 4, value.collector_fraction) || !Live(&live) ||
          !record_.CaptureDispatch(token_, live, value, kDispatchPc, sp, a3, a4, a5)) {
        Invalidate(); Inc(state.rejected); return;
      }
      dispatch_active_ = true;
      Inc(state.dispatches);
    } catch (...) { Invalidate(); Inc(state.errors); }
  }
  void AfterDispatch(std::uint32_t sp, std::uint32_t r24,
                     std::uint32_t r30, std::uint32_t r31) noexcept {
    FpGuard fp;
    try {
      Identity live = record_.identity;
      if (!dispatch_active_ || !Live(&live) || sp != pending_.frame_sp - 208 ||
          r24 != pending_.t || r30 != pending_.record || r31 != pending_.collector)
        Invalidate();
      if (record_.begun) record_.DispatchComplete(token_, live);
      else Inc(state.unmatched);
    } catch (...) {
      Invalidate(); Inc(state.errors);
      if (record_.begun) record_.DispatchComplete(token_, record_.identity);
    }
    dispatch_active_ = false; latch_ = false;
  }
  bool CallbackEntry(const PPCContext &ctx) {
    Identity live;
    if (!dispatch_active_ || !Live(&live) ||
        !record_.CallbackEntry(token_, live, ctx.lr, ctx.ctr.u32, ctx.r1.u32,
                               ctx.r3.u32, ctx.r4.u32, ctx.r5.u32)) {
      Invalidate(); return false;
    }
    return true;
  }
  void CallbackComplete(const PPCContext &ctx) noexcept {
    try {
      Identity live = record_.identity;
      if (!Live(&live) || ctx.lr != kDispatchReturn ||
          ctx.r1.u32 != pending_.frame_sp - 208 || ctx.r24.u32 != pending_.t ||
          ctx.r30.u32 != pending_.record || ctx.r31.u32 != pending_.collector)
        Invalidate();
      record_.CallbackComplete(token_, live);
    } catch (...) {
      Invalidate(); Inc(state.errors); record_.CallbackComplete(token_, record_.identity);
    }
  }
  void AfterStore(std::uint32_t sp, std::uint32_t r27, std::uint32_t r24,
                  std::uint32_t r29, std::uint32_t r28, std::uint32_t guest_csr,
                  std::uint32_t host_csr) {
    Identity live;
    Store value;
    value.controls = triangle::CaptureControls(host_csr, guest_csr);
    value.ultimate_context_register = r28;
    if (!dispatch_active_ || !Live(&live) ||
        !StoreMatches(record_.identity, kStorePc, sp, r27, r24, r29) ||
        !triangle::ReadWords(r27, 16, value.normal) ||
        !ReadOffset(r27, 4, value.published_fraction) ||
        !ReadOffset(r27, 32, value.scratch_fraction) ||
        !ReadOffset(r27, 36, value.opaque_id) ||
        !ReadOffset(r27, 96, value.ultimate_context) ||
        !ReadOffset(r24, 0, value.hit_fraction) || !Live(&live) ||
        !record_.CaptureStore(token_, live, value, kStorePc, sp, r27, r24, r29)) {
      Invalidate(); Inc(state.rejected); return;
    }
    Inc(state.stores);
  }
  void Complete(const PPCContext &ctx) noexcept {
    if (!enabled_) return;
    FpGuard fp;
    latch_ = false;
    try {
      Identity live = record_.identity;
      if (!Live(&live) || ctx.lr != 0x824A5ACC || ctx.r1.u32 != pending_.frame_sp ||
          ctx.r24.u32 != pending_.t || ctx.r30.u64 != saved30_ || ctx.r31.u64 != saved31_ ||
          dispatch_active_) Invalidate();
      if (record_.begun) record_.ChildComplete(token_, live);
    } catch (...) {
      Invalidate(); Inc(state.errors);
      if (record_.begun) record_.ChildComplete(token_, record_.identity);
    }
  }

 private:
  void Publish(bool live) {
    const auto &id = record_.identity;
    const auto &p = id.parent;
    const auto &o = p.origin;
    const auto &c = o.identity;
    const auto &primitive = record_.primitive_output;
    const auto &d = record_.dispatch;
    const auto &s = record_.store;
    REXLOG_INFO(
        "collector-publication-census: schema=1 publication={} id={} child_token={} "
        "primitive_invocation={} primitive_generation={} thread={:016X} core_entry={} "
        "leaf_id={} frame_id={} parent_frame_id={} frame_depth={} chain_id={} query_id={} "
        "child_visit={} object_visit={} iteration={} ticket={} core={:08X} state={:08X} "
        "object={:08X} core_vtable={:08X} core_type={:08X} object_vtable={:08X} "
        "query={:08X} cache={:08X} frame_sp={:08X} t={:08X} k={:08X} record={:08X} "
        "leaf={:08X} child={:08X} collector={:08X} metadata={:08X} resource16={:08X} "
        "resource20={:08X} dispatch_seen={} callback_seen={} store_seen={} child_normal={} "
        "callback_normal={} dispatch_normal={} invalidated={} nested={} identity_live={} "
        "qualified={} outcome={} target={:08X} primitive_normal={} primitive_fraction={:08X} "
        "primitive_index={:08X} primitive_predicate={:08X} primitive_depth={:08X} "
        "dispatch_normal_words={} dispatch_fraction={:08X} dispatch_opaque_id={:08X} "
        "dispatch_primitive_index={:08X} collector_fraction_before={:08X} "
        "stored_normal={} published_fraction={:08X} scratch_fraction={:08X} "
        "stored_opaque_id={:08X} ultimate_context={:08X} ultimate_context_register={:08X} "
        "hit_fraction_at_store={:08X} "
        "dispatch_host_csr={:08X} dispatch_guest_csr={:08X} dispatch_native_backend={} "
        "store_host_csr={:08X} store_guest_csr={:08X} store_native_backend={} stride={} "
        "contract=sampled_accepted_primitive_intersection_actual_store_not_query_completion",
        record_.publication, record_.invocation, id.child_token, id.primitive_invocation,
        id.primitive_generation, c.thread, p.core_entry, p.leaf_id, p.frame_id,
        p.parent_frame_id, p.frame_depth, p.chain_id, o.query_id, o.child_visit,
        o.object_visit, c.iteration, c.ticket, c.component, c.state, c.object,
        c.vtable, c.type, c.object_vtable, o.query, o.cache, p.frame_sp, p.t, p.k,
        p.record, p.leaf, p.child, p.collector, p.metadata, p.resource16, p.resource20,
        record_.dispatch_seen, record_.callback_seen, record_.store_seen, record_.child_normal,
        record_.callback_normal, record_.dispatch_normal, record_.invalidated, record_.nested,
        live, record_.QualifiedPublication(live), record_.Outcome(live), d.target,
        parent::HexWords(primitive.result.normal), primitive.result.fraction,
        primitive.result.index, primitive.predicate, primitive.depth,
        parent::HexWords(d.hit.normal), d.hit.fraction, d.hit.opaque_id, d.hit.primitive_index,
        d.collector_fraction, parent::HexWords(s.normal), s.published_fraction,
        s.scratch_fraction, s.opaque_id, s.ultimate_context, s.ultimate_context_register,
        s.hit_fraction,
        d.controls.host, d.controls.guest, d.controls.native_backend,
        s.controls.host, s.controls.guest, s.controls.native_backend,
        REXCVAR_GET(collector_publication_census_stride));
  }
  static void Summary() {
    REXLOG_INFO("collector-publication-summary: schema=1 entries={} primitive_entries={} "
        "bindings={} admitted={} dispatches={} callback_entries={} stores={} "
        "normal_children={} lost_children={} qualified={} "
        "invalid={} rejected={} unmatched={} errors={} selected={} reserved={} published={} "
        "suppressed={} skipped_sampling={} stride={} counter_saturated={} "
        "sampling=first8_then_bound_accepted_primitive_mod_stride "
        "contract=sampled_accepted_primitive_intersection",
        state.entries, state.primitive_entries, state.bindings, state.budget.admitted,
        state.dispatches, state.callback_entries, state.stores, state.normal_children,
        state.lost_children, state.qualified, state.invalid,
        state.rejected, state.unmatched, state.errors, state.budget.selected,
        state.budget.reserved, state.published, state.budget.suppressed, state.budget.skipped,
        REXCVAR_GET(collector_publication_census_stride), state.saturated);
  }
  ChildScope *previous_ = nullptr;
  traversal::FrameScope *frame_ = nullptr;
  primitive::Identity pending_{};
  Record record_{};
  std::uint64_t token_ = 0, saved30_ = 0, saved31_ = 0;
  bool enabled_ = false, valid_ = false, primitive_seen_ = false,
       bound_ = false, latch_ = false, dispatch_active_ = false;
};

class CallbackScope {
 public:
  explicit CallbackScope(const PPCContext &ctx) noexcept {
    if (!Enabled()) return;
    enabled_ = true;
    FpGuard fp;
    previous_ = state.callback;
    if (previous_ && previous_->child_) previous_->child_->Invalidate(true);
    state.callback = this;
    token_ = state.callbacks.Enter();
    state.saturated |= state.callbacks.saturated;
    child_ = state.child;
    Inc(state.callback_entries);
    try {
      if (!token_ || !child_ || !child_->CallbackEntry(ctx)) {
        if (child_) child_->Invalidate(!token_);
        Inc(state.rejected); return;
      }
      admitted_ = true;
    } catch (...) { if (child_) child_->Invalidate(); Inc(state.errors); }
  }
  CallbackScope(const CallbackScope &) = delete;
  CallbackScope &operator=(const CallbackScope &) = delete;
  ~CallbackScope() {
    if (!enabled_) return;
    FpGuard fp;
    state.callback = previous_;
    state.callbacks.Exit();
    state.saturated |= state.callbacks.saturated;
  }
  void Complete(const PPCContext &ctx) noexcept {
    if (!enabled_ || !admitted_ || !child_) return;
    FpGuard fp;
    if (state.callback != this || !state.callbacks.Matches(token_) || state.child != child_)
      child_->Invalidate();
    child_->CallbackComplete(ctx);
  }
  void AfterStore(std::uint32_t sp, std::uint32_t r27, std::uint32_t r24,
                  std::uint32_t r29, std::uint32_t r28, std::uint32_t guest_csr) noexcept {
    FpGuard fp;
    try {
      if (!admitted_ || !child_ || state.callback != this || state.child != child_ ||
          !state.callbacks.Matches(token_)) {
        if (child_) child_->Invalidate();
        Inc(state.unmatched); return;
      }
      child_->AfterStore(sp, r27, r24, r29, r28, guest_csr, fp.saved);
    } catch (...) { if (child_) child_->Invalidate(); Inc(state.errors); }
  }
 private:
  CallbackScope *previous_ = nullptr;
  ChildScope *child_ = nullptr;
  std::uint64_t token_ = 0;
  bool enabled_ = false, admitted_ = false;
};

inline void PrimitiveEntering() noexcept {
  if (Enabled() && state.child) state.child->PrimitiveEntering();
}
inline void AcceptPrimitive(triangle::Scope &scope) noexcept {
  if (Enabled() && state.child) state.child->AcceptPrimitive(scope);
}
inline void BeforeDispatch(std::uint32_t sp, std::uint32_t a3, std::uint32_t a4,
                           std::uint32_t a5, std::uint32_t r24, std::uint32_t r30,
                           std::uint32_t r31, std::uint32_t target,
                           std::uint32_t guest_csr) noexcept {
  if (!Enabled()) return;
  if (state.child) state.child->BeforeDispatch(sp, a3, a4, a5, r24, r30, r31, target, guest_csr);
  else Inc(state.unmatched);
}
inline void AfterDispatch(std::uint32_t sp, std::uint32_t r24,
                          std::uint32_t r30, std::uint32_t r31) noexcept {
  if (!Enabled()) return;
  if (state.child) state.child->AfterDispatch(sp, r24, r30, r31);
  else Inc(state.unmatched);
}
inline void AfterStore(std::uint32_t sp, std::uint32_t r27, std::uint32_t r24,
                       std::uint32_t r29, std::uint32_t r28, std::uint32_t guest_csr) noexcept {
  if (!Enabled()) return;
  if (state.callback) state.callback->AfterStore(sp, r27, r24, r29, r28, guest_csr);
  else Inc(state.unmatched);
}
} // namespace thps8::collector_publication::runtime
#endif
