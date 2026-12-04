// The native Present: the guest's own swap entry, replaced at the point it hands off to the GPU.
//
// `sub_823BB778` (846 lines, `generated/default/thps_p8_recomp.1.cpp`) is the title's present. It is
// the only caller of `__imp__VdSwap` in the whole image, at `0x823BB908`, and it sets up that call
// itself: front buffer fetch at `r30+28`, the ring slot at `r4 = *(r31+10768)+8`, the system command
// buffer at `r6 = r1+160`, and the resolved front buffer address through `r5`. `VdSwap_entry` then
// writes a `PM4_XE_SWAP` packet into the ring and returns - and the emulated command processor consumes
// that packet, performs the swap, and invokes `sub_823975B8` from the PM4 interrupt path, which is what
// advances the swap counter at `0x82970A10`.
//
// With no GPU plugin none of that exists: the packet is written into a ring nothing reads, no interrupt
// arrives, and the counter never moves. The swap-wait probe never fires either, because the guest never
// reaches the wait loop - it is stopped here.
//
// So presentation happens where the handoff would have: this calls the native presenter and delivers
// the swap completion the emulated GPU would have delivered, then lets the guest body run. The body is
// **not** skipped: `VdSwap_entry` only writes packet dwords and returns (it does not wait), and the 846
// lines around it maintain the title's own front/back buffer bookkeeping - `*(r31+40)` among them -
// which the rest of the frame reads. Replacing the GPU part and keeping the bookkeeping is the rule
// that took two attempts to learn on the submission path.
//
// The counter is advanced rather than the callback invoked, and that is deliberate: `sub_823975B8` is
// this file's own hook site, and calling it from here would re-enter it.

#pragma once

#include <atomic>

#include <SDL3/SDL.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "native_presenter_lifetime.h"
#include "queued_present_fifo.h"
#include "live_pc_sampler.h"


REXCVAR_DEFINE_BOOL(guest_native_present_pacing_probe, false, "Guest",
                    "Measurement: at the guest's Present, log how far the title's frame-rate-lock target (0x82779BF8) and the vblank counter (0x82970A08) moved since "
                    "the previous Present, so the interval the title asks for, in vblanks, is read rather than inferred. Every 10th call.");
REXCVAR_DEFINE_BOOL(sdl_hid_state_log, false, "Input",
                    "Measurement: every two seconds, log the first connected gamepad's buttons and sticks as SDL reports them, so 'a real pad press reaches the title' is a log line and not a claim.");

namespace thps::input_probe {
// SDL's own view of the pad (the same path the SDK reads input from). Cheap: once every `every` presents.
inline void SampleEvery(std::uint32_t every) {
  static std::atomic<std::uint64_t> presents{0};
  const std::uint64_t n = presents.fetch_add(1, std::memory_order_relaxed) + 1;
  if (every == 0 || n % every != 0) return;
  int count = 0;
  SDL_JoystickID* pads = SDL_GetGamepads(&count);
  if (pads == nullptr || count == 0) {
    REXLOG_INFO("sdl pad state: no gamepad open (SDL sees {} pads)", count);
    SDL_free(pads);
    return;
  }
  SDL_Gamepad* pad = SDL_GetGamepadFromID(pads[0]);
  if (pad != nullptr) {
    const auto pressed = [&](SDL_GamepadButton button) { return SDL_GetGamepadButton(pad, button) ? 1 : 0; };
    REXLOG_INFO("sdl pad state: '{}' a={} b={} x={} y={} lb={} rb={} start={} back={} lx={} ly={} rx={} ry={} lt={} rt={}",
                SDL_GetGamepadName(pad), pressed(SDL_GAMEPAD_BUTTON_SOUTH), pressed(SDL_GAMEPAD_BUTTON_EAST), pressed(SDL_GAMEPAD_BUTTON_WEST),
                pressed(SDL_GAMEPAD_BUTTON_NORTH), pressed(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER), pressed(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER),
                pressed(SDL_GAMEPAD_BUTTON_START), pressed(SDL_GAMEPAD_BUTTON_BACK),
                int(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX)), int(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY)),
                int(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX)), int(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY)),
                int(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)), int(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)));
  }
  SDL_free(pads);
}
}  // namespace thps::input_probe

REXCVAR_DEFINE_BOOL(guest_native_present, false, "Guest",
                    "Present through the native renderer at the guest's own swap entry instead of "
                    "handing a packet to a GPU that is not there, and deliver the swap completion. "
                    "Part of the Option 2 surface.");

#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them

REX_HOOK_RAW(sub_823BB778) {
  REX_FUNC_PROLOGUE();
  // Present is the other point the decomp shows as "the GPU reached here": run anything queued by this thread
  // before the frame is presented, so a callback never lands between an unbind and its re-bind.
  thps::queued_present::DrainOnCurrentThread();

  if (REXCVAR_GET(guest_native_present_pacing_probe)) {
    static std::atomic<std::uint64_t> calls{0}, previous_target{0}, previous_vblank{0}, previous_swaps{0};
    const std::uint64_t n = calls.fetch_add(1, std::memory_order_relaxed) + 1;
    const std::uint64_t target = REX_LOAD_U64(0x82779BF8u), vblank = REX_LOAD_U64(0x82970A08u), swaps = REX_LOAD_U64(0x82970A10u);
    if (n % 10 == 0) {
      const std::uint64_t t0 = previous_target.exchange(target), v0 = previous_vblank.exchange(vblank), s0 = previous_swaps.exchange(swaps);
      REXLOG_INFO("pacing probe: guest present #{}: target={} (+{} over 10 presents) vblank_counter={} (+{}) swap_counter={} (+{}) deadline={}", n, target,
                  target - t0, vblank, vblank - v0, swaps, swaps - s0, REX_LOAD_U32(0x82779C04u));
    }
  }

  const bool native_presentation =
      REXCVAR_GET(guest_native_present) && thps::native_presenter::NativeOwnsPresentation();

  if (native_presentation) {
    // The frame the guest has just finished building is what gets presented. `PresentFrame` renders a
    // cleared frame when the session has no completed submission yet, so this produces a picture from
    // the first swap onward rather than waiting for a frame the native path cannot yet build.
    thps::native_presenter::EnsureStarted();
    thps::native_presenter::PresentFrame();

    // The swap is *issued* here, and completed at vblank - the order real hardware uses.
    //
    // `sub_823975B8` computes `r11 = 0x82970000 + 2312` and stores the incremented value at `r11 + 264`,
    // which is exactly the counter the wait loop's accessor `sub_82397688` reads, and the loop it feeds
    // is `while (*(u64)0x82970A10 < *(u32)0x82779C04)`. Advancing that counter here, at the present
    // call, is what made the wait circular: the counter moved only because a present had happened, while
    // the present waited on the counter. On the 360 the GPU advances it at vblank, when a flip that was
    // issued earlier completes. So this only counts the issue, and the vblank source completes it.
    // The present path runs on the title's main thread, so this is where its ThreadState is captured for
    // the PC sampler, and the sampler is started on the first present.
#ifdef THPS_TITLE_STATE_DIAGNOSTICS
    // Wanted() is defined in title_state_link_override.cpp, which only diagnostic builds compile; the player build
    // links without the sampler (it was undefined there since 9db79078).
    thps::live_sampler::NoteMainThreadContext();
    thps::live_sampler::Start();
#endif
    thps::native_presenter::NoteSwapIssued();
    if (REXCVAR_GET(sdl_hid_state_log)) thps::input_probe::SampleEvery(120);   // measurement: the pad as SDL sees it, every two seconds
    const std::uint64_t issued = thps::native_presenter::IssuedSwaps();

    static std::atomic<uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
      REXLOG_INFO("native present: sub_823BB778 issued swap {} (completion happens at the next vblank)",
                  issued);
    }
  }

  // The guest's own body either way: it maintains the title's front/back buffer bookkeeping, and when
  // there is a GPU its `VdSwap` writes the packet that hands the frame over.
  __imp__sub_823BB778(ctx, base);
}

#endif
