#pragma once

// Core guest hooks of the native runtime. native_runtime_core.cpp is compiled into BOTH the player build and the
// diagnostics build.
//
// What lives there changes guest behaviour or feeds the native frame: the graphics-interrupt registration and its
// status register, the DPC delivery thread's start, queued present, the render gate, the render-job arena, the UI
// text path and the guest clear colour. Evidence (census, probes, logs, captures) stays in
// title_state_link_override.cpp, which only the diagnostics build compiles. The diagnostics build reaches that
// evidence from the core hooks through the observers below, and only with THPS_TITLE_STATE_DIAGNOSTICS defined.
// An observer logs, counts or reads; it never calls the original and never changes guest state.

#include <atomic>
#include <cstdint>

#include <rex/ppc.h>

namespace thps::native_runtime {

// What the title registered with VdSetGraphicsInterruptCallback: the callback and its user_data word.
struct GraphicsInterruptRegistration {
  std::atomic<std::uint32_t> callback{0};
  std::atomic<std::uint32_t> user_data{0};
};
inline GraphicsInterruptRegistration g_graphics_interrupt;

// The interrupt-status register the title's graphics handler tests.
inline constexpr std::uint32_t kGraphicsInterruptStatus = 0x7FD06544u;

// Set while the legacy host-timer source runs. The DPC delivery thread is the default source and does not set it.
inline std::atomic<bool> g_vblank_running{false};

// Registers the interrupt-status register with the MMIO handler, once.
void RegisterGraphicsInterruptStatus();
#if defined(THPS_P8_SDK_UPSTREAM)
// Upstream SDK: attach / detach the game's GPU MMIO recipient (gpu_mmio_recipient.h). Attach is idempotent.
void AttachGpuMmio();
void DetachGpuMmio();
// The app reports whether the SDK started a graphics driver (OnInit, after the modules initialise). Without one the
// game's recipient replaces the driverless graphics system's null-graphics recipient on the GPU block.
void NoteGraphicsDriver(bool present);
#endif

// Whether the DPC delivery thread is the interrupt source (guest_native_interrupt_dpc).
bool DeliveryThreadEnabled();

// The guest's render worker (the walk and the render body), marked at each render body (sub_8234E200). guest_job_wait_block keeps its job
// waits spinning: they are on the frame's critical path.
inline thread_local bool t_render_worker = false;

// native_walk_core: a thread that starts after the render worker was pinned (and may have inherited its one-CPU affinity) moves itself to the
// CPUs the walk's core and its siblings leave. A no-op when the option is off or the pin has not happened.
void AvoidWalkCore();
// The renderer's helper threads' start hook (RenderSession::helper_thread_start_setting): AvoidWalkCore, and with
// native_presenter_core_sched=2 a pass helper joins the presenter's core-scheduling cookie.
void HelperThreadStart();
// native_presenter_core_sched: called by the presenter thread after each present; gives it its core-scheduling cookie once.
void PresenterCoreSchedOnce();
// Whether native_walk_core has pinned the render worker to its own core (no other thread of the process runs on that core or its SMT
// siblings). native_stream_wait_spin spins only then: the core is the render worker's alone, so a spin takes nothing from another thread.
bool WalkPinned();
// native_background_nice: a thread with no frame deadline (the record recycler, the scene discarder) calls this on start: SCHED_BATCH at
// that nice, so the guest's main thread and job workers win the CPUs it shares with them. A no-op at 0.
void BackgroundThread();
// native_recycle_walk_gate: the render worker marks its walk (true from the previous body's end, false at this body's start); the record
// recycler calls WaitWalkIdle between chunks and waits while the walk is walking, unless more than the gate's count of batches are queued
// (`backlog`) or the wait has lasted 25 ms. A no-op when the gate is 0 or the walk is not pinned.
void NoteWalkPhase(bool walking);
void WaitWalkIdle(std::uint32_t backlog);

#ifdef THPS_TITLE_STATE_DIAGNOSTICS
// Observers, defined in title_state_link_override.cpp.
void ObserveGraphicsRegistrationBefore(PPCContext& ctx, std::uint8_t* base);  // MMIO census, before the status register
void ObserveGraphicsRegistrationAfter(PPCContext& ctx, std::uint8_t* base);   // legacy host-timer source (for comparison)
void ObserveGateBlockBefore(PPCContext& ctx, std::uint8_t* base);
void ObserveGateBlockAfter(PPCContext& ctx, std::uint8_t* base);
void ObserveTextFlush(PPCContext& ctx, std::uint8_t* base, std::uint32_t face, std::uint32_t chain,
                      std::uint32_t sheet);
void ObserveUiUp(PPCContext& ctx, std::uint8_t* base);
void ObserveResolveClear(PPCContext& ctx, std::uint8_t* base);
#endif

}  // namespace thps::native_runtime
