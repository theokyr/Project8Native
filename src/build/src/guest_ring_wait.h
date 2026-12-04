// Replace one identified guest busy-wait with a bounded host backoff.
//
// sub_8235DF50 waits for work in a guest ring whose read and write indices are
// at +24 and +20. The generated function ends with three instructions that
// continuously reload and compare those words until a producer advances the
// write index. On the Steam Deck this function is the Main XThread's largest
// symbol and burns CPU without advancing the guest.
//
// sub_8235E068 is the producer: on a separate guest XThread it increments the
// write index under the ring's critical section. Strong definitions replace
// both weak codegen aliases. The consumer may either use the accepted bounded
// backoff or wait on the exact producer event. Defaults preserve generated
// behavior.

#pragma once

#include "sdk_generation.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

#include "flight_recorder.h"
#include "native_presenter_lifetime.h"  // NativeOwnsPresentation: no GPU owns the ring
#include "retire_block.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/xthread.h>

#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
#include "main_handoff_capture.h"
#endif

REXCVAR_DEFINE_BOOL(
    guest_ring_wait_backoff, false, "Guest",
    "Back off while sub_8235DF50 waits for its guest ring producer");
REXCVAR_DEFINE_UINT32(guest_ring_wait_backoff_after, 1024, "Guest",
                      "Empty-ring polls before each host backoff");
REXCVAR_DEFINE_UINT32(guest_ring_wait_backoff_us, 1, "Guest",
                      "Host backoff duration in microseconds; zero yields");
REXCVAR_DEFINE_BOOL(guest_ring_wait_idle, true, "Guest",
                    "With no GPU there is nothing on the ring and no consumer for it, so this wait "
                    "returns immediately instead of looping until work appears. Part of the Option 2 "
                    "surface. Default on: the retirement handshake (guest_ring_wait_handshake) is inert without it, "
                    "and it only acts while the native presenter owns presentation.");
REXCVAR_DEFINE_BOOL(guest_ring_wait_backoff_stats, false, "Guest",
                    "Log guest empty-ring backoff engagement");
REXCVAR_DEFINE_BOOL(guest_ring_wait_event, false, "Guest",
                    "Block the main thread until its guest ring producer "
                    "advances the write index");
REXCVAR_DEFINE_UINT32(guest_ring_wait_event_timeout_us, 5000, "Guest",
                      "Maximum host wait before rechecking the guest ring");
REXCVAR_DEFINE_BOOL(guest_ring_wait_event_stats, false, "Guest",
                    "Log guest ring event-wait engagement and duration");

namespace thps::ring_wait {

inline std::atomic<uint64_t> g_backoffs{0};
inline std::mutex g_event_mutex;
inline std::condition_variable g_produced;
inline std::atomic<uint64_t> g_event_waits{0};
inline std::atomic<uint64_t> g_event_timeouts{0};
inline std::atomic<uint64_t> g_event_total_us{0};
inline std::atomic<uint64_t> g_event_max_us{0};
inline std::atomic<uint64_t> g_producer_notifies{0};

#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
inline thps8::main_handoff::RelationToken CurrentGuestRelation() noexcept {
  if (!rex::system::XThread::IsInThread())
    return 0;
  auto *thread = rex::system::XThread::GetCurrentThread();
  return thread != nullptr && thread->is_guest_thread()
             ? reinterpret_cast<thps8::main_handoff::RelationToken>(thread)
             : 0;
}
#endif

inline bool HasWork(uint8_t *base, uint32_t ring) {
  return REX_LOAD_U32(ring + 24) != REX_LOAD_U32(ring + 20);
}

inline void RecordEventWait(uint64_t elapsed_us, bool produced) {
  if (!REXCVAR_GET(guest_ring_wait_event_stats)) {
    return;
  }

  const uint64_t waits =
      g_event_waits.fetch_add(1, std::memory_order_relaxed) + 1;
  g_event_total_us.fetch_add(elapsed_us, std::memory_order_relaxed);
  if (!produced) {
    g_event_timeouts.fetch_add(1, std::memory_order_relaxed);
  }

  uint64_t previous = g_event_max_us.load(std::memory_order_relaxed);
  while (previous < elapsed_us &&
         !g_event_max_us.compare_exchange_weak(previous, elapsed_us,
                                               std::memory_order_relaxed)) {
  }

  if ((waits & 0xFF) == 0) {
    REXLOG_INFO("guest-ring-event: waits={} mean_us={} max_us={} timeouts={} "
                "producer_notifies={}",
                waits, g_event_total_us.load(std::memory_order_relaxed) / waits,
                g_event_max_us.load(std::memory_order_relaxed),
                g_event_timeouts.load(std::memory_order_relaxed),
                g_producer_notifies.load(std::memory_order_relaxed));
  }
}

inline void BackOff() {
  const uint32_t micros = REXCVAR_GET(guest_ring_wait_backoff_us);
  if (micros) {
    std::this_thread::sleep_for(std::chrono::microseconds(micros));
  } else {
    std::this_thread::yield();
  }

  if (REXCVAR_GET(guest_ring_wait_backoff_stats)) {
    const uint64_t count =
        g_backoffs.fetch_add(1, std::memory_order_relaxed) + 1;
    if ((count & 0x3FFF) == 0) {
      REXLOG_INFO("guest-ring-wait: backoffs={}", count);
    }
  }
}

// Retirement pacing.
//
// The empty-ring answer used to be unconditional: "everything is already consumed", which is what a GPU faster than
// the title would say. But this is the title's GPU-retire wait, and answering it immediately means the render thread
// never waits for a frame to retire - it runs ahead and can walk a frame list the producer is still filling. That is
// the shape of both remaining faults: a descriptor whose target field is unset, and a job whose flags and resource are
// unset, both seen by the walk.
//
// So the release is paced by real retirement: one release per frame the native presenter has actually presented. When
// nothing has retired the wait falls through to the guest's own wait path (`goto loc_8235DFFC`), which polls with the
// title's own cooperative backoff, so the guest waits instead of spinning and nothing is skipped that the body would
// have done.


REXCVAR_DEFINE_BOOL(guest_ring_wait_handshake, true, "Guest",
    "Pace the GPU-retire wait by the worker's completed iterations (the end-of-frame pulse), not by presents. The main "
    "thread then never recycles the render arena while the worker still walks it.");
REXCVAR_DEFINE_BOOL(guest_ring_wait_trace, false, "Guest",
    "Log each retirement-handshake decision with the guest thread, the guest caller and the iteration counts (rate limited)");

// The worker completions the main thread has already been released by. Main thread only. Every way out of the ring wait advances it,
// the handshake's own release and the guest's natural one (a ring pulse): see NoteMainReleasedByPulse.
inline std::uint32_t g_released = 0;

// The main thread left the wait because the worker pulsed the ring (the guest's own condition, at the worker's adoption of the published
// frame), not because this handshake released it. That release consumes the worker's completions too. Run 96 (flight recorder): main
// was released by the pulse of iteration j with `completed` = c, and at its next wait the handshake still saw `completed` (c) as new
// against its stale `released` (c - 1), so it released main at once while the worker was still walking the frame it had just adopted.
// Main then built and published two frames ahead, into the arena slot the worker was walking, and the walk read a job and a list
// node that the next frame had overwritten (fault B). A completion that main has been released by must not release it again.
inline void NoteMainReleasedByPulse() {
  g_released = Block()->completed;
  NoteMainReleased();
}

REXCVAR_DEFINE_BOOL(guest_ring_wait_await_take, false, "Guest",
    "Fault B's root cause (fault-b-untaken-list-2026-11-06.md): the retirement handshake also waits until the render worker has taken "
    "the render list main last published (manager+96 zero again: sub_8235A888 at the worker's frame start, or the discard "
    "sub_8235A878). That is the guest's own release condition: sub_8235DF50 waits for the worker's pulse sub_8235E068, which "
    "sub_8234E020 sends just before that take. Without it, completions of iterations that had nothing to walk (main slower than a "
    "vblank, at a zone load) release main while its latest list still waits and the worker walks the one before; main then "
    "releases targets that waiting list holds (SetScreenMode at the zone entry) and the worker frees them before it walks it - the "
    "clear with no target bound, read of 0x24 at lr 0x823BB018 - or claims jobs into the arena slot the worker walks (lr 0x8235CE9C).");
REXCVAR_DEFINE_BOOL(guest_ring_wait_take_census, false, "Guest",
    "Measurement: log the handshake releases that found main's latest render list not yet taken (the fault B precondition; "
    "guest_ring_wait_await_take holds those) and, with the fix on, how long it held main, every 4096 waits.");

inline std::atomic<std::uint64_t> g_untaken_releases{0};   // a release the completions allowed while main's latest list was untaken
inline std::atomic<std::uint64_t> g_take_holds{0}, g_take_hold_ns{0}, g_take_hold_max_ns{0}, g_take_timeouts{0}, g_handshake_waits{0};

inline std::uint64_t SteadyNs() {
  return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

inline void TakeCensus(bool untaken_release) {
  if (!REXCVAR_GET(guest_ring_wait_take_census)) return;
  if (untaken_release) {
    const std::uint64_t n = g_untaken_releases.load(std::memory_order_relaxed);
    if (n <= 16 || (n & (n - 1)) == 0)
      REXLOG_INFO("ring wait: release #{} with main's latest render list not yet taken (completed={} started={})", n, Block()->completed,
                  Block()->started);
  }
  const std::uint64_t waits = g_handshake_waits.load(std::memory_order_relaxed);
  if ((waits & 4095u) == 0)
    REXLOG_INFO("ring wait take census: {} handshake waits, {} released with the latest list untaken, {} held for the take (mean {:.3f} ms, "
                "max {:.3f} ms, {} ran to the bound)", waits, g_untaken_releases.load(), g_take_holds.load(),
                g_take_holds.load() ? double(g_take_hold_ns.load()) / 1e6 / double(g_take_holds.load()) : 0.0,
                double(g_take_hold_max_ns.load()) / 1e6, g_take_timeouts.load());
}

// The main thread's release. It releases once every iteration that was in flight when it began waiting has finished, and at least one
// finish is new since its last release (the old pacing); with guest_ring_wait_await_take also only once the worker has taken the list main
// last published (base: the guest image, for manager+96). It waits in the kernel for at most 5 ms per try, twice (with the take, for at most
// 10 ms in all, however often the event wakes it), so a worker that has stopped iterating cannot hang the guest; then the guest's own wait
// continues.
inline bool AwaitRetirement(std::uint32_t site = 0, const std::uint8_t* base = nullptr, std::uint32_t ring = 0) {
  if (!REXCVAR_GET(guest_ring_wait_handshake)) return true;  // measurement only: no pacing
  RetireBlock* block = Block();
  std::uint32_t& released = g_released;  // main thread only
  const std::uint32_t in_flight_until = block->started;
  // Not while the ring is disabled (its byte +16 zero): the worker's frame start then returns before its pulse and its take, so neither the
  // guest's wait nor this one could end.
  const bool take = base != nullptr && ring != 0 && REXCVAR_GET(guest_ring_wait_await_take) && base[ring + 16] != 0;
  const bool census = base != nullptr && REXCVAR_GET(guest_ring_wait_take_census);
  if (census) g_handshake_waits.fetch_add(1, std::memory_order_relaxed);
  TraceHandshake("await", site, released);
  std::uint64_t hold_begin = 0, deadline = 0;
  for (int attempt = 0; attempt < 2 || (take && SteadyNs() < deadline); ++attempt) {
    if (block->completed != released && std::int32_t(block->completed - in_flight_until) >= 0) {
      const bool untaken = base != nullptr && RenderListPublished(base);
      if (!untaken || !take) {
        if (untaken && (census || take)) g_untaken_releases.fetch_add(1, std::memory_order_relaxed);
        if (hold_begin != 0) {
          const std::uint64_t ns = SteadyNs() - hold_begin;
          g_take_hold_ns.fetch_add(ns, std::memory_order_relaxed);
          for (std::uint64_t m = g_take_hold_max_ns.load(std::memory_order_relaxed);
               ns > m && !g_take_hold_max_ns.compare_exchange_weak(m, ns);) {}
        }
        if (census) TakeCensus(untaken);
        released = block->completed;
        NoteMainReleased();
        return true;
      }
      if (hold_begin == 0) {   // the completions allow it; the take does not yet
        hold_begin = SteadyNs();
        if (deadline == 0) deadline = hold_begin + 10'000'000ull;
        g_take_holds.fetch_add(1, std::memory_order_relaxed);
      }
    }
    if (take && deadline == 0) deadline = SteadyNs() + 10'000'000ull;
    std::uint64_t timeout = static_cast<std::uint64_t>(std::int64_t(-50000));  // 5 ms, relative (100 ns units)
    rex::kernel::xboxkrnl::xeKeWaitForSingleObject(&block->event, 7, 0, 0, &timeout);
  }
  if (hold_begin != 0) g_take_timeouts.fetch_add(1, std::memory_order_relaxed);
  if (census) TakeCensus(false);
  TraceHandshake("await-stalled", site, released);
  return false;
}

// guest_ring_wait_await_take on the guest's own release (the worker's pulse, sub_8235E068, which sub_8234E020 sends a few instructions before
// its take): hold main until that take has happened too, so even a worker preempted between the two cannot let main run ahead of it.
inline void AwaitTakeAfterPulse(const std::uint8_t* base, std::uint32_t ring) {
  if (!REXCVAR_GET(guest_ring_wait_await_take) || ring == 0 || base[ring + 16] == 0 || !RenderListPublished(base)) return;
  const std::uint64_t begin = SteadyNs(), deadline = begin + 10'000'000ull;
  g_take_holds.fetch_add(1, std::memory_order_relaxed);
  while (RenderListPublished(base) && SteadyNs() < deadline) {
    std::uint64_t timeout = static_cast<std::uint64_t>(std::int64_t(-10000));  // 1 ms, relative (100 ns units)
    rex::kernel::xboxkrnl::xeKeWaitForSingleObject(&Block()->event, 7, 0, 0, &timeout);
  }
  if (RenderListPublished(base)) g_take_timeouts.fetch_add(1, std::memory_order_relaxed);
  const std::uint64_t ns = SteadyNs() - begin;
  g_take_hold_ns.fetch_add(ns, std::memory_order_relaxed);
  for (std::uint64_t m = g_take_hold_max_ns.load(std::memory_order_relaxed); ns > m && !g_take_hold_max_ns.compare_exchange_weak(m, ns);) {}
}

// The worker took (or discarded) the published render list: wake a main thread the take holds (guest_ring_wait_await_take).
inline void NoteListTaken() {
  if (REXCVAR_GET(guest_ring_wait_await_take)) rex::kernel::xboxkrnl::xeKeSetEvent(&Block()->event, 1, 0);
}

} // namespace thps::ring_wait

// Generated guest functions expose weak ELF aliases for title hooks. Mach-O
// has no equivalent C/C++ alias attribute, so Apple retains the generated
// functions while these cvars remain available to the shared launcher preset.
#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them
REX_HOOK_RAW(sub_8235DF50) {
  REX_FUNC_PROLOGUE();
  uint32_t ea{};
  uint32_t empty_polls = 0;
  // The flight recorder: this wait's ring and handshake counters on entry, and on exit how it was released.
  thps::ring_wait::NoteMainProductionEnd();
  thps::flight::MainWaitScope flight_wait(base, ctx.r3.u32, thps::ring_wait::Block()->started,
                                          thps::ring_wait::Block()->completed);
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
  const auto handoff_thread = thps::ring_wait::CurrentGuestRelation();
  const auto handoff_ring =
      static_cast<thps8::main_handoff::RelationToken>(ctx.r3.u32);
  thps8::main_handoff::CaptureDf50Enter(handoff_thread, handoff_ring);
#endif
  ctx.r12.u64 = ctx.lr;
  ctx.lr = 0x8235DF58;
  __savegprlr_28(ctx, base);
  ea = -128 + ctx.r1.u32;
  REX_STORE_U32(ea, ctx.r1.u32);
  ctx.r1.u32 = ea;
  ctx.r28.u64 = ctx.r3.u64;
  ctx.r3.s64 = -388104192;
  ctx.r4.s64 = 0;
  ctx.r3.u64 = ctx.r3.u64 | 37972;
  ctx.lr = 0x8235DF70;
  sub_82216E58(ctx, base);
  ctx.r29.s64 = -2105540608;
  ctx.r11.u64 = REX_LOAD_U32(ctx.r29.u32 + -20112);
  thps::sdk::CrCompare<int32_t>(ctx.cr6, ctx.r3.s32, ctx.r11.s32, ctx.xer);
  if (ctx.cr6.eq)
    goto loc_8235DF8C;
  thps::sdk::CrCompare<uint32_t>(ctx.cr6, ctx.r3.u32, 2, ctx.xer);
  if (ctx.cr6.gt)
    goto loc_8235DF8C;
  REX_STORE_U32(ctx.r29.u32 + -20112, ctx.r3.u32);
loc_8235DF8C:
  ctx.lr = 0x8235DF90;
  sub_822FABF0(ctx, base);
  ctx.r11.s64 = -2106720256;
  ctx.r4.s64 = ctx.r11.s64 + 24176;
  ctx.lr = 0x8235DF9C;
  sub_82327E30(ctx, base);
  ctx.r11.u64 = REX_LOAD_U32(ctx.r29.u32 + -20112);
  thps::sdk::CrCompare<int32_t>(ctx.cr6, ctx.r11.s32, 0, ctx.xer);
  if (ctx.cr6.eq)
    goto loc_8235DFFC;
  ctx.lr = 0x8235DFAC;
  sub_82397698(ctx, base);
  ctx.r31.s64 = -2105540608;
  ctx.r30.s64 = -2105540608;
  ctx.r11.u64 = REX_LOAD_U64(ctx.r31.u32 + -20120);
  REX_STORE_U64(ctx.r30.u32 + -20128, ctx.r3.u64);
  ctx.r10.u64 = ctx.r11.u64 - ctx.r3.u64;
  thps::sdk::CrCompare<uint64_t>(ctx.cr6, ctx.r10.u64, 2, ctx.xer);
  if (!ctx.cr6.gt)
    goto loc_8235DFD0;
  ctx.r11.s64 = ctx.r3.s64 + 2;
  REX_STORE_U64(ctx.r31.u32 + -20120, ctx.r11.u64);
loc_8235DFD0:
  thps::sdk::CrCompare<uint64_t>(ctx.cr6, ctx.r3.u64, ctx.r11.u64, ctx.xer);
  if (!ctx.cr6.lt)
    goto loc_8235DFEC;
loc_8235DFD8:
  ctx.lr = 0x8235DFDC;
  sub_82397698(ctx, base);
  ctx.r11.u64 = REX_LOAD_U64(ctx.r31.u32 + -20120);
  REX_STORE_U64(ctx.r30.u32 + -20128, ctx.r3.u64);
  thps::sdk::CrCompare<uint64_t>(ctx.cr6, ctx.r3.u64, ctx.r11.u64, ctx.xer);
  if (ctx.cr6.lt)
    goto loc_8235DFD8;
loc_8235DFEC:
  ctx.r11.u64 = REX_LOAD_U32(ctx.r29.u32 + -20112);
  ctx.r11.s64 = ctx.r11.s32;
  ctx.r11.u64 = ctx.r11.u64 + ctx.r3.u64;
  REX_STORE_U64(ctx.r31.u32 + -20120, ctx.r11.u64);
loc_8235DFFC:
  ctx.r11.u64 = REX_LOAD_U32(ctx.r28.u32 + 24);
  ctx.r10.u64 = REX_LOAD_U32(ctx.r28.u32 + 20);
  thps::sdk::CrCompare<uint32_t>(ctx.cr6, ctx.r11.u32, ctx.r10.u32, ctx.xer);
  if (ctx.cr6.eq) {
    ++flight_wait.attempts;
    // With no GPU there is no producer for this ring and no consumer either, so a wait that loops
    // until work appears waits forever: the main loop therefore presents its first frames and then
    // stops, which is exactly the "presents twice and no progress" symptom. The honest answer is the
    // one a GPU faster than the title would produce - everything is already consumed and nothing is
    // outstanding - so the caller proceeds instead of spinning. Same shape as the device poll's answer
    // (`sub_823BF8B0` returning "nothing outstanding"), and gated the same way: only when the native
    // path owns presentation, and only when it is asked for.
    if (REXCVAR_GET(guest_ring_wait_idle) &&
        thps::native_presenter::NativeOwnsPresentation() &&
        thps::ring_wait::AwaitRetirement(static_cast<std::uint32_t>(ctx.lr), base, ctx.r28.u32)) {
      flight_wait.reason = 1;
      ctx.r1.s64 = ctx.r1.s64 + 128;
      __restgprlr_28(ctx, base);
      return;
    }
    if (REXCVAR_GET(guest_ring_wait_event)) {
      std::unique_lock lock(thps::ring_wait::g_event_mutex);
      if (!thps::ring_wait::HasWork(base, ctx.r28.u32)) {
        const auto start = std::chrono::steady_clock::now();
        const bool produced = thps::ring_wait::g_produced.wait_for(
            lock,
            std::chrono::microseconds(
                REXCVAR_GET(guest_ring_wait_event_timeout_us)),
            [base, ring = ctx.r28.u32] {
              return thps::ring_wait::HasWork(base, ring);
            });
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start)
                .count();
        thps::ring_wait::RecordEventWait(
            static_cast<uint64_t>(elapsed < 0 ? 0 : elapsed), produced);
      }
      empty_polls = 0;
    } else {
      const uint32_t after = REXCVAR_GET(guest_ring_wait_backoff_after);
      if (REXCVAR_GET(guest_ring_wait_backoff) && after &&
          ++empty_polls >= after) {
        empty_polls = 0;
        thps::ring_wait::BackOff();
      }
    }
    // This hook replaces a generated guest loop, so it must supply the same
    // cooperative title-termination safe point that SDK guest waits provide.
    // The event branch's unique_lock has left scope here: never unwind through
    // g_event_mutex, and poll before either wait mode re-enters guest code.
    rex::system::XThread::CheckTitleTermination();
    goto loc_8235DFFC;
  }
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
  thps8::main_handoff::CaptureDf50Return(handoff_thread, handoff_ring);
#endif
  flight_wait.reason = 2;
  if (REXCVAR_GET(guest_ring_wait_idle) && thps::native_presenter::NativeOwnsPresentation()) {
    thps::ring_wait::AwaitTakeAfterPulse(base, ctx.r28.u32);
    thps::ring_wait::NoteMainReleasedByPulse();
  }
  ctx.r1.s64 = ctx.r1.s64 + 128;
  __restgprlr_28(ctx, base);
}

REX_HOOK_RAW(sub_8235E068) {
  REX_FUNC_PROLOGUE();
  uint32_t ea{};
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
  const auto handoff_thread = thps::ring_wait::CurrentGuestRelation();
  const auto handoff_ring =
      static_cast<thps8::main_handoff::RelationToken>(ctx.r3.u32);
  const auto handoff_caller =
      thps8::main_handoff::ClassifyProducerCaller(ctx.lr);
#endif

  const bool enabled = REXCVAR_GET(guest_ring_wait_event);
  std::unique_lock<std::mutex> event_lock(thps::ring_wait::g_event_mutex,
                                          std::defer_lock);
  if (enabled) {
    event_lock.lock();
  }

  // Generated sub_8235E068 body, kept verbatim.
  ctx.r12.u64 = ctx.lr;
  REX_STORE_U32(ctx.r1.u32 + -8, ctx.r12.u32);
  REX_STORE_U64(ctx.r1.u32 + -24, ctx.r30.u64);
  REX_STORE_U64(ctx.r1.u32 + -16, ctx.r31.u64);
  ea = -112 + ctx.r1.u32;
  REX_STORE_U32(ea, ctx.r1.u32);
  ctx.r1.u32 = ea;
  ctx.r31.u64 = ctx.r3.u64;
  ctx.r30.s64 = ctx.r31.s64 + 56;
  ctx.r3.u64 = ctx.r30.u64;
  ctx.lr = 0x8235E08C;
  __imp__RtlEnterCriticalSection(ctx, base);
  ctx.r11.u64 = REX_LOAD_U32(ctx.r31.u32 + 20);
  ctx.r3.u64 = ctx.r30.u64;
  ctx.r11.s64 = ctx.r11.s64 + 1;
  REX_STORE_U32(ctx.r31.u32 + 20, ctx.r11.u32);
  ctx.lr = 0x8235E0A0;
  __imp__RtlLeaveCriticalSection(ctx, base);
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
  thps8::main_handoff::CaptureProducerPublished(
      handoff_caller, handoff_thread, handoff_ring);
#endif
  ctx.r1.s64 = ctx.r1.s64 + 112;
  ctx.r12.u64 = REX_LOAD_U32(ctx.r1.u32 + -8);
  ctx.lr = ctx.r12.u64;
  ctx.r30.u64 = REX_LOAD_U64(ctx.r1.u32 + -24);
  ctx.r31.u64 = REX_LOAD_U64(ctx.r1.u32 + -16);

  if (enabled) {
    if (REXCVAR_GET(guest_ring_wait_event_stats)) {
      thps::ring_wait::g_producer_notifies.fetch_add(1,
                                                     std::memory_order_relaxed);
    }
    event_lock.unlock();
    thps::ring_wait::g_produced.notify_one();
  }
}
#endif

// The worker's take of the published render list (the ThpsP8RenderHandoffListTakeCommit mid-asm hook in sub_8235A888, after manager+96 is
// cleared; title_state_product_bridge.cpp / title_state_link_override.cpp) and the discard (sub_8235A878, flight_hooks.h).
void ThpsP8NoteRenderListTaken() { thps::ring_wait::NoteListTaken(); }
