// The title's frame-rate lock interval, capped at one vblank (recomp/facts/cutscene-speed-2026-11-22.md).
//
// sub_82327EE0 (the render thread's frame end, decomp bulk/hand_misc_functions_s.cpp) takes the lock the scripts request each frame
// (data_826E4F68[0], script global 0x7C22B645: 0 off, 1 = 60 fps, 2 = 30 fps) into data_82779C00 and waits that many vblanks a frame.
// The front end and the in-level cutscenes request 2. Until guest_vblank_consumer_once the vblank counter counted two a tick, so a
// 2-vblank lock elapsed in one tick and every build since the port showed menus and cutscenes at 60 fps (and played the cutscenes
// at 2x, since their clock is the same counter / 60). With the counter fixed, the console's 30 fps menus and cutscenes come back.
// guest_frame_lock_max_interval caps the requested lock so they stay at 60, as Project 8 Plus / the RPCS3 patch for the PS3 build does
// ("removes cutscene fps limit"): the cutscene clock and the frame delta are time-based, so the speed stays right at 60.
#pragma once

#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>

REXCVAR_DEFINE_UINT32(guest_frame_lock_max_interval, 1, "Guest",
                      "Cap the frame-rate lock the title's scripts request (data_826E4F68: 1 = 60 fps, 2 = 30 fps in the front end and "
                      "in-level cutscenes) at this many vblanks. 0 leaves the title's request alone. 1 keeps menus and cutscenes at 60 fps "
                      "once guest_vblank_consumer_once counts the vblank once (cutscene-speed-2026-11-22.md).");

#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them
REX_HOOK_RAW(sub_82327EE0) {
  REX_FUNC_PROLOGUE();
  const std::uint32_t cap = REXCVAR_GET(guest_frame_lock_max_interval);
  if (cap != 0u) {
    const std::uint32_t requested = REX_LOAD_U32(0x826E4F68u);
    if (requested > cap && requested <= 2u) REX_STORE_U32(0x826E4F68u, cap);
  }
  __imp__sub_82327EE0(ctx, base);
  // The main thread rewrites the request every frame; if it landed between the store above and the body's read, the body took the
  // uncapped lock and set the next frame's start (0x82779BF8) that many vblanks ahead. Take it back to the cap.
  if (cap != 0u) {
    const std::uint32_t lock = REX_LOAD_U32(0x82779C00u);
    if (lock > cap && lock <= 2u) {
      REX_STORE_U32(0x82779C00u, cap);
      REX_STORE_U64(0x82779BF8u, REX_LOAD_U64(0x82779BF8u) - (lock - cap));
    }
  }
}
#endif
