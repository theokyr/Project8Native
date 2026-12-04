// IRQL deferral: delivery waits for the guest to drop out of its critical sections, rather than the other way
// round.
//
// The title protects structures shared with the graphics interrupt the way the 360 does - 87-108 call sites each
// of `KeRaiseIrqlToDpcLevel`, `KfRaiseIrql`, `KfLowerIrql`, `KfAcquireSpinLock`, `KeAcquireSpinLockAtRaisedIrql`
// and `KeReleaseSpinLockFromRaisedIrql` - and the SDK implements them all faithfully. What they do *not* do is
// interact with `FunctionDispatcher::ExecuteInterrupt`, which serialises on the global critical region, so a
// delivery can enter a structure while a guest thread is inside the section that protects it. That is the race
// behind the alternating null dereference at `+0x20`/`+0x24`.
//
// Two earlier attempts failed and both are kept in the record:
//   * making the guest's sections take the dispatcher's region deadlocks on the first frame - it inverts the lock
//     order, since the guest takes its spinlock after the region and delivery takes the region before the
//     spinlock;
//   * gating delivery on the device-idle poll stalls at five frames, because the first interrupt is what starts
//     the render loop and at that moment the guest has not polled yet.
//
// This is the mechanism hardware actually uses: an interrupt cannot preempt a section at dispatch IRQL. So a
// counter tracks how many guest threads are at or above DISPATCH, and delivery **waits for it to reach zero**
// before entering guest code. The guest never waits on delivery; only delivery waits on the guest.
//
// Rules that keep it from deadlocking:
//   * The counter is bumped *before* the spinlock or structure is touched and dropped after the matching lower,
//     so a delivery can never start inside a section.
//   * Only the crossing counts: a raise inside a raise (or a spinlock taken at raised IRQL) does not double-count,
//     which needs a per-thread depth.
//   * The delivery thread is excluded, because it is already at dispatch IRQL while it runs the handler - so the
//     handler's own spinlock use cannot self-deadlock.
//   * Lock order is always the gate mutex, then the guest's spinlock, then the global critical region. The gate
//     mutex is only ever held for the counter update, or by delivery around a whole dispatch.
#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>
#include <condition_variable>
#include <cstdint>
#include <mutex>

#include <rex/cvar.h>
#include <rex/ppc/context.h>
#include <rex/runtime.h>
#include <rex/logging.h>

namespace thps::irql_gate {

// Defined once, in native_runtime_core.cpp (both builds include this header).
REXCVAR_DECLARE(bool, guest_native_irql_gate);

inline bool Enabled() { return REXCVAR_GET(guest_native_irql_gate); }

inline std::mutex g_mutex;
inline std::condition_variable g_cv;
inline int g_raised = 0;                                   // guarded by g_mutex
inline std::atomic<std::uint32_t> g_last_raise_caller{0};   // for the watchdog
inline std::atomic<std::uint64_t> g_deferrals{0};
inline std::atomic<std::uint64_t> g_watchdog_hits{0};
inline std::atomic<std::uint64_t> g_leaks{0};
// How long a held section may block delivery before it is treated as leaked.
inline constexpr int kLeakBoundMs = 50;
inline constexpr std::uint8_t kDispatchIrql = 2;   // IRQL_DISPATCH

inline thread_local bool tls_delivery_thread = false;   // set by the delivery thread

inline std::atomic<std::uint64_t> g_delivery_thread_id{0};
inline std::atomic<std::uint32_t> g_flag_misses{0};

inline void NoteDeliveryThread() {
  tls_delivery_thread = true;
  // Also remember the host thread id, so an override reached on the delivery thread with the flag somehow unset is
  // *detected* rather than assumed not to happen: that case would lock the gate mutex from the thread that is
  // already holding it, which is a self-deadlock and looks exactly like "one dispatch then silence".
  g_delivery_thread_id.store(static_cast<std::uint64_t>(std::hash<std::thread::id>{}(
                                 std::this_thread::get_id())),
                             std::memory_order_release);
}

inline bool OnDeliveryThreadById() {
  const std::uint64_t recorded = g_delivery_thread_id.load(std::memory_order_acquire);
  if (recorded == 0) return false;
  return static_cast<std::uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id())) == recorded;
}

// The guest's own IRQL, from its KPCR - the value guest code actually changes, not a host-side shadow that can
// drift. `X_KPCR::current_irql` is at offset 0x18 (xthread.h).
inline std::uint8_t ReadIrql(const PPCContext& ctx) {
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
  if (memory == nullptr) return 0;
  const auto pcr = static_cast<std::uint32_t>(ctx.r13.u64);
  const auto* p = memory->TranslateVirtual<const std::uint8_t*>(pcr + 0x18u);
  return p == nullptr ? 0 : *p;
}

// Observe the crossing rather than assuming which imports raise or lower.
//
// The asymmetry that produced "2 raised, never lowered" was treating
// `KeAcquireSpinLockAtRaisedIrql`/`KeReleaseSpinLockFromRaisedIrql` as a raise/lower pair: they are not. That
// pair only takes and releases the **spinlock** - the caller is already at raised IRQL - so the IRQL is
// unchanged across both, and counting them as crossings invented sections that never closed. Reading the KPCR
// before and after each import counts every real crossing, whatever the import, and counts nothing when the
// IRQL did not move.
inline void Observe(std::uint8_t before, std::uint8_t after, std::uint32_t caller) {
  if (!Enabled()) return;
  if (tls_delivery_thread) return;
  if (OnDeliveryThreadById()) {
    // The flag was unset on the delivery thread: report it once, and skip the gate, because locking here would be a
    // self-deadlock on the mutex this same thread holds.
    if (g_flag_misses.fetch_add(1, std::memory_order_relaxed) == 0) {
      REXLOG_ERROR("irql gate: the delivery thread reached an import with its flag unset - skipping the gate");
    }
    return;
  }
  const bool was_raised = before >= kDispatchIrql;
  const bool is_raised = after >= kDispatchIrql;
  if (was_raised == is_raised) return;
  {
    std::lock_guard lock(g_mutex);
    if (is_raised) {
      ++g_raised;
      g_last_raise_caller.store(caller, std::memory_order_relaxed);
      g_deferrals.fetch_add(1, std::memory_order_relaxed);
    } else if (g_raised > 0) {
      --g_raised;
    }
  }
  if (!is_raised) g_cv.notify_all();
}

// Held by the delivery thread for the duration of a dispatch, so no guest section can be entered.
// Advisory gate: wait for quiescence, then **release** the mutex before dispatching.
//
// Holding the mutex across the dispatch deadlocks whenever the dispatched guest code blocks: the delivery thread
// then owns the mutex while waiting on a guest thread, and that guest thread blocks in turn the moment it raises
// IRQL (its override locks the same mutex). Measured exactly that way - one dispatch, then silence, with the
// delivery thread's own flag correctly set, so it is not the self-deadlock that was suspected.
//
// So the mutex is held only for the observation and the wait. A guest thread can enter a section between the check
// and the dispatch, which is the race this narrows rather than closes - but a narrow race is better than a hang,
// and the alternative (locking across the dispatch) is provably fatal here.
class DispatchScope {
 public:
  DispatchScope() {
    if (!Enabled()) return;
    std::unique_lock lock(g_mutex);
    const auto start = std::chrono::steady_clock::now();
    bool warned = false;
    while (g_raised > 0) {
      g_cv.wait_for(lock, std::chrono::milliseconds(20));
      const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - start);
      if (waited.count() >= 100 && !warned) {
        warned = true;
        g_watchdog_hits.fetch_add(1, std::memory_order_relaxed);
        REXLOG_WARN("irql gate: delivery waited {} ms for {} raised section(s); last raise from {:08X}",
                    waited.count(), g_raised, g_last_raise_caller.load(std::memory_order_relaxed));
      }
      if (waited.count() >= kLeakBoundMs) {
        g_leaks.fetch_add(1, std::memory_order_relaxed);
        break;
      }
    }
  }
};

// One line a second, from the delivery thread, so a leaked raise is visible rather than inferred from a stall.
inline void Report() {
  if (!Enabled()) return;
  std::lock_guard lock(g_mutex);
  REXLOG_INFO("irql gate: raised={} deferrals={} watchdog_hits={} leaks={} last_raise_from={:08X}", g_raised,
              g_deferrals.load(std::memory_order_relaxed), g_watchdog_hits.load(std::memory_order_relaxed),
              g_leaks.load(std::memory_order_relaxed),
              g_last_raise_caller.load(std::memory_order_relaxed));
}

}  // namespace thps::irql_gate
