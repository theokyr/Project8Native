#pragma once

#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "core_displacement_census.h"
#include "core_physics_clock_runtime.h"

REXCVAR_DEFINE_BOOL(
    core_displacement_census, false, "Guest",
    "Observe up to 256 sampled state0 velocity-times-delta pairs; requires "
    "core probe or "
    "fixed delta, pacing and phase probe; no substeps or guest mutation")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(
    core_displacement_census_stride, 8, "Guest",
    "Witness first 8 pairs, then pair multiples of this stride (1..1024); "
    "invalid values disable witness admission, not retail")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::displacement::runtime {
namespace core = core_clock::runtime;
class Scope;
struct State {
  Scope *current = nullptr;
  unsigned depth = 0;
  std::uint64_t entries = 0, admitted = 0, pairs = 0, rejected = 0, lost = 0,
                errors = 0;
  std::uint64_t skipped_sampling = 0;
  Budget budget;
};
inline thread_local State state;

// Restore the actual host FP environment even if optional logging changes it.
// This does not touch the guest FPSCR bookkeeping or any PPC register.
struct HostFpGuard {
  std::uint32_t saved = PPCFPSCRRegister::Platform::getcsr();
  ~HostFpGuard() { PPCFPSCRRegister::Platform::setcsr(saved); }
};

inline Words CopyGuestLanes(const PPCVRegister &value) noexcept {
  return GuestLanes({value.u32[0], value.u32[1], value.u32[2], value.u32[3]});
}

class Scope {
public:
  Scope(std::uint64_t caller, std::uint32_t component) noexcept {
    ++state.depth;
    if (!REXCVAR_GET(core_displacement_census))
      return;
    enabled_ = true;
    HostFpGuard fp;
    Increment(state.entries);
    try {
      core_clock::Identity expected, live;
      core_scope_ = core::state.current;
      if (!ValidStride(REXCVAR_GET(core_displacement_census_stride)) ||
          !core_scope_ || !core_scope_->CopyIdentity(expected) ||
          component != expected.component ||
          !core::CaptureIdentity(component, live) ||
          !ChildAdmitted(caller, state.depth, expected, live,
                         main_iteration_phase::IsObjectUpdatePhase())) {
        Increment(state.rejected);
        return;
      }
      identity_ = live;
      eligible_ = true;
      state.current = this;
      Increment(state.admitted);
    } catch (...) {
      Increment(state.errors);
    }
  }
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;
  ~Scope() {
    if (!enabled_) {
      --state.depth;
      return;
    }
    HostFpGuard fp;
    if (eligible_) {
      RetirePending();
      state.current = nullptr;
    }
    --state.depth;
    try {
      if (enabled_ && (state.entries <= 4 || state.entries % 120 == 0))
        REXLOG_INFO(
            "core-displacement-census-summary: schema=1 entries={} admitted={} "
            "pairs={} rejected={} lost={} errors={} published={} suppressed={} "
            "stride={} skipped_sampling={} "
            "sampling=first8_then_pair_mod_stride "
            "contract=selected_state0_local_multiply_not_motion_commit",
            state.entries, state.admitted, state.pairs, state.rejected,
            state.lost, state.errors, state.budget.published,
            state.budget.suppressed,
            REXCVAR_GET(core_displacement_census_stride),
            state.skipped_sampling);
    } catch (...) {
      Increment(state.errors);
    }
  }
  bool Own(std::uint32_t component) const noexcept {
    return eligible_ && state.depth == 1 && component == identity_.component;
  }
  bool Live() {
    core_clock::Identity expected, live;
    return core::state.current == core_scope_ &&
           core_scope_->CopyIdentity(expected) && expected == identity_ &&
           main_iteration_phase::IsObjectUpdatePhase() &&
           core::CaptureIdentity(identity_.component, live) &&
           live == identity_;
  }
  void Before(std::uint32_t component, const PPCVRegister &velocity,
              const PPCVRegister &delta) noexcept {
    HostFpGuard fp;
    try {
      const bool was_pending = pair_.pending;
      if (!Own(component) || !Live() ||
          !pair_.Begin(identity_, CopyGuestLanes(velocity),
                       CopyGuestLanes(delta))) {
        if (was_pending && !pair_.pending)
          Increment(state.lost);
        RetirePending();
        Increment(state.rejected);
        return;
      }
    } catch (...) {
      RetirePending();
      Increment(state.errors);
    }
  }
  void After(std::uint32_t component, const PPCVRegister &result,
             std::uint32_t live_csr) noexcept {
    HostFpGuard fp;
    try {
      const bool was_pending = pair_.pending;
      if (!Own(component) || !Live() || !pair_.End(identity_)) {
        if (was_pending && !pair_.pending)
          Increment(state.lost);
        RetirePending();
        Increment(state.rejected);
        return;
      }
      Increment(state.pairs);
      if (!SelectedPair(state.pairs,
                        REXCVAR_GET(core_displacement_census_stride))) {
        Increment(state.skipped_sampling);
        return;
      }
      const auto decision = state.budget.Next();
      if (decision == Budget::Decision::Saturated) {
        REXLOG_INFO("core-displacement-census-saturated: schema=1 limit={} "
                    "published={} "
                    "suppressed={} stride={} skipped_sampling={} "
                    "contract=further_selected_pair_records_suppressed",
                    Budget::kLimit, state.budget.published,
                    state.budget.suppressed,
                    REXCVAR_GET(core_displacement_census_stride),
                    state.skipped_sampling);
        return;
      }
      if (decision != Budget::Decision::Publish)
        return;
      const auto output = CopyGuestLanes(result);
      // This exact VMX path requests flush mode. Verify only actual supported
      // host RN+DAZ+FTZ; architecture-specific modes are never guessed.
      bool supported = false;
#if defined(__x86_64__) || defined(_M_X64)
      supported = (live_csr & 0x6000) == 0 && (live_csr & 0x8040) == 0x8040;
#endif
      std::array<LaneResult, 4> checked{};
      for (unsigned lane = 0; lane < 4; ++lane)
        checked[lane] = Verify(pair_.velocity[lane], pair_.delta[lane],
                               output[lane], supported);
      REXLOG_INFO(
          "core-displacement-census: schema=1 publication={} pair={} "
          "child_entry={} iteration={} ticket={} "
          "stride={} skipped_sampling={} sampling=first8_then_pair_mod_stride "
          "component={:08X} object={:08X} selected_state=0 core_fixed={} "
          "velocity_bits={:08X},{:08X},{:08X},{:08X} "
          "delta_bits={:08X},{:08X},{:08X},{:08X} "
          "result_bits={:08X},{:08X},{:08X},{:08X} "
          "expected_bits={:08X},{:08X},{:08X},{:08X} verdicts={},{},{},{} "
          "host_csr={:08X} supported_mode={} "
          "contract=guest_xyzw_emitted_vmul_not_ppc_conformance_or_motion_"
          "commit",
          state.budget.published, state.pairs, state.entries,
          identity_.iteration, identity_.ticket,
          REXCVAR_GET(core_displacement_census_stride), state.skipped_sampling,
          identity_.component, identity_.object,
          REXCVAR_GET(core_physics_fixed_delta), pair_.velocity[0],
          pair_.velocity[1], pair_.velocity[2], pair_.velocity[3],
          pair_.delta[0], pair_.delta[1], pair_.delta[2], pair_.delta[3],
          output[0], output[1], output[2], output[3], checked[0].expected,
          checked[1].expected, checked[2].expected, checked[3].expected,
          unsigned(checked[0].verdict), unsigned(checked[1].verdict),
          unsigned(checked[2].verdict), unsigned(checked[3].verdict), live_csr,
          supported);
    } catch (...) {
      RetirePending();
      Increment(state.errors);
    }
  }

private:
  // A rejected/missing observation may never recover by consuming older
  // operands. Retiring repeatedly (including unwind) counts a loss only once.
  void RetirePending() noexcept {
    if (pair_.Retire())
      Increment(state.lost);
  }
  core::Scope *core_scope_ = nullptr;
  core_clock::Identity identity_{};
  Pair pair_;
  bool enabled_ = false, eligible_ = false;
};

inline void Before(std::uint32_t component, const PPCVRegister &velocity,
                   const PPCVRegister &delta) noexcept {
  if (state.current)
    state.current->Before(component, velocity, delta);
  else if (REXCVAR_GET(core_displacement_census))
    Increment(state.rejected);
}
inline void After(std::uint32_t component, const PPCVRegister &result,
                  std::uint32_t live_csr) noexcept {
  if (state.current)
    state.current->After(component, result, live_csr);
  else if (REXCVAR_GET(core_displacement_census))
    Increment(state.rejected);
}
} // namespace thps8::displacement::runtime
#endif
