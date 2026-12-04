#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "core_reconstruction_census.h"
#include "collision_query_census_runtime.h"

REXCVAR_DEFINE_BOOL(
    core_reconstruction_census, false, "Guest",
    "Passive 820DA1A8 core reconstruction stores; requires core fixed delta, "
    "pacing, phase and query object visit; no replay or guest writes")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(
    core_reconstruction_census_stride, 256, "Guest",
    "First8 eligible reconstruction helpers then invocation multiples of stride1..1024")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::core_reconstruction::runtime {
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
                entry_captured = 0, seed_captured = 0, copied_captured = 0,
                return_captured = 0, nested = 0;
  bool saturated = false, suppression_reported = false;
};
inline thread_local State state;
inline bool Enabled() noexcept {
  return REXCVAR_GET(core_reconstruction_census) &&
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
inline bool CaptureIdentity(std::uint32_t component, std::uint32_t caller,
                            std::uint32_t entry_sp, Identity &id) {
  if (core::state.disabled || core::state.depth != 1 || !core::state.current ||
      !main_iteration_phase::IsObjectUpdatePhase()) return false;
  id.caller = caller; id.entry_sp = entry_sp;
  id.object_visit = query::state.object_visit.generation;
  id.core_entry = core::state.entries;
  core_clock::Identity expected;
  std::uint32_t core_flags = 0, object_flags = 0, update = 0;
  // The existing core Scope is currently executing. Its restored sibling
  // certificate is deliberately invalid here; never borrow the prior visit.
  return core::state.current->CopyIdentity(expected) && expected.component == component &&
         core::CaptureIdentity(component, id.core) && id.core == expected &&
         ValidIdentity(id) &&
         query::state.object_visit.Matches(id.object_visit, id.core.object) &&
         query::ReadOffset(component, 8, core_flags) &&
         query::ReadOffset(id.core.object, 8, object_flags) &&
         query::ReadOffset(id.core.object, 308, update) &&
         !((core_flags | object_flags | update) & 1);
}
template <std::size_t N>
inline bool ReadWords(std::uint32_t address, std::array<std::uint32_t, N> &value) {
  static_assert(N == 4 || N == 16);
  if (!Range(address, N * 4, 16)) return false;
  for (unsigned i = 0; i < N; ++i)
    if (!query::ReadOffset(address, i * 4, value[i])) return false;
  return true;
}
inline bool ReadSnapshot(const Identity &id, Snapshot &value) {
  const auto component = id.core.component;
  return ReadWords(id.core.object + 144, value.owner) &&
         ReadWords(component + 32, value.core) && ReadWords(component + 96, value.up96) &&
         ReadWords(component + 112, value.target112) &&
         ReadWords(component + 128, value.previous128) &&
         query::ReadOffset(component, 160, value.blend160) &&
         query::ReadOffset(component, 164, value.delta164) &&
         query::ReadOffset(id.core.state, 24, value.state_id);
}

// Wrap exactly one original 820DA1A8 call. No guest writes, parent-counter
// mutations, retained parent pointers, or authority carried across visits.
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
      if (!token_ || ctx.lr > UINT32_MAX ||
          !ValidStride(REXCVAR_GET(core_reconstruction_census_stride)) ||
          !CaptureIdentity(ctx.r3.u32, std::uint32_t(ctx.lr), ctx.r1.u32, id)) {
        Increment(state.rejected); return;
      }
      const auto decision = state.budget.Next(REXCVAR_GET(core_reconstruction_census_stride));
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
        REXLOG_INFO("core-reconstruction-saturated: schema=1 limit=128 reserved={} published={} "
                    "suppressed={} skipped_sampling={} stride={} "
                    "contract=further_selected_reconstruction_rows_suppressed",
                    state.budget.reserved, state.published, state.budget.suppressed,
                    state.budget.skipped, REXCVAR_GET(core_reconstruction_census_stride));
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
    try {
      Snapshot value;
      value.controls = CaptureControls(fp.saved, ctx.fpscr.csr);
      if (!Live() || ctx.r1.u32 != record_.identity.entry_sp ||
          ctx.lr != record_.identity.caller ||
          !ReadSnapshot(record_.identity, value) || !Live()) Reject();
      else if (record_.Return(value)) Increment(state.return_captured);
      else Increment(state.rejected);
    } catch (...) { record_.Invalidate(); Increment(state.errors); }
    record_.Complete(); // Literal normal helper return, even if observer failed.
  }
  void Observe(Stage stage, std::uint32_t sp, std::uint32_t component,
               std::uint32_t destination, std::uint32_t matrix,
               std::uint32_t guest) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Snapshot value;
      value.controls = CaptureControls(fp.saved, guest);
      if (!Live() || !SeamMatches(record_.identity, stage, sp, component, destination, matrix) ||
          !ReadSnapshot(record_.identity, value) || !Live()) { Reject(); return; }
      if (!record_.Capture(stage, value)) { Increment(state.rejected); return; }
      Increment(stage == Stage::Seed ? state.seed_captured : state.copied_captured);
    } catch (...) { record_.Invalidate(); Increment(state.errors); }
  }

 private:
  bool Live() {
    if (!record_.begun || state.current != this || !state.gate.Matches(token_)) return false;
    Identity live;
    const auto &id = record_.identity;
    return CaptureIdentity(id.core.component, id.caller, id.entry_sp, live) && live == id;
  }
  void Reject() noexcept { record_.Invalidate(); Increment(state.rejected); }
  void Publish(bool live) {
    const auto &id = record_.identity;
    const auto &c = id.core;
    const auto &e = record_.entry;
    const auto &s = record_.seed;
    const auto &p = record_.copied;
    const auto &r = record_.returned;
    REXLOG_INFO(
        "core-reconstruction-census: schema=1 publication={} id={} thread={:016X} "
        "iteration={} ticket={} object_visit={} core_entry={} caller={:08X} "
        "object={:08X} object_vtable={:08X} core={:08X} state={:08X} "
        "core_vtable={:08X} core_type={:08X} entry_sp={:08X} "
        "owner_matrix_address={:08X} core_matrix_address={:08X} "
        "stride={} entry_seen={} seed_seen={} copied_seen={} return_seen={} "
        "normal_return={} invalidated={} nested={} identity_live={} qualified={} outcome={} "
        "owner_entry={} core_entry_words={} up96_entry={} target112_entry={} previous128_entry={} "
        "blend160_entry={:08X} delta164_entry={:08X} state_id_entry={} "
        "host_csr_entry={:08X} guest_csr_entry={:08X} native_backend_entry={} "
        "owner_seed={} core_seed={} up96_seed={} target112_seed={} previous128_seed={} "
        "blend160_seed={:08X} delta164_seed={:08X} state_id_seed={} "
        "host_csr_seed={:08X} guest_csr_seed={:08X} native_backend_seed={} "
        "owner_copied={} core_copied={} up96_copied={} target112_copied={} previous128_copied={} "
        "blend160_copied={:08X} delta164_copied={:08X} state_id_copied={} "
        "host_csr_copied={:08X} guest_csr_copied={:08X} native_backend_copied={} "
        "owner_return={} core_return={} up96_return={} target112_return={} previous128_return={} "
        "blend160_return={:08X} delta164_return={:08X} state_id_return={} "
        "host_csr_return={:08X} guest_csr_return={:08X} native_backend_return={} "
        "contract=raw_conditional_core_stores_not_helper_arithmetic_or_cross_visit_continuity",
        record_.publication, record_.id, c.thread, c.iteration, c.ticket, id.object_visit,
        id.core_entry, id.caller, c.object, c.object_vtable, c.component, c.state,
        c.vtable, c.type, id.entry_sp, c.object + 144, c.component + 32,
        REXCVAR_GET(core_reconstruction_census_stride), record_.entry_seen,
        record_.seed_seen, record_.copied_seen, record_.return_seen, record_.normal_return,
        record_.invalidated, record_.nested, live, record_.Qualified(live), record_.Outcome(live),
        query::HexWords(e.owner), query::HexWords(e.core), query::HexWords(e.up96),
        query::HexWords(e.target112), query::HexWords(e.previous128),
        e.blend160, e.delta164, e.state_id, e.controls.host, e.controls.guest, e.controls.native_backend,
        query::HexWords(s.owner), query::HexWords(s.core), query::HexWords(s.up96),
        query::HexWords(s.target112), query::HexWords(s.previous128),
        s.blend160, s.delta164, s.state_id, s.controls.host, s.controls.guest, s.controls.native_backend,
        query::HexWords(p.owner), query::HexWords(p.core), query::HexWords(p.up96),
        query::HexWords(p.target112), query::HexWords(p.previous128),
        p.blend160, p.delta164, p.state_id, p.controls.host, p.controls.guest, p.controls.native_backend,
        query::HexWords(r.owner), query::HexWords(r.core), query::HexWords(r.up96),
        query::HexWords(r.target112), query::HexWords(r.previous128),
        r.blend160, r.delta164, r.state_id, r.controls.host, r.controls.guest, r.controls.native_backend);
  }
  static void Summary() {
    REXLOG_INFO(
        "core-reconstruction-summary: schema=1 entries={} admitted={} selected={} reserved={} "
        "published={} skipped_sampling={} suppressed={} rejected={} unmatched={} errors={} "
        "normal={} lost={} qualified={} invalid={} entry_captured={} seed_captured={} "
        "copied_captured={} return_captured={} nested={} stride={} counter_saturated={} "
        "sampling=first8_then_reconstruction_mod_stride",
        state.entries, state.budget.admitted, state.budget.selected, state.budget.reserved,
        state.published, state.budget.skipped, state.budget.suppressed, state.rejected,
        state.unmatched, state.errors, state.normal, state.lost, state.qualified, state.invalid,
        state.entry_captured, state.seed_captured, state.copied_captured, state.return_captured,
        state.nested, REXCVAR_GET(core_reconstruction_census_stride), state.saturated);
  }
  Scope *previous_ = nullptr;
  Record record_;
  std::uint64_t token_ = 0;
  bool enabled_ = false, publish_ = false;
};
inline void Observe(Stage stage, std::uint32_t sp, std::uint32_t component,
                    std::uint32_t destination, std::uint32_t matrix,
                    std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->Observe(stage, sp, component, destination, matrix, guest);
  else Increment(state.unmatched);
}
inline void Seed(std::uint32_t sp, std::uint32_t component, std::uint32_t destination,
                 std::uint32_t matrix, std::uint32_t guest) noexcept {
  Observe(Stage::Seed, sp, component, destination, matrix, guest);
}
inline void Copied(std::uint32_t sp, std::uint32_t component, std::uint32_t destination,
                   std::uint32_t matrix, std::uint32_t guest) noexcept {
  Observe(Stage::Copied, sp, component, destination, matrix, guest);
}
} // namespace thps8::core_reconstruction::runtime
#endif
