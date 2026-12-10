// Main menu > Xbox Live > "You need to sign in to an Xbox Live enabled gamer profile." > CONTINUE softlocked the title
// (recomp/facts/xbl-softlock-2026-12-10.md).
//
// CONTINUE runs xbox360live_sign_in_go -> NetSessionFunc func = OnlineSignIn -> sub_822C17A0. With the profile not signed in to Live
// (XamUserGetSigninState != 2, always so here), sub_822C17A0 calls XamShowSigninUI(1, 2) and only then XamNotifyCreateListener(0x2F),
// and leaves a task (sub_822C1458) polling that listener for XN_SYS_SIGNINCHANGED / XN_SYS_UI. The SDK's XamShowSigninUI broadcasts
// both notifications synchronously inside the call, before the listener exists, so the task never sees either and the title waits
// forever on an empty screen (main menu and dialog already destroyed).
//
// guest_xbl_offline: when the title's user is not signed in to Live, do not open the sign-in overlay; run the title's own
// xbox360_live_not_allowed script instead - the branch sub_822C17A0 takes for a Live account without the multiplayer privilege - which
// shows "You do not have permission to access Xbox Live." with one OK button that runs launch_main_menu (z_mainmenu's script:
// create_main_menu -> UIstate_mainmenu). Same screen, same exit the title designed for "Live is not available to this player".
// A user who is signed in to Live (state 2) takes the retail path unchanged.
#pragma once

#include <atomic>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(guest_xbl_offline, true, "Guest",
                    "Xbox Live is not available: the main menu's Xbox Live > CONTINUE (NetSessionFunc OnlineSignIn, sub_822C17A0) shows "
                    "the title's own 'You do not have permission to access Xbox Live.' box (OK returns to the main menu) instead of "
                    "opening a sign-in overlay that never reports back (xbl-softlock-2026-12-10.md)");

#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them
REX_EXTERN(__imp__sub_822C17A0);
REX_HOOK_RAW(sub_822C17A0) {
  REX_FUNC_PROLOGUE();
  if (!REXCVAR_GET(guest_xbl_offline)) {
    __imp__sub_822C17A0(ctx, base);
    return;
  }
  // XamUserGetSigninState(the session's user), as sub_822C17A0's first test does (sub_822C01B0 -> sub_823A93D0).
  sub_822C01B0(ctx, base);
  sub_823A93D0(ctx, base);
  const std::uint32_t state = ctx.r3.u32;
  if (state == 2u) {
    __imp__sub_822C17A0(ctx, base);
    return;
  }
  static std::atomic<std::uint32_t> refused{0};
  REXLOG_INFO("xbl: OnlineSignIn with sign-in state {}: Xbox Live is not available, running xbox360_live_not_allowed (#{})", state,
              refused.fetch_add(1, std::memory_order_relaxed) + 1);
  // QueueScript(0xDA4BCDD7 xbox360_live_not_allowed, 0, 0, 0, 0, 0, 0, 0, false, false), the call sub_822C17A0 itself makes: a
  // 144-byte frame with the two bool arguments in the caller's parameter save area (r1+87, r1+95).
  const std::uint32_t sp = ctx.r1.u32;
  ctx.r1.u64 = sp - 144u;
  REX_STORE_U32(sp - 144u, sp);
  REX_STORE_U8(sp - 144u + 87u, 0);
  REX_STORE_U8(sp - 144u + 95u, 0);
  ctx.r3.u64 = 0xDA4BCDD7u;
  ctx.r4.u64 = 0;
  ctx.r5.u64 = 0;
  ctx.r6.u64 = 0;
  ctx.r7.u64 = 0;
  ctx.r8.u64 = 0;
  ctx.r9.u64 = 0;
  ctx.r10.u64 = 0;
  sub_82210860(ctx, base);
  ctx.r1.u64 = sp;
}
#endif
