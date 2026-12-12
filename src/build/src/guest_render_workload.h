// Tiny title-aware render workload removals that have independent visual and
// powered validation. Keep this player path separate from the invasive census
// hooks: a closed diagnostic must not leave one cvar check on every draw.

#pragma once

#include "native_hot_log.h"
#include "native_presenter_lifetime.h"
#include "render_pass_manager.h"
#include "render_walk_state.h"
#include <algorithm>
#include <atomic>
#include <cstdint>
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
#include <fstream>
#include <mutex>
#endif

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include "flight_recorder.h"
#if defined(THPS_NATIVE_REPLACEMENT)
#include "native_scene_draw.h"
#endif
#include "job_arena.h"
#include "resource_retirement_trace.h"
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
// The observer's cvars live in the selected title bridge, not this second TU.
extern void ThpsP8RenderHandoffConsumerCall(PPCContext&, std::uint8_t*);
#endif

REXCVAR_DEFINE_BOOL(
    guest_skip_redundant_render_scope, false, "Guest",
    "Skip THP8 render scope 82331008: the water ripple pass (the wake and the "
    "idle rings the water surfaces sample at fetch 12; issue #22). Off by "
    "default: skipping it removes the console's ripples. Diagnosis only");

REXCVAR_DEFINE_INT32(
    guest_skip_render_aa_ordinal, -1, "Guest",
    "Diagnostic treatment: skip one zero-based THP8 pass-loop invocation; "
    "-1 preserves every pass");

#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
REXCVAR_DEFINE_STRING(native_title_dual_color_job_probe_path, "", "Guest",
    "Record the retail render-job branch that emits the dual-color offscreen pass");
REXCVAR_DEFINE_STRING(native_title_dual_color_item_probe_path, "", "Guest",
    "Sample retail render items considered for the dual-color pass");
#endif

namespace thps::render_workload {

inline constexpr uint32_t kAaOrdinalCount = 8;
#if defined(__APPLE__)
inline thread_local constinit uint32_t g_aa_next_ordinal = 0;   // constinit: see the extern declarations (Darwin TLV wrapper)
#else
inline thread_local uint32_t g_aa_next_ordinal = 0;
#endif
inline std::atomic<uint64_t> g_aa_ordinal_skips[kAaOrdinalCount];
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
inline thread_local bool g_dual_color_branch_taken = false;
inline std::atomic<uint64_t> g_dual_color_probe_count{0};
inline std::atomic<uint64_t> g_dual_color_item_count{0};
inline std::mutex g_dual_color_probe_mutex;
#endif

}  // namespace thps::render_workload

void ThpsP8TargetRaceWalkBegin(std::uint8_t* base, std::uint32_t manager);   // target_race_probe.h (probe / reproducer, off by default)
void ThpsP8TargetRaceWalkEnd();
REX_HOOK_RAW(sub_8235CBC0) {
  REX_FUNC_PROLOGUE();
  ThpsP8TargetRaceWalkBegin(base, ctx.r3.u32);
  thps::flight::Scope flight_scope(thps::flight::kConsumer, ctx.r3.u32,
                                   ctx.r3.u32 != 0 ? REX_LOAD_U32(ctx.r3.u32 + 100) : 0u);
  thps::render_walk::Scope walk_scope(static_cast<std::uint32_t>(rex::thread::current_thread_id()));   // native_file_read_waits_walk
  thps::render_workload::SetCurrentManager(ctx.r3.u32);
  thps::render_workload::PassEnter();
  // The list head, logged only when it changes. `+100` is a linked list head walked via `+4`, and the fault is a
  // head pointing at a freed job (0x80808080 fill), so the transition from a live head to a poisoned one is the
  // window in which the writer ran - which is the only practical way to name it, since a static push-front scan
  // returns 282 candidates.
  {
    const uint32_t manager = ctx.r3.u32;
    if (manager != 0) {
      const uint32_t head = REX_LOAD_U32(manager + 100);
      static thread_local uint32_t last_head = 0;
      static thread_local uint32_t last_frame = 0;
      // The head alternates between two lists frame by frame; a return to the one before last is not a change worth a log line (dozens a
      // second from the walk). A third head - the fault's poisoned one among them - is still logged.
      static thread_local uint32_t before_last = 0;
      if (head != last_head && head != before_last) {
        const uint32_t next = head != 0 ? REX_LOAD_U32(head + 4) : 0;
        const uint32_t word0 = head != 0 ? REX_LOAD_U32(head) : 0;
        THPS_HOT_LOG("render head: manager={:08X} head={:08X} was={:08X} [head+0]={:08X} [head+4]={:08X} "
                    "frame={}", manager, head, last_head, word0, next,
                    thps::native_presenter::PresentedFrames());
      }
      if (head != last_head) {
        before_last = last_head;
        last_head = head;
        (void)last_frame;
      }
    }
  }
#if defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
  const auto trace_manager = ctx.r3.u32;
  thps::retirement_trace::Record(thps::retirement_trace::Op::ConsumerBegin,
                                ctx.r1.u32, trace_manager,
                                REX_LOAD_U32(trace_manager + 100));
#endif
  thps::render_workload::g_aa_next_ordinal = 0;
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
  thps::render_workload::g_dual_color_branch_taken = false;
#endif
#if defined(THPS_PERF_DIAGNOSTICS)
  thps::d3d_census::ScopeGuard scope(thps::d3d_census::kSub8235CBC0);
  if (thps::d3d_census::Enabled()) {
    const uint64_t call_index =
        thps::d3d_census::Note(thps::d3d_census::kSub8235CBC0);
    thps::d3d_census::NoteArgs(thps::d3d_census::kSub8235CBC0,
                               call_index, ctx, base);
  }
#endif
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  ThpsP8RenderHandoffConsumerCall(ctx, base);
#else
  __imp__sub_8235CBC0(ctx, base);
#endif
  thps::render_workload::PassLeave();
  ThpsP8TargetRaceWalkEnd();
#if defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
  thps::retirement_trace::Record(thps::retirement_trace::Op::ConsumerEnd,
                                ctx.r1.u32, trace_manager);
#endif
}

#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
REX_HOOK_RAW(sub_8235A460) {
  REX_FUNC_PROLOGUE();
  const auto& path = REXCVAR_GET(native_title_dual_color_item_probe_path);
  const uint32_t item = ctx.r4.u32;
  const uint16_t type = path.empty() ? 0 : REX_LOAD_U16(item);
  const uint32_t resource =
      type == 96 || type == 160 ? REX_LOAD_U32(item + 16) : 0;
  const uint32_t vtable = resource ? REX_LOAD_U32(resource) : 0;
  const uint32_t query = vtable ? REX_LOAD_U32(vtable + 4) : 0;
  __imp__sub_8235A460(ctx, base);
  if (!path.empty() && (type == 96 || type == 160)) {
    const auto count = thps::render_workload::g_dual_color_item_count.fetch_add(
        1, std::memory_order_relaxed) + 1;
    const uint32_t mask = ctx.r3.u32;
    if (count <= 32 || count % 512 == 0 || (mask & 0x100) != 0) {
      std::lock_guard lock(thps::render_workload::g_dual_color_probe_mutex);
      std::ofstream out(path, std::ios::app);
      if (out) out << std::dec << count << ' ' << type << ' '
                   << std::hex << mask << ' ' << item << ' ' << resource << ' '
                   << vtable << ' ' << query << '\n';
    }
  }
}

REX_HOOK_RAW(sub_8235BB88) {
  REX_FUNC_PROLOGUE();
  // The perf census would otherwise define its own hook for this address, and a translation unit
  // that sees both headers - `main.cpp` - is a redefinition error. The census skips this address
  // when this option is on; this hook notes the scope so neither behaviour is lost.
#if defined(THPS_PERF_DIAGNOSTICS) && defined(THPS_RENDER_SCOPE_HOOK)
  thps::d3d_census::ScopeGuard census_scope(thps::d3d_census::kSub8235BB88);
  if (thps::d3d_census::Enabled()) {
    const uint64_t call_index = thps::d3d_census::Note(thps::d3d_census::kSub8235BB88);
    thps::d3d_census::NoteArgs(thps::d3d_census::kSub8235BB88, call_index, ctx, base);
  }
#endif
  __imp__sub_8235BB88(ctx, base);
  thps::render_workload::g_dual_color_branch_taken = true;
}
#endif

#if defined(THPS_NATIVE_REPLACEMENT)
namespace thps::water_gate {
void NoteMainWalk(PPCContext& ctx, std::uint8_t* base);   // native_water_gate_log (title_replacement_hooks.cpp)
}
#endif
REX_HOOK_RAW(sub_8235AA00) {
  REX_FUNC_PROLOGUE();
  // The walk's identity for the flight recorder and the fault B probe (flight_hooks.h): which manager, pass and flags, and the job.
  thps::flight::NoteWalkBegin(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
  thps::flight::Scope flight_scope(thps::flight::kWalk, ctx.r3.u32, ctx.r5.u32, ctx.r4.u32,
                                   ctx.r3.u32 != 0 ? REX_LOAD_U32(ctx.r3.u32 + 104) : 0u);
  // Diagnostic (fault B): the walk's receiver is *(rs+104). When that is zero the job's state is logged once, before the body dereferences
  // it: whether the job came from the render-job factory (job_arena), and its first 80 words, so a fresh job (never written at +104)
  // can be told from one whose +104 was cleared after it was linked.
  if (ctx.r3.u32 != 0 && REX_LOAD_U32(ctx.r3.u32 + 104) == 0) {
    static std::atomic<uint32_t> job_dumps{0};
    if (job_dumps.fetch_add(1, std::memory_order_relaxed) < 2) {
      REXLOG_INFO("fault B job: rs={:08X} from_factory={} +100={:08X} +104=0", ctx.r3.u32,
                  thps::job_arena::Contains(ctx.r3.u32) ? 1 : 0, REX_LOAD_U32(ctx.r3.u32 + 100));
      for (uint32_t word = 0; word < 80; word += 8) {
        REXLOG_INFO("fault B job words +{:03X}: {:08X} {:08X} {:08X} {:08X} {:08X} {:08X} {:08X} {:08X}", word * 4,
                    REX_LOAD_U32(ctx.r3.u32 + word * 4), REX_LOAD_U32(ctx.r3.u32 + word * 4 + 4),
                    REX_LOAD_U32(ctx.r3.u32 + word * 4 + 8), REX_LOAD_U32(ctx.r3.u32 + word * 4 + 12),
                    REX_LOAD_U32(ctx.r3.u32 + word * 4 + 16), REX_LOAD_U32(ctx.r3.u32 + word * 4 + 20),
                    REX_LOAD_U32(ctx.r3.u32 + word * 4 + 24), REX_LOAD_U32(ctx.r3.u32 + word * 4 + 28));
      }
    }
  }
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
  // This return address is immediately after the guest's conditional
  // dual-color render pass, once per render job. Keep the probe read-only.
  if (ctx.lr == 0x8235CE9C) {
    const bool taken = thps::render_workload::g_dual_color_branch_taken;
    thps::render_workload::g_dual_color_branch_taken = false;
    const auto& path = REXCVAR_GET(native_title_dual_color_job_probe_path);
    if (!path.empty()) {
      const auto count = thps::render_workload::g_dual_color_probe_count.fetch_add(
          1, std::memory_order_relaxed) + 1;
      if (count <= 8192) {
        const uint32_t job = REX_LOAD_U32(ctx.r3.u32 + 104);
        const uint32_t vtable = job ? REX_LOAD_U32(job) : 0;
        const uint32_t getter = vtable ? REX_LOAD_U32(vtable + 40) : 0;
        std::lock_guard lock(thps::render_workload::g_dual_color_probe_mutex);
        std::ofstream out(path, std::ios::app);
        if (out) out << std::dec << count << ' ' << unsigned(taken)
                     << ' ' << std::hex << job << ' ' << vtable << ' ' << getter
                     << '\n';
      }
    }
  }
#endif
#if defined(THPS_NATIVE_REPLACEMENT)
  if (ctx.lr == 0x8235CE9C) thps::water_gate::NoteMainWalk(ctx, base);   // sub_8235CBC0's main walk: the water walks' gate
#endif
  const uint32_t ordinal = std::min(
      thps::render_workload::g_aa_next_ordinal++,
      thps::render_workload::kAaOrdinalCount - 1);
#if defined(THPS_NATIVE_REPLACEMENT)
  // The frame trace's pass boundaries (native_frame_trace): where this walk begins and ends, and how many items its visibility test passed.
  thps::native_scene_draw::TraceMark("walk-begin", ordinal, ctx.r5.u32, ctx.r4.u32,
                                     ctx.r3.u32 != 0 ? REX_LOAD_U32(ctx.r3.u32 + 104) : 0u);
  struct WalkTraceEnd {
    uint32_t ordinal;
    ~WalkTraceEnd() {
      thps::native_scene_draw::TraceMark("walk-end", ordinal, thps::flight::g_walk.tests, thps::flight::g_walk.passes,
                                         thps::flight::g_walk.nodes);
    }
  } walk_trace_end{ordinal};
#endif
#if defined(THPS_PERF_DIAGNOSTICS) || defined(THPS_NATIVE_REPLACEMENT)
  // The ordinal scope is the native path's pass tracking, not a census: without it every draw is
  // announced with no ordinal, the substitution gate cannot admit any of them, and the family census
  // reports nothing. It was inside the perf guard, which is why a diagnostics-off build linked and ran
  // the emulated path with an empty census.
  thps::d3d_census::AaOrdinalGuard ordinal_scope(ordinal);
#if defined(THPS_PERF_DIAGNOSTICS)
  thps::d3d_census::ScopeGuard scope(thps::d3d_census::kSub8235AA00);
  if (thps::d3d_census::Enabled()) {
    const uint64_t call_index =
        thps::d3d_census::Note(thps::d3d_census::kSub8235AA00);
    thps::d3d_census::NoteArgs(thps::d3d_census::kSub8235AA00,
                               call_index, ctx, base);
  }
#endif
  const int32_t skip_ordinal = REXCVAR_GET(guest_skip_render_aa_ordinal);
  if (skip_ordinal >= 0 &&
      skip_ordinal < int32_t(thps::render_workload::kAaOrdinalCount) &&
      uint32_t(skip_ordinal) == ordinal) {
    const uint64_t skips =
        thps::render_workload::g_aa_ordinal_skips[ordinal].fetch_add(
            1, std::memory_order_relaxed) + 1;
    if (skips == 1) {
      REXLOG_INFO("guest-render-ordinal-skip: ordinal={} engaged", ordinal);
    }
    return;
  }
#endif  // THPS_PERF_DIAGNOSTICS || THPS_NATIVE_REPLACEMENT (the ordinal scope)
  __imp__sub_8235AA00(ctx, base);
}

REX_HOOK_RAW(sub_82331008) {
  REX_FUNC_PROLOGUE();
#if defined(THPS_PERF_DIAGNOSTICS)
  thps::d3d_census::ScopeGuard scope(thps::d3d_census::kSub82331008);
  if (thps::d3d_census::Enabled()) {
    const uint64_t call_index =
        thps::d3d_census::Note(thps::d3d_census::kSub82331008);
    thps::d3d_census::NoteArgs(thps::d3d_census::kSub82331008, call_index,
                              ctx, base);
  }
#endif
  if (REXCVAR_GET(guest_skip_redundant_render_scope)) {
    return;
  }
#if defined(THPS_NATIVE_REPLACEMENT)
  thps::native_scene_draw::SetRipplePass(true);
  __imp__sub_82331008(ctx, base);
  thps::native_scene_draw::SetRipplePass(false);
#else
  __imp__sub_82331008(ctx, base);
#endif
}
