#pragma once

#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "core_physics_clock_runtime.h"
#include <array>

REXCVAR_DEFINE_BOOL(
    physics_sibling_fixed_delta, false, "Guest",
    "EXPERIMENTAL: share the restored core delta at adjustment/rotation loads; "
    "requires core_physics_fixed_delta, pacing and phase probe; not fixed "
    "physics")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(
    physics_sibling_clock_census, false, "Guest",
    "Observe at most 256 active-load invocations per component kind; requires "
    "core_physics_fixed_delta, pacing and phase probe, sibling delta may be "
    "OFF")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::sibling_clock::runtime {
namespace core = core_clock::runtime;
enum class Rejection : unsigned {
  Scope,
  Identity,
  Certificate,
  Flags,
  Clock,
  Load,
  Host,
  Count
};
struct Counters {
  std::uint64_t entries = 0, sampled = 0, applied = 0, unwinds = 0;
  std::array<std::uint64_t, unsigned(Rejection::Count)> rejected{};
};
class Scope;
struct State {
  Scope *current = nullptr;
  unsigned depth = 0, helper_depth = 0;
  bool helper_admitted = false, disabled = false;
  std::array<Counters, 2> counters{};
  std::array<CensusBudget, 2> census{};
};
inline thread_local State state;

inline bool Capture(Kind kind, std::uint32_t component, Identity &identity) {
  if (!component || component > UINT32_MAX - 84)
    return false;
  identity.component = component;
  std::uint32_t core_component = 0;
  return core::Read(component, identity.vtable) &&
         core::Read(component + 4, identity.type) &&
         core::Read(component + 12, identity.object) &&
         core::Read(component + (kind == Kind::Adjustment ? 32 : 84),
                    core_component) &&
         core::CaptureIdentity(core_component, identity.core) &&
         Qualified(kind, identity);
}
inline bool FlagsClear(const Identity &identity) {
  std::uint32_t component = 0, core_flags = 0, object = 0, update = 0;
  return identity.object <= UINT32_MAX - 308 &&
         core::Read(identity.component + 8, component) &&
         core::Read(identity.core.component + 8, core_flags) &&
         core::Read(identity.object + 8, object) &&
         core::Read(identity.object + 308, update) &&
         !((component | core_flags | object | update) & 1);
}

class Scope {
public:
  Scope(Kind kind, std::uint64_t caller, std::uint32_t component)
      : kind_(kind) {
    ++state.depth;
    try {
      if ((!REXCVAR_GET(physics_sibling_fixed_delta) &&
           !REXCVAR_GET(physics_sibling_clock_census)) ||
          state.disabled)
        return;
      enabled_ = true;
      ++Counts().entries;
      if (!REXCVAR_GET(core_physics_fixed_delta) ||
          !REXCVAR_GET(fixed_iteration_pacing) || core::state.disabled ||
          state.depth != 1 || caller != 0x8221E564 ||
          !main_iteration_phase::IsObjectUpdatePhase()) {
        Reject(Rejection::Scope);
        return;
      }
      if (!Capture(kind, component, identity_)) {
        Reject(Rejection::Identity, true);
        return;
      }
      if (!core::sibling_certificate.Matches(identity_.core)) {
        Reject(Rejection::Certificate, true);
        return;
      }
      if (!FlagsClear(identity_)) {
        Reject(Rejection::Flags, true);
        return;
      }
      eligible_ = true;
      state.current = this;
      census_enabled_ = REXCVAR_GET(physics_sibling_clock_census);
      if (census_enabled_ && kind_ == Kind::Rotation &&
          Census().published < CensusBudget::kLimit)
        before_ = ObserveAxes();
    } catch (...) {
      Reject(Rejection::Host, true);
      state.disabled = true;
    }
  }
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;
  ~Scope() {
    PublishCensus();
    if (eligible_) {
      state.current = nullptr;
      if (!complete_) {
        ++Counts().unwinds;
        core::sibling_certificate.Invalidate();
      }
    }
    --state.depth;
    try {
      if (enabled_ && (Counts().entries <= 4 || Counts().entries % 120 == 0)) {
        const auto &c = Counts();
        REXLOG_INFO("physics-sibling-clock: component={} entries={} sampled={} "
                    "applied={} unwinds={} reject_scope={} reject_identity={} "
                    "reject_certificate={} reject_flags={} reject_clock={} "
                    "reject_load={} reject_host={} "
                    "census_published={} census_suppressed={} census_errors={} "
                    "contract=sampled_scaled_delta_seams_not_fixed_physics",
                    kind_ == Kind::Adjustment ? "adjustment" : "rotation",
                    c.entries, c.sampled, c.applied, c.unwinds, c.rejected[0],
                    c.rejected[1], c.rejected[2], c.rejected[3], c.rejected[4],
                    c.rejected[5], c.rejected[6], Census().published,
                    Census().suppressed, Census().errors);
      }
    } catch (...) {
      state.disabled = true;
      core::sibling_certificate.Invalidate();
    }
  }
  void Complete() noexcept { complete_ = true; }
  // Passive observer accessor only. Never retire a certificate or touch the
  // existing sibling counters when an optional observer cannot establish proof.
  bool CopyRotationIdentity(Identity &value, std::uint64_t &entry) const {
    Identity live;
    const auto serial = state.counters[unsigned(Kind::Rotation)].entries;
    if (!eligible_ || kind_ != Kind::Rotation || state.current != this ||
        state.depth != 1 || state.disabled || core::state.disabled ||
        !serial || serial == UINT64_MAX ||
        !main_iteration_phase::IsObjectUpdatePhase() ||
        !Capture(Kind::Rotation, identity_.component, live) || live != identity_ ||
        !FlagsClear(live) || !core::sibling_certificate.Matches(live.core))
      return false;
    value = live;
    entry = serial;
    return true;
  }
  bool AdmitHelper(std::uint64_t caller,
                   std::uint32_t component) const noexcept {
    return eligible_ && kind_ == Kind::Adjustment && state.depth == 1 &&
           AdjustmentHelperAllowed(caller, component, identity_);
  }
  void Loaded(Kind kind, std::uint32_t component, PPCRegister &delta) {
    const bool own_load = OwnInvocationLoad(kind_, kind, identity_.component,
                                            component, state.depth);
    if (census_enabled_ && own_load)
      record_.Loaded(std::bit_cast<std::uint32_t>(float(delta.f64)));
    try {
      if (!eligible_ || state.disabled || core::state.disabled ||
          state.depth != 1 || kind != kind_ ||
          component != identity_.component ||
          !LoadAllowed(kind, reads_, state.helper_depth,
                       state.helper_admitted)) {
        Reject(Rejection::Load, false, own_load);
        return;
      }
      ++reads_;
      ++Counts().sampled;
      Identity live;
      if (!main_iteration_phase::IsObjectUpdatePhase() ||
          !Capture(kind, component, live) || live != identity_) {
        Reject(Rejection::Identity, true);
        return;
      }
      if (!FlagsClear(live)) {
        Reject(Rejection::Flags, true);
        return;
      }
      if (!core::sibling_certificate.Matches(live.core)) {
        Reject(Rejection::Certificate, true);
        return;
      }
      std::uint32_t ambient = 0, scale = 0;
      double replacement = 0;
      if (!core::Read(0x826E6B98, ambient) || !core::Read(0x826E6B90, scale) ||
          !core::sibling_certificate.Replacement(live.core, delta.f64, ambient,
                                                 scale, replacement)) {
        Reject(Rejection::Clock, true);
        return;
      }
      // The sole mutation: exact post-lfs f0, no guest memory or other
      // register.
      if (REXCVAR_GET(physics_sibling_fixed_delta)) {
        delta.f64 = replacement;
        ++Counts().applied;
        if (census_enabled_)
          record_.Applied(std::bit_cast<std::uint32_t>(float(replacement)));
      }
    } catch (...) {
      Reject(Rejection::Host, true, own_load);
      state.disabled = true;
    }
  }

private:
  Counters &Counts() noexcept { return state.counters[unsigned(kind_)]; }
  CensusBudget &Census() noexcept { return state.census[unsigned(kind_)]; }
  AxisSnapshot ObserveAxes() noexcept {
    AxisSnapshot result;
    try {
      Identity live;
      if (!Capture(kind_, identity_.component, live) || live != identity_) {
        IncrementSaturated(Census().errors);
        return result;
      }
      std::array<std::uint32_t, 3> active{};
      for (unsigned axis = 0; axis < 3; ++axis) {
        const auto address = identity_.component + 20 * axis;
        if (!core::Read(address + 24, result.target[axis]) ||
            !core::Read(address + 32, result.rate[axis]) ||
            !core::Read(address + 36, result.accumulated[axis]) ||
            !core::Read(address + 40, active[axis])) {
          IncrementSaturated(Census().errors);
          return result;
        }
      }
      result.active_mask = ActiveAxisMask(active);
      result.valid = true;
    } catch (...) {
      IncrementSaturated(Census().errors);
    }
    return result;
  }
  void PublishCensus() noexcept {
    if (!census_enabled_)
      return;
    try {
      const auto decision = Census().Admit(record_.loads != 0);
      const char *const kind =
          kind_ == Kind::Adjustment ? "adjustment" : "rotation";
      if (decision == CensusBudget::Decision::Saturated) {
        REXLOG_INFO(
            "physics-sibling-clock-census-saturated: schema=1 component={} "
            "limit={} published={} publication={} suppressed={} "
            "contract=further_records_suppressed_summary_counts_continue",
            kind, CensusBudget::kLimit, Census().published, Census().published,
            Census().suppressed);
        return;
      }
      if (decision != CensusBudget::Decision::Publish)
        return;
      // Optional reads/logging never change admission, certificate or guest
      // state.
      const auto after =
          complete_ && kind_ == Kind::Rotation ? ObserveAxes() : AxisSnapshot{};
      REXLOG_INFO(
          "physics-sibling-clock-census: schema=1 component={} publication={} "
          "iteration={} ticket={} "
          "guest_component={:08X} object={:08X} entry={} fixed={} "
          "loads={} applied={} guard_rejected={} complete={} "
          "original_bits={:08X},{:08X},{:08X} used_bits={:08X},{:08X},{:08X} "
          "axis_before_valid={} axis_after_valid={} active_before={} "
          "active_after={} "
          "target_bits={:08X},{:08X},{:08X} rate_bits={:08X},{:08X},{:08X} "
          "accum_before_bits={:08X},{:08X},{:08X} "
          "accum_after_bits={:08X},{:08X},{:08X} "
          "contract=one_invocation_axis_loads_share_elapsed_step_not_command_"
          "duration",
          kind, Census().published, identity_.core.iteration,
          identity_.core.ticket, identity_.component, identity_.object,
          Counts().entries, REXCVAR_GET(physics_sibling_fixed_delta),
          record_.loads, record_.applied, record_.rejected, complete_,
          record_.original[0], record_.original[1], record_.original[2],
          record_.used[0], record_.used[1], record_.used[2], before_.valid,
          after.valid, before_.active_mask, after.active_mask,
          before_.target[0], before_.target[1], before_.target[2],
          before_.rate[0], before_.rate[1], before_.rate[2],
          before_.accumulated[0], before_.accumulated[1],
          before_.accumulated[2], after.accumulated[0], after.accumulated[1],
          after.accumulated[2]);
    } catch (...) {
      IncrementSaturated(Census().errors);
    }
  }
  void Reject(Rejection reason, bool invalidate = false,
              bool record_rejection = true) noexcept {
    ++Counts().rejected[unsigned(reason)];
    if (census_enabled_ && record_rejection)
      record_.Rejected();
    if (invalidate)
      core::sibling_certificate.Invalidate();
  }
  Kind kind_;
  Identity identity_{};
  unsigned reads_ = 0;
  LoadRecord record_{};
  AxisSnapshot before_{};
  bool census_enabled_ = false;
  bool enabled_ = false, eligible_ = false, complete_ = false;
};

class AdjustmentHelperScope {
public:
  AdjustmentHelperScope(std::uint64_t caller, std::uint32_t component) noexcept
      : saved_(state.helper_admitted) {
    ++state.helper_depth;
    state.helper_admitted = state.helper_depth == 1 && state.current &&
                            state.current->AdmitHelper(caller, component);
  }
  ~AdjustmentHelperScope() {
    --state.helper_depth;
    state.helper_admitted = saved_;
  }
  AdjustmentHelperScope(const AdjustmentHelperScope &) = delete;
  AdjustmentHelperScope &operator=(const AdjustmentHelperScope &) = delete;

private:
  bool saved_;
};

inline void Loaded(Kind kind, std::uint32_t component, PPCRegister &delta) {
  if (state.current)
    state.current->Loaded(kind, component, delta);
  else if (REXCVAR_GET(physics_sibling_fixed_delta) ||
           REXCVAR_GET(physics_sibling_clock_census))
    ++state.counters[unsigned(kind)].rejected[unsigned(Rejection::Scope)];
}
} // namespace thps8::sibling_clock::runtime
#endif
