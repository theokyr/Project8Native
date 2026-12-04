#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "matrix_writer_window.h"
#include "finalizer_matrix_census_runtime.h"
#include "core_reconstruction_census_runtime.h"
#include "rotation_matrix_census_runtime.h"
#include <climits>

REXCVAR_DEFINE_BOOL(matrix_writer_window, false, "Guest",
    "Passive selected finalizer-to-next-rotation event window; no replay, "
    "allocation-lifetime claim or guest writes")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(matrix_writer_window_stride, 256, "Guest",
    "First8 eligible window anchors then multiples1..1024; max128 windows x128 events")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::matrix_writer_window::runtime {
namespace query = collision_query::runtime;
namespace core = core_clock::runtime;
namespace sibling = sibling_clock::runtime;
using FpGuard = displacement::runtime::HostFpGuard;
struct Snapshot {
  core_clock::Identity identity{};
  Matrix owner{}, core{};
  std::array<std::uint32_t, 4> up96{}, target112{}, previous128{};
  std::uint32_t blend160 = 0;
  std::uint64_t visit = 0, core_entry = 0;
  Controls controls{};
  bool owner_seen = false, core_seen = false;
  const char *identity_class = "owner_only";
};
struct State {
  Record record;
  Budget budget;
  core_clock::Identity known_core{};
  core_reconstruction::Identity helper_identity{};
  std::uint64_t known_visit = 0, expected_core_entry = 0;
  std::uint64_t owner_visit = 0, helper_serial = 0, helper_id = 0;
  std::uint32_t owner = 0, owner_entry_sp = 0;
  std::uint32_t finalizer_component = 0, finalizer_entry_sp = 0;
  std::uint64_t finalizer_visit = 0;
  unsigned visit_depth = 0, helper_depth = 0, finalizer_depth = 0;
  std::uint64_t opened = 0, ended = 0, published_events = 0, errors = 0,
                rejected = 0, timed_out = 0, overflow = 0, nested = 0;
  bool active = false, saturated = false, anchor_dispatch_pending = false,
       helper_seed = false, helper_copied = false, finalizer_admitted = false,
       suppression_reported = false;
};
inline thread_local State state;
inline bool Enabled() noexcept {
  return REXCVAR_GET(matrix_writer_window) && REXCVAR_GET(core_physics_fixed_delta) &&
         REXCVAR_GET(fixed_iteration_pacing) && query::Enabled() &&
         (REXCVAR_GET(physics_sibling_fixed_delta) ||
          REXCVAR_GET(physics_sibling_clock_census));
}
inline void Increment(std::uint64_t &v) noexcept { Inc(v, state.saturated); }
inline void Summary() {
  REXLOG_INFO("matrix-writer-window-summary: schema=1 eligible={} selected={} reserved={} "
      "skipped_sampling={} suppressed={} opened={} ended={} published_events={} errors={} "
      "rejected={} timed_out={} event_overflow={} nested={} active={} stride={} "
      "counter_saturated={} max_windows=128 max_events=128 "
      "contract=observed_prefix_not_shutdown_or_complete_writer_coverage",
      state.budget.eligible, state.budget.selected, state.budget.reserved,
      state.budget.skipped, state.budget.suppressed, state.opened, state.ended,
      state.published_events, state.errors, state.rejected, state.timed_out,
      state.overflow, state.nested, state.active, REXCVAR_GET(matrix_writer_window_stride),
      state.saturated || state.budget.saturated);
}
inline void FlushEnd() noexcept {
  if (!state.active || !state.record.closed) return;
  const auto &r = state.record;
  Increment(state.ended);
  if (r.timed_out) Increment(state.timed_out);
  if (r.event_overflow) Increment(state.overflow);
  if (r.nested) Increment(state.nested);
  // Retire before optional logging. No retry can revive this window.
  state.active = false;
  state.known_visit = state.expected_core_entry = state.helper_id = 0;
  state.anchor_dispatch_pending = false;
  try {
    REXLOG_INFO("matrix-writer-window-end: schema=1 window={} publication={} events={} "
        "anchor_returned={} anchor_visit_returned={} next_visit_seen={} rotation_seen={} "
        "normal={} invalidated={} nested={} event_overflow={} timed_out={} "
        "unowned_core_gap=1 outcome={} contract=bounded_observation_not_whole_window_causality",
        r.window, r.publication, r.events, r.anchor_returned, r.anchor_visit_returned,
        r.next_visit_seen, r.rotation_seen, r.rotation_seen && !r.invalidated,
        r.invalidated, r.nested, r.event_overflow, r.timed_out, r.outcome);
    Summary();
  } catch (...) { Increment(state.errors); }
}
inline void Fail(const char *reason) noexcept {
  if (!state.active) return;
  Increment(state.rejected); state.record.Close(reason, true); FlushEnd();
}
inline bool OwnerLive(core_clock::Identity &id) {
  if (!state.active || state.visit_depth != 1 || !state.owner ||
      !query::state.object_visit.Matches(state.owner_visit, state.owner) ||
      !main_iteration_phase::IsObjectUpdatePhase()) return false;
  const auto &pacing = fixed_iteration::state;
  auto *thread = rex::system::XThread::IsInThread()
      ? rex::system::XThread::GetCurrentThread() : nullptr;
  const auto thread_id = reinterpret_cast<std::uintptr_t>(thread);
  const auto &a = state.record.anchor;
  if (!thread || !thread->is_guest_thread() || thread_id != a.core.thread ||
      fixed_iteration::owner.load() != thread_id || pacing.disabled || pacing.depth ||
      !Serial(pacing.ticket.iteration) || !Serial(pacing.ticket.serial) ||
      state.owner != a.core.object || !Range(state.owner, 312, 16)) return false;
  const bool next = state.record.next_visit_seen;
  if (state.owner_visit != (next ? state.record.next_visit : a.object_visit) ||
      pacing.ticket.iteration != (next ? state.record.next_iteration : a.core.iteration) ||
      pacing.ticket.serial != (next ? state.record.next_ticket : a.core.ticket)) return false;
  std::uint32_t vt = 0, flags = 0, update = 0;
  if (!query::ReadOffset(state.owner, 0, vt) || vt != a.core.object_vtable ||
      !query::ReadOffset(state.owner, 8, flags) ||
      !query::ReadOffset(state.owner, 308, update) || ((flags | update) & 1)) return false;
  id = {}; id.thread = thread_id; id.iteration = pacing.ticket.iteration;
  id.ticket = pacing.ticket.serial; id.object = state.owner; id.object_vtable = vt;
  return true;
}
inline bool ReadSnapshot(Snapshot &s, bool actual_dispatch = false) {
  if (!OwnerLive(s.identity)) return false;
  s.visit = state.owner_visit;
  if (!finalizer_matrix::runtime::ReadMatrix(state.owner + 144, s.owner)) return false;
  s.owner_seen = true;
  if (state.known_visit == state.owner_visit) {
    core_clock::Identity id, expected;
    // The only historical address accepted here was freshly bound to an actual
    // core dispatch in THIS visit, or to the currently executing finalizer.
    if (actual_dispatch) {
      expected = state.known_core;
      s.identity_class = "actual_core_dispatch";
    } else if (core::state.depth == 1 && core::state.current &&
               core::state.current->CopyIdentity(expected)) {
      s.identity_class = "live_core";
    } else if (!core::state.depth) {
      expected = state.known_core;
      if (!core::sibling_certificate.Matches(expected)) return false;
      s.identity_class = "restored_core";
    } else return false;
    if (core::state.disabled || !SameStorage(expected, state.known_core) ||
        expected != state.known_core ||
        (!actual_dispatch && core::state.entries != state.expected_core_entry) ||
        !Serial(core::state.entries) ||
        !core::CaptureIdentity(expected.component, id) || id != expected) return false;
    std::uint32_t flags_before = 0, flags_after = 0;
    if (!query::ReadOffset(id.component, 8, flags_before) || (flags_before & 1)) return false;
    s.identity = id; s.core_entry = core::state.entries;
    if (!finalizer_matrix::runtime::ReadMatrix(id.component + 32, s.core) ||
        !core_reconstruction::runtime::ReadWords(id.component + 96, s.up96) ||
        !core_reconstruction::runtime::ReadWords(id.component + 112, s.target112) ||
        !core_reconstruction::runtime::ReadWords(id.component + 128, s.previous128) ||
        !query::ReadOffset(id.component, 160, s.blend160)) return false;
    core_clock::Identity after;
    if (!core::CaptureIdentity(id.component, after) || after != id ||
        !query::ReadOffset(id.component, 8, flags_after) || (flags_after & 1)) return false;
    s.core_seen = true;
  }
  core_clock::Identity owner_after;
  return OwnerLive(owner_after) && owner_after.thread == s.identity.thread &&
         owner_after.iteration == s.identity.iteration &&
         owner_after.ticket == s.identity.ticket && owner_after.object == s.identity.object;
}
inline bool Emit(const char *kind, std::uint32_t sp, std::uint32_t caller,
                 std::uint32_t guest, std::uint32_t host,
                 bool actual_dispatch = false, const Dispatch *override_dispatch = nullptr) {
  if (!state.active || !state.record.Event()) { FlushEnd(); return false; }
  Snapshot s;
  s.controls = rotation_matrix::runtime::CaptureControls(host, guest);
  const bool live = ReadSnapshot(s, actual_dispatch);
  const auto &d = override_dispatch ? *override_dispatch : state.record.dispatch;
  const auto &id = s.identity;
  REXLOG_INFO("matrix-writer-window-event: schema=1 window={} publication={} event={} kind={} "
      "thread={:016X} iteration={} ticket={} object_visit={} core_entry={} "
      "object={:08X} object_vtable={:08X} core={:08X} state={:08X} core_vtable={:08X} core_type={:08X} "
      "component={:08X} component_vtable={:08X} component_type={:08X} target={:08X} "
      "caller={:08X} sp={:08X} dispatch_id={} helper_id={} scope_depth={} "
      "owner_seen={} core_seen={} identity_live={} identity_class={} "
      "owner_words={} core_words={} up96={} target112={} previous128={} blend160={:08X} "
      "host_csr={:08X} guest_csr={:08X} native_backend={} "
      "contract=raw_event_not_all_writers_or_continuous_allocation_lifetime",
      state.record.window, state.record.publication, state.record.events, kind,
      id.thread, id.iteration, id.ticket, s.visit, s.core_entry, id.object, id.object_vtable,
      id.component, id.state, id.vtable, id.type, d.component, d.vtable, d.type, d.target,
      caller, sp, d.id, state.helper_id, state.visit_depth, s.owner_seen, s.core_seen,
      live, s.identity_class, query::HexWords(s.owner), query::HexWords(s.core),
      query::HexWords(s.up96), query::HexWords(s.target112), query::HexWords(s.previous128),
      s.blend160, s.controls.host, s.controls.guest, s.controls.native_backend);
  Increment(state.published_events);
  if (!live) Fail("snapshot_identity_lost");
  return live;
}
inline void EndIteration(std::uint64_t iteration) noexcept {
  if (!Enabled()) return;
  FpGuard fp;
  state.record.EndIteration(iteration); FlushEnd();
}

// Construct AFTER the existing ObjectVisitScope, destroy BEFORE it. No stored
// pointer to either scope is retained; sequential other-object visits are not
// permission to read the selected historical owner/core.
class VisitScope {
 public:
  explicit VisitScope(const PPCContext &ctx) noexcept {
    if (!Enabled()) return;
    FpGuard fp;
    if (state.visit_depth == UINT_MAX) { state.saturated = true; Fail("visit_depth_overflow"); return; }
    enabled_ = true; ++state.visit_depth;
    if (state.visit_depth != 1) {
      if (state.active) { state.record.Nested(); FlushEnd(); }
      return;
    }
    state.owner = ctx.r3.u32; state.owner_entry_sp = ctx.r1.u32;
    state.owner_visit = query::state.object_visit.generation;
    try {
      if (state.active && state.record.anchor_visit_returned &&
          state.owner == state.record.anchor.core.object) {
        const auto &p = fixed_iteration::state;
        if (ctx.lr != 0x82223B50 ||
            !query::state.object_visit.Matches(state.owner_visit, state.owner) ||
            !state.record.NextVisit(state.owner_visit, p.ticket.iteration, p.ticket.serial)) {
          Fail("unexpected_next_visit"); return;
        }
        state.known_visit = state.expected_core_entry = 0;
        Emit("next_visit_entry", ctx.r1.u32, std::uint32_t(ctx.lr), ctx.fpscr.csr, fp.saved);
      }
    } catch (...) { Increment(state.errors); Fail("host_error"); }
  }
  VisitScope(const VisitScope &) = delete;
  VisitScope &operator=(const VisitScope &) = delete;
  ~VisitScope() {
    if (!enabled_) return;
    FpGuard fp;
    if (state.visit_depth == 1) {
      if (state.active && state.owner == state.record.anchor.core.object && !normal_)
        Fail("object_visit_unwind");
      state.owner = state.owner_entry_sp = 0;
      state.owner_visit = state.known_visit = state.expected_core_entry = 0;
    }
    --state.visit_depth;
  }
  void Complete(const PPCContext &ctx) noexcept {
    if (!enabled_) return;
    FpGuard fp; normal_ = true;
    if (!state.active || state.owner != state.record.anchor.core.object) return;
    try {
      if (state.visit_depth != 1 || ctx.r1.u32 != state.owner_entry_sp || ctx.lr != 0x82223B50) {
        Fail("object_visit_return_mismatch"); return;
      }
      if (state.anchor_dispatch_pending) { Fail("missing_anchor_dispatch_return"); return; }
      if (!Emit("visit_return", ctx.r1.u32, std::uint32_t(ctx.lr), ctx.fpscr.csr, fp.saved)) return;
      state.record.VisitReturned(state.owner_visit); FlushEnd();
      state.known_visit = state.expected_core_entry = 0;
    } catch (...) { Increment(state.errors); Fail("host_error"); }
  }
 private:
  bool enabled_ = false, normal_ = false;
};

inline void FinalizerPublished(std::uint32_t sp, std::uint32_t component,
                               std::uint32_t guest) noexcept {
  if (!Enabled() || state.active || state.visit_depth != 1) return;
  FpGuard fp;
  try {
    finalizer_matrix::Identity id;
    if (state.finalizer_depth != 1 || !state.finalizer_admitted ||
        state.finalizer_component != component || state.finalizer_visit != state.owner_visit ||
        sp > UINT32_MAX - 112 || sp + 112 != state.finalizer_entry_sp ||
        !finalizer_matrix::runtime::CaptureIdentity(component, sp + 112, id) ||
        state.owner != id.core.object || state.owner_visit != id.object_visit ||
        state.owner_entry_sp < 160 || sp + 112 != state.owner_entry_sp - 160) return;
    const auto reservation = state.budget.Next(REXCVAR_GET(matrix_writer_window_stride));
    if (!reservation) {
      if (state.budget.suppressed && !state.suppression_reported) {
        state.suppression_reported = true; Summary();
      }
      return;
    }
    state.record = {};
    if (!state.record.Begin({id.core, id.object_visit, id.core_entry, component, sp + 112},
                            state.budget.eligible, reservation)) return;
    state.active = true; state.anchor_dispatch_pending = true;
    state.known_core = id.core; state.known_visit = id.object_visit;
    state.expected_core_entry = id.core_entry;
    Increment(state.opened);
    const Dispatch finalizer{0, component, id.vtable, id.type, 0x820FD300, sp + 112};
    Emit("anchor_published", sp, 0x8221E564, guest, fp.saved, false, &finalizer);
  } catch (...) { Increment(state.errors); Fail("host_error"); }
}
inline void FinalizerReturned(const PPCContext &ctx) noexcept {
  if (!Enabled() || !state.active || state.record.anchor_returned) return;
  FpGuard fp;
  try {
    const auto &a = state.record.anchor;
    if (ctx.lr != 0x8221E564 || ctx.r1.u32 != a.dispatch_sp ||
        state.owner_visit != a.object_visit || !state.record.AnchorReturned()) {
      Fail("anchor_return_mismatch"); return;
    }
    const Dispatch finalizer{0, a.finalizer, 0x82002B70, 0x9B373E58, 0x820FD300, a.dispatch_sp};
    Emit("anchor_return", ctx.r1.u32, std::uint32_t(ctx.lr), ctx.fpscr.csr, fp.saved, false, &finalizer);
  } catch (...) { Increment(state.errors); Fail("host_error"); }
}
class FinalizerScope {
 public:
  explicit FinalizerScope(const PPCContext &ctx) noexcept {
    if (!Enabled()) return;
    FpGuard fp;
    if (state.finalizer_depth == UINT_MAX) {
      state.saturated = true; Fail("finalizer_depth_overflow"); return;
    }
    enabled_ = true; ++state.finalizer_depth;
    if (state.finalizer_depth != 1) {
      state.finalizer_admitted = false;
      if (state.active && state.owner == state.record.anchor.core.object) {
        state.record.Nested(); FlushEnd();
      }
      return;
    }
    component_ = ctx.r3.u32; visit_ = state.owner_visit;
    state.finalizer_component = component_; state.finalizer_entry_sp = ctx.r1.u32;
    state.finalizer_visit = visit_;
    state.finalizer_admitted = ctx.lr == 0x8221E564 && state.visit_depth == 1 &&
        query::state.object_visit.Matches(visit_, state.owner) && Range(component_, 32, 4);
  }
  FinalizerScope(const FinalizerScope &) = delete;
  FinalizerScope &operator=(const FinalizerScope &) = delete;
  ~FinalizerScope() {
    if (!enabled_) return;
    FpGuard fp;
    if (!normal_ && state.active && state.record.anchor.finalizer == component_ &&
        state.record.anchor.object_visit == visit_) Fail("finalizer_unwind");
    if (state.finalizer_depth == 1) {
      state.finalizer_admitted = false;
      state.finalizer_component = state.finalizer_entry_sp = 0; state.finalizer_visit = 0;
    }
    --state.finalizer_depth;
  }
  void Complete(const PPCContext &ctx) noexcept {
    if (!enabled_) return;
    FpGuard fp; normal_ = true;
    if (state.finalizer_depth != 1 || !state.finalizer_admitted) return;
    FinalizerReturned(ctx);
  }
 private:
  std::uint32_t component_ = 0;
  std::uint64_t visit_ = 0;
  bool enabled_ = false, normal_ = false;
};
inline void DispatchBegin(std::uint32_t sp, std::uint32_t argument,
                          std::uint32_t target, std::uint32_t component,
                          std::uint32_t owner, std::uint32_t guest) noexcept {
  if (!Enabled() || !state.active || owner != state.record.anchor.core.object) return;
  FpGuard fp;
  try {
    core_clock::Identity owner_id;
    Dispatch d{0, component, 0, 0, target, sp};
    std::uint32_t linked_owner = 0, flags = 0;
    if (!OwnerLive(owner_id) || state.owner_entry_sp < 160 ||
        sp != state.owner_entry_sp - 160 || argument != component ||
        !Range(component, 16, 4) || target < 0x82090000 || target >= 0x826CD284 ||
        (target & 3) || !query::ReadOffset(component, 0, d.vtable) ||
        !query::ReadOffset(component, 4, d.type) || !query::ReadOffset(component, 8, flags) ||
        !query::ReadOffset(component, 12, linked_owner) || linked_owner != owner || (flags & 1) ||
        !state.record.BeginDispatch(d)) { Fail("dispatch_admission"); return; }
    const bool actual_core = target == 0x820FC990;
    if (actual_core) {
      core_clock::Identity id;
      if (core::state.depth || !Serial(core::state.entries) || core::state.entries >= UINT64_MAX - 1 ||
          !core::CaptureIdentity(argument, id) || !SameStorage(id, state.record.anchor.core)) {
        Fail("actual_core_dispatch_identity"); return;
      }
      state.known_core = id; state.known_visit = state.owner_visit;
      state.expected_core_entry = core::state.entries + 1;
    }
    Emit("dispatch_begin", sp, 0x8221E560, guest, fp.saved, actual_core);
  } catch (...) { Increment(state.errors); Fail("host_error"); }
}
inline void DispatchReturn(std::uint32_t sp, std::uint32_t component,
                           std::uint32_t owner, std::uint32_t guest) noexcept {
  if (!Enabled() || !state.active || owner != state.record.anchor.core.object) return;
  FpGuard fp;
  try {
    if (state.anchor_dispatch_pending) {
      if (!state.record.anchor_returned || component != state.record.anchor.finalizer ||
          sp != state.record.anchor.dispatch_sp) { Fail("anchor_dispatch_return"); return; }
      state.anchor_dispatch_pending = false;
      const Dispatch d{0, component, 0x82002B70, 0x9B373E58, 0x820FD300, sp};
      Emit("anchor_dispatch_return", sp, 0x8221E564, guest, fp.saved, false, &d); return;
    }
    if (!state.record.dispatch.id || sp != state.record.dispatch.sp ||
        component != state.record.dispatch.component) { Fail("dispatch_return_mismatch"); return; }
    if (!Emit("dispatch_return", sp, 0x8221E564, guest, fp.saved)) return;
    state.record.ReturnDispatch(sp, component); FlushEnd();
  } catch (...) { Increment(state.errors); Fail("host_error"); }
}

class ReconstructionScope {
 public:
  explicit ReconstructionScope(const PPCContext &ctx) noexcept {
    if (!Enabled() || !state.active || state.owner != state.record.anchor.core.object) return;
    FpGuard fp;
    if (state.helper_depth == UINT_MAX) { state.saturated = true; Fail("helper_depth_overflow"); return; }
    enabled_ = true; ++state.helper_depth;
    if (state.helper_depth != 1) { state.record.Nested(); FlushEnd(); return; }
    try {
      core_reconstruction::Identity id;
      if (ctx.lr > UINT32_MAX || state.helper_serial >= UINT64_MAX - 1 ||
          !core_reconstruction::runtime::CaptureIdentity(ctx.r3.u32, std::uint32_t(ctx.lr), ctx.r1.u32, id) ||
          !SameStorage(id.core, state.record.anchor.core) ||
          id.object_visit != state.owner_visit || state.known_visit != state.owner_visit) {
        Fail("helper_admission"); return;
      }
      identity_ = id; state.helper_identity = id; state.helper_id = ++state.helper_serial;
      state.helper_seed = state.helper_copied = false;
      window_ = state.record.window;
      Emit("helper_entry", ctx.r1.u32, std::uint32_t(ctx.lr), ctx.fpscr.csr, fp.saved);
    } catch (...) { Increment(state.errors); Fail("host_error"); }
  }
  ReconstructionScope(const ReconstructionScope &) = delete;
  ReconstructionScope &operator=(const ReconstructionScope &) = delete;
  ~ReconstructionScope() {
    if (!enabled_) return;
    FpGuard fp;
    if (state.active && state.record.window == window_ && !normal_) Fail("helper_unwind");
    if (state.helper_depth == 1) state.helper_id = 0;
    --state.helper_depth;
  }
  void Complete(const PPCContext &ctx) noexcept {
    if (!enabled_) return;
    FpGuard fp; normal_ = true;
    if (!state.active || state.record.window != window_) return;
    try {
      if (ctx.r1.u32 != identity_.entry_sp || ctx.lr != identity_.caller || state.helper_depth != 1) {
        Fail("helper_return_mismatch"); return;
      }
      if (state.helper_seed && !state.helper_copied) { Fail("missing_helper_copied"); return; }
      Emit("helper_return", ctx.r1.u32, std::uint32_t(ctx.lr), ctx.fpscr.csr, fp.saved);
    } catch (...) { Increment(state.errors); Fail("host_error"); }
  }
 private:
  core_reconstruction::Identity identity_{};
  std::uint64_t window_ = 0;
  bool enabled_ = false, normal_ = false;
};
inline void ReconstructionStore(bool copied, std::uint32_t sp, std::uint32_t component,
                                std::uint32_t destination, std::uint32_t matrix,
                                std::uint32_t guest) noexcept {
  if (!Enabled() || !state.active || state.owner != state.record.anchor.core.object) return;
  FpGuard fp;
  try {
    if (!state.helper_id || state.helper_depth != 1 ||
        state.known_visit != state.owner_visit || component != state.known_core.component ||
        !core_reconstruction::SeamMatches(state.helper_identity,
            copied ? core_reconstruction::Stage::Copied : core_reconstruction::Stage::Seed,
            sp, component, destination, matrix)) { Fail("helper_store_identity"); return; }
    if ((copied && (!state.helper_seed || state.helper_copied)) ||
        (!copied && (state.helper_seed || state.helper_copied))) { Fail("helper_store_order"); return; }
    if (copied) state.helper_copied = true;
    else state.helper_seed = true;
    Emit(copied ? "helper_copied" : "helper_seed", sp,
         copied ? 0x820DA354 : 0x820DA32C, guest, fp.saved);
  } catch (...) { Increment(state.errors); Fail("host_error"); }
}
inline void RotationInput(std::uint32_t sp, std::uint32_t axis,
                          std::uint32_t component, std::uint32_t active,
                          std::uint32_t guest) noexcept {
  if (!Enabled() || !state.active || !state.record.next_visit_seen) return;
  FpGuard fp;
  try {
    sibling_clock::Identity id;
    std::uint64_t serial = 0;
    rotation_matrix::Axes axes;
    if (!sibling::state.current || !sibling::state.current->CopyRotationIdentity(id, serial) ||
        id.object != state.record.anchor.core.object) return;
    if (axis != 1 || !Range(component, 84, 4) || active != component + 60 || id.component != component ||
        !SameStorage(id.core, state.record.anchor.core) ||
        !state.record.dispatch.id || state.record.dispatch.component != component ||
        state.record.dispatch.sp <= 224 || sp != state.record.dispatch.sp - 224 ||
        !rotation_matrix::runtime::ReadAxes(component, axes) || axes.active != 2) {
      Fail("rotation_identity"); return;
    }
    if (!Emit("rotation_before_matrix", sp, 0x82113CD0, guest, fp.saved)) return;
    state.record.Rotation(); FlushEnd();
  } catch (...) { Increment(state.errors); Fail("host_error"); }
}
} // namespace thps8::matrix_writer_window::runtime
#endif
