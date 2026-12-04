// Guest critical sections, mutually exclusive with interrupt delivery.
//
// The title protects structures it shares with the graphics interrupt the way the 360 does: it raises IRQL
// (`KeRaiseIrqlToDpcLevel`, `KfRaiseIrql`) or takes a spinlock (`KfAcquireSpinLock`,
// `KeAcquireSpinLockAtRaisedIrql`) around them, and drops back with `KfLowerIrql` /
// `KeReleaseSpinLockFromRaisedIrql`. There are 87-108 call sites of each, so this is real and load-bearing.
//
// The SDK implements those faithfully, but they only serialise *guest threads against each other*: they never
// interact with `FunctionDispatcher::ExecuteInterrupt`, which serialises interrupt delivery with
// `rex::thread::global_critical_region`. So a delivery at 60 Hz can enter a guest structure while a guest thread
// is inside the section that protects it - which is the race behind the alternating null dereference at `+0x20`
// / `+0x24` in the D3D callback worker.
//
// The fix is to make the guest's sections and the dispatcher use the *same* lock. `global_critical_region::mutex()`
// is a public recursive mutex and is exactly what `ExecuteInterrupt` holds, so a guest thread inside a critical
// section now keeps delivery out, and delivery keeps the guest out while it runs. The sections are short, and the
// mutex is recursive, so nesting is preserved.
//
// Behind a cvar so it can be compared against the unlocked behaviour.
#pragma once

#include <mutex>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/thread/mutex.h>

namespace thps::guest_critical {

// DO NOT ENABLE. Measured: it deadlocks on the first frame. Making the guest's sections take the dispatcher's
// region inverts the lock order - the guest acquires its spinlock *after* this region, while delivery takes the
// region *before* touching the guest's spinlock - so a guest thread waiting for its own lock and a delivery
// waiting for the region block each other. Hardware has no such ordering problem because it excludes by IRQL,
// not by lock order. Kept for the record, and superseded by idle-gated delivery.
REXCVAR_DEFINE_BOOL(guest_native_guest_critical_region, false, "Guest",
                    "Hold the dispatcher's global critical region across the guest's IRQL and spinlock "
                    "sections. DEADLOCKS on the first frame; kept only for the record.");

inline bool Enabled() { return REXCVAR_GET(guest_native_guest_critical_region); }

// One lock object per thread, because the section spans two import calls: raise ... lower, or acquire ...
// release. A recursive mutex tolerates the nesting the title actually uses.
inline thread_local std::unique_lock<std::recursive_mutex> g_region;
// Depth, because the title nests these sections: a raise inside a raise must not release on the inner lower.
inline thread_local std::uint32_t g_depth = 0;

inline void Enter() {
  if (!Enabled()) return;
  if (g_depth++ == 0) {
    g_region = rex::thread::global_critical_region::AcquireDirect();
  }
}

inline void Leave() {
  if (!Enabled()) return;
  if (g_depth == 0) return;
  if (--g_depth == 0 && g_region.owns_lock()) {
    g_region.unlock();
  }
}

}  // namespace thps::guest_critical
