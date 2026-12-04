#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "finalizer_matrix_census.h"
#include "collision_query_census_runtime.h"

REXCVAR_DEFINE_BOOL(
    finalizer_matrix_census, false, "Guest",
    "Passive finalizer normalization/repair/publication snapshots; requires core "
    "fixed delta, pacing, phase and query object visit; no replay or guest writes")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(
    finalizer_matrix_census_stride, 256, "Guest",
    "First8 eligible finalizers then invocation multiples of stride1..1024; max128 rows")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::finalizer_matrix::runtime {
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
                entry_captured = 0, before_captured = 0, normalized_captured = 0,
                repaired_captured = 0, published_captured = 0, nested = 0;
  bool saturated = false, suppression_reported = false;
};
inline thread_local State state;
inline bool Enabled() noexcept {
  return REXCVAR_GET(finalizer_matrix_census) &&
         REXCVAR_GET(core_physics_fixed_delta) && REXCVAR_GET(fixed_iteration_pacing) &&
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
inline bool CaptureIdentity(std::uint32_t component, std::uint32_t entry_sp,
                            Identity &id) {
  if (core::state.disabled || core::state.depth ||
      !main_iteration_phase::IsObjectUpdatePhase() || !Range(component, 32, 4))
    return false;
  id.component = component; id.entry_sp = entry_sp;
  id.object_visit = query::state.object_visit.generation;
  id.core_entry = core::state.entries;
  std::uint32_t core_component = 0, object = 0;
  std::uint32_t component_flags = 0, core_flags = 0, object_flags = 0, update = 0;
  return query::ReadOffset(component, 0, id.vtable) &&
         query::ReadOffset(component, 4, id.type) &&
         query::ReadOffset(component, 12, object) &&
         query::ReadOffset(component, 24, core_component) &&
         query::ReadOffset(component, 28, id.state_link) &&
         core::CaptureIdentity(core_component, id.core) && ValidIdentity(id) &&
         object == id.core.object &&
         core::sibling_certificate.Matches(id.core) &&
         query::state.object_visit.Matches(id.object_visit, object) &&
         query::ReadOffset(component, 8, component_flags) &&
         query::ReadOffset(core_component, 8, core_flags) &&
         query::ReadOffset(object, 8, object_flags) &&
         query::ReadOffset(object, 308, update) &&
         !((component_flags | core_flags | object_flags | update) & 1);
}
inline bool ReadMatrix(std::uint32_t address, Matrix &value) {
  if (!Range(address, 64, 16)) return false;
  for (unsigned i = 0; i < value.size(); ++i)
    if (!query::ReadOffset(address, i * 4, value[i])) return false;
  return true;
}
inline bool ReadSnapshot(const Identity &id, Snapshot &value) {
  return ReadMatrix(id.core.object + 144, value.owner) &&
         ReadMatrix(id.core.component + 32, value.core) &&
         ReadMatrix(id.core.object + 240, value.published);
}

// Place around the sole original 820FD300 call. The Scope never owns or mutates
// a core/sibling/query scope; all joins are fresh reads plus value certificates.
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
      Identity id;
      if (!token_ || ctx.lr != 0x8221E564 ||
          !ValidStride(REXCVAR_GET(finalizer_matrix_census_stride)) ||
          !CaptureIdentity(ctx.r3.u32, ctx.r1.u32, id)) {
        Increment(state.rejected); return;
      }
      const auto decision = state.budget.Next(REXCVAR_GET(finalizer_matrix_census_stride));
      state.saturated |= state.budget.saturated;
      if (!record_.Begin(id, decision)) { Increment(state.rejected); return; }
      publish_ = decision.publication != 0;
      if (publish_) {
        Snapshot entry;
        entry.controls = CaptureControls(fp.saved, ctx.fpscr.csr);
        if (!Live() || !ReadSnapshot(id, entry) || !Live()) Reject();
        else if (record_.Entry(entry)) Increment(state.entry_captured);
      } else if (state.budget.suppressed && !state.suppression_reported) {
        state.suppression_reported = true;
        REXLOG_INFO("finalizer-matrix-saturated: schema=1 limit=128 reserved={} published={} "
                    "suppressed={} skipped_sampling={} stride={} "
                    "contract=further_selected_finalizer_rows_suppressed",
                    state.budget.reserved, state.published, state.budget.suppressed,
                    state.budget.skipped, REXCVAR_GET(finalizer_matrix_census_stride));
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
    record_.Complete(); // Literal wrapper normal return, not publication proof.
    try {
      if (!Live() || ctx.r1.u32 != record_.identity.entry_sp || ctx.lr != 0x8221E564)
        record_.Invalidate();
    } catch (...) { record_.Invalidate(); Increment(state.errors); }
  }
  void Observe(Stage stage, std::uint32_t sp, std::uint32_t component,
               std::uint32_t guest, std::uint32_t predicate = 0,
               std::uint32_t a3 = 0, std::uint32_t a4 = 0) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Snapshot value;
      value.controls = CaptureControls(fp.saved, guest);
      if (!Live() || !SeamMatches(record_.identity, sp, component) ||
          (stage == Stage::Before &&
           (a3 != record_.identity.core.object + 144 || a4 != 1)) ||
          !ReadSnapshot(record_.identity, value) || !Live()) { Reject(); return; }
      if (!record_.Capture(stage, value, predicate)) { Increment(state.rejected); return; }
      switch (stage) {
      case Stage::Before: Increment(state.before_captured); break;
      case Stage::Normalized: Increment(state.normalized_captured); break;
      case Stage::Repaired: Increment(state.repaired_captured); break;
      case Stage::Published: Increment(state.published_captured); break;
      }
    } catch (...) { record_.Invalidate(); Increment(state.errors); }
  }

 private:
  bool Live() {
    if (!record_.begun || state.current != this || !state.gate.Matches(token_)) return false;
    Identity live;
    return CaptureIdentity(record_.identity.component, record_.identity.entry_sp, live) &&
           live == record_.identity;
  }
  void Reject() noexcept { record_.Invalidate(); Increment(state.rejected); }
  void Publish(bool live) {
    const auto &id = record_.identity;
    const auto &c = id.core;
    const auto &e = record_.entry;
    const auto &b = record_.before;
    const auto &n = record_.normalized;
    const auto &r = record_.repaired;
    const auto &p = record_.published;
    REXLOG_INFO(
        "finalizer-matrix-census: schema=1 publication={} id={} thread={:016X} "
        "iteration={} ticket={} object_visit={} core_entry={} "
        "component={:08X} component_vtable={:08X} component_type={:08X} "
        "object={:08X} object_vtable={:08X} core={:08X} state={:08X} state_link={:08X} "
        "core_vtable={:08X} core_type={:08X} entry_sp={:08X} "
        "owner_matrix_address={:08X} core_matrix_address={:08X} published_matrix_address={:08X} "
        "stride={} entry_seen={} before_seen={} normalized_seen={} repaired_seen={} "
        "published_seen={} normal_return={} invalidated={} nested={} identity_live={} "
        "qualified={} outcome={} predicate={:08X} "
        "owner_entry={} core_entry_words={} published_entry={} "
        "host_csr_entry={:08X} guest_csr_entry={:08X} native_backend_entry={} "
        "owner_before={} core_before={} published_before={} "
        "host_csr_before={:08X} guest_csr_before={:08X} native_backend_before={} "
        "owner_normalized={} core_normalized={} published_normalized={} "
        "host_csr_normalized={:08X} guest_csr_normalized={:08X} native_backend_normalized={} "
        "owner_repaired={} core_repaired={} published_repaired={} "
        "host_csr_repaired={:08X} guest_csr_repaired={:08X} native_backend_repaired={} "
        "owner_published={} core_published={} published_published={} "
        "host_csr_published={:08X} guest_csr_published={:08X} native_backend_published={} "
        "contract=raw_finalizer_stages_not_cross_visit_continuity_or_scheduler_credit",
        record_.publication, record_.id, c.thread, c.iteration, c.ticket, id.object_visit,
        id.core_entry, id.component, id.vtable, id.type, c.object, c.object_vtable,
        c.component, c.state, id.state_link, c.vtable, c.type, id.entry_sp,
        c.object + 144, c.component + 32, c.object + 240,
        REXCVAR_GET(finalizer_matrix_census_stride), record_.entry_seen, record_.before_seen,
        record_.normalized_seen, record_.repaired_seen, record_.published_seen,
        record_.normal_return, record_.invalidated, record_.nested, live,
        record_.Qualified(live), record_.Outcome(live), record_.predicate,
        query::HexWords(e.owner), query::HexWords(e.core), query::HexWords(e.published),
        e.controls.host, e.controls.guest, e.controls.native_backend,
        query::HexWords(b.owner), query::HexWords(b.core), query::HexWords(b.published),
        b.controls.host, b.controls.guest, b.controls.native_backend,
        query::HexWords(n.owner), query::HexWords(n.core), query::HexWords(n.published),
        n.controls.host, n.controls.guest, n.controls.native_backend,
        query::HexWords(r.owner), query::HexWords(r.core), query::HexWords(r.published),
        r.controls.host, r.controls.guest, r.controls.native_backend,
        query::HexWords(p.owner), query::HexWords(p.core), query::HexWords(p.published),
        p.controls.host, p.controls.guest, p.controls.native_backend);
  }
  static void Summary() {
    REXLOG_INFO(
        "finalizer-matrix-summary: schema=1 entries={} admitted={} selected={} reserved={} "
        "published={} skipped_sampling={} suppressed={} rejected={} unmatched={} errors={} "
        "normal={} lost={} qualified={} invalid={} entry_captured={} before_captured={} "
        "normalized_captured={} repaired_captured={} published_captured={} nested={} "
        "stride={} counter_saturated={} sampling=first8_then_finalizer_mod_stride",
        state.entries, state.budget.admitted, state.budget.selected, state.budget.reserved,
        state.published, state.budget.skipped, state.budget.suppressed, state.rejected,
        state.unmatched, state.errors, state.normal, state.lost, state.qualified, state.invalid,
        state.entry_captured, state.before_captured, state.normalized_captured,
        state.repaired_captured, state.published_captured, state.nested,
        REXCVAR_GET(finalizer_matrix_census_stride), state.saturated);
  }
  Scope *previous_ = nullptr;
  Record record_;
  std::uint64_t token_ = 0;
  bool enabled_ = false, publish_ = false;
};
inline void Observe(Stage stage, std::uint32_t sp, std::uint32_t component,
                    std::uint32_t guest, std::uint32_t predicate = 0,
                    std::uint32_t a3 = 0, std::uint32_t a4 = 0) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->Observe(stage, sp, component, guest, predicate, a3, a4);
  else Increment(state.unmatched);
}
inline void Before(std::uint32_t sp, std::uint32_t component, std::uint32_t a3,
                   std::uint32_t a4, std::uint32_t guest) noexcept {
  Observe(Stage::Before, sp, component, guest, 0, a3, a4);
}
inline void Normalized(std::uint32_t sp, std::uint32_t component,
                       std::uint32_t guest) noexcept {
  Observe(Stage::Normalized, sp, component, guest);
}
inline void Repaired(std::uint32_t sp, std::uint32_t component,
                     std::uint32_t predicate, std::uint32_t guest) noexcept {
  Observe(Stage::Repaired, sp, component, guest, predicate);
}
inline void Published(std::uint32_t sp, std::uint32_t component,
                      std::uint32_t guest) noexcept {
  Observe(Stage::Published, sp, component, guest);
}
} // namespace thps8::finalizer_matrix::runtime
#endif
