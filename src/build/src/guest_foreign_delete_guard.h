// Stop-gap guard for crash B (recomp/facts/roam-soak-crashes-2026-10-20.md). The title's per-frame collector sweep (`sub_82323190`) calls a collector's deleting destructor
// (`sub_8234ADE8`), which frees the object through the engine allocator (`sub_823990A0`). For an object that is not one of that allocator's blocks the free reads a block header with no
// owner and the dispatch through the null owner faults, taking the process with it. Reproduced with a real pad (run user-drive-2): ram pedestrians, the inset opens, the main view goes
// black, the inset closes, the window goes.
//
// The object is foreign in a measured way, not an assumed one: it is outside the engine allocator's small-block pool range and outside the job arena's range (`sub_822FC340`, the only
// source of render jobs), and it lies in the guest's low virtual heap (0x300BB000 in one run, 0x300C2000 in another) while carrying the job class vtable. Its deleting destructor is
// being run on memory neither allocator made. Until that is explained, this guard refuses the one call that cannot survive: the foreign object's deleting destructor is skipped and the
// sweep does the rest of its own work (it unlinks the node and frees the NODE, an ordinary block, immediately after the call).
//
// Cost: that object is not destructed and its memory is not released - one object per inset. Benefit: the process lives, so play continues and the real fix can be found on a running
// title. `guest_guard_foreign_collector_delete=false` restores the crash exactly.
#pragma once

#include <atomic>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "guest_allocator_observer.h"   // the job arena's measured range (recorded by its allocator hook)

REXCVAR_DEFINE_BOOL(guest_guard_foreign_collector_delete, false, "Guest",
                    "OFF since crash B was fixed at its cause: a `guest_native_job_arena` job is now freed through the system heap it was allocated from "
                    "(title_state_product_bridge.cpp, sub_823990A0), so the sweep's deleting destructor is safe again. With this on, a collector whose object is outside "
                    "both the engine allocator's pool and the render-job arena has its deleting destructor skipped (the old stop-gap; it breaks keep-the-body and leaks "
                    "the object). Kept only as a switch for a regression, never as a shipping default.");

#if !defined(__APPLE__)
namespace thps::foreign_delete {
inline std::atomic<std::uint64_t> g_skipped{0};
inline std::atomic<std::uint64_t> g_deletes{0};
}  // namespace thps::foreign_delete

REX_HOOK_RAW(sub_8234ADE8) {
  REX_FUNC_PROLOGUE();
  if (REXCVAR_GET(native_allocator_observer)) thps::allocator_observer::NoteCollectorDelete(base, ctx.r3.u32, ctx.r4.u32);
  const bool guard = REXCVAR_GET(guest_guard_foreign_collector_delete);
  if (guard) {
    const std::uint32_t object = ctx.r3.u32;
    thps::foreign_delete::g_deletes.fetch_add(1, std::memory_order_relaxed);
    bool known = thps::allocator_observer::InArena(object);   // a render job from the per-frame arena
    if (!known) {
      const std::uint32_t allocator = REX_LOAD_U32(0x829713A8u);
      if (allocator != 0u && allocator < 0xFFFF0000u) {
        const std::uint32_t low = REX_LOAD_U32(allocator + 1448u), high = REX_LOAD_U32(allocator + 1452u);
        known = low != 0u && high > low && object >= low && object < high;   // the engine allocator's own pool
      }
    }
    if (!known) {
      const std::uint64_t n = thps::foreign_delete::g_skipped.fetch_add(1, std::memory_order_relaxed) + 1;
      if (n <= 32)
        REXLOG_WARN("native collector guard: skipped the deleting destructor of obj={:08X} (outside the engine pool and the job arena; freeing it faults). Skipped {} of {} collector "
                    "deletes so far",
                    object, n, thps::foreign_delete::g_deletes.load(std::memory_order_relaxed));
      return;   // the sweep continues: it unlinks the node and frees the node itself right after this call
    }
  }
  __imp__sub_8234ADE8(ctx, base);   // the guest body, unchanged
}
#endif
