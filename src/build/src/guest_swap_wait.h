// Block the guest render thread on the swap-complete event it is waiting for.
//
// sub_82327EE0's hot loop at 0x82327FCC repeatedly calls sub_82397688 and
// compares its result with the one-frame deadline at 0x82779C04. The accessor
// reads the 64-bit swap-complete counter at 0x82970A10. The producer is known:
// the GPU command processor invokes sub_823975B8 from the PM4 interrupt path,
// and that callback increments the same counter after a completed swap.
//
// These strong definitions replace codegen's weak aliases for the tiny counter
// accessor and producer. Only the exact hot-loop call site blocks; all other
// counter reads preserve their generated behavior. A bounded wait protects
// against a missing interrupt, shutdown, or a hot cvar toggle.

#pragma once

#include "native_presenter_lifetime.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "clock_domains.h"
#include "presentation_completion.h"

REXCVAR_DEFINE_BOOL(guest_swap_wait, false, "Guest",
                    "Block the render thread until swap completion advances "
                    "the guest frame counter");
REXCVAR_DEFINE_UINT32(guest_swap_wait_timeout_us, 5000, "Guest",
                      "Maximum host wait before rechecking the guest counter");
REXCVAR_DEFINE_BOOL(guest_swap_wait_stats, false, "Guest",
                    "Log guest swap-wait engagement and duration");

namespace thps::swap_wait {

REXCVAR_DEFINE_BOOL(guest_swap_counter_vblank_paced, false, "Guest",
                    "Advance the presentation counter one step per elapsed vblank (60 Hz, from the host clock) instead of jumping it to the deadline the wait loop compares against. "
                    "The console's counter increments once per completion, and the title's connected-object sweep (sub_82323190) treats an object as old once the counter is 4 past its "
                    "stamp, so a jump of several makes that sweep release several frames of collectors at once.");
REXCVAR_DEFINE_BOOL(guest_swap_counter_trace, false, "Guest",
                    "Measurement: log, for every present, how far the presentation counter moves and how many vblanks the clock says passed (rate limited by the cvar's own sampling).");

// The cvars above live in this namespace; the guest hook below is at global scope, so it reads them through these.
inline bool CounterVblankPaced() { return REXCVAR_GET(guest_swap_counter_vblank_paced); }

inline constexpr uint32_t kCounter = 0x82970A10;
inline constexpr uint32_t kDeadline = 0x82779C04;
inline constexpr uint32_t kWaitLoopReturn = 0x82327FD0;

// The vblanks the host clock says went by since the previous advance (60 Hz, rounded down, at least `minimum`): the rate the console's own counter moves at, for
// guest_swap_counter_vblank_paced. Process-wide state, because the counter is process-wide.
inline std::atomic<std::int64_t> g_last_advance_ms{0};
inline std::atomic<std::uint64_t> g_advances{0}, g_advances_over_4{0};
inline std::uint64_t VblanksSinceLastAdvance(std::uint64_t minimum) {
  using clock = std::chrono::steady_clock;
  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now().time_since_epoch()).count();
  const std::int64_t last = g_last_advance_ms.exchange(now_ms);
  if (last <= 0) return minimum;
  const auto elapsed = static_cast<std::int64_t>(now_ms) - last;
  const std::uint64_t vblanks = static_cast<std::uint64_t>(elapsed > 0 ? elapsed : 0) / 17u;
  return std::max<std::uint64_t>(vblanks, minimum);
}
// Measurement (guest_swap_counter_trace): how far each advance moves the counter. "Over 4" is the case the object sweep's grace cannot survive.
inline void NoteAdvance(std::uint64_t counter, std::uint64_t deadline, std::uint64_t) {
  if (!REXCVAR_GET(guest_swap_counter_trace)) return;
  const std::uint64_t n = g_advances.fetch_add(1, std::memory_order_relaxed) + 1;
  const std::uint64_t jump = deadline > counter ? deadline - counter : 0;
  const std::uint64_t over = jump > 4 ? g_advances_over_4.fetch_add(1, std::memory_order_relaxed) + 1 : g_advances_over_4.load(std::memory_order_relaxed);
  if (n % 120u == 0u)
    REXLOG_INFO("swap counter: {} advances, {} of them more than 4 (the object sweep's grace); last advance={} counter={} deadline={}", n, over, jump, counter,
                deadline);
}

inline std::mutex g_mutex;
inline std::condition_variable g_changed;
inline std::atomic<uint64_t> g_waits{0};
inline std::atomic<uint64_t> g_timeouts{0};
inline std::atomic<uint64_t> g_total_wait_us{0};
inline std::atomic<uint64_t> g_max_wait_us{0};

inline bool DeadlineReached(uint8_t *base) {
  return thps8::clock_domains::PresentationDeadlineReached(
      thps8::clock_domains::PresentationFrameOrdinal{REX_LOAD_U64(kCounter)},
      thps8::clock_domains::PresentationFrameOrdinal{REX_LOAD_U32(kDeadline)});
}

inline void RecordWait(uint64_t elapsed_us, bool reached) {
  const uint64_t waits = g_waits.fetch_add(1, std::memory_order_relaxed) + 1;
  g_total_wait_us.fetch_add(elapsed_us, std::memory_order_relaxed);
  if (!reached) {
    g_timeouts.fetch_add(1, std::memory_order_relaxed);
  }

  uint64_t previous = g_max_wait_us.load(std::memory_order_relaxed);
  while (previous < elapsed_us &&
         !g_max_wait_us.compare_exchange_weak(previous, elapsed_us,
                                              std::memory_order_relaxed)) {
  }

  if (REXCVAR_GET(guest_swap_wait_stats) && (waits & 0xFF) == 0) {
    const uint64_t total = g_total_wait_us.load(std::memory_order_relaxed);
    REXLOG_INFO("guest-swap-wait: waits={} mean_us={} max_us={} timeouts={}",
                waits, total / waits,
                g_max_wait_us.load(std::memory_order_relaxed),
                g_timeouts.load(std::memory_order_relaxed));
  }
}

} // namespace thps::swap_wait

// Generated guest functions expose weak ELF aliases for title hooks. Mach-O
// has no equivalent C/C++ alias attribute, so Apple retains the generated
// functions while these cvars remain available to the shared launcher preset.
// Keep the runtime publisher on that same ELF override seam; the standalone
// publisher type remains portable and host-tested on every platform.
#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them
namespace thps::swap_wait {

inline thps8::presentation::GuestSwapCompletionPublisher
    g_presentation_completion;

} // namespace thps::swap_wait

REX_HOOK_RAW(sub_82397688) {
  REX_FUNC_PROLOGUE();

  // Native presentation is the completion when there is no GPU emulation.
  //
  // The counter this accessor reads is advanced by `sub_823975B8`, which the emulated command
  // processor invokes from the PM4 interrupt path after consuming the `PM4_XE_SWAP` packet that
  // `VdSwap` wrote into the ring buffer. With no plugin there is no command processor, so that packet
  // is never consumed, the interrupt never arrives, and the render thread spins in this loop forever -
  // the title reaches function-table init, writes no further log line, and never presents a frame.
  //
  // So the native path has to be the completion *and* the presenter here: it presents what the frame
  // built, then advances the counter to the deadline the loop is already comparing against, which is
  // the same value the emulated path would have reached. This is deliberately at the consumer, not at
  // `sub_823975B8`: that function is the completion callback, and calling it from the presenter would
  // re-enter this file's own hook.
  // Bounded evidence for the configuration this exists for: whether the native path owns
  // presentation at all, whether this accessor is being entered from the wait loop's call site, and
  // what the loop is comparing. Three lines per process, so a wrong assumption is visible instead of
  // being inferred from a hung thread.
  {
    static std::atomic<uint32_t> diagnostics{0};
    const uint32_t seen = diagnostics.fetch_add(1, std::memory_order_relaxed);
    if (seen < 3) {
      REXLOG_INFO(
          "swap-wait probe: native_owns_presentation={} from_wait_loop={} (lr={:08X}, want={:08X}) "
          "counter={} deadline={}",
          thps::native_presenter::NativeOwnsPresentation(),
          ctx.lr == thps::swap_wait::kWaitLoopReturn, ctx.lr,
          thps::swap_wait::kWaitLoopReturn, REX_LOAD_U64(thps::swap_wait::kCounter),
          REX_LOAD_U32(thps::swap_wait::kDeadline));
    }
  }

  if (thps::native_presenter::NativeOwnsPresentation() &&
      ctx.lr == thps::swap_wait::kWaitLoopReturn) {
    thps::native_presenter::EnsureStarted();
    thps::native_presenter::PresentFrame();
    const uint64_t deadline = REX_LOAD_U32(thps::swap_wait::kDeadline);
    const uint64_t counter = REX_LOAD_U64(thps::swap_wait::kCounter);
    // How far this advance moves the counter, and how many vblanks the wall clock says went by: the title's own connected-object sweep treats an object as old once
    // `counter - stamp > 4`, which assumes one increment a vblank. A jump to the deadline is a jump of several on a machine whose frames take 45 to 150 ms.
    thps::swap_wait::NoteAdvance(counter, deadline, static_cast<std::uint64_t>(ctx.lr));
    if (thps::swap_wait::CounterVblankPaced()) {
      // Faithful pacing: the counter moves one step a vblank, as the console's does (sub_823975B8 increments it once per completion), so a consumer that reads it sees
      // the same rate it would on hardware. Progress is still guaranteed: at least one step every call, so a loop comparing against the deadline always ends.
      REX_STORE_U64(thps::swap_wait::kCounter, counter + thps::swap_wait::VblanksSinceLastAdvance(1));
    } else if (deadline > counter) {
      REX_STORE_U64(thps::swap_wait::kCounter, deadline);
    }
  }

  if (REXCVAR_GET(guest_swap_wait) &&
      ctx.lr == thps::swap_wait::kWaitLoopReturn) {
    std::unique_lock lock(thps::swap_wait::g_mutex);
    if (!thps::swap_wait::DeadlineReached(base)) {
      const auto start = thps8::clock_domains::RealServiceClock::now();
      const bool reached = thps::swap_wait::g_changed.wait_for(
          lock,
          std::chrono::microseconds(REXCVAR_GET(guest_swap_wait_timeout_us)),
          [base] { return thps::swap_wait::DeadlineReached(base); });
      const auto elapsed =
          std::chrono::duration_cast<std::chrono::microseconds>(
              thps8::clock_domains::RealServiceClock::now() - start)
              .count();
      thps::swap_wait::RecordWait(
          static_cast<uint64_t>(std::max<int64_t>(0, elapsed)), reached);
    }
  }

  ctx.r3.u64 = REX_LOAD_U64(thps::swap_wait::kCounter);
}

REX_HOOK_RAW(sub_823975B8) {
  REX_FUNC_PROLOGUE();

  std::uint64_t completed_frame = 0;
  std::uint64_t elapsed_timebase_ticks = 0;

  const bool enabled = REXCVAR_GET(guest_swap_wait);
  std::unique_lock<std::mutex> lock(thps::swap_wait::g_mutex, std::defer_lock);
  if (enabled) {
    lock.lock();
  }

  // Generated sub_823975B8 body, kept verbatim apart from named addresses.
  ctx.r11.s64 = -2104033280;
  ctx.r11.s64 = ctx.r11.s64 + 2312;
  ctx.r9.s64 = ctx.r11.s64 + 248;
  ctx.r10.u64 = REX_LOAD_U64(ctx.r11.u32 + 0);
  REX_STORE_U64(ctx.r11.u32 + 8, ctx.r10.u64);
  ctx.r10.u64 = REX_LOAD_U64(ctx.r11.u32 + 264);
  ctx.r10.s64 = ctx.r10.s64 + 1;
  completed_frame = ctx.r10.u64;
  REX_STORE_U64(ctx.r11.u32 + 264, ctx.r10.u64);
  ctx.r10.u64 = REX_LOAD_U64(ctx.r9.u32 + 0);
  REX_STORE_U64(ctx.r11.u32 + 0, ctx.r10.u64);
  ctx.r10.u64 = REX_QUERY_TIMEBASE();
  ctx.r9.s64 = -2104033280;
  ctx.r9.u64 = REX_LOAD_U64(ctx.r9.u32 + 2432);
  ctx.r10.u64 = ctx.r10.u64 - ctx.r9.u64;
  elapsed_timebase_ticks = ctx.r10.u64;
  REX_STORE_U64(ctx.r11.u32 + 72, ctx.r10.u64);

  thps::swap_wait::g_presentation_completion.Publish(
      {thps8::clock_domains::PresentationFrameOrdinal{completed_frame},
       thps8::clock_domains::GuestTimebaseElapsedTicks{
           elapsed_timebase_ticks}});

#ifdef THPS_NATIVE_PRESENTER
  // A completed swap is this process's frame end, which is where the native presenter belongs when
  // the native path owns presentation. Both calls are inert unless no GPU plugin is loaded, so this
  // costs a branch per frame in the configuration that still has emulation and nothing else.
  thps::native_presenter::EnsureStarted();
  thps::native_presenter::PresentFrame();
#endif

  if (enabled) {
    lock.unlock();
    thps::swap_wait::g_changed.notify_one();
  }
}
#endif
