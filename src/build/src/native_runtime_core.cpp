// Core guest hooks of the native runtime. See native_runtime_core.h for what belongs here and why this unit is
// compiled into the player build as well as the diagnostics build.

#include "native_runtime_core.h"
#include "thps_p8_pch.h"
#include "render_walk_state.h"   // REX_LOAD_U32 / REX_STORE_U32 for the 82359E88 guard
#include "flight_recorder.h"
#include "retire_block.h"
#include "native_tail_timing.h"
#include "draw_caller_census.h"
#include "engine_mesh_verify.h"
#include "async_measure_io.h"

#include <format>
#include <dirent.h>
#if defined(__linux__)
#include <linux/futex.h>
#endif
#include <fcntl.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <mutex>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/graphics/graphics_system.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/memory.h>
#include <rex/ppc.h>
#include <rex/runtime.h>
#if defined(THPS_P8_SDK_UPSTREAM)
#include <rex/kernel/xboxkrnl.h>
#include <rex/ppc/mmio.h>
#include "gpu_mmio_recipient.h"
#else
#include <rex/system/mmio_handler.h>
#endif

#include "guest_clear_color.h"
#include "menu_draw_census.h"
#include "native_rt_census.h"
#include "native_scene_draw.h"
#include "native_renderer/renderer.h"
#include "interrupt_dpc.h"
#include "job_arena.h"
#include "queued_present_fifo.h"
#include "ui_batch_snapshot.h"
#include "ui_texture_object.h"

// ---------------------------------------------------------------- configuration (each cvar defined once)

namespace thps::irql_gate {
REXCVAR_DEFINE_BOOL(guest_native_irql_gate, false, "Guest",
                    "Defer interrupt delivery while any guest thread is at dispatch IRQL, so a delivery cannot "
                    "enter a structure a guest section is protecting.");
}  // namespace thps::irql_gate

REXCVAR_DEFINE_BOOL(guest_native_idle_gated_delivery, false, "Guest",
                    "Deliver only while the guest is polling an idle device, so an interrupt cannot enter a "
                    "structure the guest is working on.");

namespace thps::interrupt_dpc {
bool IdleGateEnabled() { return REXCVAR_GET(guest_native_idle_gated_delivery); }
}  // namespace thps::interrupt_dpc

REXCVAR_DEFINE_BOOL(guest_native_render_gate_arm, false, "Guest",
                    "Arm the render gate at 0x827F0000 before the render thread's body, since with no GPU "
                    "the frame is complete. Test of whether that gate is what stops rendering.");

REXCVAR_DEFINE_BOOL(guest_native_queued_present, false, "Guest",
                    "Run the present callback that sub_823B61C0 queues, the way the GPU would when it "
                    "reached that point in the ring. Without a GPU the queue is never drained.");

REXCVAR_DEFINE_BOOL(guest_native_job_arena, true, "Guest",
                    "Allocate render jobs (312 bytes) from the system heap instead of the shared pool, so vertex "
                    "buffers from that pool cannot overwrite a job the render list still walks.");

// The 2D rect-list panels drawn through the UI batch path. Off by default: a panel sampling an 8888 sheet stalls the
// presenter after its first upload, so the path is opt-in until that is
// fixed.
// The user-pointer quads that are scene content, not UI: a four-vertex triangle strip into RT0 (primitive 6, count 4). The Bink movie frame is one
// (vs=226DF0E42B9B86CD with the YCrCb pixel programs 1BEE3C3A96D0A59B / 8793138ADBB66987, 1040x584): Bink decodes on the guest CPU and
// draws its planes through this quad, which no native path took, so every FMV - the intro, the menu's background movie - was black.
REXCVAR_DEFINE_BOOL(native_scene_user_pointer, true, "Native",
                    "Record DrawPrimitiveUP triangle-strip quads into RT0 (the Bink movie frame) as scene draws. The call's own stream binding is "
                    "taken after it returns, as for DrawPrimitive.");
REXCVAR_DEFINE_BOOL(native_ripple_quads, true, "Native",
                    "Record the water ripple pass's DrawPrimitiveUP quad lists (sub_82331008: one camera-facing sprite per live ripple, materials "
                    "sys_ripple3 / sys_fastripple) as scene draws into the ripple target, as the console draws them, instead of UI batches. The water "
                    "surfaces sample the resolved target at fetch 12: the wake and the idle rings (issue #22).");
REXCVAR_DEFINE_BOOL(native_rect_panels, false, "Native",
                    "Draw the title's rect-list panels (DrawPrimitiveUP, primitive 8, three vertices, stride 24) through the UI batch "
                    "path, sampling their 8888 sheets. Opt-in: the 8888 upload stalls the presenter.");

namespace thps::native_runtime {

namespace {

#if !defined(THPS_P8_SDK_UPSTREAM)
// Bit 0 is asserted while either delivery path runs. Tying this to the legacy host tick alone was a bug: with the
// delivery thread owning interrupts, g_vblank_running is false, so the register read back zero and the handler took
// its early-exit branch.
std::uint32_t ReadGraphicsInterruptStatus(void*, void*, std::uint32_t address) {
  static std::atomic<std::uint32_t> reads{0};
  const std::uint32_t n = reads.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n == 1 || n % 2000 == 0) {
    REXLOG_INFO("graphics interrupt: interrupt-status register read {} times (addr={:08X}, asserting "
                "bit 0 = {})", n, address, g_vblank_running.load(std::memory_order_relaxed) ? 1 : 0);
  }
  const bool delivering = g_vblank_running.load(std::memory_order_relaxed) || thps::interrupt_dpc::Enabled();
  return delivering ? 1u : 0u;
}

void WriteGraphicsInterruptStatus(void*, void*, std::uint32_t, std::uint32_t) {
  // Acknowledging or masking the interrupt has no native effect yet; the source asserts it each tick.
}
#endif

}  // namespace

#if defined(THPS_P8_SDK_UPSTREAM)
namespace {
// The GPU MMIO recipient (gpu_mmio_recipient.h has the register table and why). Reads run on guest threads,
// including the DPC delivery thread inside the title's interrupt handler: lock-free, no allocation after the
// first read of each register.
std::atomic<std::uint64_t> g_gpu_mmio_reads{0};
std::atomic<std::uint64_t> g_gpu_mmio_writes{0};
std::atomic<std::uint32_t> g_gpu_mmio_status_reads{0};

thps::gpu_mmio::Inputs GpuMmioInputs() {
  static const auto mode = [] {
    rex::kernel::X_VIDEO_MODE video{};
    rex::kernel::xboxkrnl::VdQueryVideoMode(&video);
    return std::pair<std::uint32_t, std::uint32_t>(video.display_width, video.display_height);
  }();
  thps::gpu_mmio::Inputs in;
  in.delivering = g_vblank_running.load(std::memory_order_relaxed) || thps::interrupt_dpc::Enabled();
  in.display_width = mode.first;
  in.display_height = mode.second;
  return in;
}

void NoteGpuMmioFirst(std::uint32_t address, bool write, std::uint32_t value) {
  // One line per distinct register and direction (at most 64 + 64), so a run names every register it touched.
  static std::array<std::atomic<std::uint32_t>, 128> seen{};
  const std::uint32_t key = (thps::gpu_mmio::RegisterIndex(address) << 1) | (write ? 1u : 0u);
  for (auto& slot : seen) {
    std::uint32_t current = slot.load(std::memory_order_acquire);
    if (current == key + 1u) return;
    if (current == 0u && slot.compare_exchange_strong(current, key + 1u, std::memory_order_acq_rel)) {
      REXLOG_INFO("gpu mmio: first {} of register {:04X} (addr={:08X}) {}={:08X}", write ? "write" : "read",
                  thps::gpu_mmio::RegisterIndex(address), address, write ? "value" : "answer", value);
      return;
    }
    if (current == key + 1u) return;
  }
}

std::uint32_t ReadGpuMmio(void*, std::uint32_t address) {
  const auto in = GpuMmioInputs();
  const std::uint32_t value = thps::gpu_mmio::ReadRegister(address, in);
  g_gpu_mmio_reads.fetch_add(1, std::memory_order_relaxed);
  NoteGpuMmioFirst(address, false, value);
  if (address == thps::gpu_mmio::kInterruptStatus) {
    // The same cadence and wording as the fork's ReadGraphicsInterruptStatus, so a run log shows the handler's
    // status read being served (the fork's never was: the title reads 7FC86544, the fork registered 7FD06544).
    const std::uint32_t n = g_gpu_mmio_status_reads.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 1 || n % 2000 == 0) {
      REXLOG_INFO("graphics interrupt: interrupt-status register read {} times (addr={:08X}, asserting bit 0 = {})",
                  n, address, value & 1u);
    }
  }
  return value;
}

void WriteGpuMmio(void*, std::uint32_t address, std::uint32_t value) {
  // Dropped, as the fork with no GPU plugin dropped them (CP_RB_WPTR, the display surface and two CP registers).
  g_gpu_mmio_writes.fetch_add(1, std::memory_order_relaxed);
  NoteGpuMmioFirst(address, true, value);
}

int g_gpu_mmio_context = 0;  // the recipient's identity for DetachMMIO
}  // namespace

REXCVAR_DEFINE_UINT32(native_gpu_mmio, 1, "Guest",
                      "Upstream SDK only: 1 attaches the game's GPU MMIO recipient (gpu_mmio_recipient.h: the interrupt "
                      "status asserted while vblank delivery runs, V_COUNTER and the viewport size from the video mode, "
                      "writes dropped); 0 leaves the block to the null recipient (every GPU register reads 0, writes "
                      "dropped).");

namespace {
// Set by the app once the SDK's modules have initialised (OnInit): whether a graphics driver runs. The rexgpu module
// is always loaded upstream (the app refuses to start without its graphics system), but with the product's
// requirements (graphics family none, gpu.driver=none) it creates no driver: its GraphicsSystem then still attaches
// itself to the GPU block as a "null graphics" recipient (fixed register answers, CP_RB_WPTR written back to the
// title's read-pointer address). That is not a driver, and the game's recipient replaces it.
std::atomic<bool> g_graphics_driver{false};
}  // namespace

void NoteGraphicsDriver(bool present) { g_graphics_driver.store(present, std::memory_order_release); }

void AttachGpuMmio() {
  static std::atomic<bool> attached{false};
  if (attached.exchange(true, std::memory_order_acq_rel)) return;
  const rex::ppc::MMIORecipient current =
      rex::ppc::detail::mmio_slots[static_cast<std::size_t>(rex::ppc::MMIOBlock::kGPU)];
  // A graphics driver serves the block (an emulated reference run): never take it over.
  if (g_graphics_driver.load(std::memory_order_acquire)) {
    REXLOG_INFO("gpu mmio: a graphics driver serves the GPU block; the game's recipient is not attached");
    return;
  }
  if (REXCVAR_GET(native_gpu_mmio) == 0u) {
    // The comparison setting: the null recipient (every read 0, writes dropped), not the SDK's null-graphics answers.
    if (current.context != nullptr) rex::ppc::DetachMMIO(rex::ppc::MMIOBlock::kGPU, current.context);
    REXLOG_WARN("gpu mmio: native_gpu_mmio=0 - no graphics driver; the GPU block has the null recipient (every read 0)");
    return;
  }
  rex::ppc::AttachMMIO(rex::ppc::MMIOBlock::kGPU,
                       rex::ppc::MMIORecipient{&g_gpu_mmio_context, &ReadGpuMmio, &WriteGpuMmio});
  REXLOG_INFO("gpu mmio: no graphics driver; GPU MMIO recipient attached - the game's recipient serves the GPU block "
              "{:08X} (interrupt status {:08X}, V_COUNTER {:08X}, viewport {:08X}; the fork registered {:08X}, which the "
              "title never reads){}",
              thps::gpu_mmio::kGpuBlockBase, thps::gpu_mmio::kInterruptStatus, thps::gpu_mmio::kVCounter,
              thps::gpu_mmio::kViewportSize, thps::gpu_mmio::kForkRegisteredStatus,
              current.context != nullptr ? "; replaced the SDK's driverless null-graphics recipient" : "");
}

void DetachGpuMmio() { rex::ppc::DetachMMIO(rex::ppc::MMIOBlock::kGPU, &g_gpu_mmio_context); }
#endif

void RegisterGraphicsInterruptStatus() {
#if defined(THPS_P8_SDK_UPSTREAM)
  AttachGpuMmio();
#else
  static std::atomic<bool> registered{false};
  if (registered.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  auto* mmio = rex::runtime::MMIOHandler::global_handler();
  if (mmio == nullptr) {
    REXLOG_ERROR("graphics interrupt: no MMIO handler to register the interrupt-status register with");
    return;
  }
  const bool ok = mmio->RegisterRange(kGraphicsInterruptStatus, 0xFFFFFFFFu, 4, nullptr,
                                      &ReadGraphicsInterruptStatus, &WriteGraphicsInterruptStatus);
  REXLOG_INFO("graphics interrupt: interrupt-status register {:08X} registered ({})",
              kGraphicsInterruptStatus, ok ? "ok" : "failed");
#endif
}

bool DeliveryThreadEnabled() { return thps::interrupt_dpc::Enabled(); }

}  // namespace thps::native_runtime

// ---------------------------------------------------------------- completion path

REX_EXTERN(__imp__sub_823B61C0);
REX_EXTERN(__imp__sub_8234E200);
REX_EXTERN(__imp__sub_82359E88);
REX_EXTERN(__imp__sub_823AB040);
REX_EXTERN(__imp__sub_823AB990);
REX_EXTERN(__imp__sub_8234DFF8);
REX_EXTERN(__imp__sub_82322478);
REX_EXTERN(__imp__sub_8235C590);
REX_EXTERN(__imp__sub_8234AA98);
REX_EXTERN(__imp__sub_8234FCA0);
REX_EXTERN(__imp__sub_823B42A8);
REX_EXTERN(__imp__sub_823BC4B8);
// The job constructor: the title's own body, or the diagnostics unit's census wrapper when that build is made.
REX_EXTERN(sub_8234AB70);

// What the title registers for graphics interrupts.
//
// `VdSetGraphicsInterruptCallback` is the title telling the kernel where to deliver vblank and graphics interrupts. With
// no `graphics_system` the SDK's handler warns and returns, so the registration would be dropped and the title would
// never receive an interrupt. This override records the callback and user_data, and starts delivery through the DPC
// thread. Delivery is not started here: on the 360 the interrupt is registered after device init, and it starts from the
// display-init block's witness (sub_8234DFF8), so the render gate is never racing it.
extern "C" REX_FUNC(__imp__VdSetGraphicsInterruptCallback) {
  thps::native_runtime::g_graphics_interrupt.callback.store(ctx.r3.u32, std::memory_order_release);
  thps::native_runtime::g_graphics_interrupt.user_data.store(ctx.r4.u32, std::memory_order_release);
  static std::atomic<std::uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
    REXLOG_INFO("graphics interrupt: the title registered callback={:08X} user_data={:08X} "
                "(delivery passes source=0 for a normal vblank)", ctx.r3.u32, ctx.r4.u32);
  }
#ifdef THPS_TITLE_STATE_DIAGNOSTICS
  thps::native_runtime::ObserveGraphicsRegistrationBefore(ctx, base);
#endif
  // With a GPU plugin (the emulated reference run) the SDK's handler must get the callback too: the emulated
  // command processor raises the title's interrupts through it, and the title clears the CPU->GPU gates in its render jobs from that
  // callback. Without it the emulated GPU blocked on WAIT_REG_MEM (memory 0x1FCA3000 == 0) after the first frames and presented
  // nothing.
  if (auto* runtime = rex::Runtime::instance(); runtime != nullptr && runtime->graphics_system() != nullptr) {
    static_cast<rex::graphics::GraphicsSystem*>(runtime->graphics_system())->SetInterruptCallback(ctx.r3.u32, ctx.r4.u32);
    REXLOG_INFO("graphics interrupt: forwarded to the GPU plugin");
  }
#if defined(THPS_P8_SDK_UPSTREAM)
  // The GPU block's reads (interrupt status, V_COUNTER, viewport) are served whichever delivery path runs.
  thps::native_runtime::AttachGpuMmio();
#endif
  if (thps::interrupt_dpc::Enabled()) {
    thps::native_runtime::RegisterGraphicsInterruptStatus();
    thps::interrupt_dpc::SetCallback(ctx.r3.u32, ctx.r4.u32);
  }
#ifdef THPS_TITLE_STATE_DIAGNOSTICS
  thps::native_runtime::ObserveGraphicsRegistrationAfter(ctx, base);
#endif
}

// The queued present callback.
//
// `sub_82327EE0` presents one of two ways. Directly, when the display singleton's `+635` and `+640` are zero, it calls the
// device's present hook itself, `sub_823975B8`, which increments `present_count` at `0x82970A10`. Otherwise it queues the
// same hook as a GPU-executed callback: `sub_823B61C0(device, 1, present_hook, 0)`. The body of `sub_823B61C0` only
// appends that callback to the command queue, so with no GPU the callback never runs, and the wait that follows spins.
//
// The callback is therefore deferred to the next submission boundary and run there, where the GPU would have reached it
// in the ring, on the thread that queued it, exactly once (queued_present_fifo.h).
extern "C" REX_FUNC(sub_823B61C0) {
  if (!REXCVAR_GET(guest_native_queued_present) || ctx.r5.u32 == 0) {
    __imp__sub_823B61C0(ctx, base);
    return;
  }
  const std::uint32_t callback = ctx.r5.u32;
  const std::uint32_t parameter = ctx.r6.u32;
  static std::atomic<std::uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
    REXLOG_INFO("queued present: callback {:08X} queued for the next submission boundary (param {})", callback,
                parameter);
  }
  // Drain first, then queue: draining after the push would run this very callback immediately, which is the inline
  // behaviour being replaced.
  thps::queued_present::DrainOnCurrentThread();
  thps::queued_present::Push(callback, parameter, static_cast<std::uint32_t>(rex::thread::current_thread_id()));
}


#if !defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
// Diagnostic: the display gamma ramp the title uploads (823C50B8: three 256-entry big-endian u16 channels at r4). The emulated presenter applies
// it to the whole frame; the native presenter does not (the diagnostic build's bridge hooks this function for its UI packets instead).
REX_EXTERN(__imp__sub_823C50B8);
extern "C" REX_FUNC(sub_823C50B8) {
  static std::atomic<std::uint32_t> logged{0};
  auto* gamma_runtime = rex::Runtime::instance();
  const auto* ramp = ctx.r4.u32 != 0u && gamma_runtime != nullptr && gamma_runtime->memory() != nullptr
                         ? gamma_runtime->memory()->TranslateVirtual<const std::uint8_t*>(ctx.r4.u32)
                         : nullptr;
  if (ramp != nullptr) {
    std::array<std::uint16_t, 768> values{};
    for (std::size_t i = 0; i < values.size(); ++i) values[i] = std::uint16_t((std::uint32_t(ramp[i * 2]) << 8) | ramp[i * 2 + 1]);
    thps::native_renderer::set_display_gamma_ramp(values);   // native_display_gamma applies it at the present
  }
  if (logged.fetch_add(1, std::memory_order_relaxed) < 6u && ctx.r4.u32 != 0u) {
    if (ramp != nullptr) {
      std::string text;
      for (const int channel : {0, 1, 2}) {
        text += channel == 0 ? " R" : channel == 1 ? " G" : " B";
        for (const int i : {0, 16, 32, 64, 96, 128, 160, 192, 224, 255}) {
          const std::uint8_t* v = ramp + channel * 512 + i * 2;
          text += ' ' + std::to_string((std::uint32_t(v[0]) << 8) | v[1]);
        }
      }
      REXLOG_INFO("native title gamma ramp (u16 at 0,16,32,64,96,128,160,192,224,255):{}", text);
    }
  }
  __imp__sub_823C50B8(ctx, base);
}
// The stale nested-state flag of a scene object's state block (sub_82359E88). With bit 0x200 of `[state+304]` set the title follows
// `[[state+300]+4]+12`, and at a zone load that nested pointer can already be cleared while the flag is still set: the walk then reads
// guest 0x0000000C and the run ends (Deck, centre zone load: lr=0x82359E90, r3=0xB5D67308, deterministic once
// the presenter's timing changes). The diagnostic build has carried this guard in title_constant_order_bridge.cpp, which the product
// build does not compile, so the product never had it: a flag whose nested state is gone is cleared before the title reads through it.
namespace {
// native_walk_draw_prefetch_census: at the mesh draw, before the title's loads. The node is the one the item-test hook last tested
// (8235A0F8 tail-calls 82359E88 right after it). Counts whether the walk-ahead chain derived this mesh's vertex buffer, pairs and
// textures; mode 2 also times one load of each of the three lines (vb+24, pair+24, texture+32), which pulls them, so mode 2 is a census
// run, never a comparison setting.
inline std::uint64_t DrawCensusTick() {
  unsigned aux;
  return __builtin_ia32_rdtscp(&aux);
}
inline std::uint64_t DrawCensusTime(std::uint8_t* base, std::uint32_t address, std::array<std::uint64_t, 4>& bucket,
                                    std::uint64_t& ticks) {
  __builtin_ia32_lfence();
  const std::uint64_t t0 = DrawCensusTick();
  const std::uint32_t v = *reinterpret_cast<const volatile std::uint32_t*>(base + address);
  const std::uint64_t t1 = DrawCensusTick();
  __builtin_ia32_lfence();
  const std::uint64_t d = t1 - t0;
  ++bucket[d < 100 ? 0 : d < 200 ? 1 : d < 400 ? 2 : 3];
  ticks += d;
  return v;
}
void DrawAheadCensus(std::uint8_t* base, thps::flight::WalkAhead& w, std::uint32_t object) {
  using thps::flight::Plausible;
  auto& c = w.dc;
  ++c.draws;
  const bool timing = w.draw_census >= 2u;
  const std::uint32_t j = w.last_i;
  const bool located = w.last_live && j < w.count && (w.progress[j] >> 4) == w.serial && (w.progress[j] & 15u) >= 1u &&
                       w.mesh[j] == object;
  const std::uint32_t level = located ? (w.progress[j] & 15u) : 0u;
  if (located) {
    ++c.located;
    ++c.mesh_hits;
  }
  // stream 0's buffer as 82359E88 picks it
  std::uint32_t vb = REX_LOAD_U32(object + 64);
  const std::uint32_t ov = REX_LOAD_U32(thps::flight::kDrawOverride);
  if (Plausible(ov) && REX_LOAD_U32(ov) != 0u) vb = REX_LOAD_U32(ov);
  if (located && level >= 2u && w.vb[j] == vb) ++c.vb_hits;
  if (timing && Plausible(vb)) DrawCensusTime(base, vb + 24, c.t_vb, c.ticks_vb);
  if (w.draw_ext || timing) {
    // the index buffer SetIndices binds (82359E88's non-custom-draw path; NoteIndexBuffer reads +0 / +24) and the walk's next item word
    ++c.ext_tests;
    const std::uint32_t ib = REX_LOAD_U32(object + 92);
    if (located && level >= 2u && w.ib[j] == ib) ++c.ib_hits;
    if (timing && Plausible(ib)) DrawCensusTime(base, ib + 24, c.t_ib, c.ticks_ib);
    if (timing && w.last_live && j + 1u < w.count && Plausible(w.node[j + 1u]))
      DrawCensusTime(base, w.node[j + 1u] + 12, c.t_node, c.ticks_node);
  }
  // the custom material chain, as apply_first_pass walks it
  const std::uint32_t mt = REX_LOAD_U32(object + 20);
  if (!Plausible(mt) || (REX_LOAD_U32(mt + 304) & 0x200u) == 0u) return;
  const std::uint32_t cu = REX_LOAD_U32(mt + 300);
  if (!Plausible(cu)) return;
  const std::uint32_t vt = REX_LOAD_U32(cu);
  if (!Plausible(vt) || REX_LOAD_U32(vt + 4) != thps::flight::kCustomDraw) return;
  const std::uint32_t tm = REX_LOAD_U32(cu + 4);
  if (!Plausible(tm)) return;
  ++c.custom;
  if (level == 8u) ++c.chain_full;
  const std::uint32_t technique = REX_LOAD_U32(tm + 28) + REX_LOAD_U32(cu + 32) * 320u;
  const std::uint32_t p = technique + REX_LOAD_U32(thps::flight::kPassSelect) * 48u + 80u;
  if (!Plausible(p)) return;
  if (w.draw_ext || timing) {
    // the programs 82357268 binds (variant +8 / +20) and its material pass ([technique+16], pass 0)
    const std::uint32_t vs = REX_LOAD_U32(p + 8), ps = REX_LOAD_U32(p + 20), mp = Plausible(technique) ? REX_LOAD_U32(technique + 16) : 0u;
    if (level >= 6u && w.vs[j] == vs) ++c.vs_hits;
    if (level >= 6u && w.ps[j] == ps) ++c.ps_hits;
    if (level >= 6u && w.mpass[j] == mp) ++c.mp_hits;
    if (c.sample_vs == 0u) c.sample_vs = vs;
    if (c.sample_ps == 0u) c.sample_ps = ps;
    auto phys = [](std::uint32_t address) { return address + (address >= 0xE0000000u ? 0x1000u : 0u); };
    if (timing && (vs & 3u) == 0u && vs >= 0x10000u && vs < 0xFFFFF000u) DrawCensusTime(base, phys(vs + 892), c.t_vs, c.ticks_vs);
    if (timing && (ps & 3u) == 0u && ps >= 0x10000u && ps < 0xFFFFF000u) DrawCensusTime(base, phys(ps + 60), c.t_ps, c.ticks_ps);
    if (timing && Plausible(mp)) DrawCensusTime(base, mp + 4, c.t_mp, c.ticks_mp);
  }
  const std::uint32_t n = std::min<std::uint32_t>(REX_LOAD_U32(p + 40), thps::flight::WalkAhead::kPairs);
  const std::uint32_t ar = REX_LOAD_U32(p + 44);
  if (!Plausible(ar)) return;
  for (std::uint32_t k = 0; k < n; ++k) {
    const std::uint32_t index = REX_LOAD_U32(ar + 12u * k + 8u);
    const std::uint32_t pr = index < 16u ? REX_LOAD_U32(mt + 32u + 4u * index) : 0u;
    if (!Plausible(pr)) continue;
    ++c.pair_tests;
    if (level >= 7u && k < w.samplers[j] && w.pair[j][k] == pr) ++c.pair_hits;
    std::uint32_t tx = timing ? __builtin_bswap32(static_cast<std::uint32_t>(DrawCensusTime(base, pr + 24, c.t_pair, c.ticks_pair)))
                              : REX_LOAD_U32(pr + 24);
    if (tx == 0u) tx = REX_LOAD_U32(pr + 28);
    if (!Plausible(tx)) continue;
    ++c.tex_tests;
    if (level >= 8u && k < w.samplers[j] && w.tex[j][k] == tx) ++c.tex_hits;
    if (timing) DrawCensusTime(base, tx + 32, c.t_tex, c.ticks_tex);
  }
}
void LogDrawAhead(const thps::flight::WalkAhead& w) {
  const auto& c = w.dc;
  auto pct = [](std::uint64_t a, std::uint64_t b) { return b ? 100.0 * double(a) / double(b) : 0.0; };
  auto buckets = [&](const std::array<std::uint64_t, 4>& b, std::uint64_t ticks) {
    const std::uint64_t n = b[0] + b[1] + b[2] + b[3];
    return std::format("n={} <100={:.1f}% <200={:.1f}% <400={:.1f}% >=400={:.1f}% mean={:.0f}", n, pct(b[0], n), pct(b[1], n), pct(b[2], n),
                       pct(b[3], n), n ? double(ticks) / double(n) : 0.0);
  };
  REXLOG_INFO("walk draw-ahead census: lead={} gap={} prime={} draws={} located={:.2f}% vb_hits={:.2f}% custom={:.2f}% chain_full={:.2f}% "
              "pair_hits={:.2f}% ({} of {}) tex_hits={:.2f}% ({} of {}) issued vb={} pair={} tex={} | time vb[{}] pair[{}] tex[{}]",
              w.draw_lead, w.draw_gap, w.draw_prime, c.draws, pct(c.located, c.draws), pct(c.vb_hits, c.draws), pct(c.custom, c.draws), pct(c.chain_full, c.custom),
              pct(c.pair_hits, c.pair_tests), c.pair_hits, c.pair_tests, pct(c.tex_hits, c.tex_tests), c.tex_hits, c.tex_tests, c.issued_vb,
              c.issued_pair, c.issued_tex, buckets(c.t_vb, c.ticks_vb), buckets(c.t_pair, c.ticks_pair), buckets(c.t_tex, c.ticks_tex));
  if (w.draw_ext || w.draw_census >= 2u)
    REXLOG_INFO("walk draw-ahead ext census: tests={} ib_hits={:.2f}% vs_hits={:.2f}% ps_hits={:.2f}% mp_hits={:.2f}% (of custom) issued ib={} "
                "vs={} ps={} mp={} sample vs={:08X} ps={:08X} | time ib[{}] node[{}] vs[{}] ps[{}] mp[{}]",
                c.ext_tests, pct(c.ib_hits, c.ext_tests), pct(c.vs_hits, c.custom), pct(c.ps_hits, c.custom), pct(c.mp_hits, c.custom),
                c.issued_ib, c.issued_vs, c.issued_ps, c.issued_mp, c.sample_vs, c.sample_ps, buckets(c.t_ib, c.ticks_ib), buckets(c.t_node, c.ticks_node),
                buckets(c.t_vs, c.ticks_vs), buckets(c.t_ps, c.ticks_ps), buckets(c.t_mp, c.ticks_mp));
  if (w.draw_light)
    REXLOG_INFO("walk draw-ahead light census: calls={} hits={:.2f}% issued={} | time light+244[{}]", c.light_calls,
                pct(c.light_hits, c.light_calls), c.issued_light, buckets(c.t_light, c.ticks_light));
}
}  // namespace

extern "C" REX_FUNC(sub_82359E88) {
  const std::uint32_t object = ctx.r3.u32;
  if (thps::flight::WalkAhead* w = thps::flight::t_ahead; w != nullptr && w->draw_census != 0u && thps::flight::Plausible(object)) {
    DrawAheadCensus(base, *w, object);
    if ((w->dc.draws & ((1u << 18) - 1u)) == 0u) LogDrawAhead(*w);
  }
  if (thps::flight::WalkAhead* w = thps::flight::t_ahead; w != nullptr && w->census && w->live) {
    // native_walk_prefetch's census: was this object among those the walk-ahead derived for the last few item tests?
    ++w->object_tests;
    for (std::uint32_t k = 2; k <= 5 && k <= w->cursor; ++k) {
      if (w->object[w->cursor - k] == object) {
        ++w->object_hits;
        break;
      }
    }
  }
  const std::uint32_t state = object ? REX_LOAD_U32(object + 20) : 0;
  const std::uint32_t flags = state ? REX_LOAD_U32(state + 304) : 0;
  if (state && (flags & 0x200u)) {
    const std::uint32_t owner = REX_LOAD_U32(state + 300);
    const std::uint32_t nested = owner ? REX_LOAD_U32(owner + 4) : 0;
    if (!nested) {
      static std::atomic<std::uint32_t> reported{0};
      const std::uint32_t n = reported.fetch_add(1, std::memory_order_relaxed);
      if (n < 4 || (n & (n + 1)) == 0)
        REXLOG_WARN("native title state: cleared stale 82359E88 nested-state flag (object {:08X} vtbl {:08X} state {:08X} owner {:08X}, #{})",
                    object, REX_LOAD_U32(object), state, owner, n + 1);
      // The first one: what both threads did up to it (the zone-load race - the walk reaching objects freed at the zone load).
      thps::flight::Note(thps::flight::kStaleState, 0, object, state, owner);
      if (n == 0) thps::flight::Dump("82359E88 stale nested state", 1500);
      REX_STORE_U32(state + 304, flags & ~0x200u);
    }
  }
  // native_engine_mesh_verify: a covered world-mesh call tags the draws it submits (engine_mesh_verify.h). 8235A0F8 reached here with a branch,
  // so lr is still the walk's return (0x8235AC40: item type 1; 0x8235AF48: types 4 / 512, phase 3), r4 the request and r30 the walk's item.
  const bool engine_covered = thps::engine_mesh_verify::Enabled() &&
                              thps::engine_mesh_verify::BeginMesh(object, std::uint32_t(ctx.lr), ctx.r4.u32, thps::flight::g_walk.rs,
                                                                  thps::flight::g_walk.idx, ctx.r30.u32, base);
  __imp__sub_82359E88(ctx, base);
  if (engine_covered) thps::engine_mesh_verify::EndMesh();
}
#endif

REXCVAR_DEFINE_BOOL(native_file_read_waits_walk, true, "Native",
                    "A guest file read (the title's NtReadFile wrappers 823AB040 / 823AB990) made by a thread other than the render worker waits, at most "
                    "100 ms, for the worker's walk in progress to finish: at a zone load the loader read the new zone into memory the walked frame still "
                    "referenced, and the walk read file data as objects (render_walk_state.h).");
namespace {
void WaitForWalkBeforeRead(std::uint32_t function) {
  if (!REXCVAR_GET(native_file_read_waits_walk)) return;
  auto waited = thps::render_walk::WaitForWalk(static_cast<std::uint32_t>(rex::thread::current_thread_id()), std::chrono::milliseconds(100));
  // A deferred capture's tail reads the walk's streams, indices and shader objects after the walk (native_deferred_capture): the read waits
  // for those too, within the same bound.
  if (thps::native_scene_draw::DeferredCapturesOutstanding() != 0) {
    const auto start = std::chrono::steady_clock::now();
    while (thps::native_scene_draw::DeferredCapturesOutstanding() != 0 &&
           std::chrono::steady_clock::now() - start + waited < std::chrono::milliseconds(100))
      std::this_thread::sleep_for(std::chrono::microseconds(50));
    waited += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start);
  }
  if (waited.count() == 0) return;
  static std::atomic<std::uint32_t> waits{0};
  const std::uint32_t n = waits.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n <= 8 || (n & (n - 1)) == 0)
    REXLOG_INFO("native file read: {:08X} waited {} us for the render walk in progress (#{})", function, waited.count(), n);
}
}  // namespace
extern "C" REX_FUNC(sub_823AB040) {
  WaitForWalkBeforeRead(0x823AB040u);
  __imp__sub_823AB040(ctx, base);
}
extern "C" REX_FUNC(sub_823AB990) {
  WaitForWalkBeforeRead(0x823AB990u);
  __imp__sub_823AB990(ctx, base);
}
REXCVAR_DEFINE_UINT32(native_watch_guest_address, 0, "Native",
                      "Diagnostic: write-watch the guest page holding this virtual address (re-armed by the render worker each iteration) and "
                      "record every write to it in the flight recorder with the writing thread (the zone-load race: who frees the objects the walk "
                      "still reads). 0 is off.");
namespace {
std::atomic<bool> g_guest_watch_armed{false};
std::pair<std::uint32_t, std::uint32_t> GuestWatchHit(void*, std::uint32_t start, std::uint32_t length, bool) {
  thps::flight::Note(thps::flight::kGuestWrite, 0, start, length);
  static std::atomic<std::uint32_t> hits{0};
  const std::uint32_t n = hits.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n <= 8 || (n & (n - 1)) == 0)
    REXLOG_INFO("native guest watch: write #{} to physical {:08X}+{:X} on thread {:08X}", n, start, length,
                static_cast<std::uint32_t>(rex::thread::current_thread_id()));
  // A write of a megabyte or more is a load into guest memory (a file read): what both render threads were doing when it came.
  static std::atomic<std::uint32_t> dumps{0};
  if (length >= (1u << 20) && n > 1 && dumps.fetch_add(1, std::memory_order_relaxed) == 0) thps::flight::Dump("large guest write", 1500);
  g_guest_watch_armed.store(false, std::memory_order_relaxed);
  return {0u, UINT32_MAX};
}
// Arms the watch when it is not armed (the first write unwatches the page).
void ArmGuestWatch() {
  const std::uint32_t address = REXCVAR_GET(native_watch_guest_address);
  if (address == 0 || g_guest_watch_armed.load(std::memory_order_relaxed)) return;
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
  if (memory == nullptr) return;
  static const bool registered = [memory] {
    memory->RegisterPhysicalMemoryInvalidationCallback(GuestWatchHit, nullptr);
    return true;
  }();
  (void)registered;
  const std::uint32_t physical = memory->GetPhysicalAddress(address & ~0xFFFu);
  memory->EnablePhysicalMemoryAccessCallbacks(physical, 0x1000u, true, false);
  g_guest_watch_armed.store(true, std::memory_order_relaxed);
}
}  // namespace
REXCVAR_DEFINE_STRING(native_peek_guest, "", "Native",
                      "Diagnostic: comma-separated <hex virtual address>:<bytes> ranges of guest memory logged as hex every native_peek_every "
                      "render iterations (e.g. p06084000:4, a 'p' prefix for a physical address). Works on the emulated path too. Empty: off.");
REXCVAR_DEFINE_UINT32(native_peek_every, 60, "Native", "Diagnostic: the native_peek_guest interval in render iterations.");
namespace {
// native_peek_guest: the ranges, parsed once; each logged as raw bytes in guest order.
void PeekGuest() {
  struct Range {
    std::uint32_t address = 0, bytes = 0;
    bool physical = false;
  };
  static const std::vector<Range> ranges = [] {
    std::vector<Range> parsed;
    std::string text = REXCVAR_GET(native_peek_guest);
    std::size_t at = 0;
    while (at < text.size()) {
      const std::size_t comma = std::min(text.find(',', at), text.size());
      const std::string item = text.substr(at, comma - at);
      const std::size_t colon = item.find(':');
      if (colon != std::string::npos) {
        const bool physical = !item.empty() && (item[0] == 'p' || item[0] == 'P');
        const auto address = std::uint32_t(std::stoul(item.substr(physical ? 1 : 0, colon - (physical ? 1 : 0)), nullptr, 16));
        const auto bytes = std::min<std::uint32_t>(std::uint32_t(std::stoul(item.substr(colon + 1))), 256u);
        parsed.push_back({address, bytes, physical});
      }
      at = comma + 1;
    }
    return parsed;
  }();
  if (ranges.empty()) return;
  static std::uint64_t iterations = 0;
  if (++iterations % std::max<std::uint32_t>(REXCVAR_GET(native_peek_every), 1u) != 0) return;
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
  if (memory == nullptr) return;
  for (const auto& [address, bytes, physical] : ranges) {
    const auto* data = physical ? memory->TranslatePhysical<const std::uint8_t*>(address) : memory->TranslateVirtual<const std::uint8_t*>(address);
    if (data == nullptr) continue;
    std::string hex;
    for (std::uint32_t i = 0; i < bytes; ++i) {
      char byte[4];
      std::snprintf(byte, sizeof byte, "%02X", data[i]);
      hex += byte;
      if ((i & 3u) == 3u) hex += ' ';
    }
    REXLOG_INFO("native peek: iteration={} {}{:08X}[{}] = {}", iterations, physical ? "p" : "", address, bytes, hex);
  }
}
}  // namespace
REXCVAR_DEFINE_INT32(native_walk_core, -2, "Native",
                     "The CPU the render worker (the guest walk) runs on alone: its SMT sibling is kept free and every other thread of the "
                     "process is moved off both (the Deck's four cores: the walk lost ~2 ms to the threads sharing its core). -1 is off; -2 "
                     "(auto) is cpu 0 on a machine of 8 or fewer CPUs (the Deck: more frames in one vblank on heavy views) and off on a larger one.");
REXCVAR_DEFINE_BOOL(native_walk_core_shared_sibling, false, "Native",
                    "native_walk_core: leave the walk core's SMT sibling to the other threads (the walk keeps its CPU alone, the rest get seven "
                    "CPUs, not six).");
REXCVAR_DEFINE_INT32(native_presenter_core, -1, "Native",
                     "native_walk_core: the presenter thread (thps-present) runs alone on this CPU, its SMT sibling is left to the threads with no "
                     "frame deadline (thps-recycle, thps-discard), and every other thread gets the remaining cores (the presenter frame costs "
                     "more while it shares a core during the walk). -1 is off.");
REXCVAR_DEFINE_BOOL(native_presenter_core_shared_sibling, false, "Native",
                    "native_presenter_core: the presenter keeps its CPU alone but its SMT sibling goes to every thread, not only the light ones "
                    "(with the presenter alone on a core, four CPUs were too few for the pool and main).");
REXCVAR_DEFINE_BOOL(native_s3_sibling, false, "Native",
                    "native_walk_core + native_layer_s3_sequencer: the S3 sequencer (thps-sequence) runs alone on the walk core's idle SMT "
                    "sibling, so the walk's constant interpretation and queueing (~1.3-1.7 ms of a heavy walk) leave it without taking a CPU from "
                    "the main thread or the pool (without a free CPU the S3 sequencer loses its gain). Refused when "
                    "the sibling is shared (native_walk_core_shared_sibling) or the presenter has it (native_presenter_core). Verify with "
                    "native_layer_s3_sequencer=2 (the sequencer shadows the guest path on the sibling and compares every lean draw).");
REXCVAR_DEFINE_UINT32(native_stream_tail_helper, 0, "Native",
                      "native_stream_tail_async=1: a thread (thps-tailhelp) woken at each release converts the released frames' queued records "
                      "until none is left, so the presenter, which completes a frame's tail when it reaches it, finds less of it. "
                      "1: alone on the walk core's idle SMT sibling (refused when the sibling is shared, the presenter's or "
                      "the S3 sequencer's: it then runs on the shared CPUs); 2: on the shared CPUs. 0: off.");
REXCVAR_DEFINE_STRING(native_thread_affinity, "", "Native",
                      "native_walk_core: per-thread CPU sets by thread name, ahead of every other placement rule. "
                      "Rules separated by '/', each <name prefix>=<cpus>, the CPUs separated by '.' with ranges as a-b; the first "
                      "matching prefix wins and '*' matches any thread (it replaces the default 'every CPU but the walk core and its sibling'). "
                      "Example: thps-present=2/thps-recycle=3/thps-discard=3/*=1.4-7. Applied when the walk is pinned and when each of our "
                      "threads starts; guest threads made later inherit their creator's set. Empty: off.");
REXCVAR_DEFINE_INT32(native_background_nice, 0, "Native",
                     "The threads with no frame deadline (thps-recycle, thps-discard) run SCHED_BATCH at this nice. "
                     "0 is off.");
REXCVAR_DEFINE_INT32(native_guest_slice_us, 0, "Native",
                     "native_walk_core: when the walk is pinned, the guest's threads (XThread*, the main thread and its job workers) and thps-jobpulse get this EEVDF "
                     "slice in microseconds, so a thread woken on the six shared CPUs waits less than a competitor's default ~3 ms slice "
                     "0 leaves the kernel's default.");
REXCVAR_DEFINE_UINT32(native_recycle_walk_gate, 0, "Native",
                      "native_walk_core: the record recycler (thps-recycle) waits while the render worker is walking and works in the walk's gaps "
                      "(the present, the post and frame-lock waits): with native_thread_affinity putting it on the walk core's SMT sibling it then "
                      "co-runs with the walk's draws as little as it can (ungated there it adds walk CPU; gated the walk is back to base). The value is the backlog, in queued batches, past which it stops "
                      "waiting; a wait also ends after 25 ms. 0 is off.");
namespace {
std::atomic<std::uint32_t> g_walk_word{0};      // 1 while the render worker walks (native_recycle_walk_gate)
std::atomic<std::uint32_t> g_walk_waiters{0};
std::atomic<std::uint64_t> g_gate_waits{0}, g_gate_wait_ns{0}, g_gate_bypass{0}, g_gate_timeouts{0};
}  // namespace
void thps::native_runtime::NoteWalkPhase(bool walking) {
  static const bool on = REXCVAR_GET(native_recycle_walk_gate) != 0u;
  if (!on) return;
  g_walk_word.store(walking ? 1u : 0u, std::memory_order_seq_cst);
#if defined(__linux__)
  if (!walking && g_walk_waiters.load(std::memory_order_seq_cst) != 0u)
    ::syscall(SYS_futex, reinterpret_cast<std::uint32_t*>(&g_walk_word), FUTEX_WAKE_PRIVATE, INT32_MAX, nullptr, nullptr, 0);
#endif   // Darwin: the waiters below poll (the gate needs native_walk_core pinning, which macOS cannot do, so it never waits there)
}
void thps::native_runtime::WaitWalkIdle(std::uint32_t backlog) {
  static const std::uint32_t gate = REXCVAR_GET(native_recycle_walk_gate);
  if (gate == 0u || !WalkPinned() || g_walk_word.load(std::memory_order_seq_cst) == 0u) return;
  if (backlog > gate) {
    g_gate_bypass.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const auto start = std::chrono::steady_clock::now();
  const auto limit = start + std::chrono::milliseconds(25);
  bool timed_out = false;
  g_walk_waiters.fetch_add(1, std::memory_order_seq_cst);
  while (g_walk_word.load(std::memory_order_seq_cst) != 0u) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= limit) {
      timed_out = true;
      break;
    }
    const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(limit - now).count();
    timespec ts{time_t(left / 1'000'000'000), long(left % 1'000'000'000)};
#if defined(__linux__)
    ::syscall(SYS_futex, reinterpret_cast<std::uint32_t*>(&g_walk_word), FUTEX_WAIT_PRIVATE, 1u, &ts, nullptr, 0);
#else
    (void)ts;
    std::this_thread::sleep_for(std::chrono::microseconds(100));
#endif
  }
  g_walk_waiters.fetch_sub(1, std::memory_order_seq_cst);
  const auto ns = std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
  g_gate_wait_ns.fetch_add(ns, std::memory_order_relaxed);
  if (timed_out) g_gate_timeouts.fetch_add(1, std::memory_order_relaxed);
  if (const std::uint64_t n = g_gate_waits.fetch_add(1, std::memory_order_relaxed) + 1; n <= 2 || n % 8192 == 0)
    REXLOG_INFO("native recycle walk gate: {} waits, mean {:.3f} ms, {} timed out, {} bypassed (backlog over {})", n,
                double(g_gate_wait_ns.load(std::memory_order_relaxed)) / 1.0e6 / double(n), g_gate_timeouts.load(std::memory_order_relaxed),
                g_gate_bypass.load(std::memory_order_relaxed), gate);
}
void thps::native_runtime::BackgroundThread() {
  const std::int32_t nice = REXCVAR_GET(native_background_nice);
  if (nice <= 0) return;
  const sched_param param{};
  ::sched_setscheduler(0, SCHED_BATCH, &param);
  ::setpriority(PRIO_PROCESS, static_cast<id_t>(::gettid()), std::min(nice, 19));
}
namespace {
// sched_setattr's argument (glibc has no wrapper): for SCHED_OTHER, sched_runtime is the EEVDF slice (Linux 6.12+).
struct SchedAttr {
  std::uint32_t size, sched_policy;
  std::uint64_t sched_flags;
  std::int32_t sched_nice;
  std::uint32_t sched_priority;
  std::uint64_t sched_runtime, sched_deadline, sched_period;
  std::uint32_t sched_util_min, sched_util_max;
};
bool SetSlice(pid_t tid, std::uint32_t us) {
  SchedAttr attr{};
  attr.size = sizeof attr;
  attr.sched_policy = SCHED_OTHER;
  errno = 0;
  const int nice = ::getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
  attr.sched_nice = errno == 0 ? nice : 0;
  attr.sched_runtime = std::uint64_t(us) * 1000u;
#if defined(__linux__)
  return ::syscall(SYS_sched_setattr, tid, &attr, 0u) == 0;
#else
  return false;   // no EEVDF slice outside Linux
#endif
}
std::atomic<bool> g_walk_pinned{false};
cpu_set_t g_walk_others;
// native_presenter_core: the presenter's CPU, and the set the light threads get (g_walk_others plus the presenter's sibling).
bool g_presenter_pinned = false;
cpu_set_t g_presenter_set, g_light_set;
// native_s3_sibling: the sequencer's CPU (the walk core's sibling, alone).
bool g_sequencer_pinned = false;
cpu_set_t g_sequencer_set;
// native_stream_tail_helper=1: the tail helper's CPU (the walk core's sibling, alone).
bool g_tailhelp_pinned = false;
cpu_set_t g_tailhelp_set;
// native_thread_affinity: the parsed rules (thread-name prefix, its CPUs), first match wins; "*" matches every thread.
struct AffinityRule {
  std::string prefix;
  cpu_set_t cpus;
};
std::vector<AffinityRule> g_affinity_rules;
// The affinity a thread of this name gets once the walk is pinned.
const cpu_set_t& SetForThread(const char* comm) {
  for (const auto& rule : g_affinity_rules)
    if (rule.prefix == "*" || std::strncmp(comm, rule.prefix.c_str(), rule.prefix.size()) == 0) return rule.cpus;
  if (g_sequencer_pinned && std::strncmp(comm, "thps-sequence", 13) == 0) return g_sequencer_set;
  if (g_tailhelp_pinned && std::strncmp(comm, "thps-tailhelp", 13) == 0) return g_tailhelp_set;
  if (g_presenter_pinned) {
    if (std::strncmp(comm, "thps-present", 12) == 0) return g_presenter_set;
    if (std::strncmp(comm, "thps-recycle", 12) == 0 || std::strncmp(comm, "thps-discard", 12) == 0) return g_light_set;
  }
  return g_walk_others;
}
// Clears `cpu`'s SMT siblings (the kernel's "0-1" or "0,4" list, `cpu` included) from `set`.
void ClearSiblings(long cpu, long cpus, cpu_set_t& set) {
  CPU_CLR(cpu, &set);
  std::FILE* f = std::fopen(("/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/topology/thread_siblings_list").c_str(), "r");
  if (!f) return;
  char text[64] = {};
  if (std::fgets(text, sizeof text, f)) {
    int a = -1, b = -1;
    const char separator = std::strchr(text, '-') ? '-' : ',';
    if (std::sscanf(text, separator == '-' ? "%d-%d" : "%d,%d", &a, &b) >= 1)
      for (int c = a; c <= (b >= a ? b : a); c += (separator == '-' ? 1 : std::max(1, b - a)))
        if (c >= 0 && c < cpus) CPU_CLR(c, &set);
  }
  std::fclose(f);
}
}  // namespace
bool thps::native_runtime::WalkPinned() { return g_walk_pinned.load(std::memory_order_acquire); }
REXCVAR_DEFINE_UINT32(native_presenter_slice_us, 0, "Native",
                      "The presenter (thps-present) and its pass helpers "
                      "(thps-passhelp) get this EEVDF slice in microseconds (sched_setattr, unprivileged on 6.12+), so on a full machine a woken "
                      "helper, or one preempted inside a chunk the presenter waits for, is picked again ahead of the throughput threads' default "
                      "~3 ms slices. Scheduling only: the same work in the same order. 0 is off.");
namespace {
bool PresenterSliceName(const char* comm) {
  return std::strncmp(comm, "thps-present", 12) == 0 || std::strncmp(comm, "thps-passhelp", 13) == 0;
}
std::atomic<std::uint32_t> g_presenter_sliced{0}, g_presenter_slice_refused{0};
}  // namespace
void thps::native_runtime::AvoidWalkCore() {
  if (const std::uint32_t slice = REXCVAR_GET(native_presenter_slice_us); slice != 0u) {
    char name[32] = {};
    ::pthread_getname_np(::pthread_self(), name, sizeof name);
    if (PresenterSliceName(name)) {
      const bool ok = SetSlice(static_cast<pid_t>(::gettid()), slice);
      const std::uint32_t n = (ok ? g_presenter_sliced : g_presenter_slice_refused).fetch_add(1, std::memory_order_relaxed) + 1;
      if (n <= 4u) REXLOG_INFO("native presenter slice: {} us on {} ({})", slice, name, ok ? "set" : "refused");
    }
  }
  if (!g_walk_pinned.load(std::memory_order_acquire)) return;
  char comm[32] = {};
  ::pthread_getname_np(::pthread_self(), comm, sizeof comm);
  const cpu_set_t& set = SetForThread(comm);
  ::sched_setaffinity(static_cast<pid_t>(::gettid()), sizeof set, &set);
}
REXCVAR_DEFINE_UINT32(native_presenter_core_sched, 0, "Native",
                      "Linux core scheduling (prctl PR_SCHED_CORE, unprivileged, CONFIG_SCHED_CORE) for the presenter: while it runs, its SMT "
                      "sibling runs only a thread of the same cookie or nothing, but the core is everyone's while it sleeps (a heavy compose is "
                      "markedly slower with a busy sibling, and over-budget heavy frames are late on the hand-over's wait for it; "
                      "native_presenter_core's static core cost the pool and main two CPUs). "
                      "1: the presenter's own cookie; 2: shared with the pass helpers (thps-passhelp), which then may use that sibling. Set after "
                      "600 presents (the session and its helpers exist). 0 is off.");
namespace {
// native_presenter_core_sched: PR_SCHED_CORE's commands (linux/prctl.h) and PIDTYPE_PID (a single thread).
constexpr int kPrSchedCore = 62, kSchedCoreCreate = 1, kSchedCoreShareTo = 2, kSchedCoreShareFrom = 3, kPidTypePid = 0;
std::mutex g_core_sched_mutex;
std::vector<pid_t> g_core_sched_helpers;   // pass helpers started before the presenter's cookie (mode 2 pushes it to them)
pid_t g_core_sched_presenter = 0;          // set once the cookie exists; a helper starting later pulls it from this thread
}  // namespace
void thps::native_runtime::HelperThreadStart() {
  AvoidWalkCore();
  static const std::uint32_t mode = REXCVAR_GET(native_presenter_core_sched);
  if (mode < 2u) return;
  char comm[32] = {};
  ::pthread_getname_np(::pthread_self(), comm, sizeof comm);
  if (std::strncmp(comm, "thps-passhelp", 13) != 0) return;
  std::lock_guard lock(g_core_sched_mutex);
  if (g_core_sched_presenter == 0) {
    g_core_sched_helpers.push_back(static_cast<pid_t>(::gettid()));
    return;
  }
  if (::prctl(kPrSchedCore, kSchedCoreShareFrom, g_core_sched_presenter, kPidTypePid, 0) != 0)
    REXLOG_WARN("native presenter core sched: a late pass helper could not take the presenter's cookie (errno {})", errno);
}
void thps::native_runtime::PresenterCoreSchedOnce() {
  static const std::uint32_t mode = REXCVAR_GET(native_presenter_core_sched);
  static std::uint32_t presents = 0;
  if (mode == 0u || presents > 600u || ++presents <= 600u) return;
  const pid_t self = static_cast<pid_t>(::gettid());
  if (::prctl(kPrSchedCore, kSchedCoreCreate, 0, kPidTypePid, 0) != 0) {
    REXLOG_WARN("native presenter core sched: PR_SCHED_CORE_CREATE failed (errno {}); off", errno);
    return;
  }
  std::uint32_t shared = 0, failed = 0;
  {
    std::lock_guard lock(g_core_sched_mutex);
    if (mode >= 2u)
      for (const pid_t helper : g_core_sched_helpers) {
        if (::prctl(kPrSchedCore, kSchedCoreShareTo, helper, kPidTypePid, 0) == 0) ++shared;
        else ++failed;
      }
    g_core_sched_helpers.clear();
    g_core_sched_presenter = self;
  }
  REXLOG_INFO("native presenter core sched: mode {} - the presenter (tid {}) has its own core-scheduling cookie; {} pass helpers share it "
              "({} failed)", mode, self, shared, failed);
}
namespace {
// native_walk_core: called on the render worker. Its own affinity is the core; every other thread of the process (and the threads they make
// later, which inherit it) gets the remaining CPUs minus the core's SMT siblings. Unprivileged: a process may set its own threads' affinity.
void PinWalkOnce() {
  // After boot (the menus' first ~600 iterations), when the presenter and the conversion pool exist.
  static std::uint32_t iterations = 0;
  static bool done = false;
  if (done || ++iterations < 600u) return;
  done = true;
  const long cpus = ::sysconf(_SC_NPROCESSORS_ONLN);
  const std::int32_t setting = REXCVAR_GET(native_walk_core);
  const std::int32_t core = setting == -2 ? (cpus <= 8 ? 0 : -1) : setting;
  if (core < 0 || cpus < 4 || core >= cpus) return;
  cpu_set_t walk, others;
  CPU_ZERO(&walk);
  CPU_ZERO(&others);
  CPU_SET(core, &walk);
  for (long cpu = 0; cpu < cpus; ++cpu) CPU_SET(cpu, &others);
  CPU_CLR(core, &others);
  int sibling = -1;   // the core's first SMT sibling (native_s3_sibling)
  // The core's siblings, from the topology the kernel reports ("0-1" or "0,4").
  if (std::FILE* f = REXCVAR_GET(native_walk_core_shared_sibling)
                         ? nullptr
                         : std::fopen(("/sys/devices/system/cpu/cpu" + std::to_string(core) + "/topology/thread_siblings_list").c_str(), "r")) {
    char text[64] = {};
    if (std::fgets(text, sizeof text, f)) {
      int a = -1, b = -1;
      const char separator = std::strchr(text, '-') ? '-' : ',';
      if (std::sscanf(text, separator == '-' ? "%d-%d" : "%d,%d", &a, &b) >= 1)
        for (int cpu = a; cpu <= (b >= a ? b : a); cpu += (separator == '-' ? 1 : std::max(1, b - a)))
          if (cpu >= 0 && cpu < cpus) {
            CPU_CLR(cpu, &others);
            if (cpu != core && sibling < 0) sibling = cpu;
          }
    }
    std::fclose(f);
  }
  if (const std::int32_t present = REXCVAR_GET(native_presenter_core);
      present >= 0 && present < cpus && present != core && !CPU_ISSET(present, &others)) {
    // The walk core's idle SMT sibling: the presenter alone there, every other thread keeps the rest.
    CPU_ZERO(&g_presenter_set);
    CPU_SET(present, &g_presenter_set);
    g_light_set = others;
    g_presenter_pinned = true;
    REXLOG_INFO("native presenter core: cpu {} (the walk core's sibling), the rest on {}", present, CPU_COUNT(&others));
  } else if (const std::int32_t present = REXCVAR_GET(native_presenter_core); present >= 0 && present < cpus && CPU_ISSET(present, &others)) {
    // The presenter's CPU alone; its sibling only for the light threads; the rest for everyone else.
    CPU_ZERO(&g_presenter_set);
    CPU_SET(present, &g_presenter_set);
    g_light_set = others;
    CPU_CLR(present, &g_light_set);
    cpu_set_t rest = others;
    if (REXCVAR_GET(native_presenter_core_shared_sibling)) CPU_CLR(present, &rest);
    else ClearSiblings(present, cpus, rest);
    if (CPU_COUNT(&rest) >= 2) {
      others = rest;
      g_presenter_pinned = true;
    }
    REXLOG_INFO("native presenter core: cpu {} ({}), light threads on {} CPUs, the rest on {}", present,
                g_presenter_pinned ? "pinned" : "refused: too few CPUs left", CPU_COUNT(&g_light_set), CPU_COUNT(&others));
  }
  if (REXCVAR_GET(native_s3_sibling)) {
    // The sibling is the walk's own idle half-core: the sequencer alone there, unless it is shared or the presenter's.
    const bool taken = sibling < 0 || CPU_ISSET(sibling, &others) || (g_presenter_pinned && CPU_ISSET(sibling, &g_presenter_set));
    if (!taken) {
      CPU_ZERO(&g_sequencer_set);
      CPU_SET(sibling, &g_sequencer_set);
      g_sequencer_pinned = true;
    }
    REXLOG_INFO("native s3 sibling: sequencer on cpu {} ({})", sibling,
                taken ? "refused: no free sibling (shared, the presenter's, or none)" : "the walk core's sibling, alone");
  }
  if (REXCVAR_GET(native_stream_tail_helper) == 1u) {
    // The walk's own idle half-core, as for the sequencer: the tail helper alone there, only for the ~1 ms after each release.
    const bool taken = sibling < 0 || CPU_ISSET(sibling, &others) || (g_presenter_pinned && CPU_ISSET(sibling, &g_presenter_set)) ||
                       g_sequencer_pinned;
    if (!taken) {
      CPU_ZERO(&g_tailhelp_set);
      CPU_SET(sibling, &g_tailhelp_set);
      g_tailhelp_pinned = true;
    }
    REXLOG_INFO("native stream tail helper: cpu {} ({})", sibling,
                taken ? "refused: no free sibling (shared, the presenter's, the sequencer's, or none); on the shared CPUs" : "the walk core's sibling, alone");
  }
  // native_thread_affinity's rules.
  {
    const std::string text = REXCVAR_GET(native_thread_affinity);
    std::size_t at = 0;
    std::string described;
    while (at < text.size()) {
      const std::size_t end = std::min(text.find('/', at), text.size());
      const std::string item = text.substr(at, end - at);
      at = end + 1;
      const std::size_t eq = item.find('=');
      if (eq == std::string::npos || eq == 0) continue;
      AffinityRule rule{item.substr(0, eq), {}};
      CPU_ZERO(&rule.cpus);
      std::size_t c = eq + 1;
      while (c < item.size()) {
        const std::size_t dot = std::min(item.find('.', c), item.size());
        const std::string range = item.substr(c, dot - c);
        c = dot + 1;
        int a = -1, b = -1;
        const int got = std::sscanf(range.c_str(), "%d-%d", &a, &b);
        if (got < 1) continue;
        if (got < 2) b = a;
        for (int cpu = a; cpu <= b; ++cpu)
          if (cpu >= 0 && cpu < cpus) CPU_SET(cpu, &rule.cpus);
      }
      if (CPU_COUNT(&rule.cpus) == 0) continue;
      described += (described.empty() ? "" : " / ") + rule.prefix + " on " + std::to_string(CPU_COUNT(&rule.cpus)) + " CPUs" +
                   (CPU_ISSET(core, &rule.cpus) ? " (incl. the walk core)" : "");
      g_affinity_rules.push_back(std::move(rule));
    }
    if (!g_affinity_rules.empty()) REXLOG_INFO("native thread affinity: {} rules: {}", g_affinity_rules.size(), described);
  }
  g_walk_others = others;
  g_walk_pinned.store(true, std::memory_order_release);
  const pid_t self = static_cast<pid_t>(::gettid());
  std::uint32_t moved = 0, sliced = 0, slice_failed = 0;
  if (DIR* dir = ::opendir("/proc/self/task")) {
    while (const dirent* entry = ::readdir(dir)) {
      const long tid = std::strtol(entry->d_name, nullptr, 10);
      if (tid <= 0 || tid == self) continue;
      char comm[32] = {};
      if (g_presenter_pinned || g_sequencer_pinned || g_tailhelp_pinned || !g_affinity_rules.empty() || REXCVAR_GET(native_guest_slice_us) > 0 ||
          REXCVAR_GET(native_presenter_slice_us) != 0u)
        if (std::FILE* f = std::fopen(("/proc/self/task/" + std::to_string(tid) + "/comm").c_str(), "r")) {
          if (!std::fgets(comm, sizeof comm, f)) comm[0] = 0;
          std::fclose(f);
        }
      const cpu_set_t& set = SetForThread(comm);
      if (::sched_setaffinity(static_cast<pid_t>(tid), sizeof set, &set) == 0) ++moved;
      if (const std::uint32_t slice = REXCVAR_GET(native_presenter_slice_us); slice != 0u && comm[0] && PresenterSliceName(comm))
        (SetSlice(static_cast<pid_t>(tid), slice) ? g_presenter_sliced : g_presenter_slice_refused).fetch_add(1, std::memory_order_relaxed);
      if (const std::uint32_t slice = std::uint32_t(std::max(REXCVAR_GET(native_guest_slice_us), 0)); slice != 0u) {
        // The job pulse's resetter too: while it waits for a CPU the workers' event stays set and they spin (fix 1a).
        if (std::strncmp(comm, "XThread", 7) == 0 || std::strncmp(comm, "Main XThread", 12) == 0 || std::strncmp(comm, "thps-jobpulse", 13) == 0) {
          if (SetSlice(static_cast<pid_t>(tid), slice)) ++sliced;
          else ++slice_failed;
        }
      }
    }
    ::closedir(dir);
  }
  const bool pinned = ::sched_setaffinity(self, sizeof walk, &walk) == 0;
  REXLOG_INFO("native walk core: render worker {} on cpu {} ({}), {} other threads moved off it and its siblings; guest slice {} us on {} "
              "threads ({} refused)", self, core, pinned ? "pinned" : "pin failed", moved, REXCVAR_GET(native_guest_slice_us), sliced, slice_failed);
}
}  // namespace
REXCVAR_DEFINE_UINT32(guest_main_publish_wait_us, 4000, "Guest",
                      "When the render worker finishes an iteration while the title's main thread is still building the frame the next "
                      "iteration walks, wait up to this many microseconds for main to publish it instead of running an empty iteration that "
                      "idles a whole vblank (main often misses by a millisecond or a few). 0 off");
REXCVAR_DEFINE_UINT32(guest_main_publish_wait_on, 1, "Guest",
                      "What ends guest_main_publish_wait_us. 0: main's ring-wait entry (sub_8235DF50), which comes "
                      "after the publish and a post-publish tail, so most waits ran to the bound although the frame was already there. 1: the "
                      "render list's publish itself (sub_8235C798's store at 0x827EB090, the word the next iteration adopts): no wait when the "
                      "frame is already published, and the wait ends at the store");
namespace {
// guest_main_publish_wait_us. Called at the end of an iteration, after NoteIterationCompleted (which releases main if it was waiting) and
// outside the render pass, so the DPC delivers vblanks normally meanwhile. Main is late for the next iteration when it is still producing
// and it was released by an earlier completion than this one; a production released by this completion is the frame after next.
// guest_main_publish_wait_on=1 also checks the published word: main may have published and be in the tail before its ring wait.
void AwaitMainPublish(const std::uint8_t* base) {
  const std::uint32_t us = REXCVAR_GET(guest_main_publish_wait_us);
  if (us == 0u) return;
  namespace rw = thps::ring_wait;
  if (!rw::g_main_producing.load(std::memory_order_seq_cst)) return;
  if (std::int32_t(rw::Block()->completed - rw::g_main_release_completed.load(std::memory_order_relaxed)) <= 0) return;
  const bool on_list = REXCVAR_GET(guest_main_publish_wait_on) == 1u;
  static std::atomic<std::uint64_t> waits{0}, published{0}, wait_ns{0}, max_ns{0}, already{0};
  if (on_list && rw::RenderListPublished(base)) {
    already.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const auto start = std::chrono::steady_clock::now();
  bool ok;
  {
    rw::g_publish_waiter.store(true, std::memory_order_seq_cst);
    std::atomic_thread_fence(std::memory_order_seq_cst);   // pairs with NoteMainPublished's fence
    std::unique_lock lock(rw::g_publish_mutex);
    ok = rw::g_publish_cv.wait_for(lock, std::chrono::microseconds(us), [base, on_list] {
      return !rw::g_main_producing.load(std::memory_order_seq_cst) || (on_list && rw::RenderListPublished(base));
    });
    rw::g_publish_waiter.store(false, std::memory_order_relaxed);
  }
  const auto ns = std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
  wait_ns.fetch_add(ns, std::memory_order_relaxed);
  if (ok) published.fetch_add(1, std::memory_order_relaxed);
  for (std::uint64_t m = max_ns.load(std::memory_order_relaxed); ns > m && !max_ns.compare_exchange_weak(m, ns);) {}
  // Every wait is counted; the line is printed for the first 4 and then every 64th (every 600th was never reached in a run, so
  // the logs showed only the four load-time waits).
  if (const std::uint64_t n = waits.fetch_add(1, std::memory_order_relaxed) + 1; n <= 4 || n % 64 == 0)
    REXLOG_INFO("main publish wait ({}): {} waits, {} ended in time ({} timed out at {} us), mean {:.2f} ms, max {:.2f} ms; {} skipped, "
                "already published", on_list ? "list publish" : "ring-wait entry", n, published.load(std::memory_order_relaxed),
                n - published.load(std::memory_order_relaxed), us, double(wait_ns.load(std::memory_order_relaxed)) / 1.0e6 / double(n),
                double(max_ns.load(std::memory_order_relaxed)) / 1.0e6, already.load(std::memory_order_relaxed));
}
}  // namespace
// The ThpsP8RenderHandoffListCommit mid-asm hook (title_state_product_bridge.cpp / title_state_link_override.cpp), on the main thread right
// after sub_8235C798 publishes the render list.
void ThpsP8NoteRenderListPublished() { thps::ring_wait::NoteMainPublished(); }
REXCVAR_DEFINE_BOOL(native_worker_timing, false, "Native",
                    "Measurement: the render worker's walk (draws and the draw hook) against its render body (the present and its waits), logged "
                    "every 600 iterations.");
REXCVAR_DEFINE_BOOL(native_worker_schedstat, false, "Native",
                    "Measurement (with native_worker_timing_file): worker.csv gains walk_run_delay_ms and walk_slices, the "
                    "render worker's run-queue wait and times scheduled in over each walk (/proc/thread-self/schedstat). A walk's off-CPU time "
                    "(walk_ms - walk_cpu_ms) is then preemption (the run delay) or blocking (the rest): off-CPU walks that drop "
                    "a vblank tick are one or the other.");
namespace {
// native_worker_schedstat: the calling thread's cumulative run-queue wait (ns) and timeslice count; false when unreadable.
bool ReadThreadSchedstat(std::uint64_t& run_delay_ns, std::uint64_t& slices) {
  static thread_local int fd = -2;
  if (fd == -2) fd = ::open("/proc/thread-self/schedstat", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  char buffer[128];
  const ssize_t n = ::pread(fd, buffer, sizeof buffer - 1, 0);
  if (n <= 0) return false;
  buffer[n] = 0;
  unsigned long long on_cpu = 0, delay = 0, count = 0;
  if (std::sscanf(buffer, "%llu %llu %llu", &on_cpu, &delay, &count) != 3) return false;
  run_delay_ns = delay;
  slices = count;
  return true;
}
}  // namespace
REXCVAR_DEFINE_BOOL(native_async_measure_io, true, "Native",
                    "Measurement files off the frame threads (async_measure_io.h): worker.csv, present.csv, shown.csv "
                    "and the presenter's per-present stdout line are appended to memory and written by a background thread (thps-measureio) "
                    "every 250 ms, so an ext4 journal commit (~every 5 s on the Deck's /home) never sleeps a walk, compose or window step. "
                    "Same bytes, same order per file. On by default: it only changes how measurement output is "
                    "written; false is the old synchronous writes.");
REXCVAR_DEFINE_STRING(native_worker_timing_file, "", "Native",
                      "Measurement: one CSV row per render worker iteration - the wall clock at its end, its walk, its body and the part of the body "
                      "the frame-rate lock spent blocked (frame_lock_wait.h) - to line up with native_present_timings_file by epoch_ms. Empty: off.");
// Arm the render gate the body tests.
//
// `sub_8234E200` returns immediately when the byte at `0x827F0000` is zero. With no GPU the frame's edits are complete, so
// the gate is satisfiable natively: it is set here, before the body, and the body keeps every other decision it makes.
extern "C" REX_FUNC(sub_8234E200) {
  thps::native_runtime::t_render_worker = true;
  if (REXCVAR_GET(guest_native_render_gate_arm) && base[thps::ring_wait::kRenderGate] == 0) {
    base[thps::ring_wait::kRenderGate] = 1;
    static std::atomic<std::uint32_t> armed{0};
    if (armed.fetch_add(1, std::memory_order_relaxed) < 4) {
      REXLOG_INFO("render gate: armed 0x827F0000 before the render body (it read 0)");
    }
  }
  // The worker's iteration ends here, after its walk. It is counted only when the ring is active, which is when the body runs.
  const bool iteration = base[thps::ring_wait::kRenderGate] != 0;
  thps::ring_wait::TraceHandshake(iteration ? "body-run" : "body-gated", static_cast<std::uint32_t>(ctx.lr), 0);
  if (iteration) thps::ring_wait::NoteIterationStarted();
  // Measurement (native_worker_timing): the worker's walk (from the previous body's end to this one: the draws and our hook) against the body
  // (the present and its waits), in heavy and light iterations, every 600 iterations.
  static std::chrono::steady_clock::time_point last_end{};
  thps::native_scene_draw::DrainDeferredCaptures();   // native_deferred_capture: the walk's records complete before the body takes them
  thps::native_scene_draw::VerifyCaptureReplays();   // native_capture_replay_verify: where a deferred capture would have to be done
  thps::native_scene_draw::WalkWatchEnd();
  thps::native_runtime::NoteWalkPhase(false);   // native_recycle_walk_gate
  const auto body_begin = std::chrono::steady_clock::now();
  static thread_local std::uint64_t g_walk_cpu_begin = 0;
  static thread_local std::uint64_t g_walk_delay_begin = 0, g_walk_slices_begin = 0;   // native_worker_schedstat
  if (static const bool to_file = !REXCVAR_GET(native_worker_timing_file).empty(); to_file) {
    timespec ts{};
    ::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    g_walk_cpu_begin = std::uint64_t(ts.tv_sec) * 1'000'000'000ull + std::uint64_t(ts.tv_nsec);
    if (static const bool sched = REXCVAR_GET(native_worker_schedstat); sched) ReadThreadSchedstat(g_walk_delay_begin, g_walk_slices_begin);
  }
  {
    const auto* retire = thps::ring_wait::Block();
    thps::flight::Scope flight_scope(thps::flight::kWorkerE200, retire->started, retire->completed);
    __imp__sub_8234E200(ctx, base);
  }
  if (iteration) PeekGuest();
  if (iteration) PinWalkOnce();
  thps::native_scene_draw::WalkWatchBegin();
  if (iteration) thps::native_runtime::NoteWalkPhase(true);   // native_recycle_walk_gate
  if (static const bool to_file = !REXCVAR_GET(native_worker_timing_file).empty(); to_file && iteration) {
    // Per iteration: the walk is the previous body's end to this body's start (the draws and the draw hook), the body the present and its waits.
    static std::FILE* file = [] {
      std::FILE* f = thps::async_io::OpenForWrite(REXCVAR_GET(native_worker_timing_file).c_str(), REXCVAR_GET(native_async_measure_io));
      if (f) std::fprintf(f, "epoch_ms,walk_ms,body_ms,lock_blocked_ms,walk_cpu_ms,present_ms,ui_ms,begin_ms,stream_wait_ms,post_wait_ms,records,chain_ms,main_prod_ms,main_cpu_ms,main_pulses,catch_ups,vblank_drops,vblank_deferred%s,lock_wake_us\n",
                          REXCVAR_GET(native_worker_schedstat) ? ",walk_run_delay_ms,walk_slices" : "");
      return f;
    }();
    static std::chrono::steady_clock::time_point previous_end{};
    static std::uint64_t blocked_before = 0, late_before = 0, drops_before = 0, deferred_before = 0, rows = 0;
    static std::uint64_t wakes_before = 0;
    static std::int64_t wake_lag_before = 0;
    // The present tail's parts (native_tail_timing.h), as deltas since the previous row.
    namespace tt = thps::tail_timing;
    static std::uint64_t tail_before[7] = {};
    const std::uint64_t tail_now[7] = {tt::g_present_ns.load(std::memory_order_relaxed), tt::g_ui_ns.load(std::memory_order_relaxed),
                                       tt::g_begin_ns.load(std::memory_order_relaxed), tt::g_stream_wait_ns.load(std::memory_order_relaxed),
                                       tt::g_post_wait_ns.load(std::memory_order_relaxed), tt::g_records.load(std::memory_order_relaxed),
                                       tt::g_chain_ns.load(std::memory_order_relaxed)};
    // The thread's own CPU time: a walk whose wall time exceeds it was off the CPU (blocked or preempted) for the difference.
    static std::uint64_t cpu_previous_end = 0;
    const auto thread_cpu_ns = [] {
      timespec ts{};
      ::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
      return std::uint64_t(ts.tv_sec) * 1'000'000'000ull + std::uint64_t(ts.tv_nsec);
    };
    const std::uint64_t cpu_body_end = thread_cpu_ns();
    static const bool sched_on = REXCVAR_GET(native_worker_schedstat);
    static std::uint64_t sched_delay_previous_end = 0, sched_slices_previous_end = 0;
    std::uint64_t sched_delay_end = 0, sched_slices_end = 0;
    if (sched_on) ReadThreadSchedstat(sched_delay_end, sched_slices_end);
    const auto body_end = std::chrono::steady_clock::now();
    const std::uint64_t blocked = thps::frame_lock::g_blocked_ns.load(std::memory_order_relaxed);
    const std::uint64_t late = thps::frame_lock::g_late.load(std::memory_order_relaxed);
    const std::uint64_t drops = thps::interrupt_dpc::g_pass_skips.load(std::memory_order_relaxed);
    const std::uint64_t deferred = thps::interrupt_dpc::g_pass_deferred.load(std::memory_order_relaxed);
    if (file && previous_end.time_since_epoch().count() != 0) {
      const auto ms = [](auto d) { return double(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()) / 1.0e6; };
      const auto epoch_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
      const auto tail_ms = [&](int i) { return double(tail_now[i] - tail_before[i]) / 1.0e6; };
      std::fprintf(file, "%lld,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%llu,%.3f,%.3f,%.3f,%llu,%llu,%llu,%llu", (long long)epoch_ms,
                   ms(body_begin - previous_end), ms(body_end - body_begin), double(blocked - blocked_before) / 1.0e6,
                   double(g_walk_cpu_begin - cpu_previous_end) / 1.0e6, tail_ms(0), tail_ms(1), tail_ms(2), tail_ms(3), tail_ms(4),
                   (unsigned long long)(tail_now[5] - tail_before[5]), tail_ms(6),
                   double(thps::ring_wait::g_main_prod_ns.load(std::memory_order_relaxed)) / 1.0e6,
                   double(thps::ring_wait::g_main_prod_cpu_ns.load(std::memory_order_relaxed)) / 1.0e6,
                   (unsigned long long)thps::ring_wait::g_main_prod_pulses.load(std::memory_order_relaxed),
                   (unsigned long long)(late - late_before), (unsigned long long)(drops - drops_before),
                   (unsigned long long)(deferred - deferred_before));
      // native_worker_schedstat: the walk's run-queue wait and times scheduled in, from the previous body's end to this body's start. The row's
      // line is ended here (the fprintf above leaves it open when the columns are on).
      if (sched_on) std::fprintf(file, ",%.3f,%llu", double(g_walk_delay_begin - sched_delay_previous_end) / 1.0e6,
                                 (unsigned long long)(g_walk_slices_begin - sched_slices_previous_end));
      // The frame lock's wake lag over the row's waits that ended on the counter (frame_lock_wait.h), -1 when none.
      const std::uint64_t wakes = thps::frame_lock::g_wakes.load(std::memory_order_relaxed) - wakes_before;
      std::fprintf(file, ",%.1f", wakes != 0u ? double(thps::frame_lock::g_wake_lag_ns.load(std::memory_order_relaxed) - wake_lag_before) /
                                                    1000.0 / double(wakes)
                                              : -1.0);
      std::fputc('\n', file);
      if (++rows % 64 == 0) std::fflush(file);
    }
    previous_end = body_end;
    blocked_before = blocked;
    late_before = late;
    drops_before = drops;
    deferred_before = deferred;
    wakes_before = thps::frame_lock::g_wakes.load(std::memory_order_relaxed);
    wake_lag_before = thps::frame_lock::g_wake_lag_ns.load(std::memory_order_relaxed);
    for (int i = 0; i < 7; ++i) tail_before[i] = tail_now[i];
    cpu_previous_end = cpu_body_end;
    sched_delay_previous_end = sched_delay_end;
    sched_slices_previous_end = sched_slices_end;
  }
  if (REXCVAR_GET(native_worker_timing) && iteration) {
    const auto body_end = std::chrono::steady_clock::now();
    static std::uint64_t n = 0, walk_ns = 0, body_ns = 0, over = 0, walk_max = 0;
    if (last_end.time_since_epoch().count() != 0) {
      const auto walk = std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(body_begin - last_end).count());
      walk_ns += walk;
      body_ns += std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(body_end - body_begin).count());
      walk_max = std::max(walk_max, walk);
      if (walk > 16'000'000ull) ++over;
      if (++n == 600) {
        REXLOG_INFO("native worker timing: 600 iterations, walk {:.2f} ms (max {:.2f}, {} over 16 ms), body {:.2f} ms", double(walk_ns) / 6.0e8,
                    double(walk_max) / 1.0e6, over, double(body_ns) / 6.0e8);
        n = walk_ns = body_ns = over = walk_max = 0;
      }
    }
    last_end = body_end;
  }
  ArmGuestWatch();
  // Before the handshake may release main: the iteration's stream snapshots are all taken (native_defer_streams), whether or not it ran.
  thps::native_scene_draw::DrainDeferredStreams();
  if (iteration) {
    thps::native_scene_draw::VerifyDeferredStreams();
    thps::ring_wait::NoteIterationCompleted();
    AwaitMainPublish(base);
  }
}

// The gate block's unique witness.
//
// `sub_8234DFF8` has exactly one caller in the image, the one-shot display-init block that opens the render gate. Delivery
// begins after that block has run, which is the ordering the hardware has: the interrupt is registered and delivered after
// init, never during it.
extern "C" REX_FUNC(sub_8234DFF8) {
#ifdef THPS_TITLE_STATE_DIAGNOSTICS
  thps::native_runtime::ObserveGateBlockBefore(ctx, base);
#endif
  __imp__sub_8234DFF8(ctx, base);
  thps::interrupt_dpc::NoteDeviceInitialised();
  if (thps::interrupt_dpc::Enabled()) {
    thps::interrupt_dpc::Start();
  }
#ifdef THPS_TITLE_STATE_DIAGNOSTICS
  thps::native_runtime::ObserveGateBlockAfter(ctx, base);
#endif
}

// ---------------------------------------------------------------- render-job arena

extern "C" REX_FUNC(sub_8234AA98) {
  if (REXCVAR_GET(guest_native_job_arena)) {
    auto* runtime = rex::Runtime::instance();
    auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
    if (memory != nullptr) {
      constexpr std::uint32_t kJobSize = 312;
      const std::uint32_t block = memory->SystemHeapAlloc(kJobSize);
      if (block != 0) {
        const std::uint32_t owner = ctx.r3.u32;
        const std::uint32_t argument = ctx.r4.u32;
        static std::atomic<std::uint32_t> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
          REXLOG_INFO("job arena: allocated job={:08X} from the system heap (pool owner={:08X})", block, owner);
        }
        {
          std::uint32_t low = thps::job_arena::Low().load(std::memory_order_relaxed);
          while (block < low && !thps::job_arena::Low().compare_exchange_weak(low, block)) {
          }
          std::uint32_t high = thps::job_arena::High().load(std::memory_order_relaxed);
          while (block + kJobSize > high && !thps::job_arena::High().compare_exchange_weak(high, block + kJobSize)) {
          }
        }
        thps::flight::Note(thps::flight::kFactory, 0, block, owner, argument);
        ctx.r3.u32 = block;
        ctx.r4.u32 = owner;
        ctx.r5.u32 = argument;
        ctx.r6.u32 = 0;
        sub_8234AB70(ctx, base);
        ctx.r3.u32 = block;
        return;
      }
    }
  }
  __imp__sub_8234AA98(ctx, base);
}

// ---------------------------------------------------------------- shadow view probe (measurement)

// The resource field (+308) of each shadow view the title looks up (sub_82322478) and claims into a render job (sub_8235C590). The
// claim copies +308 from its source, so a zero here is the value the render walk later binds. Logged when it changes for an object.
REXCVAR_DEFINE_BOOL(native_view_probe, false, "Native",
                    "Measurement: log the resource field (+308) of each shadow view the title looks up and claims, when it changes.");

namespace {
std::mutex& ViewProbeMutex() {
  static std::mutex mutex;
  return mutex;
}
std::map<std::uint32_t, std::uint32_t>& ViewProbeLast() {
  static std::map<std::uint32_t, std::uint32_t> last;
  return last;
}
std::atomic<std::uint32_t> g_view_probe_lines{0};

std::uint32_t ViewProbeWord(std::uint32_t address) {
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
  const auto* p = memory != nullptr ? memory->TranslateVirtual<const std::uint8_t*>(address) : nullptr;
  if (p == nullptr) return 0xFFFFFFFFu;
  return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
}

void ViewProbeNote(const char* site, std::uint32_t object, std::uint32_t caller) {
  if (object == 0u || object == 0xFFFFFFFFu) return;
  const std::uint32_t field = ViewProbeWord(object + 308u);
  std::lock_guard lock(ViewProbeMutex());
  auto& last = ViewProbeLast();
  const auto found = last.find(object);
  const bool known = found != last.end();
  const std::uint32_t previous = known ? found->second : 0u;
  if (known && previous == field) return;
  last[object] = field;
  if (g_view_probe_lines.fetch_add(1, std::memory_order_relaxed) >= 800u) return;
  REXLOG_INFO("native view probe: site={} object={:08X} plus308={:08X} previous={:08X} known={} plus24={:08X} plus0={:08X} "
              "caller={:08X} swap_low={:08X}",
              site, object, field, previous, known, ViewProbeWord(object + 24u), ViewProbeWord(object), caller,
              ViewProbeWord(0x82970A14u));
}
}  // namespace

extern "C" REX_FUNC(sub_82322478) {
  const std::uint32_t caller = std::uint32_t(ctx.lr);
  __imp__sub_82322478(ctx, base);
  if (REXCVAR_GET(native_view_probe)) ViewProbeNote("lookup", ctx.r3.u32, caller);
}

void ThpsP8TargetRaceNoteClaim(std::uint8_t* base, std::uint32_t manager);   // target_race_probe.h (native_target_race_probe)
extern "C" REX_FUNC(sub_8235C590) {
  if (REXCVAR_GET(native_view_probe)) ViewProbeNote("claim", ctx.r4.u32, std::uint32_t(ctx.lr));
  const std::uint32_t manager = ctx.r3.u32;
  __imp__sub_8235C590(ctx, base);
  ThpsP8TargetRaceNoteClaim(base, manager);
}

// ---------------------------------------------------------------- UI text path

// The text flush: the sheet a text draw samples is the one its flush computes from the decomp's own chain
// (face -> *(face+0x20098) -> +28). Recorded for the draw that follows, and cleared after it.
extern "C" REX_FUNC(sub_8234FCA0) {
  const std::uint32_t self = ctx.r3.u32;
  auto* flush_runtime = rex::Runtime::instance();
  auto* flush_memory = flush_runtime != nullptr ? flush_runtime->memory() : nullptr;
  const auto guest32 = [flush_memory](std::uint32_t address) -> std::uint32_t {
    const auto* q = flush_memory != nullptr ? flush_memory->TranslateVirtual<const std::uint8_t*>(address) : nullptr;
    if (q == nullptr) return 0;
    return (std::uint32_t(q[0]) << 24) | (std::uint32_t(q[1]) << 16) | (std::uint32_t(q[2]) << 8) | std::uint32_t(q[3]);
  };
  const std::uint32_t override_face = guest32(0x827E4B88u);
  const std::uint32_t face = override_face != 0 ? override_face : guest32(self + 32u);
  const std::uint32_t chain = face != 0 ? guest32(face + 0x20098u) : 0u;
  const std::uint32_t sheet = chain != 0 ? guest32(chain + 28u) : 0u;
  thps::ui_texture::SetCurrentBatch(sheet);
#ifdef THPS_TITLE_STATE_DIAGNOSTICS
  thps::native_runtime::ObserveTextFlush(ctx, base, face, chain, sheet);
#endif
  __imp__sub_8234FCA0(ctx, base);
  thps::ui_texture::SetCurrentBatch(0);
}

// The UI draw. Text quads (primitive 13, a multiple of four vertices, at most 4096) are appended to the UI batch list,
// each with the sheet its flush selected. Rect-list panels are opt-in (native_rect_panels).
REXCVAR_DECLARE(bool, native_draw_census);
REXCVAR_DECLARE(std::string, native_mark_capture_dir);

// How many times this channel has seen this object before this call; counts the call. Per object, so a probe can bound its logs and
// take a one-off dump without a whole-log cap that the chain's copies would use up before the menu's own destinations are reached.
int SeenBefore(int channel, std::uint32_t object) {
  static std::mutex mutex;
  static std::map<std::pair<int, std::uint32_t>, int> seen;
  std::lock_guard<std::mutex> guard(mutex);
  return seen[{channel, object}]++;
}

// The first four calls per object on a channel, for logs.
bool TakeLogSlot(int channel, std::uint32_t object) { return SeenBefore(channel, object) < 4; }

// Measurement (native_draw_census): the user-pointer quads the menu draws (primitive 6 with four vertices: a triangle strip, so a
// quad) are the non-indexed draws a white quad can be. Logged for the first four calls per sampled texture object: the object's base
// and size, the render target bound at the call, and the four vertex positions as the title wrote them (big-endian floats).
// Measurement: the rect-list panels (primitive 8, three vertices), the first four calls. Their three vertices as written, the render
// target, and the device's vertex and pixel constant banks (four float4s each), to decode where the guest's vertex shader puts them.
void LogRectPanel(PPCContext& ctx, std::uint8_t* base) {
  if (ctx.r4.u32 != 8u || ctx.r5.u32 != 3u || ctx.r6.u32 == 0u || ctx.r3.u32 == 0u) return;
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
  if (memory == nullptr) return;
  const auto guest_word = [&](std::uint32_t address) -> std::uint32_t {
    if (address < 4u) return 0xFFFFFFFFu;
    auto* heap = memory->LookupHeap(address);
    if (heap == nullptr || heap->QueryRangeAccess(address, address + 3u) == rex::memory::PageAccess::kNoAccess) return 0xFFFFFFFFu;
    const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
    return p != nullptr ? (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3] : 0xFFFFFFFFu;
  };
  const auto f = [&](std::uint32_t address) {
    const std::uint32_t bits = guest_word(address);
    float value = 0.f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  };
  std::uint32_t rt0 = 0;
  std::uint32_t raw = 0;
  std::memcpy(&raw, base + ctx.r3.u32 + 12168u, sizeof(raw));
  rt0 = __builtin_bswap32(raw);
  // The first panel per render target, so every target the panels draw into is named once with its extent.
  static std::mutex panel_mutex;
  static std::map<std::uint32_t, int> seen_targets;
  {
    std::lock_guard<std::mutex> guard(panel_mutex);
    if (seen_targets[rt0]++ >= 1) return;
  }
  const std::uint32_t v = ctx.r6.u32, stride = ctx.r7.u32;
  const std::uint32_t device = ctx.r3.u32;
  REXLOG_INFO("native panel: rt0={:08X} stride={} v0=({:.3f},{:.3f},{:.3f},{:.3f}) v1=({:.3f},{:.3f},{:.3f},{:.3f}) "
              "v2=({:.3f},{:.3f},{:.3f},{:.3f}) col0={:08X} uv0=({:.4f},{:.4f})",
              rt0, stride, f(v), f(v + 4u), f(v + 8u), f(v + 12u), f(v + stride), f(v + stride + 4u), f(v + stride + 8u),
              f(v + stride + 12u), f(v + 2u * stride), f(v + 2u * stride + 4u), f(v + 2u * stride + 8u), f(v + 2u * stride + 12u),
              guest_word(v + 16u), f(v + 20u), f(v + 22u));
  char bank[512];
  std::snprintf(bank, sizeof bank, "vbank=");
  std::string text = bank;
  for (std::uint32_t i = 0; i < 16u; ++i) {
    char word[16];
    std::snprintf(word, sizeof word, "%.4f ", f(device + 1792u + i * 4u));
    text += word;
  }
  text += " pbank=";
  for (std::uint32_t i = 0; i < 16u; ++i) {
    char word[16];
    std::snprintf(word, sizeof word, "%.4f ", f(device + 5888u + i * 4u));
    text += word;
  }
  REXLOG_INFO("native panel banks: {}", text);
}

void LogUserPointerQuad(PPCContext& ctx, std::uint8_t* base) {
  if (ctx.r4.u32 != 6u || ctx.r5.u32 != 4u || ctx.r6.u32 == 0u) return;
  const std::uint32_t texture = thps::ui_texture::Resource().load(std::memory_order_relaxed);
  if (!TakeLogSlot(1, texture)) return;
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
  if (memory == nullptr) return;
  const auto guest_word = [&](std::uint32_t address) -> std::uint32_t {
    if (address < 4u) return 0xFFFFFFFFu;
    auto* heap = memory->LookupHeap(address);
    if (heap == nullptr || heap->QueryRangeAccess(address, address + 3u) == rex::memory::PageAccess::kNoAccess) return 0xFFFFFFFFu;
    const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
    return p != nullptr ? (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3] : 0xFFFFFFFFu;
  };
  const auto float_at = [&](std::uint32_t address) -> float {
    const std::uint32_t bits = guest_word(address);
    float value = 0.f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  };
  std::uint32_t rt0 = 0;
  if (ctx.r3.u32 != 0u) {
    std::uint32_t raw = 0;
    std::memcpy(&raw, base + ctx.r3.u32 + 12168u, sizeof(raw));
    rt0 = __builtin_bswap32(raw);
  }
  const std::uint32_t v = ctx.r6.u32, stride = ctx.r7.u32, size = guest_word(texture + 0x24u);
  REXLOG_INFO("native quad: texture={:08X} base={:08X} size={}x{} rt0={:08X} stride={} "
              "v0=({:.1f},{:.1f},{:.3f},{:.3f}) v1=({:.1f},{:.1f},{:.3f},{:.3f}) v2=({:.1f},{:.1f},{:.3f},{:.3f}) v3=({:.1f},{:.1f},{:.3f},{:.3f})",
              texture, guest_word(texture + 0x20u) & 0xFFFFF000u, (size & 0x1FFFu) + 1u, ((size >> 13) & 0x1FFFu) + 1u, rt0, stride,
              float_at(v), float_at(v + 4u), float_at(v + 8u), float_at(v + 12u),
              float_at(v + stride), float_at(v + stride + 4u), float_at(v + stride + 8u), float_at(v + stride + 12u),
              float_at(v + 2u * stride), float_at(v + 2u * stride + 4u), float_at(v + 2u * stride + 8u), float_at(v + 2u * stride + 12u),
              float_at(v + 3u * stride), float_at(v + 3u * stride + 4u), float_at(v + 3u * stride + 8u), float_at(v + 3u * stride + 12u));
  // What the sampled texture holds in guest memory: its non-zero bytes over the base level, RGBA8 assumed. A count, not a verdict; a
  // texture nothing has written reads as all zero here.
  const std::uint32_t data = 0xA0000000u | (guest_word(texture + 0x20u) & 0x1FFFFFFFu & 0xFFFFF000u);
  const std::uint32_t width = (size & 0x1FFFu) + 1u, height = ((size >> 13) & 0x1FFFu) + 1u;
  const std::size_t bytes = std::size_t(width) * height * 4u;
  std::size_t nonzero = 0;
  const bool first = SeenBefore(2, texture) == 0;
  if (auto* heap = memory->LookupHeap(data);
      heap != nullptr && heap->QueryRangeAccess(data, data + std::uint32_t(bytes) - 1u) != rex::memory::PageAccess::kNoAccess) {
    if (const auto* p = memory->TranslateVirtual<const std::uint8_t*>(data); p != nullptr) {
      for (std::size_t i = 0; i < bytes; ++i) nonzero += p[i] != 0;
    }
  }
  REXLOG_INFO("native quad data: texture={:08X} data={:08X} bytes={} nonzero={}", texture, data, bytes, nonzero);
  // One PNG per object, decoded the way the scene decodes its textures, in the scratch marks directory (game content, not committed).
  const std::string dir = REXCVAR_GET(native_mark_capture_dir);
  if (first && !dir.empty()) {
    char name[256];
    std::snprintf(name, sizeof name, "%s/quadtex-%08X.png", dir.c_str(), texture);
    thps::native_scene_draw::DumpStage0Texture(ctx.r3.u32, name);
  }
}

extern "C" REX_FUNC(sub_823B42A8) {
  thps::draw_caller_census::Note(thps::draw_caller_census::kUserPointer, ctx, base, ctx.r5.u32);
  // The DrawPrimitiveUP census (native_draw_census), in both builds: the rect-list panels and the text quads are the user-pointer
  // draws, and this entry sees every one of them. It was diagnostics-only, so the player build never counted them.
  thps::menu_census::NoteDraw(thps::menu_census::kUserPointer, ctx, base, ctx.r4.u32, ctx.r5.u32, 0u);
  thps::native_scene_draw::TraceUserPointer(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  thps::native_scene_draw::NoteChainDraw(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  const std::size_t batches_before = thps::ui_batch::Pending();
  if (REXCVAR_GET(native_draw_census)) {
    LogUserPointerQuad(ctx, base);
    LogRectPanel(ctx, base);
  }
#ifdef THPS_TITLE_STATE_DIAGNOSTICS
  thps::native_runtime::ObserveUiUp(ctx, base);
#endif
  if (REXCVAR_GET(native_rect_panels) && ctx.r4.u32 == 8u && ctx.r5.u32 == 3u && ctx.r7.u32 == 24u) {
    auto* rect_runtime = rex::Runtime::instance();
    auto* rect_memory = rect_runtime != nullptr ? rect_runtime->memory() : nullptr;
    const std::uint32_t rect_texture = thps::ui_texture::Resource().load(std::memory_order_relaxed);
    if (rect_memory != nullptr && rect_texture != 0u && ctx.r6.u32 != 0u) {
      std::uint32_t rect_fetch[6] = {};
      for (std::uint32_t i = 0; i < 6; ++i) {
        const auto* q = rect_memory->TranslateVirtual<const std::uint8_t*>(rect_texture + 0x1Cu + 4u * i);
        if (q != nullptr) {
          rect_fetch[i] = (std::uint32_t(q[0]) << 24) | (std::uint32_t(q[1]) << 16) | (std::uint32_t(q[2]) << 8) | std::uint32_t(q[3]);
        }
      }
      const auto* rect_source = rect_memory->TranslateVirtual<const std::uint8_t*>(ctx.r6.u32);
      const auto* rect_device = rect_memory->TranslateVirtual<const std::uint8_t*>(ctx.r3.u32);
      thps::ui_batch::AlphaState rect_alpha;
      rect_alpha.known = thps::native_scene_draw::AlphaControlFor(ctx.r3.u32, &rect_alpha.color_control, &rect_alpha.reference_bits);
      thps::ui_batch::AppendRect(rect_source, ctx.r6.u32, rect_texture, rect_fetch, rect_device,
                                 thps::native_scene_draw::BlendControlFor(ctx.r3.u32), rect_alpha);
    }
  }
  const std::uint32_t count = ctx.r5.u32;
  // native_scene_user_pointer: a strip quad into RT0 goes to the scene like a DrawPrimitive; FinishDraw after the call takes the stream it bound.
  bool scene_quad = false;
  if (REXCVAR_GET(native_scene_user_pointer) && ctx.r4.u32 == 6u && count == 4u && ctx.r3.u32 != 0u && ctx.r6.u32 != 0u) {
    std::uint32_t raw = 0;
    std::memcpy(&raw, base + ctx.r3.u32 + 12168u, sizeof(raw));
    const std::uint32_t rt0 = __builtin_bswap32(raw);
    if (rt0 != 0u)
      scene_quad = thps::native_scene_draw::SubmitDrawPrimitive(ctx.r3.u32, 6u, 0u, 4u, rt0, std::int32_t(thps::ui_batch::Pending()), ctx.r6.u32,
                                                                ctx.r7.u32);
  }
  // native_ripple_quads: inside the water ripple pass a quad list into RT0 is a ripple sprite (a world-space quad the vertex program projects),
  // drawn into the ripple target under the pass's stencil; it goes to the scene like a DrawPrimitive, never to the UI layer.
  if (!scene_quad && REXCVAR_GET(native_ripple_quads) && thps::native_scene_draw::RipplePass() && ctx.r4.u32 == 13u && count != 0u &&
      (count % 4u) == 0u && ctx.r3.u32 != 0u && ctx.r6.u32 != 0u) {
    std::uint32_t raw = 0;
    std::memcpy(&raw, base + ctx.r3.u32 + 12168u, sizeof(raw));
    const std::uint32_t rt0 = __builtin_bswap32(raw);
    if (rt0 != 0u) scene_quad = thps::native_scene_draw::SubmitDrawPrimitive(ctx.r3.u32, 13u, 0u, count, rt0, -1, ctx.r6.u32, ctx.r7.u32);
  }
  // native_chain_ordered: the postfx chain's rect draws (primitive 8, three corners, stride 24, the chain's vertex program) into whatever the RT0
  // slot holds - the chain's own targets and RT0 itself - are recorded as chain ops, with the call's vertices.
  if (!scene_quad && thps::native_scene_draw::ChainOrdered() && ctx.r4.u32 == 8u && count == 3u && ctx.r7.u32 == 24u && ctx.r3.u32 != 0u &&
      ctx.r6.u32 != 0u) {
    std::uint32_t raw = 0;
    std::memcpy(&raw, base + ctx.r3.u32 + 12168u, sizeof(raw));
    const std::uint32_t target = __builtin_bswap32(raw);
    if (target != 0u && thps::native_scene_draw::ChainRectProgramBound())
      scene_quad = thps::native_scene_draw::SubmitDrawPrimitive(ctx.r3.u32, 8u, 0u, 3u, target, -1, ctx.r6.u32, 24u, true);
  }
  if (!scene_quad && ctx.r4.u32 == 13u && count != 0 && (count % 4u) == 0u && count <= 4096u) {
    auto* runtime = rex::Runtime::instance();
    auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
    const auto* source = (memory != nullptr && ctx.r6.u32 != 0)
                             ? memory->TranslateVirtual<const std::uint8_t*>(ctx.r6.u32)
                             : nullptr;
    if (source != nullptr) {
      const std::uint32_t flush_sheet = thps::ui_texture::GetCurrentBatch();
      const std::uint32_t texture_now =
          flush_sheet != 0 ? flush_sheet : thps::ui_texture::Resource().load(std::memory_order_relaxed);
      const auto* device = memory->TranslateVirtual<const std::uint8_t*>(ctx.r3.u32);
      thps::ui_batch::UpCalls().fetch_add(1, std::memory_order_relaxed);
      std::uint32_t fetch_now[6] = {};
      if (texture_now != 0) {
        for (int i = 0; i < 6; ++i) {
          const auto* q = memory->TranslateVirtual<const std::uint8_t*>(texture_now + 0x1Cu + 4u * std::uint32_t(i));
          if (q != nullptr) {
            fetch_now[i] = (std::uint32_t(q[0]) << 24) | (std::uint32_t(q[1]) << 16) | (std::uint32_t(q[2]) << 8) |
                           std::uint32_t(q[3]);
          }
        }
      }
      thps::ui_batch::AlphaState alpha;
      alpha.known = thps::native_scene_draw::AlphaControlFor(ctx.r3.u32, &alpha.color_control, &alpha.reference_bits);
      thps::ui_batch::Append(source, count, ctx.r6.u32, texture_now, fetch_now, device,
                             thps::native_scene_draw::BlendControlFor(ctx.r3.u32), ctx.r7.u32,
                             ctx.r7.u32 == 36u ? thps::ui_texture::Stage1Resource().load(std::memory_order_relaxed) : 0u, alpha);
    }
  }
  __imp__sub_823B42A8(ctx, base);
  // The blend and alpha test read above are the previous draw's: this draw's raster is flushed inside the call. After the movie's opaque
  // strip, a faded HUD sprite drawn next took its one/zero blend and showed as a black box over every FMV.
  if (thps::ui_batch::Pending() > batches_before) {
    thps::ui_batch::AlphaState after;
    after.known = thps::native_scene_draw::AlphaControlFor(ctx.r3.u32, &after.color_control, &after.reference_bits);
    thps::ui_batch::Restate(batches_before, thps::native_scene_draw::BlendControlFor(ctx.r3.u32), after);
  }
  if (scene_quad) thps::native_scene_draw::FinishDraw();
}

// ---------------------------------------------------------------- guest clear colour

// The resolve publishes the clear colour the title draws the frame over (its colour pointer is in r10). The native
// presenter composes the UI over that colour.
REXCVAR_DEFINE_BOOL(native_resolve_log, false, "Native",
                    "Measurement: log the first resolves' source rectangle, point, destination texture size and level.");

REXCVAR_DEFINE_BOOL(native_clear_census, false, "Native",
                    "Measurement: log every clear the title issues - the clear routine's rectangle, flags, colour, depth and stencil, and every resolve that carries a clear colour - with "
                    "the number of scene draws queued before it. This is the order position a faithful renderer has to clear at.");
extern "C" REX_FUNC(sub_823BC4B8) {
  thps::native_scene_draw::BeginChainResolve(ctx.r3.u32);
  if (REXCVAR_GET(native_resolve_log)) {
    static std::atomic<std::uint32_t> logged{0};
    if (logged.load(std::memory_order_relaxed) < 4000u) {
      auto* runtime = rex::Runtime::instance();
      auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
      // Checked before every read: an argument that is not a pointer must not fault the guest (a host read of an unmapped address does).
      const auto word = [&](std::uint32_t address) -> std::uint32_t {
        if (memory == nullptr || address < 4u) return 0xFFFFFFFFu;
        auto* heap = memory->LookupHeap(address);
        if (heap == nullptr || heap->QueryRangeAccess(address, address + 3u) == rex::memory::PageAccess::kNoAccess) return 0xFFFFFFFFu;
        const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
        return p != nullptr ? (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3] : 0xFFFFFFFFu;
      };
      const std::uint32_t rect = ctx.r5.u32, point = ctx.r7.u32, texture = ctx.r6.u32;
      const std::uint32_t size = word(texture + 0x24u);
      // Four copies per destination object, of any size. The budget is per object: the chain's own copies used up the old whole-log
      // cap before the menu's destinations were reached, so AEA1E030 never appeared in a log.
      if (TakeLogSlot(0, texture)) {
      REXLOG_INFO("resolve log: flags={:08X} source_rect={:08X} rect=({},{},{},{}) texture={:08X} texture_w={} texture_h={} "
                  "base={:08X} point={:08X} point=({},{}) level={} slice={}",
                  ctx.r4.u32, rect, std::int32_t(word(rect)), std::int32_t(word(rect + 4u)), std::int32_t(word(rect + 8u)),
                  std::int32_t(word(rect + 12u)), texture, (size & 0x1FFFu) + 1u, ((size >> 13) & 0x1FFFu) + 1u,
                  word(texture + 0x20u) & 0xFFFFF000u, point, std::int32_t(word(point)), std::int32_t(word(point + 4u)),
                  ctx.r8.u32, ctx.r9.u32);
      }
    }
  }
  // Every resolve, not only the ones that carry a clear colour, drives the RT0 mark (native_rt0_debug). RT0 is the scene
  // render target the device binds at slot 0: the binder stores it at device + 12168 (sub_823B9440, 3042 * 4).
  if (REXCVAR_GET(native_clear_census) && ctx.r10.u32 != 0u) {
    // A resolve that carries a clear colour: its source rectangle is the region it clears, so a resolve limited to a small rectangle is a rect clear
    // and one that covers the source target is the frame's clear. Logged with the draws already queued, which is the position it has in the stream.
    // Every read is range-checked: an argument that is not a pointer must not fault the guest.
    auto* census_runtime = rex::Runtime::instance();
    auto* census_memory = census_runtime != nullptr ? census_runtime->memory() : nullptr;
    const auto readable = [&](std::uint32_t address, std::uint32_t bytes) {
      if (census_memory == nullptr || address < 4u) return false;
      auto* heap = census_memory->LookupHeap(address);
      return heap != nullptr && heap->QueryRangeAccess(address, address + bytes - 1u) != rex::memory::PageAccess::kNoAccess;
    };
    const auto dword_at = [&](std::uint32_t address) -> std::uint32_t {
      if (!readable(address, 4u)) return 0u;
      const auto* p = census_memory->TranslateVirtual<const std::uint8_t*>(address);
      return p != nullptr ? (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3] : 0u;
    };
    const auto signed_at = [&](std::uint32_t address) { return std::int32_t(dword_at(address)); };
    const auto float_at = [&](std::uint32_t address, unsigned index) {
      const std::uint32_t bits = dword_at(address + index * 4u);
      float value = 0.f;
      std::memcpy(&value, &bits, sizeof(value));
      return value;
    };
    const std::uint32_t size = dword_at(ctx.r6.u32 + 0x24u);
    REXLOG_INFO("native clear census: resolve clear flags={:08X} src_rect=({},{}..{},{}) dest={}x{} point=({},{}) level={} slice={} "
                "colour=({:.3f},{:.3f},{:.3f},{:.3f}) queued={}",
                ctx.r4.u32, signed_at(ctx.r5.u32), signed_at(ctx.r5.u32 + 4u), signed_at(ctx.r5.u32 + 8u), signed_at(ctx.r5.u32 + 12u),
                (size & 0x1FFFu) + 1u, ((size >> 13) & 0x1FFFu) + 1u, signed_at(ctx.r7.u32), signed_at(ctx.r7.u32 + 4u), ctx.r8.u32, ctx.r9.u32,
                float_at(ctx.r10.u32, 0), float_at(ctx.r10.u32, 1), float_at(ctx.r10.u32, 2), float_at(ctx.r10.u32, 3),
                thps::native_scene_draw::QueuedCount());
  }
  // The resolve destinations, for composition: the title composites its picture-in-picture inset from a texture it resolves into, and that texture's guest
  // memory is never written by our path.
  if (ctx.r6.u32 != 0u) {
    auto* target_runtime = rex::Runtime::instance();
    auto* target_memory = target_runtime != nullptr ? target_runtime->memory() : nullptr;
    const auto* words = target_memory != nullptr ? target_memory->TranslateVirtual<const std::uint8_t*>(ctx.r6.u32 + 0x20u) : nullptr;
    if (words != nullptr) {
      const std::uint32_t base_word = (std::uint32_t(words[0]) << 24) | (std::uint32_t(words[1]) << 16) | (std::uint32_t(words[2]) << 8) | words[3];
      const std::uint32_t size_word = (std::uint32_t(words[4]) << 24) | (std::uint32_t(words[5]) << 16) | (std::uint32_t(words[6]) << 8) | words[7];
      thps::native_scene_draw::NoteResolvedTarget(base_word & 0xFFFFF000u, (size_word & 0x1FFFu) + 1u, ((size_word >> 13) & 0x1FFFu) + 1u, ctx.r6.u32);
    }
  }
  thps::native_presenter::NoteRt0Resolve(ctx.r3.u32, ctx.r6.u32);
  thps::native_scene_draw::TraceResolve(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r10.u32);
  {
    // Measurement (native_rt_census): resolves while RT0 is bound, the clears among them, and the destinations.
    std::uint32_t raw = 0;
    if (ctx.r3.u32 != 0u) std::memcpy(&raw, base + ctx.r3.u32 + 12168u, sizeof(raw));
    if (__builtin_bswap32(raw) != 0u) {
      thps::native_scene_draw::NoteOrder("resolve", ctx.r6.u32);
      // The destination sheet, keyed as the UI atlas keys it: the fetch's physical base (dword 1, bits 12-28) in the virtual window.
      if (auto* marker_runtime = rex::Runtime::instance(); marker_runtime != nullptr && marker_runtime->memory() != nullptr &&
          ctx.r6.u32 != 0u) {
        const auto* object = marker_runtime->memory()->TranslateVirtual<const std::uint8_t*>(ctx.r6.u32 + 0x20u);
        if (object != nullptr) {
          const std::uint32_t fetch1 = (std::uint32_t(object[0]) << 24) | (std::uint32_t(object[1]) << 16) |
                                       (std::uint32_t(object[2]) << 8) | std::uint32_t(object[3]);
          // The source and size for the ordered chain: the target the resolve reads (the RT0 slot), the destination's size word (+0x24), and the
          // source rectangle the title passed (r5, four signed words, or none).
          const auto* size_bytes = marker_runtime->memory()->TranslateVirtual<const std::uint8_t*>(ctx.r6.u32 + 0x24u);
          const std::uint32_t size = size_bytes == nullptr ? 0u : (std::uint32_t(size_bytes[0]) << 24) | (std::uint32_t(size_bytes[1]) << 16) |
                                                                     (std::uint32_t(size_bytes[2]) << 8) | std::uint32_t(size_bytes[3]);
          std::array<std::int32_t, 4> rect{-1, -1, -1, -1};
          if (ctx.r5.u32 != 0u)
            if (const auto* r = marker_runtime->memory()->TranslateVirtual<const std::uint8_t*>(ctx.r5.u32); r != nullptr)
              for (int i = 0; i < 4; ++i)
                rect[i] = std::int32_t((std::uint32_t(r[i * 4]) << 24) | (std::uint32_t(r[i * 4 + 1]) << 16) | (std::uint32_t(r[i * 4 + 2]) << 8) |
                                       std::uint32_t(r[i * 4 + 3]));
          const std::uint32_t physical = ((fetch1 & 0x1FFFFFFFu) & ~0xFFFu) + (fetch1 >= 0xE0000000u ? 0x1000u : 0u);
          // The size word holds width-1 and height-1: zero is a 1x1 destination (the exposure pass's history), not an unknown size. Read as
          // unknown, the chain skipped those resolves and every frame's exposure pass sampled an unwritten (zero) history.
          const bool sized = size_bytes != nullptr;
          thps::native_scene_draw::NoteResolve(((fetch1 & 0x1FFFFFFFu) & ~0xFFFu) | 0xA0000000u, __builtin_bswap32(raw),
                                               sized ? (size & 0x1FFFu) + 1u : 0u, sized ? ((size >> 13) & 0x1FFFu) + 1u : 0u, rect,
                                               (physical & 0x1FFFFFFFu) | 0xA0000000u, ctx.r4.u32);
        }
      }
      auto& interval = thps::native_rt_census::Current();
      interval.resolves.fetch_add(1, std::memory_order_relaxed);
      if (ctx.r10.u32 != 0u) interval.resolves_clear.fetch_add(1, std::memory_order_relaxed);
      if (ctx.r10.u32 != 0u) thps::native_scene_draw::NoteSceneTargetClearResolve(__builtin_bswap32(raw));
      thps::native_rt_census::NoteDestination(ctx.r6.u32);
    }
  }
  static std::atomic<std::uint32_t> rt0_logged{0};
  if (rt0_logged.fetch_add(1, std::memory_order_relaxed) < 3) {
    std::uint32_t rt0 = 0;
    if (ctx.r3.u32 != 0) {
      std::uint32_t raw = 0;
      std::memcpy(&raw, base + ctx.r3.u32 + 12168u, sizeof(raw));
      rt0 = __builtin_bswap32(raw);
    }
    REXLOG_INFO("rt0 resolve: device={:08X} texture={:08X} rt0 surface={:08X}", ctx.r3.u32, ctx.r6.u32, rt0);
  }
  const std::uint32_t colour_pointer = ctx.r10.u32;
  if (colour_pointer != 0) {
    auto* runtime = rex::Runtime::instance();
    auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
    if (memory != nullptr) {
      const auto* p = memory->TranslateVirtual<const std::uint8_t*>(colour_pointer);
      if (p != nullptr) {
        const auto read_be_float = [&](int index) -> float {
          const std::uint32_t bits = (std::uint32_t(p[index * 4]) << 24) | (std::uint32_t(p[index * 4 + 1]) << 16) |
                                     (std::uint32_t(p[index * 4 + 2]) << 8) | std::uint32_t(p[index * 4 + 3]);
          float value = 0.f;
          std::memcpy(&value, &bits, sizeof(value));
          return value;
        };
        const float r = read_be_float(0), g = read_be_float(1), b = read_be_float(2), a = read_be_float(3);
        thps::guest_clear::Publish(r, g, b, a);
#ifdef THPS_TITLE_STATE_DIAGNOSTICS
        thps::native_runtime::ObserveResolveClear(ctx, base);
#endif
      }
    }
  }
  __imp__sub_823BC4B8(ctx, base);
}

REX_EXTERN(__imp__sub_823B52A0);
// The title's copy-state routine. The resolve calls it from 823BCE94 with its destination, pitch, format and control already set, so
// the chain reads the copy state here, at the entry (the bridge reads it at the same point).
extern "C" REX_FUNC(sub_823B52A0) {
  if (uint32_t(ctx.lr) == 0x823BCE94u)
    thps::native_scene_draw::NoteChainResolveAt(ctx.r3.u32, ctx.r19.u32, ctx.r1.u32,
                                                {ctx.r23.s32, ctx.r24.s32, ctx.r22.s32, ctx.r21.s32});
  __imp__sub_823B52A0(ctx, base);
}
