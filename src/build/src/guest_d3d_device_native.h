// The native D3D device surface: Option 2's first family.
//
// The title reaches D3D initialisation with no GPU plugin (see `facts/guest-d3d-entry-points.md`),
// and then stops inside the device's own progress handshake: `sub_823B58A0` polls `sub_823BF8B0`,
// which delays briefly and compares a consumer index it holds (`r31+8`) against the producer index it
// reads through `r29+10768`. With an emulated GPU the producer advances and the poll ends; with no
// GPU there is no producer and no ring, and the poll is a spin.
//
// Option 2 has no ring to advance. So the answer is not to fake the producer - that is the
// ring-consumer work the direction excludes, and it would leave the title building PM4, which is
// exactly what the zero-PM4 proof has to show it does not. The answer is that this layer is
// *replaced*: a native device is never busy, because nothing is ever submitted anywhere.
//
// `sub_823BF8B0` returns the status the caller polls on, and its own code gives the contract:
// `r3 = 0` is reached by the `*(r29+10809) & 0x2` path, and the caller treats `r3 == 0` as "stop
// polling" (it jumps straight to the function epilogue at `loc_823B5958`). So a device with nothing
// outstanding reports 0, and the poll ends on the first call.
//
// This is deliberately a *measurement* first: it answers "does replacing the device/init surface
// alone reach a first frame, or does something else still need an emulated GPU?" by forcing the one
// status the caller already treats as done. Every call is logged once, so the answer is not inferred
// from a hang. If something further down still waits on the GPU, it will stop there and name itself.

#pragma once

#include "native_hot_log.h"
#include <atomic>

#include "device_idle_signal.h"
#include "flight_recorder.h"

#include "device_idle_signal.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(guest_native_device_surface, false, "Guest",
                    "Answer the guest D3D device's progress handshake natively instead of waiting "
                    "for an emulated GPU. Diagnostic and measurement only until the surface is "
                    "complete; never a player mode on its own.");

#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them

REX_EXTERN(__imp__sub_823BF8B0);

REX_HOOK_RAW(sub_823BF8B0) {
  REX_FUNC_PROLOGUE();

  if (REXCVAR_GET(guest_native_device_surface)) {
    static std::atomic<uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
      REXLOG_INFO("native device: sub_823BF8B0 answered natively (nothing is submitted, so the "
                  "device is never busy); r3=0");
    }
    // Run the body, then answer the poll.
    //
    // This used to return 0 without running the body at all, which is the one place in the device path that
    // skipped a body outright. The body is what advances the device's own callback bookkeeping, and the D3D
    // callback worker (`sub_823A3228` -> `sub_823A0ED0` -> `sub_823A3D08`) later walks that structure: skipping
    // it leaves the worker dereferencing null at `+0x20`/`+0x24`, which is the storm this file has been chasing.
    // Keep the body's side effects and only override the status it reports.
    {
      PPCContext body_ctx = ctx;
      __imp__sub_823BF8B0(body_ctx, base);
    }
    // Nothing outstanding: the same status the device's own flag path produces. Reporting it also tells the
    // delivery thread that the guest is between device operations, which is when an interrupt is safe.
    thps::device_idle::NoteIdle();
    thps::flight::Note(thps::flight::kDevicePoll, 0, static_cast<std::uint32_t>(ctx.lr));
    ctx.r3.s64 = 0;
    // Where the gate and its latch stand *while the loading window runs*.
    //
    // The render entry `sub_8234E680` turns out to be called about four hundred times in the first
    // twenty-five milliseconds and then never again, so a probe attached to it can only ever report
    // values from before the display-init block that opens the gate. This hook keeps running through the
    // window, which is where the question actually lives.
    {
      static std::atomic<uint32_t> gate_logged{0};
      const uint32_t gn = gate_logged.fetch_add(1, std::memory_order_relaxed) + 1;
      if (gn == 1 || gn % 5000 == 0) {
        uint32_t latch = 0, gate_word = 0;
        std::memcpy(&latch, base + 0x82779C10u, sizeof(latch));
        std::memcpy(&gate_word, base + 0x827F0000u, sizeof(gate_word));
        THPS_HOT_LOG("device hook #{}: latch_word={:08X} gate_word={:08X} gate_byte={} render_state={}",
                    gn, __builtin_bswap32(latch), __builtin_bswap32(gate_word),
                    unsigned(base[0x827F0000u]), ([base] { uint32_t v = 0; std::memcpy(&v, base + 0x827F3B50u, 4); return __builtin_bswap32(v); }() != 0));
      }
    }
    return;
  }

  __imp__sub_823BF8B0(ctx, base);
}

// The frame-completion wait, one layer up.
//
// With the device handshake answered, the title reaches its frame loop and then spins in
// `sub_82327D00`: `while (*(r31+4) == 0) { ++*(0x82779BF4); }`, where `r31` comes from
// `sub_8235DF40`, which is three instructions that return the fixed global `0x827EFFF0`. So the flag
// is `0x827EFFF4`, and the counter the loop bumps sits in the same block as the swap deadline
// (`0x82779BF4` against `0x82779C04`, sixteen bytes apart) - this is the frame state, and the flag is
// the completion the emulated GPU would have signalled.
//
// Option 2 has nothing to signal from, so the native path answers it: the completion is delivered here
// for the same reason the device handshake is answered rather than satisfied. The value is 1, the
// non-zero the loop tests for; the address is a fixed global rather than a computed one, so this does
// not depend on guessing which structure the caller meant.
REXCVAR_DEFINE_BOOL(guest_native_frame_completion, false, "Guest",
                    "Deliver the guest frame-completion flag natively instead of waiting for an "
                    "emulated GPU to signal it. Measurement only until the family it belongs to is "
                    "implemented properly.");

REX_HOOK_RAW(sub_82327D00) {
  REX_FUNC_PROLOGUE();

  if (REXCVAR_GET(guest_native_frame_completion)) {
    // The flag the loop tests, and the counter it increments, both named rather than derived.
    constexpr uint32_t kFrameCompletionFlag = 0x827EFFF4u;
    if (REX_LOAD_U32(kFrameCompletionFlag) == 0) {
      REX_STORE_U32(kFrameCompletionFlag, 1);
      static std::atomic<uint32_t> logged{0};
      if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
        REXLOG_INFO("native device: frame completion set natively at {:08X} (no emulated GPU will "
                    "signal it)", kFrameCompletionFlag);
      }
    }
    return;
  }

  __imp__sub_82327D00(ctx, base);
}

#endif
