// The title's frame-rate lock, blocked instead of spun.
//
// sub_82327EE0 ends each guest frame with `while (sub_82397698() < *(u64)0x82779BF8)` (0x823280D0): it waits
// for the vblank counter at 0x82970A08 to reach the frame's target, one past the counter it read when the
// frame began. On the console that loop spins on a core of its own; here the counter is advanced by the guest's
// vblank consumer sub_82397570, which the interrupt DPC thread dispatches once a vertical blank
// (interrupt_dpc.h), so the render thread burns a host core polling a value that changes 60 times a second.
// Measured on the Deck (dk199-cpu1, centre route, 1280x800): the lock's two loops are 15-41% of the guest
// render thread's 0.85 CPUs, on a 4-core machine whose presenter and conversion threads are competing for it.
//
// The hook blocks at that one call site until the counter reaches the target or one vblank period has gone by,
// whichever is first, and then returns the counter exactly as the generated accessor does - so the loop sees
// the same values, in the same order, as it would have spinning; only the polls between them are gone. The
// DPC thread wakes it right after each consumer dispatch. The bound means a missed wake costs at most a period,
// never progress. Every other caller of the accessor runs the generated body unchanged.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

#include "native_tail_timing.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(guest_frame_lock_wait, true, "Guest",
                    "Block the render thread in the title's frame-rate lock (sub_82327EE0 at 0x823280D0) until the vblank "
                    "counter reaches the frame's target, instead of polling it");
REXCVAR_DEFINE_UINT32(guest_frame_lock_catch_up, 1, "Guest",
                      "A late frame starts the next one at once instead of waiting out a whole vblank (walk-investigation-8): at the lock's "
                      "re-align read (0x823280C8, reached only when the frame missed its target) the accessor returns one less, so the title "
                      "stores target = now and the wait falls through. One present a vblank (0x82327FCC) still holds. 0 off, 1 on, 2 count "
                      "the late frames only. Default 1 since 2026-11-04 (owner: single-digit ms latency accepted; ab524cl / ab525cl / ab527cn).");
REXCVAR_DEFINE_UINT32(guest_walk_start_defer_us, 0, "Guest",
                      "records-2100-2026-10-30.md section 3: with guest_frame_lock_catch_up=1, a late frame whose hand-over waited for the "
                      "presenter starts the next walk at once, so the walk and the converters run beside the presenter's whole frame and slow it "
                      "(validate and classify double when the walk starts within its first ~1.9 ms). This sleeps at the catch-up fall-through for "
                      "min(that hand-over's wait - 0.3 ms, N us) first: time the worker would have spent waiting at the next hand-over anyway, "
                      "moved to the row's start. No added work, no queued frame (the walk samples input later for the same present); only timing "
                      "changes. 0 off.");
REXCVAR_DEFINE_UINT32(guest_frame_lock_spin_us, 0, "Guest",
                      "spike-walk-2026-10-31: in the frame-rate lock's wait (0x823280D0), sleep only until this many microseconds before the "
                      "next vblank is due (the DPC's last tick + one period) and poll the counter from there, so the walk starts when the "
                      "counter advances instead of after the condvar wake. The loop sees the same counter values in the same order (the "
                      "console spun here); the target, the counter and the frame's inputs are unchanged. Only on a pinned walk core "
                      "(native_walk_core / auto), whose core is the render worker's alone. The poll gives up 1 ms past the due time and "
                      "blocks as before. 0 off.");

// cutscene-cpu-2026-12-10.md (public #17, loud fans in cutscenes): the main thread's own pacing loop, in its ring wait sub_8235DF50 at
// 0x8235DFD8, is `while (now < *(u64)0x827FB168) now = sub_82397698();` with the interval the scripts set in global 0xE8DE9454
// (data_827FB170). Gameplay sets 0 and never enters it; in-level cutscenes set 2, and there the Main XThread spun on the counter for
// 96% of its time (0.98 CPUs against 0.28-0.40 in gameplay, CPU power 6.3 W against 2.4 W on the Deck, beta binary). Same treatment
// as the render thread's lock below: block until the counter reaches the target or a vblank period has gone by, and return the
// counter as the generated accessor does, so the loop sees the same values in the same order.
REXCVAR_DEFINE_BOOL(guest_main_pace_wait, true, "Guest",
                    "Block the main thread in its frame pacing loop (sub_8235DF50 at 0x8235DFD8: the scripts' interval, 2 in in-level "
                    "cutscenes) until the vblank counter reaches the target, instead of polling it (cutscene-cpu-2026-12-10.md)");

namespace thps::native_runtime {
bool WalkPinned();   // native_runtime_core.cpp
}  // namespace thps::native_runtime
namespace thps::native_scene_draw {
bool HelpReleasedTail(std::int64_t due_ns);   // native_stream_tail_lock_help_us (native_scene_draw.cpp)
}  // namespace thps::native_scene_draw

namespace thps::frame_lock {

// The vertical blank the DPC thread stands in for: the title's video modes are all 60 Hz.
inline constexpr std::chrono::microseconds kVblankPeriod{16667};

inline constexpr std::uint32_t kVblankCounter = 0x82970A08;  // what sub_82397698 reads
inline constexpr std::uint32_t kTarget = 0x82779BF8;         // the frame's target, written just before the loop
inline constexpr std::uint32_t kLockReturn = 0x823280D4;     // the loop's call of sub_82397698
inline constexpr std::uint32_t kLockRealign = 0x823280C8;    // the late branch's "target = now + 1" read
inline constexpr std::uint32_t kMainPaceReturn = 0x8235DFDC; // the main thread's pacing loop's call of sub_82397698 (sub_8235DF50)
inline constexpr std::uint32_t kMainPaceTarget = 0x827FB168; // its target: the previous pass's counter + the scripts' interval

inline std::mutex g_mutex;
inline std::condition_variable g_tick;
inline std::atomic<bool> g_ticking{false};  // a DPC thread is dispatching the consumer and will wake waiters
// Wall time the lock spent blocked, summed (native_worker_timing_file reads it per worker iteration).
inline std::atomic<std::uint64_t> g_blocked_ns{0};
// Late frames the re-align read saw (guest_frame_lock_catch_up 1 or 2), summed (worker.csv's catch_ups).
inline std::atomic<std::uint64_t> g_late{0};
// guest_walk_start_defer_us: the walks it deferred, and the time asked for, summed.
inline std::atomic<std::uint64_t> g_deferred{0}, g_deferred_ns{0};
// steady_clock ns, stored by the DPC thread just before the vblank consumer advances the counter (NoteTickStart): the due time of the
// next tick for guest_frame_lock_spin_us, and the start of the lock's wake lag (worker.csv lock_wake_us).
inline std::atomic<std::int64_t> g_tick_start_ns{0};
// The lock's waits that ended on the counter (not on the period bound), and their lag from NoteTickStart to the walk thread's return.
inline std::atomic<std::uint64_t> g_wakes{0};
inline std::atomic<std::int64_t> g_wake_lag_ns{0};
// guest_frame_lock_spin_us: waits that ended in the poll, and waits whose poll gave up and blocked.
inline std::atomic<std::uint64_t> g_spun{0}, g_spin_gave_up{0};
// guest_main_pace_wait: the main thread's pacing waits that blocked, and the time they spent blocked.
inline std::atomic<std::uint64_t> g_main_waits{0}, g_main_blocked_ns{0};

inline std::int64_t SteadyNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Called by the DPC thread right before it dispatches the vblank consumer. On x86 the store is visible before the consumer's counter
// store, so a waiter that reads the new counter also reads this tick's stamp.
inline void NoteTickStart() { g_tick_start_ns.store(SteadyNs(), std::memory_order_release); }

// Called by the DPC thread after the consumer has advanced the counter. Taking the mutex orders the wake after a
// waiter's check: a waiter holds it from reading the counter until it sleeps, so the advance cannot fall between.
inline void NotifyVblank() {
  { std::lock_guard lock(g_mutex); }
  g_tick.notify_all();
}

}  // namespace thps::frame_lock

// Generated guest functions expose weak ELF aliases for title hooks; Mach-O has no equivalent (guest_swap_wait.h).
#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them
REX_HOOK_RAW(sub_82397698) {
  REX_FUNC_PROLOGUE();
  if (ctx.lr == thps::frame_lock::kMainPaceReturn && REXCVAR_GET(guest_main_pace_wait) &&
      thps::frame_lock::g_ticking.load(std::memory_order_acquire)) {
    namespace fl = thps::frame_lock;
    const auto reached = [base] {
      std::atomic_signal_fence(std::memory_order_seq_cst);
      return REX_LOAD_U64(fl::kVblankCounter) >= REX_LOAD_U64(fl::kMainPaceTarget);
    };
    if (!reached()) {
      const auto start = std::chrono::steady_clock::now();
      {
        std::unique_lock lock(fl::g_mutex);
        fl::g_tick.wait_until(lock, start + fl::kVblankPeriod, reached);
      }
      const std::uint64_t ns =
          std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
      const std::uint64_t total_ns = fl::g_main_blocked_ns.fetch_add(ns, std::memory_order_relaxed) + ns;
      if (const std::uint64_t n = fl::g_main_waits.fetch_add(1, std::memory_order_relaxed) + 1; (n & 1023u) == 0u)
        REXLOG_INFO("main pace wait: {} waits blocked, {:.2f} ms each on average", n, double(total_ns) / double(n) / 1.0e6);
    }
  }
  if (ctx.lr == thps::frame_lock::kLockReturn && REXCVAR_GET(guest_frame_lock_wait) &&
      thps::frame_lock::g_ticking.load(std::memory_order_acquire)) {
    namespace fl = thps::frame_lock;
    const auto start = std::chrono::steady_clock::now();
    const auto reached = [base] {
      std::atomic_signal_fence(std::memory_order_seq_cst);   // re-read guest memory on every call (the poll below)
      return REX_LOAD_U64(fl::kVblankCounter) >= REX_LOAD_U64(fl::kTarget);
    };
    bool waiting = !reached();
    // native_stream_tail_async=1 + native_stream_tail_lock_help_us: the slack converts the released frame's queued records first.
    if (waiting) {
      const std::int64_t tick = fl::g_tick_start_ns.load(std::memory_order_acquire);
      const std::int64_t start_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(start.time_since_epoch()).count();
      const std::int64_t period_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(fl::kVblankPeriod).count();
      const std::int64_t due_ns = tick != 0 ? std::min(tick + period_ns, start_ns + period_ns) : start_ns + period_ns;
      if (thps::native_scene_draw::HelpReleasedTail(due_ns)) waiting = !reached();
    }
    bool done = !waiting, polled = false;
    // guest_frame_lock_spin_us: sleep to shortly before the tick is due, then poll. Same counter values, read sooner.
    if (const std::uint32_t spin_us = REXCVAR_GET(guest_frame_lock_spin_us); waiting && spin_us != 0u && thps::native_runtime::WalkPinned()) {
      const std::int64_t tick = fl::g_tick_start_ns.load(std::memory_order_acquire);
      if (tick != 0) {
        const auto at = [](std::int64_t ns) {
          return std::chrono::steady_clock::time_point(std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::nanoseconds(ns)));
        };
        const std::int64_t start_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(start.time_since_epoch()).count();
        const std::int64_t bound_ns = start_ns + std::chrono::duration_cast<std::chrono::nanoseconds>(fl::kVblankPeriod).count();
        const std::int64_t due_ns = tick + std::chrono::duration_cast<std::chrono::nanoseconds>(fl::kVblankPeriod).count();
        const std::int64_t wake_ns = std::min(due_ns - std::int64_t(spin_us) * 1000, bound_ns);
        if (wake_ns > start_ns) {
          std::unique_lock lock(fl::g_mutex);
          fl::g_tick.wait_until(lock, at(wake_ns), reached);
        }
        done = reached();
        if (!done) {
          const std::int64_t give_up_ns = std::min(due_ns + 1'000'000, bound_ns);
          for (std::uint32_t n = 1;; ++n) {
            if (reached()) {
              done = polled = true;
              break;
            }
            __builtin_ia32_pause();
            if ((n & 63u) == 0u && fl::SteadyNs() >= give_up_ns) break;
          }
          if (!done) fl::g_spin_gave_up.fetch_add(1, std::memory_order_relaxed);
        }
      }
    }
    if (!done) {
      std::unique_lock lock(fl::g_mutex);
      fl::g_tick.wait_until(lock, start + fl::kVblankPeriod, reached);
    }
    // The wake lag: from the DPC's stamp of the tick that released this wait to the return (worker.csv lock_wake_us).
    if (waiting && reached()) {
      fl::g_wake_lag_ns.fetch_add(fl::SteadyNs() - fl::g_tick_start_ns.load(std::memory_order_acquire), std::memory_order_relaxed);
      fl::g_wakes.fetch_add(1, std::memory_order_relaxed);
    }
    if (polled) {
      if (const std::uint64_t spun = fl::g_spun.fetch_add(1, std::memory_order_relaxed) + 1; (spun & 4095u) == 0u)
        REXLOG_INFO("frame lock spin: {} waits ended in the poll, {} gave up and blocked; mean wake lag {:.1f} us over {} waits", spun,
                    fl::g_spin_gave_up.load(std::memory_order_relaxed),
                    double(fl::g_wake_lag_ns.load(std::memory_order_relaxed)) / 1000.0 /
                        double(std::max<std::uint64_t>(fl::g_wakes.load(std::memory_order_relaxed), 1)),
                    fl::g_wakes.load(std::memory_order_relaxed));
    }
    thps::frame_lock::g_blocked_ns.fetch_add(
        std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count()),
        std::memory_order_relaxed);
  }
  // Generated sub_82397698 body: lis r11,-32105; ld r3,2568(r11).
  ctx.r11.s64 = -2104033280;
  ctx.r3.u64 = REX_LOAD_U64(ctx.r11.u32 + 2568);
  if (ctx.lr == thps::frame_lock::kLockRealign) {
    if (const std::uint32_t mode = REXCVAR_GET(guest_frame_lock_catch_up); mode != 0u) {
      thps::frame_lock::g_late.fetch_add(1, std::memory_order_relaxed);
      if (mode == 1u) {
        ctx.r3.u64 -= 1;  // the title stores target = now, not now + 1
        if (const std::uint32_t cap_us = REXCVAR_GET(guest_walk_start_defer_us); cap_us != 0u) {
          const std::uint64_t waited = thps::tail_timing::g_last_post_wait_ns.load(std::memory_order_relaxed);
          if (waited > 300000u) {
            const std::uint64_t defer_ns = std::min<std::uint64_t>(waited - 300000u, std::uint64_t(cap_us) * 1000u);
            std::this_thread::sleep_for(std::chrono::nanoseconds(defer_ns));
            thps::frame_lock::g_deferred.fetch_add(1, std::memory_order_relaxed);
            const std::uint64_t total_ns = thps::frame_lock::g_deferred_ns.fetch_add(defer_ns, std::memory_order_relaxed) + defer_ns;
            if (const std::uint64_t n = thps::frame_lock::g_deferred.load(std::memory_order_relaxed); (n & 1023u) == 0u)
              REXLOG_INFO("guest walk start defer: {} walks deferred, {:.2f} ms each on average (cap {} us)", n,
                          double(total_ns) / double(n) / 1.0e6, cap_us);
          }
        }
      }
    }
  }
}
#endif
