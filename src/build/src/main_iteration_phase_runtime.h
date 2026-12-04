#pragma once

#if !defined(THPS_FIXED_ITERATION_EXPERIMENT)
#error "Main iteration phase capture requires the fixed iteration experiment"
#endif

#include <chrono>
#include <cstdint>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/memory.h>
#include <rex/system/thread_state.h>

inline bool& FLAGS_main_iteration_phase_probe_storage_() {
  static bool enabled = false;
  return enabled;
}
inline auto main_iteration_phase_probe_registration = ::rex::cvar::FlagRegistrar({
    "main_iteration_phase_probe", ::rex::cvar::FlagType::Boolean, "Guest",
    "Experimental bounded natural Main iteration task phase census",
    [](std::string_view value) {
      FLAGS_main_iteration_phase_probe_storage_() =
          ::rex::string::from_string<bool>(value, false);
      return true;
    },
    []() { return FLAGS_main_iteration_phase_probe_storage_() ? "true" : "false"; },
    [](std::string_view) {}, ::rex::cvar::Lifecycle::kInitOnly, {}, "false", false});

namespace thps8::main_iteration_phase {

enum class Callback : uint32_t {
  ManagerTransitions = 0, DeviceUpdate = 1, InputProjection = 2, Other = 3
};
constexpr Callback ClassifyCallback(uint32_t address) noexcept {
  return address == 0x8222AD30 ? Callback::ManagerTransitions :
         address == 0x823A6DC8 ? Callback::DeviceUpdate :
         address == 0x82229C18 ? Callback::InputProjection : Callback::Other;
}

namespace detail {
using Clock = std::chrono::steady_clock;
// Bounded identities close the gap left by the three bootstrap callbacks.
// These are code identities, not task pointers; no guest memory is retained.
constexpr uint32_t kIdentityCapacity = 64;
struct Identity {
  uint32_t address = 0;
  uint64_t count = 0, ns = 0;
};
constexpr uint32_t kComponentIdentityCapacity = 128;
constexpr uint32_t kObjectSampleCapacity = 1024;
constexpr uint32_t kComponentSampleCapacity = 8192;
constexpr uint32_t kComponentsPerObjectCapacity = 64;
struct ComponentIdentity {
  uint32_t object_vtable = 0, component_vtable = 0, update = 0;
  uint32_t type = 0, flags = 0;
  uint64_t count = 0;
};
struct State {
  uint64_t iteration = 0, boundaries = 0, window_iterations = 0, order_errors = 0;
  uint64_t list_count[2]{}, list_ns[2]{}, callback_count[2][4]{}, callback_ns[2][4]{};
  uint64_t unreadable = 0, nested_lists = 0, nested_tasks = 0;
  Identity identities[2][kIdentityCapacity]{};
  uint32_t identity_count[2]{};
  uint64_t identity_overflow[2]{}, non_code_callbacks[2]{};
  ComponentIdentity component_identities[kComponentIdentityCapacity]{};
  uint32_t component_identity_count = 0;
  uint64_t object_entries = 0, objects_sampled = 0, component_samples = 0;
  uint64_t object_budget_skips = 0, component_budget_stops = 0;
  uint64_t component_identity_overflow = 0, component_cycles = 0;
  uint64_t component_unreadable = 0, component_non_code = 0;
  uint64_t order_hash = 1469598103934665603ull;
  uint32_t phase = 0, stage = 0, task_depth = 0;
  bool iteration_open = false;
};
inline thread_local State state;
inline uint64_t Elapsed(Clock::time_point start) noexcept {
  const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
  return ns > 0 ? uint64_t(ns) : 0;
}
inline void Order(uint32_t event) noexcept {
  state.order_hash = (state.order_hash ^ event) * 1099511628211ull;
}
inline uint32_t RecordIdentity(uint32_t phase, uint32_t address) noexcept {
  const uint32_t list = phase - 1;
  // This image's generated executable range; reject pointers/data/unaligned
  // values instead of logging arbitrary guest contents as code addresses.
  if (address < 0x82090000 || address >= 0x826CD284 || (address & 3)) {
    ++state.non_code_callbacks[list];
    return kIdentityCapacity;
  }
  for (uint32_t i = 0; i < state.identity_count[list]; ++i) {
    if (state.identities[list][i].address == address) {
      ++state.identities[list][i].count;
      return i;
    }
  }
  if (state.identity_count[list] == kIdentityCapacity) {
    ++state.identity_overflow[list];
    return kIdentityCapacity;
  }
  const auto index = state.identity_count[list]++;
  state.identities[list][index] = {address, 1, 0};
  return index;
}
}  // namespace detail

// The bridge performs a checked four-byte read of task+24 only when this is
// true. Neither this header nor the scopes retain guest pointers or call guest
// code. Their destructors also run on unwind, so count means entered, not that
// a callback returned normally; the boundary closes only complete iterations.
inline bool ShouldCaptureTask(uint32_t caller) noexcept {
  return REXCVAR_GET(main_iteration_phase_probe) && caller == 0x821F0440 &&
         detail::state.iteration_open && detail::state.phase != 0;
}

// Phase membership alone is not component admission. Callers must additionally
// validate their exact component callsite, identity and scheduler ticket.
inline bool IsObjectUpdatePhase() noexcept {
  return REXCVAR_GET(main_iteration_phase_probe) &&
         detail::state.iteration_open && detail::state.phase == 2 &&
         detail::state.task_depth > 0;
}

inline bool ReadGuestWord(uint32_t address, uint32_t* callback) noexcept {
  if (!callback) return false;
  *callback = 0;
  if (!address || address > UINT32_MAX - 3 || (address & 3)) return false;
  try {
    auto* thread = rex::runtime::ThreadState::Get();
    if (!thread || !thread->memory()) return false;
    auto* memory = thread->memory();
    auto* heap = memory->LookupHeap(address);
    if (!heap || heap->QueryRangeAccess(address, address + 3) ==
                     rex::memory::PageAccess::kNoAccess) return false;
    const auto* bytes = memory->TranslateVirtual<const uint8_t*>(address);
    if (!bytes) return false;
    *callback = (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) |
                (uint32_t(bytes[2]) << 8) | uint32_t(bytes[3]);
    return true;
  } catch (...) {
    return false;
  }
}

inline bool ReadTaskCallback(uint32_t task, uint32_t* callback) noexcept {
  return task <= UINT32_MAX - 27 && ReadGuestWord(task + 24, callback);
}

// Entry snapshot only: the original subsequently runs a script that can mutate
// these flags and this chain. Presence/eligibility here does NOT prove that a
// component update executed. No pointer survives this bounded host-only call.
inline void ObserveObjectUpdateEntry(uint32_t caller, uint32_t object) noexcept {
  auto& s = detail::state;
  if (!REXCVAR_GET(main_iteration_phase_probe) || caller != 0x82223B50 ||
      !s.iteration_open || s.phase != 2 || !s.task_depth) return;
  ++s.object_entries;
  if (s.objects_sampled >= detail::kObjectSampleCapacity) {
    ++s.object_budget_skips;
    return;
  }
  ++s.objects_sampled;
  uint32_t object_vtable = 0, object_flags = 0, update_flags = 0, component = 0;
  if (!object || object > UINT32_MAX - 311 ||
      !ReadGuestWord(object, &object_vtable) ||
      !ReadGuestWord(object + 8, &object_flags) ||
      !ReadGuestWord(object + 308, &update_flags) ||
      !ReadGuestWord(object + 304, &component)) {
    ++s.component_unreadable;
    return;
  }
  uint32_t seen[detail::kComponentsPerObjectCapacity]{};
  uint32_t seen_count = 0;
  while (component) {
    if (seen_count == detail::kComponentsPerObjectCapacity ||
        s.component_samples == detail::kComponentSampleCapacity) {
      ++s.component_budget_stops;
      return;
    }
    for (uint32_t i = 0; i < seen_count; ++i) {
      if (seen[i] == component) { ++s.component_cycles; return; }
    }
    seen[seen_count++] = component;
    ++s.component_samples;
    uint32_t vtable = 0, update = 0, type = 0, flags = 0, next = 0;
    if (component > UINT32_MAX - 19 || !ReadGuestWord(component, &vtable) ||
        vtable > UINT32_MAX - 7 || !ReadGuestWord(vtable + 4, &update) ||
        !ReadGuestWord(component + 4, &type) ||
        !ReadGuestWord(component + 8, &flags) ||
        !ReadGuestWord(component + 16, &next)) {
      ++s.component_unreadable;
      return;
    }
    if (update < 0x82090000 || update >= 0x826CD284 || (update & 3) ||
        vtable < 0x82000000 || vtable >= 0x82090000 ||
        object_vtable < 0x82000000 || object_vtable >= 0x82090000) {
      ++s.component_non_code;
      component = next;
      continue;
    }
    // Only control bits actually read by8221E440; never arbitrary object data.
    const uint32_t flag_key = (flags & 1) | ((object_flags & 1) << 1) |
                              ((update_flags & 3) << 2);
    uint32_t index = 0;
    for (; index < s.component_identity_count; ++index) {
      const auto& row = s.component_identities[index];
      if (row.object_vtable == object_vtable && row.component_vtable == vtable &&
          row.update == update && row.type == type && row.flags == flag_key) break;
    }
    if (index < s.component_identity_count) {
      ++s.component_identities[index].count;
    } else if (index < detail::kComponentIdentityCapacity) {
      s.component_identities[s.component_identity_count++] =
          {object_vtable, vtable, update, type, flag_key, 1};
    } else {
      ++s.component_identity_overflow;
    }
    component = next;
  }
}

class PhaseListScope {
 public:
  explicit PhaseListScope(uint32_t caller) noexcept {
    if (!REXCVAR_GET(main_iteration_phase_probe)) return;
    phase_ = caller == 0x8222A9E0 ? 1 : caller == 0x8222AACC ? 2 : 0;
    if (!phase_) return;
    auto& s = detail::state;
    previous_ = s.phase;
    if (previous_) {
      ++s.nested_lists;
      phase_ = 0;
      return;
    }
    if (phase_ == 1) {
      if (s.iteration_open) ++s.order_errors;
      ++s.iteration;
      s.iteration_open = true;
      s.stage = 1;
    } else {
      if (!s.iteration_open || s.stage != 2) ++s.order_errors;
      s.stage = 3;
    }
    s.phase = phase_;
    ++s.list_count[phase_ - 1];
    detail::Order(phase_ * 16);
    start_ = detail::Clock::now();
  }
  ~PhaseListScope() noexcept {
    if (!phase_) return;
    auto& s = detail::state;
    s.list_ns[phase_ - 1] += detail::Elapsed(start_);
    s.phase = previous_;
    s.stage = phase_ == 1 ? 2 : 4;
    detail::Order(phase_ * 16 + 15);
  }
  PhaseListScope(const PhaseListScope&) = delete;
  PhaseListScope& operator=(const PhaseListScope&) = delete;
 private:
  uint32_t phase_ = 0, previous_ = 0;
  detail::Clock::time_point start_{};
};

class PhaseTaskScope {
 public:
  PhaseTaskScope(uint32_t caller, uint32_t callback, bool readable) noexcept {
    if (!ShouldCaptureTask(caller)) return;
    auto& s = detail::state;
    phase_ = s.phase;
    callback_ = uint32_t(ClassifyCallback(callback));
    if (!readable) { ++s.unreadable; callback_ = uint32_t(Callback::Other); }
    if (readable) identity_ = detail::RecordIdentity(phase_, callback);
    if (s.task_depth++) ++s.nested_tasks;
    ++s.callback_count[phase_ - 1][callback_];
    detail::Order(0x100 + phase_ * 16 + callback_);
    start_ = detail::Clock::now();
  }
  ~PhaseTaskScope() noexcept {
    if (!phase_) return;
    auto& s = detail::state;
    const auto elapsed = detail::Elapsed(start_);
    s.callback_ns[phase_ - 1][callback_] += elapsed;
    if (identity_ < detail::kIdentityCapacity)
      s.identities[phase_ - 1][identity_].ns += elapsed;
    --s.task_depth;
  }
  PhaseTaskScope(const PhaseTaskScope&) = delete;
  PhaseTaskScope& operator=(const PhaseTaskScope&) = delete;
 private:
  uint32_t phase_ = 0, callback_ = 0;
  uint32_t identity_ = detail::kIdentityCapacity;
  detail::Clock::time_point start_{};
};

// Call only after the real 823979A8 import returns, before admitting the next
// natural iteration. Exact LR filtering keeps unrelated callers inert.
inline void NaturalIterationBoundary(uint32_t caller) noexcept {
  if (!REXCVAR_GET(main_iteration_phase_probe) || caller != 0x8222AB0C) return;
  auto& s = detail::state;
  if (!s.iteration_open || s.stage != 4 || s.phase || s.task_depth) ++s.order_errors;
  s.iteration_open = false;
  s.stage = 0;
  ++s.boundaries;
  ++s.window_iterations;
  if (s.boundaries > 3 && s.window_iterations < 120) return;
  try {
    REXLOG_INFO("main-iteration-phase: iteration={} boundaries={} window={} order_errors={} "
        "list_count=({},{}) list_ns=({},{}) unreadable={} nested_lists={} nested_tasks={} "
        "order_hash={:016X} contract=natural_iteration_not_simulation_only",
        s.iteration, s.boundaries, s.window_iterations, s.order_errors,
        s.list_count[0], s.list_count[1], s.list_ns[0], s.list_ns[1],
        s.unreadable, s.nested_lists, s.nested_tasks, s.order_hash);
    for (uint32_t phase = 0; phase < 2; ++phase) {
      REXLOG_INFO("main-iteration-phase-tasks: iteration={} phase={} "
          "manager_count={} device_count={} input_count={} other_count={} "
          "manager_ns={} device_ns={} input_ns={} other_ns={}",
          s.iteration, phase + 1,
          s.callback_count[phase][0], s.callback_count[phase][1],
          s.callback_count[phase][2], s.callback_count[phase][3],
          s.callback_ns[phase][0], s.callback_ns[phase][1],
          s.callback_ns[phase][2], s.callback_ns[phase][3]);
      REXLOG_INFO("main-iteration-phase-identity-coverage: iteration={} phase={} "
          "unique={} capacity={} overflow_calls={} non_code_calls={} "
          "contract=observed_82141998_thunk_not_all_vtables",
          s.iteration, phase + 1, s.identity_count[phase],
          detail::kIdentityCapacity, s.identity_overflow[phase],
          s.non_code_callbacks[phase]);
      for (uint32_t i = 0; i < s.identity_count[phase]; ++i) {
        const auto& identity = s.identities[phase][i];
        REXLOG_INFO("main-iteration-phase-identity: iteration={} phase={} "
            "callback={:08X} count={} ns={}",
            s.iteration, phase + 1, identity.address, identity.count, identity.ns);
      }
    }
    REXLOG_INFO("main-iteration-object-candidates: iteration={} entries={} "
        "objects_sampled={} component_samples={} object_budget_skips={} "
        "component_budget_stops={} unique={} identity_overflow={} cycles={} "
        "unreadable={} non_code={} contract=entry_candidates_not_executed_components",
        s.iteration, s.object_entries, s.objects_sampled, s.component_samples,
        s.object_budget_skips, s.component_budget_stops, s.component_identity_count,
        s.component_identity_overflow, s.component_cycles, s.component_unreadable,
        s.component_non_code);
    for (uint32_t i = 0; i < s.component_identity_count; ++i) {
      const auto& row = s.component_identities[i];
      REXLOG_INFO("main-iteration-component-candidate: iteration={} "
          "object_vtable={:08X} component_vtable={:08X} update={:08X} "
          "type={:08X} component_disabled={} object_flag0={} update_flags={} count={}",
          s.iteration, row.object_vtable, row.component_vtable, row.update,
          row.type, row.flags & 1, (row.flags >> 1) & 1, (row.flags >> 2) & 3, row.count);
    }
  } catch (...) {
    // Only host logging is inside this catch, never guest execution or Exit.
  }
  const auto iteration = s.iteration;
  const auto boundaries = s.boundaries;
  s = {};
  s.iteration = iteration;
  s.boundaries = boundaries;
}

}  // namespace thps8::main_iteration_phase
