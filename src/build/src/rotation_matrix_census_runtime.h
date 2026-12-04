#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "rotation_matrix_census.h"
#include "physics_sibling_clock_runtime.h"
#include "collision_query_census_runtime.h"

REXCVAR_DEFINE_BOOL(
    rotation_matrix_census, false, "Guest",
    "Passive single-active-Y rotation matrix IO; requires sibling clock, core "
    "fixed delta, pacing, phase and query object-visit census; no extra step")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(
    rotation_matrix_census_stride, 256, "Guest",
    "Capture first8 eligible rotations then invocation multiples of stride1..1024")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::rotation_matrix::runtime {
namespace parent = sibling_clock::runtime;
namespace query = collision_query::runtime;
namespace core = core_clock::runtime;
using FpGuard = displacement::runtime::HostFpGuard;
class Scope;
struct State {
  Scope *current = nullptr;
  Gate gate;
  Budget budget;
  std::uint64_t entries = 0, rejected = 0, unmatched = 0, errors = 0,
                published = 0, normal = 0, lost = 0, qualified = 0, invalid = 0,
                scalars = 0, inputs = 0, outputs = 0, nested = 0;
  bool saturated = false, suppression_reported = false;
};
inline thread_local State state;
inline bool Enabled() noexcept {
  return REXCVAR_GET(rotation_matrix_census) &&
         REXCVAR_GET(core_physics_fixed_delta) && REXCVAR_GET(fixed_iteration_pacing) &&
         (REXCVAR_GET(physics_sibling_fixed_delta) || REXCVAR_GET(physics_sibling_clock_census)) &&
         query::Enabled();
}
inline void Increment(std::uint64_t &value) noexcept { Inc(value, state.saturated); }
inline Controls CaptureControls(std::uint32_t host, std::uint32_t guest) noexcept {
  bool native = false;
#if (defined(__x86_64__) || defined(_M_X64)) && defined(SIMDE_X86_SSE4_1_NATIVE) && !defined(__FAST_MATH__)
  native = true;
#endif
  return {host, guest, native};
}
inline bool ReadAxes(std::uint32_t component, Axes &axes) {
  std::array<std::uint32_t, 3> active{};
  for (unsigned axis = 0; axis < 3; ++axis) {
    const auto offset = axis * 20;
    if (!query::ReadOffset(component, offset + 24, axes.target[axis]) ||
        !query::ReadOffset(component, offset + 32, axes.rate[axis]) ||
        !query::ReadOffset(component, offset + 36, axes.accumulator[axis]) ||
        !query::ReadOffset(component, offset + 40, active[axis])) return false;
  }
  axes.active = sibling_clock::ActiveAxisMask(active);
  return true;
}
inline bool ReadMatrix(std::uint32_t address, Matrix &value) {
  if (!Range(address, 64, 16)) return false;
  for (unsigned i = 0; i < value.size(); ++i)
    if (!query::ReadOffset(address, i * 4, value[i])) return false;
  return true;
}

class Scope {
 public:
  explicit Scope(const PPCContext &ctx) noexcept {
    if (!Enabled()) return;
    FpGuard fp;
    enabled_ = true;
    previous_ = state.current;
    if (previous_) previous_->record_.Invalidate(true);
    state.current = this;
    token_ = state.gate.Enter();
    state.saturated |= state.gate.saturated;
    Increment(state.entries);
    try {
      parent_ = parent::state.current;
      Identity id;
      id.entry_sp = ctx.r1.u32;
      id.object_visit = query::state.object_visit.generation;
      id.core_entry = core::state.entries;
      Axes axes;
      if (!token_ || !ValidStride(REXCVAR_GET(rotation_matrix_census_stride)) ||
          ctx.lr != 0x8221E564 || !parent_ ||
          !parent_->CopyRotationIdentity(id.sibling, id.sibling_entry) ||
          ctx.r3.u32 != id.sibling.component || !ValidIdentity(id) ||
          !query::state.object_visit.Matches(id.object_visit, id.sibling.object) ||
          !ReadAxes(id.sibling.component, axes) || axes.active != 2) {
        Increment(state.rejected); return;
      }
      const auto decision = state.budget.Next(REXCVAR_GET(rotation_matrix_census_stride));
      state.saturated |= state.budget.saturated;
      if (!record_.Begin(id, decision, axes, CaptureControls(fp.saved, ctx.fpscr.csr))) {
        Increment(state.rejected); return;
      }
      publish_ = decision.publication != 0;
      if (!publish_ && state.budget.suppressed && !state.suppression_reported) {
        state.suppression_reported = true;
        REXLOG_INFO("rotation-matrix-saturated: schema=1 limit=128 reserved={} published={} "
                    "suppressed={} skipped_sampling={} stride={} "
                    "contract=further_selected_rotation_rows_suppressed",
                    state.budget.reserved, state.published, state.budget.suppressed,
                    state.budget.skipped, REXCVAR_GET(rotation_matrix_census_stride));
      }
    } catch (...) { record_.Invalidate(); Increment(state.errors); }
  }
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;
  ~Scope() {
    if (!enabled_) return;
    FpGuard fp;
    if (publish_) {
      bool live = false;
      try { live = Live(); } catch (...) { record_.Invalidate(); Increment(state.errors); }
      Increment(record_.normal_return ? state.normal : state.lost);
      Increment(record_.Qualified(live) ? state.qualified : state.invalid);
      if (record_.nested) Increment(state.nested);
      try { Publish(live); Increment(state.published); }
      catch (...) { Increment(state.errors); }
    }
    state.current = previous_;
    state.gate.Exit();
    state.saturated |= state.gate.saturated;
    if (!state.gate.depth && (state.entries <= 4 || state.entries % 120 == 0))
      try { Summary(); } catch (...) { Increment(state.errors); }
  }
  void Complete(const PPCContext &ctx) noexcept {
    if (!publish_) return;
    FpGuard fp;
    record_.Complete(); // Literal normal wrapper return, not a second step.
    try {
      if (!Live() || ctx.r1.u32 != record_.identity.entry_sp || ctx.lr != 0x8221E564)
        record_.Invalidate();
    } catch (...) { record_.Invalidate(); Increment(state.errors); }
  }
  void ScalarInput(std::uint32_t sp, std::uint32_t axis, std::uint32_t component,
                   std::uint32_t active_word, std::uint64_t delta,
                   std::uint64_t rate, std::uint64_t angle, std::uint32_t guest) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Scalar value;
      value.controls = CaptureControls(fp.saved, guest);
      value.delta64 = delta; value.rate64 = rate; value.angle64 = angle;
      value.exact = PromotedBinary32(delta, value.delta) &&
                    PromotedBinary32(rate, value.rate) && PromotedBinary32(angle, value.angle);
      if (!Own(sp, component, axis, active_word) || !ReadAxes(component, value.axes) || !Live()) {
        Reject(); return;
      }
      if (record_.ScalarInput(value)) Increment(state.scalars);
      else Increment(state.rejected);
    } catch (...) { record_.Invalidate(); Increment(state.errors); }
  }
  void MatrixInput(std::uint32_t sp, std::uint32_t axis, std::uint32_t component,
                   std::uint32_t active_word, std::uint32_t guest) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Before value;
      value.controls = CaptureControls(fp.saved, guest);
      const auto &id = record_.identity;
      if (!Own(sp, component, axis, active_word) ||
          !ReadMatrix(sp + 80, value.rotation) ||
          !ReadMatrix(id.sibling.object + 144, value.owner) ||
          !ReadMatrix(id.sibling.core.component + 32, value.core) ||
          !ReadAxes(component, value.axes) || !Live()) { Reject(); return; }
      if (record_.MatrixInput(value)) Increment(state.inputs);
      else Increment(state.rejected);
    } catch (...) { record_.Invalidate(); Increment(state.errors); }
  }
  void MatrixOutput(std::uint32_t sp, std::uint32_t axis, std::uint32_t component,
                    std::uint32_t active_word, std::uint32_t guest) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      After value;
      value.controls = CaptureControls(fp.saved, guest);
      const auto &id = record_.identity;
      if (!Own(sp, component, axis, active_word) ||
          !ReadMatrix(id.sibling.object + 144, value.owner) ||
          !ReadMatrix(id.sibling.core.component + 32, value.core) ||
          !ReadAxes(component, value.axes) || !Live()) { Reject(); return; }
      if (record_.MatrixOutput(value)) Increment(state.outputs);
      else Increment(state.rejected);
    } catch (...) { record_.Invalidate(); Increment(state.errors); }
  }

 private:
  bool Live() {
    if (!record_.begun || state.current != this || !state.gate.Matches(token_) ||
        !parent_ || parent::state.current != parent_) return false;
    Identity live = record_.identity;
    live.core_entry = core::state.entries;
    live.object_visit = query::state.object_visit.generation;
    return parent_->CopyRotationIdentity(live.sibling, live.sibling_entry) &&
           ValidIdentity(live) && live == record_.identity &&
           query::state.object_visit.Matches(live.object_visit, live.sibling.object);
  }
  bool Own(std::uint32_t sp, std::uint32_t component, std::uint32_t axis,
           std::uint32_t active_word) {
    return Live() && SeamMatches(record_.identity, sp, component, axis, active_word);
  }
  void Reject() noexcept { record_.Invalidate(); Increment(state.rejected); }
  void Publish(bool live) {
    const auto &id = record_.identity;
    const auto &s = id.sibling;
    const auto &c = s.core;
    const auto &e = record_.entry;
    const auto &v = record_.scalar;
    const auto &b = record_.before;
    const auto &a = record_.after;
    REXLOG_INFO(
        "rotation-matrix-census: schema=1 publication={} id={} thread={:016X} "
        "iteration={} ticket={} object_visit={} core_entry={} sibling_entry={} "
        "component={:08X} component_vtable={:08X} component_type={:08X} "
        "object={:08X} object_vtable={:08X} core={:08X} state={:08X} "
        "core_vtable={:08X} core_type={:08X} entry_sp={:08X} "
        "rotation_address={:08X} owner_matrix_address={:08X} core_matrix_address={:08X} "
        "stride={} fixed={} scalar_seen={} before_seen={} after_seen={} normal_return={} "
        "invalidated={} nested={} identity_live={} active_y={} qualified={} outcome={} "
        "entry_active={} entry_target={} entry_rate={} entry_accum={} "
        "host_csr_entry={:08X} guest_csr_entry={:08X} native_backend_entry={} "
        "scalar_active={} scalar_target={} scalar_rate={} scalar_accum={} "
        "delta64={:016X} rate64={:016X} angle64={:016X} "
        "delta_bits={:08X} rate_bits={:08X} angle_bits={:08X} scalar_exact={} "
        "host_csr_scalar={:08X} guest_csr_scalar={:08X} native_backend_scalar={} "
        "before_active={} before_target={} before_rate={} before_accum={} "
        "rotation={} owner_before={} core_before={} "
        "host_csr_before={:08X} guest_csr_before={:08X} native_backend_before={} "
        "after_active={} after_target={} after_rate={} after_accum={} "
        "owner_after={} core_after={} "
        "host_csr_after={:08X} guest_csr_after={:08X} native_backend_after={} "
        "contract=raw_single_y_rotation_io_not_second_step_or_publication_or_scheduler_credit",
        record_.publication, record_.id, c.thread, c.iteration, c.ticket, id.object_visit,
        id.core_entry, id.sibling_entry, s.component, s.vtable, s.type, s.object,
        c.object_vtable, c.component, c.state, c.vtable, c.type, id.entry_sp,
        id.entry_sp - 144, s.object + 144, c.component + 32,
        REXCVAR_GET(rotation_matrix_census_stride), REXCVAR_GET(physics_sibling_fixed_delta),
        record_.scalar_seen, record_.before_seen, record_.after_seen, record_.normal_return,
        record_.invalidated, record_.nested, live, record_.ActiveY(), record_.Qualified(live),
        record_.Outcome(live), e.active, query::HexWords(e.target), query::HexWords(e.rate),
        query::HexWords(e.accumulator), record_.entry_controls.host, record_.entry_controls.guest,
        record_.entry_controls.native_backend, v.axes.active, query::HexWords(v.axes.target),
        query::HexWords(v.axes.rate), query::HexWords(v.axes.accumulator),
        v.delta64, v.rate64, v.angle64, v.delta, v.rate, v.angle, v.exact,
        v.controls.host, v.controls.guest, v.controls.native_backend,
        b.axes.active, query::HexWords(b.axes.target), query::HexWords(b.axes.rate),
        query::HexWords(b.axes.accumulator), query::HexWords(b.rotation), query::HexWords(b.owner),
        query::HexWords(b.core), b.controls.host, b.controls.guest, b.controls.native_backend,
        a.axes.active, query::HexWords(a.axes.target), query::HexWords(a.axes.rate),
        query::HexWords(a.axes.accumulator), query::HexWords(a.owner), query::HexWords(a.core),
        a.controls.host, a.controls.guest, a.controls.native_backend);
  }
  static void Summary() {
    REXLOG_INFO(
        "rotation-matrix-summary: schema=1 entries={} admitted={} selected={} reserved={} "
        "published={} skipped_sampling={} suppressed={} rejected={} unmatched={} errors={} "
        "normal={} lost={} qualified={} invalid={} scalar_captured={} before_captured={} "
        "after_captured={} nested={} stride={} counter_saturated={} "
        "sampling=first8_then_rotation_mod_stride",
        state.entries, state.budget.admitted, state.budget.selected, state.budget.reserved,
        state.published, state.budget.skipped, state.budget.suppressed, state.rejected,
        state.unmatched, state.errors, state.normal, state.lost, state.qualified, state.invalid,
        state.scalars, state.inputs, state.outputs, state.nested,
        REXCVAR_GET(rotation_matrix_census_stride), state.saturated);
  }
  Scope *previous_ = nullptr;
  parent::Scope *parent_ = nullptr;
  Record record_;
  std::uint64_t token_ = 0;
  bool enabled_ = false, publish_ = false;
};
inline void ScalarInput(std::uint32_t sp, std::uint32_t axis, std::uint32_t component,
                        std::uint32_t active_word, std::uint64_t delta,
                        std::uint64_t rate, std::uint64_t angle, std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->ScalarInput(sp, axis, component, active_word, delta, rate, angle, guest);
  else Increment(state.unmatched);
}
inline void MatrixInput(std::uint32_t sp, std::uint32_t axis, std::uint32_t component,
                        std::uint32_t active_word, std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->MatrixInput(sp, axis, component, active_word, guest);
  else Increment(state.unmatched);
}
inline void MatrixOutput(std::uint32_t sp, std::uint32_t axis, std::uint32_t component,
                         std::uint32_t active_word, std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->MatrixOutput(sp, axis, component, active_word, guest);
  else Increment(state.unmatched);
}
} // namespace thps8::rotation_matrix::runtime
#endif
