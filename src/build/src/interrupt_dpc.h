// A guest-capable delivery thread for the graphics interrupt: the shape a DPC has.
//
// On the 360 the graphics interrupt is a DPC - it runs on a kernel thread with a guest context, not on whichever
// thread happens to reach an input poll. Delivering it from the title's main thread made every result depend on
// that thread's timing: the pacing counters starved whenever it was busy, and the frame loop then worked or not
// from run to run.
//
// An `XThread` subclass with `Execute()` overridden is that shape. `Create()` allocates a guest stack, the TLS
// block, the thread state and a KPCR, so the thread is a real guest thread - `ThreadState` is bound and the
// dispatcher works - while the body is host code.
//
// Two things were learned the hard way and are load-bearing here:
//
// * An interrupt is dispatched through `FunctionDispatcher::ExecuteInterrupt`, not as a plain guest call. That
//   entry holds the global critical region for the duration and zeroes the TLS pointer, because games check TLS
//   and early-exit routines under interrupts - this title's handler does. With it, delivery ran 146 consecutive
//   seconds where a plain call parked the thread after nine ticks.
// * The **queued present callbacks are not delivered here at all.** `sub_823975B8` is not an interrupt routine:
//   run through `ExecuteInterrupt` it faults at `+0x24` three million times (TLS zeroed), and run as a plain call
//   from this thread it parks. They run synchronously inside `sub_823B61C0` on the thread that queued them,
//   which has the TLS and device context they expect. That also keeps the hook to one entry path at a time,
//   since the direct path runs on the title's own thread too.
//
// Counters are left to the guest: the handler calls the vblank consumer `sub_82397570`, which is what advances
// `0x82970A00` / `0x82970A08` on hardware. Nothing here writes them, so each counter has exactly one writer.
#pragma once

#include <atomic>
#include <mutex>
#include <chrono>
#include <cstdint>
#include <thread>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/thread_state.h>

#include "frame_lock_wait.h"
#include <rex/system/xthread.h>

#include "device_idle_signal.h"
#include "irql_gate.h"
#include "device_bind_sync.h"
#include "render_pass_manager.h"
#include "ring_registration.h"
#include "native_presenter_lifetime.h"

namespace thps::interrupt_dpc {

REXCVAR_DEFINE_BOOL(guest_native_interrupt_dpc, true, "Guest",
                    "Deliver the graphics interrupt from a dedicated guest thread at the refresh rate, as the "
                    "command processor's DPC did.");

REXCVAR_DEFINE_UINT32(guest_vblank_pass_defer, 1, "Guest",
                      "A vblank tick that falls inside the render pass waits for the pass to end (bounded to the tick's own period) instead of "
                      "being dropped (investigation-9: under guest_frame_lock_catch_up a walk often crosses a tick, the counter loses it and the "
                      "lock waits a whole extra vblank). 0 drops (as before), 1 defers, 2 counts the ticks that would be deferred, 3 defers "
                      "up to four periods, so a walk longer than a period delivers its ticks late instead of dropping the first "
                      "(late-ticks-census-2026-10-30.md)");

REXCVAR_DEFINE_BOOL(guest_vblank_consumer_once, true, "Guest",
                    "Advance the vblank counter once a tick: the DPC calls the vblank consumer sub_82397570 itself only when the title's "
                    "interrupt handler did not (cutscene-speed-2026-11-22.md). Since the upstream port's GPU MMIO recipient raises the "
                    "interrupt-status bit, the handler calls the consumer it registered at user_data+15120 every tick, and the DPC's own "
                    "call made 0x82970A08 count 120 a second: in-level cutscenes (time = counter / 60) played at 2x against their audio.");

// `REXCVAR_GET` cannot name a cvar through a namespace, so the switch is read here, inside it.
inline bool Enabled() { return REXCVAR_GET(guest_native_interrupt_dpc); }
inline bool ConsumerOnce() { return REXCVAR_GET(guest_vblank_consumer_once); }
inline std::uint32_t PassDefer() { return REXCVAR_GET(guest_vblank_pass_defer); }

inline std::atomic<std::uint32_t> g_callback{0};
inline std::atomic<std::uint32_t> g_user_data{0};
inline std::atomic<bool> g_running{false};
inline std::atomic<std::uint32_t> g_delivered{0};
inline std::atomic<std::uint64_t> g_unbound_skips{0};
inline std::atomic<std::uint64_t> g_pass_skips{0};
// guest_vblank_consumer_once: ticks whose counter the handler advanced, and ticks the DPC advanced itself.
inline std::atomic<std::uint64_t> g_consumer_by_handler{0};
inline std::atomic<std::uint64_t> g_consumer_direct{0};
// guest_vblank_pass_defer: ticks that found the pass running and waited for it (1) or would have (2), and the time waited (1).
inline std::atomic<std::uint64_t> g_pass_deferred{0};
inline std::atomic<std::uint64_t> g_pass_defer_ns{0};
// Set by the device poll (`sub_823BF8B0`) when it reports nothing outstanding, i.e. when the guest is between
// device operations. The delivery thread only delivers while this is fresh, which is the scheduling answer to the
// race: an interrupt cannot enter a structure the guest is holding if it is not delivered during guest work.
// Defined where `REXCVAR_GET` can name it; this header is included from more than one translation unit.
bool IdleGateEnabled();
inline rex::system::XThread* g_thread = nullptr;

// Set when the one-shot display-init block has run (its unique callee `sub_8234DFF8` is the witness). Delivery
// starts only after this: on the 360 the interrupt is registered and delivered after device init, never during
// it, and starting earlier races the block that arms the render gate.
inline std::atomic<bool> g_device_initialised{false};
inline void NoteDeviceInitialised() { g_device_initialised.store(true, std::memory_order_release); }
inline bool DeviceInitialised() { return g_device_initialised.load(std::memory_order_acquire); }

inline void SetCallback(std::uint32_t callback, std::uint32_t user_data) {
  g_callback.store(callback, std::memory_order_release);
  g_user_data.store(user_data, std::memory_order_release);
}

// The handler's own spinlock, and who holds it.
//
// `sub_823B4E38` takes `KeAcquireSpinLockAtRaisedIrql(user_data + 10776)` before touching the device block, and an
// `X_KSPINLOCK` is a single big-endian owner word (the owner's PCR address, zero when free). Dispatching while
// that lock is held puts delivery into a spin on a lock a guest thread owns - the deadlock that the IRQL gate was
// supposed to make impossible. Reading the lock directly is the precise condition: anyone holding it is inside the
// section delivery must not enter, whether or not their raise was counted.
inline std::uint32_t ReadGuestU32(std::uint32_t address) {
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
  if (memory == nullptr) return 0;
  const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
  if (p == nullptr) return 0;
  return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
         std::uint32_t(p[3]);
}

inline constexpr std::uint32_t kHandlerSpinLockOffset = 10776u;

// Read a 64-bit guest counter through the runtime's memory - the same view the guest uses.
inline std::uint64_t ReadGuestU64(std::uint32_t address) {
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
  if (memory == nullptr) return 0;
  const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
  if (p == nullptr) return 0;
  std::uint64_t value = 0;
  for (int i = 0; i < 8; ++i) value = (value << 8) | p[i];
  return value;
}

// Dispatch as an interrupt, not as an ordinary guest call - see the header comment.
inline bool DispatchInterrupt(std::uint32_t address, const std::uint64_t* args, std::size_t count) {
  auto* runtime = rex::Runtime::instance();
  auto* dispatcher = runtime != nullptr ? runtime->function_dispatcher() : nullptr;
  auto* thread_state = rex::runtime::ThreadState::Get();
  if (dispatcher == nullptr || thread_state == nullptr) return false;
  std::uint64_t local[5] = {0, 0, 0, 0, 0};
  for (std::size_t i = 0; i < count && i < 5; ++i) local[i] = args[i];
  const std::uint64_t result = dispatcher->ExecuteInterrupt(thread_state, address, local, count);
  return result != 0xDEADBABEull;
}

// The delivery loop: one tick a vertical blank until g_running clears. Runs on the delivery thread with its thread
// state bound (both SDK generations, below).
inline void DeliveryLoop();

#if defined(THPS_P8_SDK_UPSTREAM)
// Upstream: a KernelThread with a host function is exactly this shape - Create allocates the guest stack, TLS, PCR and
// thread state for it like any guest thread, Execute binds the state and then runs the function instead of guest code
// (kernel_thread.cpp). The thread registry owns it; nothing here deletes it.
inline void Start() {
  if (!Enabled()) return;
  if (g_running.exchange(true, std::memory_order_acq_rel)) return;
  auto* runtime = rex::Runtime::instance();
  if (runtime == nullptr) {
    REXLOG_ERROR("interrupt dpc: no title runtime; delivery thread not started");
    g_running.store(false, std::memory_order_release);
    return;
  }
  // 256 KB: enough guest stack for the interrupt handler this thread invokes.
  auto thread = std::make_unique<rex::kernel::KernelThread>(runtime->title(), 0x40000u, /*creation_flags=*/0u, [] {
    REXLOG_INFO("interrupt dpc: delivery thread registered with the kernel");
    // The delivery thread is already at dispatch IRQL while it runs the handler, so it is excluded from the
    // gate's counter; otherwise the handler's own spinlock use would deadlock against itself.
    thps::irql_gate::NoteDeliveryThread();
    DeliveryLoop();
    return 0;
  });
  g_thread = static_cast<rex::system::XThread*>(thread.get());
  const auto handle = runtime->title().GetThreadRegistry().Launch(std::move(thread));
  if (!handle) {
    REXLOG_ERROR("interrupt dpc: delivery thread creation failed ({})", handle.error().GetDescription());
    g_thread = nullptr;
    g_running.store(false, std::memory_order_release);
    return;
  }
  REXLOG_INFO("interrupt dpc: delivery thread started");
}
#else
class DeliveryThread final : public rex::system::XThread {
 public:
  DeliveryThread(rex::system::KernelState* kernel_state, std::uint32_t stack_size)
      : XThread(kernel_state, stack_size, /*xapi_thread_startup=*/0, /*start_address=*/0,
                /*start_context=*/0, /*creation_flags=*/0, /*guest_thread=*/true) {}

  void Execute() override;
};

inline void Start() {
  if (!Enabled()) return;
  if (g_running.exchange(true, std::memory_order_acq_rel)) return;
  auto* runtime = rex::Runtime::instance();
  if (runtime == nullptr || runtime->kernel_state() == nullptr) {
    REXLOG_ERROR("interrupt dpc: no runtime kernel state; delivery thread not started");
    g_running.store(false, std::memory_order_release);
    return;
  }
  // 256 KB: enough guest stack for the interrupt handler this thread invokes.
  g_thread = new DeliveryThread(runtime->kernel_state(), 0x40000u);
  const auto status = g_thread->Create();
  if (status != 0) {
    REXLOG_ERROR("interrupt dpc: delivery thread creation failed ({:08X})", status);
    delete g_thread;
    g_thread = nullptr;
    g_running.store(false, std::memory_order_release);
    return;
  }
  REXLOG_INFO("interrupt dpc: delivery thread started");
}

inline void DeliveryThread::Execute() {
  // The base `Execute()` registers the thread with the kernel before running guest code, and that registration
  // binds the thread state the dispatcher needs. Overriding `Execute()` skips it, so it is done here first.
  if (auto* runtime = rex::Runtime::instance(); runtime != nullptr) {
    if (auto* kernel_state = runtime->kernel_state(); kernel_state != nullptr) {
      kernel_state->OnThreadExecute(this);
      REXLOG_INFO("interrupt dpc: delivery thread registered with the kernel");
      // The delivery thread is already at dispatch IRQL while it runs the handler, so it is excluded from the
      // gate's counter; otherwise the handler's own spinlock use would deadlock against itself.
      thps::irql_gate::NoteDeliveryThread();
    }
  }
  DeliveryLoop();
}
#endif

inline void DeliveryLoop() {
  using clock = std::chrono::steady_clock;
  auto next = clock::now();
  std::uint32_t ticks = 0;
  while (g_running.load(std::memory_order_relaxed)) {
#if defined(THPS_P8_SDK_UPSTREAM)
    // Upstream stops a terminating title by asking each of its threads to stop and then waits for them
    // (TitleState::DestroySubsystems); a host-function thread must leave on its own. Without this the loop ticked on
    // after the title ended and shutdown waited on it forever (vv621up-1: "Thread 00000015 'XThread374616C0' still
    // running after 2000 ms" every 1.7 s until the run was killed). The fork's TerminateTitle did not wait for it.
    if (rex::kernel::KernelThread::IsStopPending()) {
      g_running.store(false, std::memory_order_release);
      break;
    }
#endif
    // native_vblank_display_lock (window-stalls-2026-10-30.md): the presenter's bounded slew toward the display's flips; 0 when off.
    next += thps::frame_lock::kVblankPeriod + std::chrono::microseconds(thps::native_presenter::TakeDisplayLockCorrectionUs());
    std::this_thread::sleep_until(next);

    const std::uint32_t callback = g_callback.load(std::memory_order_acquire);
    const std::uint32_t user_data = g_user_data.load(std::memory_order_acquire);

    // Idle gate: skip this tick unless the guest reported an idle device since the last tick.
    if (IdleGateEnabled()) {
      static std::uint32_t last_seen = 0;
      const std::uint32_t generation = thps::device_idle::Snapshot();
      if (generation == last_seen) {
        continue;
      }
      last_seen = generation;
    }

    // Never dispatch while the handler's own spinlock is held: it would spin on a guest-owned lock.
    if (callback != 0) {
      const std::uint32_t owner = ReadGuestU32(user_data + kHandlerSpinLockOffset);
      if (owner != 0) {
        static std::atomic<std::uint32_t> logged{0};
        const std::uint32_t n = logged.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 6 || n % 600 == 0) {
          REXLOG_INFO("interrupt dpc: handler lock held by PCR {:08X} - deferring delivery ({})", owner, n);
        }
        continue;
      }
    }

    // Do not deliver into a torn-down device.
    //
    // `sub_823B9770` stores its device argument into `user_data+12184` unconditionally - and it handles a zero
    // argument explicitly, so zero means "no device bound". `sub_823BB010` then reads that word and dereferences
    // `*(device+36)` with no null check, which is the `read of guest 0x24` that kills a run at frame 66-149.
    // Hardware does not keep raising a graphics interrupt into a device the title has unbound; this thread
    // otherwise does, because it is the vertical blank and knows nothing about the bind state. Skipping the tick is
    // therefore faithful rather than a workaround: no guest body is skipped, the interrupt simply is not raised
    // while the guest says there is nothing to raise it for.
    {
      const std::uint32_t bind = thps::ring::ReadGuest32(user_data + 12184u);
      if (bind == 0) {
        g_unbound_skips.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
    }

    // guest_vblank_pass_defer: a tick that lands inside the render pass waits for the pass to end, holding neither the
    // dispatch scope nor the bind lock, so it is delivered late instead of lost. The wait is bounded to the tick's own
    // period (1 ms short of the next tick); past it the tick is dropped as before. Mode 3 waits up to four periods: the
    // ticks the pass held back are then delivered back to back when it leaves (the loop's next sleep_until has already
    // passed), so the counter keeps real time. The check below still refuses a delivery inside the pass.
    if (const std::uint32_t defer = PassDefer(); defer != 0u && thps::render_workload::InPass()) {
      g_pass_deferred.fetch_add(1, std::memory_order_relaxed);
      if (defer == 1u || defer == 3u) {
        const auto start = clock::now();
        const auto bound = defer == 1u ? next + thps::frame_lock::kVblankPeriod - std::chrono::milliseconds(1)
                                       : next + 4 * thps::frame_lock::kVblankPeriod;
        while (thps::render_workload::InPass() && clock::now() < bound)
          std::this_thread::sleep_for(std::chrono::microseconds(100));
        g_pass_defer_ns.fetch_add(std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - start).count()),
                                  std::memory_order_relaxed);
      }
      if (const std::uint64_t n = g_pass_deferred.load(std::memory_order_relaxed); n % 600u == 0u)
        REXLOG_INFO("interrupt dpc: pass defer mode {}: deferred={} dropped={} waited_ms={:.1f}", defer, n,
                    g_pass_skips.load(std::memory_order_relaxed), double(g_pass_defer_ns.load(std::memory_order_relaxed)) / 1.0e6);
    }

    // Wait for the guest to leave any dispatch-IRQL section, then dispatch while nobody can enter one.
    thps::irql_gate::DispatchScope dispatch_scope;

    // An interrupt must not overlap the guest changing its device binding - see device_bind_sync.h. The bind hook
    // takes this mutex across its store, so a delivery either completes before the unbind or does not start.
    std::unique_lock bind_lock(thps::device_bind::Mutex());

    // Nor may it run in the middle of the render pass. The pass snapshots its job list into a stack array at entry
    // and iterates it afterwards, so a retirement taking the interrupt path between snapshot and iteration leaves the
    // pass walking freed memory - the `0x80808080` node behind fault A. Hardware does not deliver a graphics
    // interrupt inside the pass. Skipping the tick skips no guest body: the interrupt simply arrives later.
    if (thps::render_workload::InPass()) {
      g_pass_skips.fetch_add(1, std::memory_order_relaxed);
      continue;
    }

    // The interrupt, with the values the title registered. Source 0 is the normal vblank interrupt.
    // guest_vblank_consumer_once: the handler may call the vblank consumer itself (it does on the upstream SDK: the MMIO recipient
    // raises the status bit), so the counter is read around it and the DPC's own call below is made only if it did not move.
    const bool consumer_once = ConsumerOnce();
    std::uint64_t counter_before = 0;
    if (consumer_once && callback != 0) {
      thps::frame_lock::NoteTickStart();   // the stamp precedes whichever call advances the counter
      counter_before = ReadGuestU64(0x82970A08u);
    }
    if (callback != 0) {
      const std::uint64_t args[2] = {0ull, user_data};
      if (DispatchInterrupt(callback, args, 2)) {
        const std::uint32_t n = g_delivered.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n == 1 || n % 600 == 0) {
          REXLOG_INFO("interrupt dpc: delivered interrupt {} (callback {:08X})", n, callback);
        }
      }
    }

    // The vblank consumer, every tick - the guest's own function, so the guest owns the counter writes.
    //
    // The handler only signals this consumer when its pending count reaches zero, which happens once, so relying
    // on the handler alone leaves the frame counters static and the present path's pacing wait parked. On
    // hardware a vertical blank is what advances them, and this thread is the vertical blank.
    if (callback != 0) {
      if (!consumer_once) {
        thps::frame_lock::NoteTickStart();   // the due time of the next tick and the lock's wake lag (guest_frame_lock_spin_us)
        (void)DispatchInterrupt(0x82397570u, nullptr, 0);
      } else if (ReadGuestU64(0x82970A08u) == counter_before) {
        (void)DispatchInterrupt(0x82397570u, nullptr, 0);
        g_consumer_direct.fetch_add(1, std::memory_order_relaxed);
      } else {
        g_consumer_by_handler.fetch_add(1, std::memory_order_relaxed);
      }
      if (consumer_once) {
        if (const std::uint64_t n = g_consumer_by_handler.load(std::memory_order_relaxed) + g_consumer_direct.load(std::memory_order_relaxed);
            n == 1 || n % 3600 == 0)
          REXLOG_INFO("interrupt dpc: vblank consumer once a tick: {} ticks counted by the title's handler, {} by the DPC",
                      g_consumer_by_handler.load(std::memory_order_relaxed), g_consumer_direct.load(std::memory_order_relaxed));
      }
      // The frame-rate lock waits on the counter that consumer advances (frame_lock_wait.h).
      thps::frame_lock::g_ticking.store(true, std::memory_order_release);
      thps::frame_lock::NotifyVblank();
    }

    // One summary line per second: the ground truth a log cap cannot hide. The title's own state diagnostics can
    // write hundreds of megabytes when the loop iterates, and the runner kills the run at its cap - which reads
    // like a stall, because the presenter only logs frames 1-5 and then every 300th.
#ifdef THPS_TITLE_STATE_DIAGNOSTICS
    // Evidence only: the once-a-second summary and the counter probe. The delivery above does not depend on it.
    if (++ticks % 60 == 0) {
      auto* memory = rex::Runtime::instance() != nullptr ? rex::Runtime::instance()->memory() : nullptr;
      const auto read8 = [&](std::uint32_t address) -> unsigned {
        if (memory == nullptr) return 0;
        const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
        return p == nullptr ? 0u : unsigned(p[0]);
      };
      const auto read32 = [&](std::uint32_t address) -> std::uint32_t {
        if (memory == nullptr) return 0;
        const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
        if (p == nullptr) return 0;
        return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
               std::uint32_t(p[3]);
      };
      // Diagnostic (measurement only): the counters the two present-path waits compare, once a second. The swap
      // wait is `*(u64)0x82970A10 < *(u32)0x82779C04`; the frame-rate lock is `sub_82397698() < *(u64)0x82779BF8`
      // (the accessor reads 0x82970A08); 0x827EFFF4 is the frame-completion flag.
      {
        const auto read64 = [&](std::uint32_t address) -> std::uint64_t {
          if (memory == nullptr) return 0;
          const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
          if (p == nullptr) return 0;
          std::uint64_t value = 0;
          for (int i = 0; i < 8; ++i) value = (value << 8) | p[i];
          return value;
        };
        REXLOG_INFO("zero-emu probe: tick={} a00={:016X} a08={:016X} bf8={:016X} a10={:016X} c04={:08X} flag={:08X} callback={:08X}",
                    ticks, read64(0x82970A00u), read64(0x82970A08u), read64(0x82779BF8u), read64(0x82970A10u),
                    read32(0x82779C04u), read32(0x827EFFF4u), callback);
      }
      thps::irql_gate::Report();
      // The "PM4 = 0" gate as a number rather than an argument: with no command processor the ring write
      // pointer cannot advance, and any advance is a real PM4 write.
      thps::ring::Sample();
      const auto& ring_progress = thps::ring::Ledger();
      REXLOG_INFO("tick summary: frames={} gate={} latch={} block_ran={} delivered={} vblank={} frames_ctr={} "
                  "present={}",
                  thps::native_presenter::PresentedFrames(), read8(0x827F0000u), read32(0x82779C10u),
                  DeviceInitialised() ? 1 : 0, g_delivered.load(std::memory_order_relaxed),
                  ReadGuestU64(0x82970A00u), ReadGuestU64(0x82970A08u), ReadGuestU64(0x82970A10u));
      REXLOG_INFO("pass summary: max_nodes={} over_bound={} skips={}", thps::render_workload::MaxPassNodes(),
                  thps::render_workload::PassesOverBound(), g_pass_skips.load(std::memory_order_relaxed));
      REXLOG_INFO("ring summary: base={:08X} write_back={:08X} advances={} dwords={} max_step={}",
                  thps::ring::Instance().base.load(std::memory_order_relaxed),
                  thps::ring::Instance().write_back.load(std::memory_order_relaxed), ring_progress.advances,
                  ring_progress.total_dwords, ring_progress.max_step);
    }
#endif
  }
  // No more ticks: a frame-rate lock waiting on one goes back to polling (frame_lock_wait.h).
  thps::frame_lock::g_ticking.store(false, std::memory_order_release);
  thps::frame_lock::NotifyVblank();
  REXLOG_INFO("interrupt dpc: delivery thread exiting");
}

}  // namespace thps::interrupt_dpc
