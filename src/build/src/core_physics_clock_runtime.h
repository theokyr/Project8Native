#pragma once

#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "core_physics_clock.h"
#include "fixed_iteration_runtime.h"
#include "main_iteration_phase_runtime.h"
#include "physics_sibling_clock.h"
#include <cstring>

REXCVAR_DEFINE_BOOL(core_physics_clock_probe, false, "Guest",
                    "Observe the admitted SkaterCorePhysics local timestep; "
                    "requires pacing and main iteration phase probe")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(core_physics_state_census, false, "Guest",
                    "Observe actual pre-switch core state selectors; requires "
                    "core probe or fixed delta, pacing and phase probe")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(
    core_physics_fixed_delta, false, "Guest",
    "EXPERIMENTAL: replace only the admitted core physics local "
    "timestep; not whole-player fixed simulation")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::core_clock::runtime {

inline std::uint8_t *CheckedWord(std::uint32_t address, bool write = false) {
  if (!address || (address & 3) || address > UINT32_MAX - 3)
    return nullptr;
  auto *thread = rex::runtime::ThreadState::Get();
  auto *memory = thread ? thread->memory() : nullptr;
  auto *heap = memory ? memory->LookupHeap(address) : nullptr;
  if (!heap)
    return nullptr;
  const auto access = heap->QueryRangeAccess(address, address + 3);
  if (access == rex::memory::PageAccess::kNoAccess ||
      (write && access != rex::memory::PageAccess::kReadWrite &&
       access != rex::memory::PageAccess::kExecuteReadWrite))
    return nullptr;
  return memory->TranslateVirtual<std::uint8_t *>(address);
}
inline bool Read(std::uint32_t address, std::uint32_t &value) {
  const auto *p = CheckedWord(address);
  if (!p)
    return false;
  value = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
          (std::uint32_t(p[2]) << 8) | p[3];
  return true;
}
inline bool Write(std::uint32_t address, std::uint32_t value) {
  auto *p = CheckedWord(address, true);
  if (!p)
    return false;
  p[0] = std::uint8_t(value >> 24);
  p[1] = std::uint8_t(value >> 16);
  p[2] = std::uint8_t(value >> 8);
  p[3] = std::uint8_t(value);
  return true;
}
inline bool CaptureIdentity(std::uint32_t component, Identity &result) {
  const auto &pacing = fixed_iteration::state;
  auto *thread = rex::system::XThread::IsInThread()
                     ? rex::system::XThread::GetCurrentThread()
                     : nullptr;
  const auto owner = reinterpret_cast<std::uintptr_t>(thread);
  if (!thread || !thread->is_guest_thread() || pacing.disabled ||
      pacing.depth || !pacing.ticket.serial || !pacing.ticket.iteration ||
      fixed_iteration::owner.load() != owner || !component ||
      component > UINT32_MAX - 2848)
    return false;
  result = {owner, pacing.ticket.iteration, pacing.ticket.serial, component};
  if (!Read(component, result.vtable) || !Read(component + 4, result.type) ||
      !Read(component + 12, result.object) ||
      !Read(component + 2848, result.state) ||
      !Read(result.object, result.object_vtable))
    return false;
  return Qualified(result);
}

class Scope;
struct State {
  Scope *current = nullptr;
  std::uint64_t entries = 0, sampled = 0, applied = 0, restored = 0;
  std::uint64_t rejected = 0, conflicts = 0, unwinds = 0;
  unsigned depth = 0;
  bool disabled = false;
};
inline thread_local State state;
inline thread_local SelectorCensus selector_census;
inline thread_local sibling_clock::Certificate sibling_certificate;

class Scope {
public:
  Scope(std::uint64_t caller, std::uint32_t component) {
    // Any intervening core entry retires the previous owner/order certificate.
    sibling_certificate.Invalidate();
    ++state.depth;
    try {
      if ((!REXCVAR_GET(core_physics_clock_probe) &&
           !REXCVAR_GET(core_physics_fixed_delta)) ||
          state.disabled)
        return;
      ++state.entries;
      std::uint32_t component_flags = 0, object_flags = 0, update_flags = 0;
      if (state.depth != 1 || caller != 0x8221E564 ||
          !REXCVAR_GET(fixed_iteration_pacing) ||
          !main_iteration_phase::IsObjectUpdatePhase() ||
          !CaptureIdentity(component, identity_) ||
          identity_.object > UINT32_MAX - 308 ||
          !Read(component + 8, component_flags) ||
          !Read(identity_.object + 8, object_flags) ||
          !Read(identity_.object + 308, update_flags) ||
          (component_flags & 1) || (object_flags & 1) || (update_flags & 1)) {
        ++state.rejected;
        return;
      }
      eligible_ = true;
      state.current = this;
    } catch (...) {
      // Only optional host admission reads are inside this catch. Construction
      // still completes, so the destructor balances depth and retail runs.
      ++state.rejected;
      state.disabled = true;
    }
  }
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;
  ~Scope() {
    if (eligible_) {
      if (!complete_)
        ++state.unwinds;
      try {
        if (patch_.active()) {
          Identity live;
          std::uint32_t current = 0, restore = 0;
          // A different object/type/state pointer or modified timestep must
          // not receive a stale write. This is fail-closed identity checking,
          // not a claim that the title exposes a complete ABA lifetime token.
          if (CaptureIdentity(identity_.component, live) &&
              Read(identity_.component + 164, current) &&
              patch_.Restore(live, current, &restore) &&
              Write(identity_.component + 164, restore)) {
            ++state.restored;
            if (complete_ && !state.disabled)
              sibling_certificate.Publish(identity_, original_, scale_bits_,
                                          used_);
          } else {
            ++state.conflicts;
            state.disabled = true;
          }
        }
        if (sampled_ && (state.sampled <= 4 || state.sampled % 120 == 0)) {
          REXLOG_INFO("core-physics-clock: iteration={} samples={} applied={} "
                      "restored={} rejected={} conflicts={} unwinds={} "
                      "original_bits={:08X} used_bits={:08X} "
                      "contract=partial_core_local_clock_not_fixed_player_tick",
                      identity_.iteration, state.sampled, state.applied,
                      state.restored, state.rejected, state.conflicts,
                      state.unwinds, original_, used_);
        }
      } catch (...) {
        // Never let optional logging/access exceptions replace guest unwind.
        state.disabled = true;
        sibling_certificate.Invalidate();
      }
      state.current = nullptr;
    }
    --state.depth;
  }
  void Complete() noexcept { complete_ = true; }

  // Read-only ownership certificate for a nested, source-qualified observer.
  bool CopyIdentity(Identity &result) const noexcept {
    if (!eligible_ || state.disabled || state.depth != 1 || state.current != this)
      return false;
    result = identity_;
    return true;
  }

  bool AdmitStateSelector(std::uint32_t component) {
    Identity live;
    if (!eligible_ || state.disabled || !CaptureIdentity(component, live) ||
        !SelectorAdmitted(identity_, live, component, state.depth,
                          main_iteration_phase::IsObjectUpdatePhase(),
                          eligible_, selector_seen_))
      return false;
    selector_seen_ = true;
    return true;
  }

  void AfterRetailGates(std::uint64_t caller, std::uint32_t component) {
    try {
      if (!eligible_ || sampled_ || state.depth != 1 || caller != 0x820FCAE4 ||
          component != identity_.component)
        return;
      Identity live;
      std::uint32_t ambient = 0;
      if (!CaptureIdentity(component, live) || live != identity_ ||
          !main_iteration_phase::IsObjectUpdatePhase() ||
          !Read(component + 164, original_) || !Read(0x826E6B98, ambient) ||
          !Read(0x826E6B90, scale_bits_)) {
        ++state.rejected;
        return;
      }
      sampled_ = true;
      ++state.sampled;
      used_ = original_;
      if (!REXCVAR_GET(core_physics_fixed_delta))
        return;
      if (!patch_.Begin(identity_, original_, ambient,
                        std::bit_cast<float>(scale_bits_))) {
        ++state.rejected;
        return;
      }
      if (!Write(component + 164, patch_.replacement())) {
        ++state.conflicts;
        state.disabled = true;
        return;
      }
      used_ = patch_.replacement();
      ++state.applied;
    } catch (...) {
      // Do not let host observation/access failure skip the original helper.
      // Its guest call remains outside this method and outside every catch.
      ++state.rejected;
      state.disabled = true;
    }
  }

private:
  Identity identity_{};
  Patch patch_;
  std::uint32_t original_ = 0, used_ = 0, scale_bits_ = 0;
  bool eligible_ = false, sampled_ = false, complete_ = false,
       selector_seen_ = false;
};

// Manifest hook after 820FCC88 supplies r31 and the actual loaded r11 selector.
// 820FCC84 is an internal label, not a separately callable function. The next
// retail instruction compares r11 with 9; neither register nor CR is modified.
inline void ObserveStateSelector(std::uint32_t component,
                                 std::uint32_t selector) noexcept {
  if (!REXCVAR_GET(core_physics_state_census))
    return;
  bool recorded = false;
  try {
    const bool admitted =
        state.current && state.current->AdmitStateSelector(component);
    const bool publish = selector_census.Observe(admitted, selector);
    recorded = true;
    if (publish) {
      const auto &c = selector_census;
      REXLOG_INFO("core-physics-state-census: schema=1 attempts={} admitted={} "
                  "state0={} state1={} state2={} state3={} state4={} state5={} "
                  "state6={} state7={} state8={} state9={} unknown={} "
                  "rejected={} errors={} saturated={} "
                  "contract=actual_loaded_selector_not_child_completion",
                  c.attempts, c.admitted, c.selected[0], c.selected[1],
                  c.selected[2], c.selected[3], c.selected[4], c.selected[5],
                  c.selected[6], c.selected[7], c.selected[8], c.selected[9],
                  c.unknown, c.rejected, c.errors, c.saturated);
    }
  } catch (...) {
    // Observer-only access/log failure cannot disable a clock experiment,
    // invalidate its certificate, skip retail, or replace a guest unwind.
    selector_census.Increment(selector_census.errors);
    if (!recorded)
      (void)selector_census.Observe(false, selector);
  }
}

inline void AfterRetailGates(std::uint64_t caller, std::uint32_t component) {
  if (state.current)
    state.current->AfterRetailGates(caller, component);
}
} // namespace thps8::core_clock::runtime
#endif
