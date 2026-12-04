// The title's render entry points, for the native replacement path alone.
//
// These two functions belong to the product, not to a diagnostic: the draw-queue probe cannot see a
// draw the title never announces, and the R-C hook is what announces it. They used to be defined only
// in `title_constant_order_bridge.cpp`, which a player build does not compile, so a build with every
// diagnostic off had no native path at all - it linked, and it ran the emulated path.
//
// What is here is the runtime half only: the census hook, which announces the draw and emits the
// ordered-draw token, and the real call. The capture scopes the bridge interleaves between them
// (`CpuOperationScope`, `BeginSceneInputs`, `BeginIndexedConstantAudit`) stay there, under
// `THPS_UI_GEOMETRY_DIAGNOSTICS`. The bridge's copies of these two definitions are guarded by
// `THPS_NATIVE_REPLACEMENT`, so exactly one definition of each address exists in any build.
//
// The calls header declares the hooks without defining them: `guest_d3d_census.h` defines them once,
// in `main.cpp`'s translation unit, and including it here would be a second definition.
#include "sdk_generation.h"
#include "thps_p8_pch.h"
#if defined(_WIN32)
#include <pthread.h>  // Windows port: thread names through compat/windows-posix
#endif

#include "guest_d3d_census_calls.h"

#include <bit>
#include <format>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <chrono>

#include <rex/cvar.h>
#include <rex/memory.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xevent.h>

#include <condition_variable>
#include <thread>

#include "guest_d3d_state.h"
#include "native_rt_census.h"
#include "native_scene_draw.h"
#include "native_runtime_core.h"
#include "menu_art_streams.h"
#include "menu_draw_census.h"
#include "ui_batch_snapshot.h"
#include "ui_texture_object.h"
#include "draw_caller_census.h"
#include "engine_mesh_verify.h"
#include "native_inflate.h"

REX_EXTERN(__imp__sub_823B4710);
REX_EXTERN(__imp__sub_821E6590);
REX_EXTERN(__imp__sub_821E63F0);
REX_EXTERN(__imp__sub_821E6928);
REX_EXTERN(__imp__sub_821E5880);
REX_EXTERN(__imp__sub_821E63E0);
REX_EXTERN(__imp__sub_82216E58);
REX_EXTERN(__imp__sub_82365858);
REX_EXTERN(__imp__sub_822163F0);
REX_EXTERN(__imp__sub_822CC250);
REX_EXTERN(__imp__sub_822CC398);
REX_EXTERN(__imp__sub_823A4700);
REX_EXTERN(sub_823A3228);
REX_EXTERN(sub_823A9DE8);
REX_EXTERN(sub_823AA258);
void ThpsP8JobDrainTerminationSafePoint();   // title_state_product_bridge.cpp
REX_EXTERN(__imp__sub_821E5818);
REX_EXTERN(__imp__sub_821E5410);
REX_EXTERN(__imp__sub_821E44F8);
REX_EXTERN(__imp__sub_823C1C98);
REX_EXTERN(__imp__sub_823C2790);
REX_EXTERN(__imp__sub_823C2578);
REX_EXTERN(__imp__sub_823B4308);
REX_EXTERN(__imp__sub_823B28B0);
REX_EXTERN(sub_823C28D8);
REX_EXTERN(sub_823C1560);
REX_EXTERN(sub_823C1848);
REX_EXTERN(sub_823C2790);
REX_EXTERN(sub_823C2578);
REX_EXTERN(sub_823C1378);

REXCVAR_DEFINE_BOOL(native_d3d_binder, true, "Native",
                    "With native_d3d_draw: the shader binder (sub_823C28D8) natively - its device writes, the default-constant observers, "
                    "the guest's in-place check and patch, copy load and Hi-Z evaluation - without the default-constant and microcode "
                    "packets. The two-bin-group mode (+10808 & 0x40) keeps the guest's binder. See notes/native-renderer/d3d-binder-spec.md.");

REXCVAR_DEFINE_BOOL(native_d3d_draw, true, "Native",
                    "The draws' bodies (sub_823B4710 indexed, sub_823B4308 not) without their command-ring work: the dirty masks are consumed as the title's commit "
                    "does - the observers fed directly, the shader binder and the Hi-Z/tiling emitter run as the guest's - and no draw packet "
                    "is written (nothing reads the ring without GPU emulation). The tiling path keeps the guest's body. See "
                    "notes/native-renderer/d3d-api-inventory.md.");
REXCVAR_DEFINE_BOOL(native_walk_run_census, false, "Native",
                    "Measurement: at each native draw commit, which dirty groups are clean and whether the program pair equals the walk's "
                    "previous draw's (the ceiling of capturing per-draw state once per run of draws sharing it); a log line every 2^20 draws. "
                    "Walk round 2026-11-01.");

namespace {
// rldicr rA,rS,sh,me: rotate left, keep bits 0..me (big-endian bit numbering, bit 0 the most significant).
constexpr std::uint64_t Rldicr(std::uint64_t value, unsigned sh, unsigned me) {
  const std::uint64_t rotated = sh ? (value << sh) | (value >> (64u - sh)) : value;
  return rotated & (me >= 63u ? ~0ull : ~((~0ull) >> (me + 1u)));
}
// A guest call from the native body, on a frame of its own below the caller's (the guest body allocated 240 bytes before its calls).
void GuestCall(PPCContext& ctx, std::uint8_t* base, void (*function)(PPCContext&, std::uint8_t*), std::uint32_t lr) {
  const std::uint32_t sp = ctx.r1.u32;
  ctx.r1.u32 = sp - 256u;
  ctx.lr = lr;
  thps::native_scene_draw::PauseDrawHold();   // native_draw_fused: the draw's state hold is let go around guest code
  function(ctx, base);
  thps::native_scene_draw::ResumeDrawHold();
  ctx.r1.u32 = sp;
}
// The shader binder sub_823C28D8 (d3d-binder-spec.md, section 2) without its command-ring packets: the LOAD_ALU_CONSTANT runs of the
// default constants (their observer, ObserveDefaults, still runs: it is what the hook on 823C26D8 did), the PS and VS IM_LOADs and the
// kicks. The in-place check and patch (823C2790), the ring-copy load (823C2578, which also patches the copy the capture reads) and the
// Hi-Z evaluation (823C1378) run as the guest's. Returns false, having written nothing, when the guest binder must run (the two-bin-group
// mode, or no vertex shader).
bool NativeBinder(PPCContext& ctx, std::uint8_t* base, std::uint32_t dev, std::uint64_t& mask) {
  if (REX_LOAD_U8(dev + 10808u) & 0x40u) return false;
  const std::uint32_t vs = REX_LOAD_U32(dev + 12420u), ps = REX_LOAD_U32(dev + 12416u), decl = REX_LOAD_U32(dev + 11536u);
  if (vs == 0u) return false;
  using thps::native_scene_draw::ObserveDefaults;
  std::uint64_t m = mask;
  std::uint32_t variant = 0, hv = vs + REX_LOAD_U32(vs + 896u) + 872u, record = 0, ps_cntl = 0, ps_misc = 0, link = 0;
  if (ps == 0u) {                                                                       // 2930
    if (REX_LOAD_U32(vs + 872u) & 0x20u) {variant = 1;hv = vs + REX_LOAD_U32(vs + 904u) + 872u;}
    const std::uint32_t mode = REX_LOAD_U32(dev + 10452u);
    if ((mode & 7u) != 5u) {REX_STORE_U32(dev + 10452u, (mode & ~7u) | 5u);m |= (1ull << 51) | (1ull << 3);}
    link = REX_LOAD_U32(hv + 20u) & 0x1Fu;
  } else {
    record = ps + REX_LOAD_U32(ps + 64u) + 40u;
    ps_cntl = REX_LOAD_U32(record + 8u);ps_misc = REX_LOAD_U32(record + 12u);
    if ((ps_cntl & 0x70000000u) > 0x10000000u) REX_STORE_U8(dev + 10810u, std::uint8_t(REX_LOAD_U8(dev + 10810u) | 0x08u));   // 29D8
    if (m & (1ull << 52)) {
      ObserveDefaults(dev, ps + 40u, REX_LOAD_U32(ps + 24u));                           // 29EC (packets dropped)
      m |= 1ull << 46;
      REX_STORE_U32(dev + 10408u, REX_LOAD_U32(record + 24u));                           // 2A70
      const std::uint32_t mode = REX_LOAD_U32(dev + 10452u);
      if ((mode & 7u) != 4u) {REX_STORE_U32(dev + 10452u, (mode & ~7u) | 4u);m |= (1ull << 51) | (1ull << 3);}
    }
    link = (REX_LOAD_U32(record + 20u) ^ REX_LOAD_U32(hv + 20u)) & 0x7FFFFu;
  }
  const bool mismatch = link != 0u;
  const std::uint32_t vs_misc = REX_LOAD_U32(hv + 12u);
  std::uint32_t cntl = REX_LOAD_U32(hv + 8u);
  // CopyLoad(dev, fix, vs, &cntl, decl, Hv, P, v): cntl lives in a slot of the frame GuestCall gives the callee's caller.
  const auto copy_load = [&](bool fix) {
    const std::uint32_t sp = ctx.r1.u32, frame = sp - 256u, slot = frame + 80u;
    REX_STORE_U32(slot, cntl);
    ctx.r3.u64 = dev;ctx.r4.u64 = fix ? 1u : 0u;ctx.r5.u64 = vs;ctx.r6.u64 = slot;ctx.r7.u64 = decl;ctx.r8.u64 = hv;
    ctx.r9.u64 = record;ctx.r10.u64 = variant;
    GuestCall(ctx, base, sub_823C2578, 0x823C2BDCu);
    cntl = REX_LOAD_U32(slot);
  };
  const auto clear_vs1 = [&] {REX_STORE_U8(dev + 10810u, std::uint8_t(REX_LOAD_U8(dev + 10810u) & ~0x40u));};
  if ((REX_LOAD_U8(dev + 10810u) & 0x80u) || mismatch) {                               // COPYPATH, 2C48
    if (m & (3ull << 51)) {
      clear_vs1();
      ObserveDefaults(dev, vs + 872u, REX_LOAD_U32(vs + 28u));
      copy_load(mismatch);
    }
  } else if (m & (1ull << 51)) {                                                        // 2B3C
    ObserveDefaults(dev, vs + 872u, REX_LOAD_U32(vs + 28u));
    clear_vs1();
    if (decl != 0u && !(REX_LOAD_U32(vs + 872u) & 0x40u)) {                             // without the 0x40 mode the alternate variant never loads
      if (REX_LOAD_U8(dev + 10808u) & 0x80u) {
        copy_load(false);
      } else {
        ctx.r3.u64 = dev;ctx.r4.u64 = vs;ctx.r5.u64 = decl;ctx.r6.u64 = variant;
        GuestCall(ctx, base, sub_823C2790, 0x823C2BA8u);
        if (ctx.r3.u32 == 0u) copy_load(false);
      }
    }
  }
  if (m & (3ull << 51)) {                                                               // TAIL, 2C98
    REX_STORE_U32(dev + 10404u, vs_misc | ps_misc);
    REX_STORE_U32(dev + 10400u, cntl | ps_cntl);
    m |= 3ull << 47;
  }
  if (m & (1ull << 49)) {                                                               // 2F70
    ctx.r3.u64 = dev;ctx.r4.u64 = m;
    GuestCall(ctx, base, sub_823C1378, 0x823C2F8Cu);
    m = ctx.r3.u64;
  }
  mask = m;
  return true;
}

// The draws' state commit (sub_823B4710 and sub_823B4308 inline the same sequence), as the generated bodies order it, with the ring left alone: each mask's dirty groups go to the observers
// with the shifted masks the guest passes its emitters (ObserveDirty for the constant banks, ObserveRaster for every register run and
// the bool/loop bank), the binder (+16 bits 49-52) and the Hi-Z emitter (+16 bit 8) run as the guest's, the fetch run is dropped (the
// capture reads the fetch block itself), and each mask is cleared after its groups. Returns false when the guest body must run instead.
// native_walk_run_census (measurement): how much state a draw's commit finds unchanged since the walk's previous draw - the ceiling of a
// capture that takes per-draw state once per run of draws sharing it. Per draw: the dirty masks (vertex / pixel constant banks, the binder's
// shader / texture bits, raster groups) and whether both program objects equal the previous draw's. Logged every 2^20 draws.
void NoteWalkRunCensus(std::uint8_t* base, std::uint32_t device, std::uint64_t m0, std::uint64_t m8, std::uint64_t m16, std::uint64_t m24, std::uint64_t m32) {
  thread_local std::uint32_t last_vs = 0, last_ps = 0;
  thread_local std::uint64_t draws = 0, banks_clean = 0, binder_clean = 0, raster_clean = 0, all_clean = 0, same_pair = 0,
                             same_pair_banks_clean = 0, same_pair_binder_clean = 0;
  const std::uint32_t vs = REX_LOAD_U32(device + 12420u), ps = REX_LOAD_U32(device + 12416u);
  const bool banks = (m0 | m8) == 0u, binder = (m16 & (15ull << 49)) == 0u,
             raster = (m16 & ~(15ull << 49)) == 0u && m24 == 0u && m32 == 0u, pair = vs == last_vs && ps == last_ps;
  last_vs = vs;last_ps = ps;
  ++draws;
  banks_clean += banks;binder_clean += binder;raster_clean += raster;all_clean += banks && binder && raster;
  same_pair += pair;same_pair_banks_clean += pair && banks;same_pair_binder_clean += pair && binder;
  if ((draws & ((1u << 20) - 1)) == 0) {
    const double n = double(draws) / 100.0;
    std::fprintf(stderr, "native walk run census: %llu draws; constant banks clean %.1f%%, binder clean %.1f%%, raster clean %.1f%%, all clean "
                         "%.1f%%; same program pair %.1f%% (with banks clean %.1f%%, with binder clean %.1f%%)\n",
                 (unsigned long long)draws, banks_clean / n, binder_clean / n, raster_clean / n, all_clean / n, same_pair / n,
                 same_pair_banks_clean / n, same_pair_binder_clean / n);
  }
}
bool NativeDrawCommit(PPCContext& ctx, std::uint8_t* base) {
  const std::uint32_t device = ctx.r3.u32;
  if (device == 0u || (REX_LOAD_U8(device + 10808u) & 0x2u)) return false;   // the tiling path records the draw for EndTiling
  thps::native_scene_draw::BeginDrawHold(device);   // native_draw_fused: one state hold from here through FinishDraw
  const std::uint64_t m0 = REX_LOAD_U64(device + 0u), m8 = REX_LOAD_U64(device + 8u);
  std::uint64_t m16 = REX_LOAD_U64(device + 16u);
  const std::uint64_t m24 = REX_LOAD_U64(device + 24u), m32 = REX_LOAD_U64(device + 32u);
  static const bool run_census = REXCVAR_GET(native_walk_run_census);
  if (run_census) NoteWalkRunCensus(base, device, m0, m8, m16, m24, m32);
  using thps::native_scene_draw::ObserveDirty;
  using thps::native_scene_draw::ObserveRaster;
  thps::native_scene_draw::CommitStateScope state;   // native_commit_state_scope: one lock for the observer calls below
  if (m0) {
    ObserveDirty(device, m0, 16384u, device + 1792u);
    REX_STORE_U64(device + 0u, 0ull);
  }
  if (m8) {
    ObserveDirty(device, m8, 17408u, device + 5888u);
    REX_STORE_U64(device + 8u, 0ull);
  }
  if (m16) {
    if (m16 & (15ull << 49)) {
      state.Pause();   // the binder's guest calls (its own or the guest's) run without the lock
      if (!(REXCVAR_GET(native_d3d_binder) && NativeBinder(ctx, base, device, m16))) {
        ctx.r3.u64 = device;ctx.r4.u64 = m16;
        GuestCall(ctx, base, sub_823C28D8, 0x823B47ACu);
        m16 = ctx.r3.u64;
      }
      state.Resume();
    }
    if (m16 & 0xFFFull) {
      if (m16 & 0x100ull) {
        ctx.r3.u64 = device;ctx.r4.u64 = m16;ctx.r5.u64 = REX_LOAD_U32(device + 10432u);ctx.r6.u64 = 0;
        state.Pause();
        GuestCall(ctx, base, sub_823C1560, 0x823B47DCu);
        state.Resume();
        m16 = ctx.r3.u64;
      }
      if (m16 & 0xFFFull) ObserveRaster(device, Rldicr(m16, 52, 11), 8704u, device + 10420u);
    }
    if (m16 & (31ull << 44)) ObserveRaster(device, Rldicr(m16, 15, 4), 8576u, device + 10400u);
    REX_STORE_U64(device + 16u, 0ull);
  }
  if (m24) {
    if (m24 & 0x2ull) {
      constexpr std::uint64_t kBoolLoop = 0xFFFFFFFFFF000000ull;   // lis r4,-256: every bool word and loop word
      REX_STORE_U64(device + 11568u, kBoolLoop);
      ObserveRaster(device, kBoolLoop, 18688u, device + 9984u);
    }
    if (m24 & 0x7FFFFCull) ObserveRaster(device, Rldicr(m24, 41, 20), 8448u, device + 10316u);
    if (m24 & 0x7FFF800000ull) ObserveRaster(device, Rldicr(m24, 25, 15), 8192u, device + 10240u);
    if (m24 & (0x1FFFFFull << 39)) ObserveRaster(device, Rldicr(m24, 4, 20), 8832u, device + 10468u);
    REX_STORE_U64(device + 24u, 0ull);
  }
  if (m32) {
    if (m32 & 0x3FFFFFFFFFull) ObserveRaster(device, Rldicr(m32, 26, 37), 8960u, device + 10552u);
    if (m32 & (0xFFull << 38)) ObserveRaster(device, Rldicr(m32, 18, 7), 9088u, device + 10704u);
    if (m32 & (63ull << 49)) {
      ctx.r3.u64 = device;ctx.r4.u64 = Rldicr(m32, 9, 5);
      state.Pause();
      GuestCall(ctx, base, sub_823C1848, 0x823B4960u);
      state.Resume();
    }
    REX_STORE_U64(device + 32u, 0ull);
  }
  thps::native_scene_draw::NoteNativeCommit();
  return true;
}
}  // namespace

REXCVAR_DEFINE_BOOL(guest_job_pulse_async, true, "Native",
                    "The job system's submit pulse (sub_821E6590: PulseEvent on the job workers' manual-reset event, inside the queue lock) "
                    "sets the event at once and a helper resets it 10 us after the latest set, instead of the SDK's Pulse yielding and "
                    "sleeping ~65 us with the lock held (main-thread-investigation-2026-10-28.md).");
REXCVAR_DEFINE_BOOL(guest_job_wake_one, true, "Native",
                    "The job workers' idle wait (sub_821E63F0: while the queue is empty, a 5 ms wait on the workers' manual-reset event) waits on "
                    "a native count that each submit (sub_821E6590) raises by one, so a submit wakes one worker, not all four "
                    "(main-thread-pinned-2026-10-28.md fix 6). The title's 5 ms loop, its queue test and its stop flag are kept.");
REXCVAR_DEFINE_BOOL(guest_anim_inline, false, "Native",
                    "The anim dispatcher (sub_823760D0) runs every task on the main thread: its script-global lookup of 0x4A8E6BFC (the title's "
                    "threaded-anim switch) answers 0. The few tasks it queued were ~0.02 ms of worker work that main spun ~1-1.4 ms a heavy frame "
                    "waiting for (decomp-speed-leads-2026-10-28.md L2).");
REXCVAR_DEFINE_BOOL(guest_cull_inline, false, "Native",
                    "The main view's cull (sub_82365858) runs its helper's share on the main thread: the title's switch at 0x826E5F90 is set to 0 "
                    "before each call, so sub_82365788 calls the helper's body directly and main does not wait for a worker (L1).");
REXCVAR_DEFINE_BOOL(guest_cull_census, false, "Native",
                    "Counts what the title's view cull (sub_82365858) hands the walk, per view kind: the five visible lists' lengths, the "
                    "occluders the view kept (+520) against the script cap max_occluders (0x826E5E84, read by sub_82361030), and the "
                    "screen-size threshold in effect (0x826E5F94, radius / distance, 0.015 in the image). Logs only, every 600 main-view culls "
                    "(abstract-workload-platform-2026-10-29.md).");
REXCVAR_DEFINE_DOUBLE(guest_cull_size_scale, 0.0, "Native",
                      "VISUAL, owner decision: multiplies the title's own screen-size cull threshold (0x826E5F94: an item whose bounding radius / "
                      "eye distance is below it is not drawn; read by sub_82365858 and its helper sub_82363E98, every view) before each cull. "
                      "1.5 culls items up to 1.5x as large on screen as the title does. Items flagged 0x48 are exempt in the title. 0: the "
                      "title's value, untouched.");
REXCVAR_DEFINE_UINT32(guest_max_occluders, 80, "Native",
                      "Owner-approved default 80 (ab411: heavy views 57.0 -> 58.1 fps, marks clean). The answer to sub_82361030's lookup of the script global max_occluders (0x01E400EF, returning to "
                      "0x82361068), i.e. how many of the level designers' occluder quads a view keeps (the title's table holds 80). More quads "
                      "hide more items that lie wholly behind one. 0: the title's script value.");
REXCVAR_DEFINE_UINT32(guest_async_poll_block_ms, 2, "Native",
                      "The async file poller thread (sub_823A4700: poll the request queue, then test its stop event with a 0 ms wait, forever) waits "
                      "this many ms on the stop event after a poll that found the queue empty, instead of spinning (~0.085 CPUs always runnable, "
                      "decomp-speed-leads-2026-10-28.md L4). 0 keeps the title's loop.");
REXCVAR_DEFINE_UINT32(guest_job_wait_block, 20, "Native",
                      "The job-group wait (sub_821E6928: spin until a job's busy count is 0) spins this many us, then sleeps until a job worker "
                      "leaves the queue lock (sub_821E5880, after its busy-count decrements) or 1 ms passes, and tests again; the safe point runs "
                      "after every test. The render worker and the all-jobs form (-1) keep the title's spin. ~1.1 ms of the main thread's CPU a "
                      "heavy frame held a shared CPU for no work (walk-investigation-7 #5). 0: off.");
REXCVAR_DEFINE_UINT32(guest_job_idle_block, 0, "Native",
                      "The job workers' idle test (sub_821E63F0) after a pass that ran no job while the pool still holds jobs (taken by another "
                      "worker, or waiting on a group): the title returns at once and the worker re-takes the queue lock and re-scans, a hot loop "
                      "(at a level entry two workers inflate the level's streamed files while the other two spin ~0.3 CPU-s on the lock in the "
                      "first 500 ms, engine-render-hook-scoping section 35). With this, such a worker sleeps until a submit (sub_821E6590) or a "
                      "retire (the queue-lock leave after a pass that ran jobs) changes the queue, or this many us pass, then tests as the title "
                      "does. 0: off.");
REXCVAR_DEFINE_UINT32(guest_job_lock_spin, 0, "Native",
                    "The job queue's critical section (sub_821E5818: RtlInitializeCriticalSectionAndSpinCount(cs, 4096)) spins this many "
                    "locked compare-exchanges before it waits in the kernel, rounded up to 256 (the SDK packs it /256 into the header); 0 "
                    "keeps the title's 4096. The four job workers spin ~3.3 ms a heavy frame on it (walk-investigation-4).");
REXCVAR_DEFINE_UINT32(native_draw_caller_census, 0, "Native",
                      "Engine-render-hook scoping (2026-11-05): per guest draw, the return-address chain, the walk item and its mesh / matrix / light "
                      "words, the stream override and the world-matrix hash (draw_caller_census.h), for frames of at least "
                      "native_draw_caller_census_min_draws draws, in bursts; the number of frames to write. 0 = off.");
REXCVAR_DEFINE_UINT32(native_draw_caller_census_min_draws, 1500, "Native", "native_draw_caller_census: the fewest draws a written frame has.");
REXCVAR_DEFINE_UINT32(native_draw_caller_census_burst, 2, "Native", "native_draw_caller_census: consecutive qualifying frames written per burst.");
REXCVAR_DEFINE_UINT32(native_draw_caller_census_every, 120, "Native", "native_draw_caller_census: a burst starts every N qualifying frames.");
REXCVAR_DEFINE_STRING(native_draw_caller_census_file, "", "Native",
                      "Where native_draw_caller_census writes (empty: draw-callers.bin beside the log).");
REXCVAR_DEFINE_BOOL(native_draw_hook_census, false, "Native",
                    "The indexed draw hook's counting: the rt draw census and the rt census interval's indexed counts (logs only). Off: "
                    "none of it on the walk.");
REXCVAR_DEFINE_BOOL(native_draw_census, false, "Native",
                    "Count every title draw by entry point, primitive, count, stage-0 texture (format and size) and the vertex and "
                    "pixel shader objects, and log the top shapes every 240 presents. A measurement; off by default.");
REXCVAR_DEFINE_BOOL(native_menu_art, true, "Native",
                    "Carry the title's menu art into the native pass: indexed quads (DrawIndexedPrimitive, primitive 13, four "
                    "indices) are copied at the call, from the stream and index bindings the title made, and drawn behind the "
                    "menu text. Off restores the text-only composition.");

namespace {

// A guest word or half-word, or false if the address is not mapped. The probe reads what the title addressed, so it must never
// fault: an unmapped read here would be counted as a guest access violation.
bool MappedWord(rex::memory::Memory* memory, std::uint32_t address, std::uint32_t* out) {
  const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
  if (p == nullptr) return false;
  *out = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
  return true;
}
bool MappedHalf(rex::memory::Memory* memory, std::uint32_t address, std::uint32_t* out) {
  const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
  if (p == nullptr) return false;
  *out = (std::uint32_t(p[0]) << 8) | std::uint32_t(p[1]);
  return true;
}

// The title's menu art. `sub_823B4710` is DrawIndexedPrimitive(device, primitive, base vertex, start index, index count). The menu's
// quads are primitive 13 with four indices and base vertex 0. The geometry is the title's own binding: stream zero's vertex buffer
// and stride (SetStreamSource), the index data (SetIndices), both recorded by menu_art_streams.h, and the texture on stage 0.
void NoteMenuArt(std::uint32_t primitive, std::uint32_t base_vertex, std::uint32_t start_index, std::uint32_t index_count) {
  if (!REXCVAR_GET(native_menu_art)) return;
  if (primitive != 13u || index_count != 4u || base_vertex != 0u) return;
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
  if (memory == nullptr) return;
  static std::atomic<std::uint32_t> qualified{0}, admitted{0};
  qualified.fetch_add(1, std::memory_order_relaxed);
  auto& binding = thps::menu_art::State();
  const std::uint32_t vertex_buffer = binding.vertex_buffer.load(std::memory_order_relaxed);
  const std::uint32_t offset = binding.offset.load(std::memory_order_relaxed);
  const std::uint32_t stride = binding.stride.load(std::memory_order_relaxed);
  const std::uint32_t element = binding.index_element.load(std::memory_order_relaxed);
  const std::uint32_t index_base = binding.index_base.load(std::memory_order_relaxed);
  if (vertex_buffer == 0u || index_base == 0u || (element != 2u && element != 4u) || (stride != 28u && stride != 36u)) return;
  std::uint32_t buffer_raw = 0, buffer_size_raw = 0;
  if (!MappedWord(memory, vertex_buffer + 24u, &buffer_raw) || !MappedWord(memory, vertex_buffer + 28u, &buffer_size_raw)) return;
  // The census's vertex-buffer arithmetic: the physical base plus the bound offset, on the physical window, plus the guest bias.
  // Snapshot bases are physical; the CPU reads them through the physical window, which is 0xA0000000 + physical.
  const std::uint32_t vertex_base = 0xA0000000u | (((buffer_raw + offset) & 0x1FFFFFFFu) & ~3u);
  const std::uint32_t buffer_size = buffer_size_raw & 0x0FFFFFFFu;
  if (buffer_size <= offset) return;
  const std::uint64_t vertex_bytes = std::uint64_t(buffer_size - offset);
  const std::uint64_t first = std::uint64_t(start_index) * element;
  std::array<std::uint32_t, 4> indices{};
  for (std::uint32_t k = 0; k < 4; ++k) {
    const std::uint32_t address = (0xA0000000u | index_base) + std::uint32_t(first) + k * element;
    const bool ok = element == 2u ? MappedHalf(memory, address, &indices[k]) : MappedWord(memory, address, &indices[k]);
    if (!ok) return;
  }
  thps::ui_batch::MenuArtQuad quad;
  std::uint32_t nonzero = 0;
  for (std::uint32_t k = 0; k < 4; ++k) {
    const std::uint32_t v = indices[k];
    if (std::uint64_t(v) * stride + stride > vertex_bytes) return;
    for (std::uint32_t w = 0; w < 7; ++w) {
      std::uint32_t word = 0;
      if (!MappedWord(memory, vertex_base + v * stride + 4u * w, &word)) return;
      if (word != 0u) ++nonzero;
      std::memcpy(quad.vertices.data() + k * 28u + 4u * w, &word, sizeof(word));
    }
  }
  // A quad of zeros is unbound or unwritten memory, not art.
  if (nonzero < 8u) return;
  float x = 0.f, y = 0.f;
  std::memcpy(&x, quad.vertices.data() + 0, sizeof(x));
  std::memcpy(&y, quad.vertices.data() + 4, sizeof(y));
  if (!(std::isfinite(x) && std::isfinite(y) && std::fabs(x) < 4096.f && std::fabs(y) < 4096.f)) return;
  quad.texture = thps::ui_texture::Resource().load(std::memory_order_relaxed);
  if (quad.texture == 0u) return;
  quad.alpha = quad.vertices[19];
  thps::ui_batch::AppendMenuArt(quad);
  const std::uint32_t n = admitted.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n <= 6u) {
    float p[2][4] = {};
    std::memcpy(p[0], quad.vertices.data() + 0, 16);
    std::memcpy(p[1], quad.vertices.data() + 2 * 28, 16);
    REXLOG_INFO("native menu art: quad {} of {} qualified: sheet={:08X} indices={} {} {} {} stride={} vertex_base={:08X} "
                "index_base={:08X} element={} v0=({:.2f},{:.2f},{:.4f},{:.4f}) v2=({:.2f},{:.2f},{:.4f},{:.4f})",
                n, qualified.load(std::memory_order_relaxed), quad.texture, indices[0], indices[1], indices[2], indices[3],
                stride, vertex_base, index_base, element, p[0][0], p[0][1], p[0][2], p[0][3], p[1][0], p[1][1], p[1][2],
                p[1][3]);
  } else if (n % 4096u == 0u) {
    REXLOG_INFO("native menu art: {} quads admitted of {} qualified draws", n, qualified.load(std::memory_order_relaxed));
  }
}

}  // namespace

namespace {
// Known-answer table: the scene shader pairs the recipe table names, read from the same .def the renderer compiles. A fingerprint
// read at the right microcode address reproduces these; a wrong address reproduces none. (Shader step, measurement.)
struct KnownPair {
  std::uint64_t vertex, pixel;
  const char* vs;
  const char* ps;
};
constexpr KnownPair kKnownPairs[] = {
#define THPS_SCENE_SHADER(v, p, vs, ps, assets, optional) {v, p, vs, ps},
#include "native_renderer/title_scene_shaders.def"
#undef THPS_SCENE_SHADER
};

// title_shader_word_fingerprint: FNV-1a over each word's bytes, low byte first.
std::uint64_t WordFingerprint(const std::vector<std::uint32_t>& words) {
  std::uint64_t hash = 1469598103934665603ull;
  for (std::uint32_t word : words) {
    for (unsigned byte = 0; byte < 4; ++byte) {
      hash = (hash ^ std::uint8_t(word)) * 1099511628211ull;
      word >>= 8;
    }
  }
  return hash;
}

// The microcode fingerprint of a shader object, read at a candidate offset from the physical base: `offset` 0x40 (the header)
// or 0x1040 (the old bias), with big-endian words (`swap` false) or little-endian (`swap` true).
std::uint64_t ShaderFingerprint(rex::memory::Memory* memory, std::uint32_t object, bool vertex, std::uint32_t offset, bool swap) {
  std::uint32_t source = 0, encoded = 0;
  if (!MappedWord(memory, object + (vertex ? 28u : 24u), &source)) return 0;
  if (!MappedWord(memory, object + (vertex ? 872u : 40u) + 8u, &encoded)) return 0;
  if (encoded < 0x40u) return 0;
  const std::uint32_t count = std::min<std::uint32_t>((encoded - 0x40u) / 4u, 8192u);
  const std::uint32_t base = 0xA0000000u | ((source & 0x1FFFFFFFu) + offset);
  std::vector<std::uint32_t> words(count);
  for (std::uint32_t i = 0; i < count; ++i) {
    std::uint32_t word = 0;
    if (!MappedWord(memory, base + 4u * i, &word)) return 0;
    words[i] = swap ? ((word >> 24) | ((word >> 8) & 0xFF00u) | ((word << 8) & 0xFF0000u) | (word << 24)) : word;
  }
  return WordFingerprint(words);
}

// The fingerprint with the header offset, the word count and the endianness as parameters (the variant census).
std::uint64_t ShaderFingerprintV(rex::memory::Memory* memory, std::uint32_t object, bool vertex, std::uint32_t offset, bool swap,
                                 bool whole) {
  std::uint32_t source = 0, encoded = 0;
  if (!MappedWord(memory, object + (vertex ? 28u : 24u), &source)) return 0;
  if (!MappedWord(memory, object + (vertex ? 872u : 40u) + 8u, &encoded)) return 0;
  const std::uint32_t bytes = whole ? encoded : (encoded >= 0x40u ? encoded - 0x40u : 0u);
  const std::uint32_t count = std::min<std::uint32_t>(bytes / 4u, 8192u);
  if (count == 0u) return 0;
  const std::uint32_t base = 0xA0000000u | ((source & 0x1FFFFFFFu) + offset);
  std::vector<std::uint32_t> words(count);
  for (std::uint32_t i = 0; i < count; ++i) {
    std::uint32_t word = 0;
    if (!MappedWord(memory, base + 4u * i, &word)) return 0;
    words[i] = swap ? ((word >> 24) | ((word >> 8) & 0xFF00u) | ((word << 8) & 0xFF0000u) | (word << 24)) : word;
  }
  return WordFingerprint(words);
}

bool KnownPairFor(std::uint64_t vertex, std::uint64_t pixel) {
  for (const auto& known : kKnownPairs) {
    if (known.vertex == vertex && known.pixel == pixel) return true;
  }
  return false;
}

bool KnownVertex(std::uint64_t vertex) {
  for (const auto& known : kKnownPairs) {
    if (known.vertex == vertex) return true;
  }
  return false;
}

bool KnownPixel(std::uint64_t pixel) {
  for (const auto& known : kKnownPairs) {
    if (known.pixel == pixel) return true;
  }
  return false;
}

// Measurement, once per call of the census: which readings of the current shader pair reproduce the known table.
void ShaderReadingCensus() {
  static std::atomic<std::uint64_t> draws{0}, pair_new{0}, pair_old{0}, pair_le{0}, vertex_new{0}, pixel_new{0};
  const std::uint64_t n = draws.fetch_add(1, std::memory_order_relaxed) + 1;
  // Ten samples, taken after 110 s so the level's scene shaders are in the draws (the menu uses none of the table's pairs).
  static std::atomic<int> sampled{0};
  static const auto started = std::chrono::steady_clock::now();
  if (n % 300u != 0u || sampled.load(std::memory_order_relaxed) >= 10 ||
      std::chrono::steady_clock::now() - started < std::chrono::seconds(150)) {
    return;
  }
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
  const std::uint32_t vs = thps::guest_d3d_state::State().vertex.load(std::memory_order_relaxed);
  const std::uint32_t ps = thps::guest_d3d_state::State().pixel.load(std::memory_order_relaxed);
  if (memory == nullptr || vs == 0u || ps == 0u) return;   // depth-only passes bind no pixel shader: not a sample
  sampled.fetch_add(1, std::memory_order_relaxed);
  {   // variant census: the header offset {0, 0x40} x word count {minus header, whole} x endianness {BE, LE}, bounded by the sampling
    static std::atomic<std::uint64_t> pairs[8]{}, vertices[8]{}, pixels[8]{}, ui_vs[8]{}, ui_ps[8]{};
    for (int variant = 0; variant < 8; ++variant) {
      const std::uint32_t offset = (variant & 1) != 0 ? 0x40u : 0u;
      const bool whole = (variant & 2) != 0;
      const bool swap = (variant & 4) != 0;
      const std::uint64_t v = ShaderFingerprintV(memory, vs, true, offset, swap, whole);
      const std::uint64_t p = ShaderFingerprintV(memory, ps, false, offset, swap, whole);
      if (KnownPairFor(v, p)) pairs[variant].fetch_add(1, std::memory_order_relaxed);
      if (KnownVertex(v)) vertices[variant].fetch_add(1, std::memory_order_relaxed);
      if (KnownPixel(p)) pixels[variant].fetch_add(1, std::memory_order_relaxed);
      // The positive control: Plume's retail and dual UI pairs (the menu's text draws), named by their source hashes in the backend.
      if (v == 0xDD3D2FB34BD5D585ull || v == 0x8AD8A17EC2D63185ull) ui_vs[variant].fetch_add(1, std::memory_order_relaxed);
      if (p == 0x9567C79307ACC6F5ull || p == 0xC58F737150D97311ull) ui_ps[variant].fetch_add(1, std::memory_order_relaxed);
      REXLOG_INFO("shader variant {}: offset={:04X} whole={} swap={} pairs={} vertices={} pixels={} ui_vs={} ui_ps={} vs={:016X} ps={:016X}",
                  variant, offset, int(whole), int(swap), pairs[variant].load(), vertices[variant].load(), pixels[variant].load(),
                  ui_vs[variant].load(), ui_ps[variant].load(), v, p);
    }
  }
  const std::uint64_t vs_new = ShaderFingerprint(memory, vs, true, 0x40u, false);
  const std::uint64_t ps_new = ShaderFingerprint(memory, ps, false, 0x40u, false);
  const std::uint64_t vs_old = ShaderFingerprint(memory, vs, true, 0x1040u, false);
  const std::uint64_t ps_old = ShaderFingerprint(memory, ps, false, 0x1040u, false);
  const std::uint64_t vs_le = ShaderFingerprint(memory, vs, true, 0x40u, true);
  const std::uint64_t ps_le = ShaderFingerprint(memory, ps, false, 0x40u, true);
  if (KnownPairFor(vs_new, ps_new)) pair_new.fetch_add(1, std::memory_order_relaxed);
  if (KnownPairFor(vs_old, ps_old)) pair_old.fetch_add(1, std::memory_order_relaxed);
  if (KnownPairFor(vs_le, ps_le)) pair_le.fetch_add(1, std::memory_order_relaxed);
  if (KnownVertex(vs_new)) vertex_new.fetch_add(1, std::memory_order_relaxed);
  if (KnownPixel(ps_new)) pixel_new.fetch_add(1, std::memory_order_relaxed);
  REXLOG_INFO("shader reading census: samples={} pairs(new 0x40 BE)={} pairs(old 0x1040)={} pairs(0x40 LE)={} vertex(new)={} "
              "pixel(new)={} vs={:08X} ps={:08X}",
              n / 300u, pair_new.load(), pair_old.load(), pair_le.load(), vertex_new.load(), pixel_new.load(), vs, ps);
}
}  // namespace

namespace thps::menu_census {

// The census's per-draw entry (menu_draw_census.h). The shape names what the draw sampled: the stage-0 texture the title last bound,
// the shader objects its own setters recorded, and the count argument. The texture's format and size come from the title's own
// describe routine (sub_823B28B0), called once per texture object on a scratch copy of the context, so the draw's arguments in
// `ctx` are untouched; the result is cached by object.
namespace {
struct TextureShape {
  std::uint32_t format = 0, width = 0, height = 0;
};
std::mutex& DescribeMutex() {
  static std::mutex mutex;
  return mutex;
}
std::unordered_map<std::uint32_t, TextureShape>& DescribeCache() {
  static std::unordered_map<std::uint32_t, TextureShape> cache;
  return cache;
}
}  // namespace

void NoteDraw(std::uint8_t kind, PPCContext& ctx, std::uint8_t* base, std::uint32_t primitive, std::uint32_t count,
              std::uint32_t base_vertex) {
  if (!REXCVAR_GET(native_draw_census)) return;
  ShaderReadingCensus();
  Row shape;
  shape.kind = kind;
  shape.primitive = primitive;
  shape.count = count;
  shape.base = base_vertex;
  shape.texture = thps::ui_texture::Resource().load(std::memory_order_relaxed);
  shape.vertex_shader = thps::guest_d3d_state::State().vertex.load(std::memory_order_relaxed);
  shape.pixel_shader = thps::guest_d3d_state::State().pixel.load(std::memory_order_relaxed);
  if (shape.texture != 0u) {
    TextureShape known;
    bool cached = false;
    {
      std::lock_guard guard(DescribeMutex());
      const auto found = DescribeCache().find(shape.texture);
      if (found != DescribeCache().end()) {
        known = found->second;
        cached = true;
      }
    }
    if (!cached) {
      // The fetch words the atlas reads at the same offsets (object+0x20 fetch dword 1, object+0x24 size): no guest call. A guest
      // call from a draw hook re-entered the title and stalled the presenter in levels with many new textures.
      auto* runtime = rex::Runtime::instance();
      auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
      std::uint32_t fetch1 = 0, size_dword = 0;
      if (memory != nullptr && MappedWord(memory, shape.texture + 0x20u, &fetch1) &&
          MappedWord(memory, shape.texture + 0x24u, &size_dword)) {
        known.format = fetch1;
        known.width = (size_dword & 0x1FFFu) + 1u;
        known.height = ((size_dword >> 13) & 0x1FFFu) + 1u;
        std::lock_guard guard(DescribeMutex());
        DescribeCache()[shape.texture] = known;
      }
    }
    shape.texture_format = known.format;
    shape.texture_width = known.width;
    shape.texture_height = known.height;
  }
  Note(shape);
}

}  // namespace thps::menu_census

namespace thps::render_workload {
// Defined inline in guest_render_workload.h: the walk's ordinal counter, one past the job that is running.
#if defined(__APPLE__)
// Darwin: with constinit (as on the inline definition) the access is direct; without it the TLV wrapper _ZTW is referenced, and the
// defining TU never emits one for an inline thread_local.
extern thread_local constinit uint32_t g_aa_next_ordinal;
#else
extern thread_local uint32_t g_aa_next_ordinal;
#endif
}  // namespace thps::render_workload

// Measurement (ground census): every indexed draw by the render-job ordinal it ran under and by its raw RT0. A fixed table, no
// allocation on the draw path: a slot is claimed with a compare-and-swap on a packed key. At most four dumps a process, every 8192
// draws. Captured means an RT0 was bound (the scene path's only filter, title_replacement_hooks).
namespace thps::rt_draw_census {
struct Slot {
  std::atomic<std::uint64_t> key{0};
  std::atomic<std::uint64_t> all{0};
  std::atomic<std::uint64_t> captured{0};
};
inline Slot g_slots[64];
inline std::atomic<std::uint64_t> g_total{0};

inline void Dump() {
  for (const Slot& slot : g_slots) {
    const std::uint64_t key = slot.key.load(std::memory_order_relaxed);
    if (key == 0) continue;
    const std::uint32_t ordinal = static_cast<std::uint32_t>((key >> 32) & 0xFFu);
    REXLOG_INFO("rt draw census: ordinal={} rt0={:08X} draws={} captured={}",
                ordinal == 0xFFu ? -1 : static_cast<int>(ordinal), static_cast<std::uint32_t>(key),
                slot.all.load(std::memory_order_relaxed), slot.captured.load(std::memory_order_relaxed));
  }
}

inline void Note(std::int32_t ordinal, std::uint32_t rt0) {
  const std::uint64_t key = (std::uint64_t(1) << 62) | (std::uint64_t(std::uint32_t(ordinal) & 0xFFu) << 32) | rt0;
  const std::size_t start = static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> 58);
  for (std::size_t probe = 0; probe < 64; ++probe) {
    Slot& slot = g_slots[(start + probe) & 63];
    std::uint64_t current = slot.key.load(std::memory_order_relaxed);
    if (current == 0 && slot.key.compare_exchange_strong(current, key, std::memory_order_relaxed)) current = key;
    if (current == key) {
      slot.all.fetch_add(1, std::memory_order_relaxed);
      if (rt0 != 0u) slot.captured.fetch_add(1, std::memory_order_relaxed);
      break;
    }
  }
  const std::uint64_t n = g_total.fetch_add(1, std::memory_order_relaxed) + 1;
  if ((n & 8191u) == 0 && n <= 4u * 8192u) Dump();
}
}  // namespace thps::rt_draw_census

// The vertex-declaration patch (sub_823C1C98: r3 device, r4 the program it patches). The draw's binder (823C2578) copies the vertex object's microcode
// into the command buffer and patches that copy for the draw's declaration - the program the GPU runs; the object keeps its own patch. The
// destination is noted so the held capture reads the program from there once the draw call returns (native_scene_draw::FinishDraw).
extern "C" REX_FUNC(sub_823C1C98) {
  const std::uint32_t object = ctx.r3.u32, program = ctx.r4.u32, variant = ctx.r7.u32;
  __imp__sub_823C1C98(ctx, base);
  thps::native_scene_draw::NoteBoundVertexProgram(object, variant, program);
}

// The binder's in-place load (r3 device, r4 vertex object, r5 declaration, r6 variant): nonzero means the GPU runs the object's own microcode,
// patched for this declaration (now, or by an earlier load of the same declaration, which this one then skips).
extern "C" REX_FUNC(sub_823C2790) {
  const std::uint32_t device = ctx.r3.u32, object = ctx.r4.u32, variant = ctx.r6.u32;
  __imp__sub_823C2790(ctx, base);
  if (ctx.r3.u32 != 0u) thps::native_scene_draw::NoteInPlaceVertexBind(device, object, variant);
}

// The binder's command-buffer load (r3 device): a copy of the object's microcode, patched for the declaration (sub_823C1C98 inside).
extern "C" REX_FUNC(sub_823C2578) {
  const std::uint32_t device = ctx.r3.u32;
  thps::native_scene_draw::BeginCopyVertexBind();
  __imp__sub_823C2578(ctx, base);
  thps::native_scene_draw::EndCopyVertexBind(device);
}

extern "C" REX_FUNC(sub_823B4710) {
  thps::engine_mesh_verify::NoteIndexedCall();
  thps::draw_caller_census::Note(thps::draw_caller_census::kIndexed, ctx, base, ctx.r7.u32);
  thps::menu_census::NoteDraw(thps::menu_census::kIndexed, ctx, base, ctx.r4.u32, ctx.r7.u32, ctx.r5.u32);
  thps::native_scene_draw::TraceIndexed(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  // The V1696 contract diff's dump (native_texture_dump_family). It sits above the native_scene_path gate on purpose: the emulated build
  // declares the same family and the same draw, and the two dumps are the same measurement at the same boundary.
  thps::native_scene_draw::DumpDrawInputs(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  {
    // Measurement (native_rt_census): is RT0 bound at this draw? The binder stores it at device + 12168, big-endian.
    std::uint32_t raw = 0;
    if (ctx.r3.u32 != 0u) std::memcpy(&raw, base + ctx.r3.u32 + 12168u, sizeof(raw));
    const std::uint32_t rt0 = __builtin_bswap32(raw);
    // native_draw_hook_census off: none of this hook's counting (the rt draw census, the rt census interval's indexed counts, the logged
    // first draws) - shared atomics on every draw of the walk, feeding logs only (walk-investigation-3 #4).
    static const bool census = REXCVAR_GET(native_draw_hook_census);
    auto& interval = thps::native_rt_census::Current();
    if (census) {
      thps::rt_draw_census::Note(static_cast<std::int32_t>(std::min<std::uint32_t>(thps::render_workload::g_aa_next_ordinal, 8u)) - 1,
                                 rt0);
      interval.indexed_all.fetch_add(1, std::memory_order_relaxed);
    }
    if (rt0 == 0u && census) {
      // Measurement: indexed draws with no RT0 bound. Their target is not the scene target; the first few are logged with their pair.
      static std::atomic<std::uint32_t> logged_unbound{0};
      if (logged_unbound.fetch_add(1, std::memory_order_relaxed) < 6u) {
        REXLOG_INFO("native rt census: indexed draw with no RT0 device={:08X} raw_rt0={:08X} prim={} base={} first={} count={} "
                    "vs={:08X} ps={:08X}",
                    ctx.r3.u32, raw, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                    thps::guest_d3d_state::State().vertex.load(std::memory_order_relaxed),
                    thps::guest_d3d_state::State().pixel.load(std::memory_order_relaxed));
      }
    }
    if (rt0 == 0u) {
      std::uint32_t depth_raw = 0;
      if (ctx.r3.u32 != 0u) std::memcpy(&depth_raw, base + ctx.r3.u32 + 12184u, sizeof(depth_raw));
      if (depth_raw == 0u)
        thps::native_scene_draw::NoteDrawDropped("indexed draw with no RT0 and no depth target",
                                                 thps::guest_d3d_state::State().vertex.load(std::memory_order_relaxed),
                                                 thps::guest_d3d_state::State().pixel.load(std::memory_order_relaxed));
    }
    if (rt0 == 0u && REXCVAR_GET(native_shadow_passes)) {
      // A depth-only pass: no colour target is bound and a depth surface is (device + 12184). These are the title's shadow maps, the render
      // walks that run before the scene. The presenter renders them natively, ahead of the scene, as cascades the scene's materials sample.
      std::uint32_t depth_raw = 0;
      if (ctx.r3.u32 != 0u) std::memcpy(&depth_raw, base + ctx.r3.u32 + 12184u, sizeof(depth_raw));
      if (depth_raw != 0u)
        thps::native_scene_draw::SubmitIndexedDraw(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, 0u);
    }
    if (rt0 != 0u) {
      if (census) interval.indexed.fetch_add(1, std::memory_order_relaxed);
      thps::native_scene_draw::SubmitIndexedDraw(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, rt0);
      static std::atomic<std::uint32_t> logged{0};
      if (census && logged.fetch_add(1, std::memory_order_relaxed) < 3u) {
        REXLOG_INFO("native rt census: indexed draw into rt0={:08X} device={:08X} prim={} base={} first={} count={} vs={:08X} ps={:08X}",
                    rt0, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                    thps::guest_d3d_state::State().vertex.load(std::memory_order_relaxed),
                    thps::guest_d3d_state::State().pixel.load(std::memory_order_relaxed));
      }
    }
  }
  // The hook notes the draw, emits the token, and returns whether the guest call should be skipped
  // (`guest_d3d_suppress_draws`). Suppressing skips the call, and the bridge skips its capture too,
  // because there is no call left to capture.
  if (thps::d3d_census::hook_sub_823B4710(ctx, base)) {
    thps::native_scene_draw::FinishDraw();
    return;
  }
  NoteMenuArt(ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  thps::native_scene_draw::DrawReadScope reads(ctx.r3.u32);   // native_commit_page_scope: the commit's and FinishDraw's guest reads
  if (!(REXCVAR_GET(native_d3d_draw) && NativeDrawCommit(ctx, base))) __imp__sub_823B4710(ctx, base);
  // The call's shader binder patched the vertex program for this draw's declaration; the held capture takes that program now.
  thps::native_scene_draw::FinishDraw();
}

extern "C" REX_FUNC(sub_823B4308) {
  thps::draw_caller_census::Note(thps::draw_caller_census::kNonIndexed, ctx, base, ctx.r6.u32);
  thps::menu_census::NoteDraw(thps::menu_census::kNonIndexed, ctx, base, ctx.r4.u32, ctx.r6.u32, ctx.r5.u32);
  // DrawPrimitive: device, primitive type, start vertex, primitive count - no index buffer. With native_scene_nonindexed the draw's sequence is
  // synthesised and it is recorded like an indexed one (the target decides, exactly as for sub_823B4710: RT0 for the scene, a bound depth target for a
  // shadow pass). With the switch off it is counted by reason, so a pack can say the geometry exists and this path never saw it.
  {
    std::uint32_t raw = 0;
    if (ctx.r3.u32 != 0u) std::memcpy(&raw, base + ctx.r3.u32 + 12168u, sizeof(raw));
    const std::uint32_t rt0 = __builtin_bswap32(raw);
    std::uint32_t depth_raw = 0;
    if (rt0 == 0u && ctx.r3.u32 != 0u) std::memcpy(&depth_raw, base + ctx.r3.u32 + 12184u, sizeof(depth_raw));
    bool submitted = false;
    if (rt0 != 0u)
      submitted = thps::native_scene_draw::SubmitDrawPrimitive(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, rt0);
    else if (depth_raw != 0u && REXCVAR_GET(native_shadow_passes))
      submitted = thps::native_scene_draw::SubmitDrawPrimitive(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, 0u);
    // Counted by reason when it was not recorded (the switch is off, or the topology is outside scope), so a pack can say the geometry exists and this
    // path never saw it, instead of the surface simply not being there.
    if (!submitted)
      thps::native_scene_draw::NoteDrawDropped("non-indexed draw", thps::guest_d3d_state::State().vertex.load(std::memory_order_relaxed),
                                               thps::guest_d3d_state::State().pixel.load(std::memory_order_relaxed));
  }
  if (thps::d3d_census::hook_sub_823B4308(ctx, base)) {
    thps::native_scene_draw::FinishDraw();
    return;
  }
  if (!(REXCVAR_GET(native_d3d_draw) && NativeDrawCommit(ctx, base))) __imp__sub_823B4308(ctx, base);
  thps::native_scene_draw::FinishDraw();
}

// The job system's submit pulse (sub_821E6590 -> sub_823A9E68 -> NtPulseEvent(*0x82732038)), called for every job submit with the queue's
// critical section held. The event is the workers' (CreateEvent manual reset, sub_821E6498); they wait on it with a 5 ms timeout while the
// queue is empty. The SDK's Pulse is Signal, sched_yield, nanosleep(10 us), Reset - ~65 us of the main thread asleep with the lock held at
// every submit, with the woken workers spinning on that lock (main-thread-investigation-2026-10-28.md). guest_job_pulse_async: the event is
// set here (the waiters wake at once) and a helper resets it at least 10 us after the latest set, so it stays signalled as long as the SDK's
// window; a worker that reaches its wait inside it passes and finds the queue as it would after a wake.
namespace {
#if defined(THPS_P8_SDK_UPSTREAM)
// The workers' event object (upstream: rex::kernel::EventObject, held through a Pinned reference).
using JobPulseEvent = rex::kernel::EventObject;
inline void SetJobPulseEvent(JobPulseEvent* event) { event->Set(); }
#else
using JobPulseEvent = rex::system::XEvent;
inline void SetJobPulseEvent(JobPulseEvent* event) { event->Set(0, false); }
#endif
class JobPulseResetter {
 public:
  static JobPulseResetter& Get() {
    static auto* resetter = new JobPulseResetter();   // never destroyed: its thread runs until exit
    return *resetter;
  }
  // The set and the reset are both made under mutex_, so a reset is never made after a set it has not waited 10 us for.
  void Pulse(JobPulseEvent* event) {
    bool was_pending;
    {
      std::lock_guard lock(mutex_);
      SetJobPulseEvent(event);
      event_ = event;
      last_set_ = std::chrono::steady_clock::now();
      was_pending = pending_;
      pending_ = true;
    }
    if (!was_pending) wake_.notify_one();   // a pending reset re-reads last_set_ when its wait ends
  }

 private:
  JobPulseResetter() {
    std::thread([this] { Loop(); }).detach();
  }
  void Loop() {
    pthread_setname_np(pthread_self(), "thps-jobpulse");
    std::unique_lock lock(mutex_);
    for (;;) {
      wake_.wait(lock, [&] { return pending_; });
      // Reset no sooner than 10 us after the latest set: a set during the wait moves the deadline.
      for (;;) {
        const auto due = last_set_ + std::chrono::microseconds(10);
        if (std::chrono::steady_clock::now() >= due) break;
        wake_.wait_until(lock, due);
      }
      pending_ = false;
      event_->Reset();
    }
  }
  std::mutex mutex_;
  std::condition_variable wake_;
  JobPulseEvent* event_ = nullptr;
  std::chrono::steady_clock::time_point last_set_{};
  bool pending_ = false;
};
}  // namespace

// guest_job_wake_one: a count of submits not yet taken by a worker, capped at the worker count (a post with every worker awake only lets the
// next wait through, which then tests the queue as the title's loop does).
class JobWake {
 public:
  static JobWake& Get() {
    static auto* wake = new JobWake();
    return *wake;
  }
  void Post() {
    {
      std::lock_guard lock(mutex_);
      if (count_ >= kCap) return;
      ++count_;
    }
    ready_.notify_one();
  }
  void Wait(std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    if (ready_.wait_for(lock, timeout, [&] { return count_ != 0u; })) --count_;
  }

 private:
  static constexpr std::uint32_t kCap = 4;
  std::mutex mutex_;
  std::condition_variable ready_;
  std::uint32_t count_ = 0;
};
// guest_job_idle_block: a generation the queue's changes advance (a submit, a retire), and a sleep until it moves. The waiter reads the
// generation before its scan (at the previous idle test) and sleeps only while it is unchanged, so a change after that read is never lost:
// the signaller advances it before it reads the waiter count (seq_cst on both sides, Dekker), and a waiter between its test and its sleep
// holds the mutex the signaller takes. A change on any other path is seen at the timeout.
class JobChanged {
 public:
  static JobChanged& Get() {
    static auto* changed = new JobChanged();
    return *changed;
  }
  std::uint64_t Generation() const { return generation_.load(std::memory_order_seq_cst); }
  void Signal() {
    generation_.fetch_add(1, std::memory_order_seq_cst);
    if (waiters_.load(std::memory_order_seq_cst) == 0u) return;
    { std::lock_guard lock(mutex_); }
    wake_.notify_all();
  }
  void WaitFrom(std::uint64_t seen, std::chrono::microseconds timeout) {
    std::unique_lock lock(mutex_);
    waiters_.fetch_add(1, std::memory_order_seq_cst);
    if (generation_.load(std::memory_order_seq_cst) == seen) {
      blocks.fetch_add(1, std::memory_order_relaxed);
      if (!wake_.wait_for(lock, timeout, [&] { return generation_.load(std::memory_order_seq_cst) != seen; }))
        timeouts.fetch_add(1, std::memory_order_relaxed);
    }
    waiters_.fetch_sub(1, std::memory_order_seq_cst);
  }
  std::atomic<std::uint64_t> blocks{0}, timeouts{0}, tests{0};

 private:
  std::mutex mutex_;
  std::condition_variable wake_;
  std::atomic<std::uint64_t> generation_{0};
  std::atomic<std::uint32_t> waiters_{0};
};
// Per worker: the generation read at its last idle test, and whether it ran a job since (set by the job runner sub_821E63E0).
thread_local std::uint64_t t_job_seen_generation = 0;
thread_local bool t_job_ran = true;
thread_local bool t_job_ran_since_leave = false;

// The job runner (sub_821E63E0: one taken job's call through the dispatcher), counted for guest_job_idle_block.
extern "C" REX_FUNC(sub_821E63E0) {
  t_job_ran = true;
  t_job_ran_since_leave = true;
  __imp__sub_821E63E0(ctx, base);
}

// The job workers' idle wait, natively (guest_job_wake_one). The title's: while the pool's free count (+24) equals its capacity (+4) and the
// stop byte is clear, wait 5 ms on the event; then a sync and "still running". Each pass keeps the termination safe point the job spins use.
extern "C" REX_FUNC(sub_821E63F0) {
  static const bool wake_one = REXCVAR_GET(guest_job_wake_one);
  if (!wake_one) {
    __imp__sub_821E63F0(ctx, base);
    return;
  }
  constexpr std::uint32_t kPool = 0x82731F38u, kStop = 0x8273203Cu;
  static const std::uint32_t idle_block_us = REXCVAR_GET(guest_job_idle_block);
  if (idle_block_us != 0u) {
    auto& changed = JobChanged::Get();
    // The pass before this test ran nothing, the pool holds jobs (free count below capacity) and the stop byte is clear: the title would
    // re-take the lock and re-scan at once. Sleep until the queue changes after the generation read before that scan.
    if (!t_job_ran && REX_LOAD_U32(kPool + 24u) != REX_LOAD_U32(kPool + 4u) && REX_LOAD_U8(kStop) == 0u) {
      changed.WaitFrom(t_job_seen_generation, std::chrono::microseconds(idle_block_us));
      ThpsP8JobDrainTerminationSafePoint();
    }
    t_job_ran = false;
    t_job_seen_generation = changed.Generation();
    if ((changed.tests.fetch_add(1, std::memory_order_relaxed) & 0x3FFFFu) == 0x3FFFFu)
      REXLOG_INFO("guest job idle block: blocks={} timeouts={} (since the last line, 262144 idle tests)", changed.blocks.exchange(0),
                  changed.timeouts.exchange(0));
  }
  while (REX_LOAD_U32(kPool + 24u) == REX_LOAD_U32(kPool + 4u)) {
    if (REX_LOAD_U8(kStop) != 0u) break;
    JobWake::Get().Wait(std::chrono::milliseconds(5));
    ThpsP8JobDrainTerminationSafePoint();
  }
  std::atomic_thread_fence(std::memory_order_seq_cst);
  ctx.r3.u64 = REX_LOAD_U8(kStop) == 0u ? 1u : 0u;
}

// guest_job_wait_block: the waiters asleep in the job-group wait, woken by the job workers' queue-lock leave. A worker decrements a job's
// busy count under the lock and then leaves it, so a leave is the point after which a waited job can be done. Lost wakes: the waiter raises
// the count before its last test, the worker fences after its decrement before it reads the count (Dekker: one of the two sees the other),
// and a waiter between its test and its sleep holds the mutex the waker takes; a decrement made on any other path is seen at the 1 ms timeout.
class JobDone {
 public:
  static JobDone& Get() {
    static auto* done = new JobDone();
    return *done;
  }
  void Notify() {
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (waiters_.load(std::memory_order_relaxed) == 0u) return;
    { std::lock_guard lock(mutex_); }
    wake_.notify_all();
    notifies.fetch_add(1, std::memory_order_relaxed);
  }
  // One sleep, unless `done` holds once the waiter is counted; false when the timeout ran out.
  template <typename Done>
  bool Wait(const Done& done, std::chrono::microseconds timeout) {
    std::unique_lock lock(mutex_);
    waiters_.fetch_add(1, std::memory_order_seq_cst);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    bool woken = true;
    if (!done()) woken = wake_.wait_for(lock, timeout) == std::cv_status::no_timeout;
    waiters_.fetch_sub(1, std::memory_order_relaxed);
    return woken;
  }
  // Log totals: waits taken, waits that reached the sleep, sleeps, sleeps that timed out, wakes the workers sent, time in the sleep phase.
  std::atomic<std::uint64_t> waits{0}, blocked{0}, sleeps{0}, timeouts{0}, notifies{0}, blocked_ns{0};

 private:
  std::mutex mutex_;
  std::condition_variable wake_;
  std::atomic<std::uint32_t> waiters_{0};
};
// The title's (decomp inline_il_821E6928.cpp): `while (!queue.done(job)) {}`; the generated loop reads the job table once and the job's busy
// word every pass, with the termination safe point after each test. Natively: the same test and safe point, spun for the cvar's us, then a
// sleep per pass. The registers the title's loop leaves (r8-r11, cr6) are set as it would leave them. Called from the job wait's census
// scope hook (guest_d3d_census_hooks.h), which owns sub_821E6928.
void ThpsP8JobGroupWait(PPCContext& ctx, std::uint8_t* base) {
  static const std::uint32_t spin_us = REXCVAR_GET(guest_job_wait_block);
  if (spin_us == 0u || ctx.r3.s32 == -1 || thps::native_runtime::t_render_worker) {
    __imp__sub_821E6928(ctx, base);
    return;
  }
  constexpr std::uint32_t kQueue = 0x82731F38u;
  ctx.r10.u64 = REX_LOAD_U32(kQueue + 24u);
  ctx.r9.u64 = REX_LOAD_U32(kQueue + 8u);
  ctx.r8.u64 = REX_LOAD_U32(kQueue + 4u);
  const std::uint32_t busy = ctx.r9.u32 + (ctx.r3.u32 << 5);
  const auto done = [&] { return REX_LOAD_U32(busy) == 0u; };
  auto& waits = JobDone::Get();
  const std::uint64_t taken = waits.waits.fetch_add(1, std::memory_order_relaxed) + 1;
  const auto spin_end = std::chrono::steady_clock::now() + std::chrono::microseconds(spin_us);
  bool finished = false;
  for (std::uint32_t pass = 0; !finished; ++pass) {
    finished = done();
    ThpsP8JobDrainTerminationSafePoint();
    if (!finished && (pass & 63u) == 63u && std::chrono::steady_clock::now() >= spin_end) break;
  }
  if (!finished) {
    waits.blocked.fetch_add(1, std::memory_order_relaxed);
    const auto blocked_at = std::chrono::steady_clock::now();
    while (!finished) {
      if (!waits.Wait(done, std::chrono::microseconds(1000))) waits.timeouts.fetch_add(1, std::memory_order_relaxed);
      waits.sleeps.fetch_add(1, std::memory_order_relaxed);
      finished = done();
      ThpsP8JobDrainTerminationSafePoint();   // outside the mutex: a termination unwinds from here
    }
    waits.blocked_ns.fetch_add(std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - blocked_at).count()),
                               std::memory_order_relaxed);
  }
  std::atomic_thread_fence(std::memory_order_acquire);   // the job's results, after its busy word reads 0
  ctx.r11.u64 = 1;
  thps::sdk::CrCompare<uint32_t>(ctx.cr6, 1u, 0u, ctx.xer);
  if ((taken & 4095u) == 0u)
    REXLOG_INFO("guest job wait block: waits={} blocked={} sleeps={} timeouts={} wakes sent={} blocked_ms={:.1f} (since the last line)",
                waits.waits.exchange(0), waits.blocked.exchange(0), waits.sleeps.exchange(0), waits.timeouts.exchange(0),
                waits.notifies.exchange(0), double(waits.blocked_ns.exchange(0)) / 1.0e6);
}
// The job workers' queue-lock leave (sub_821E5880: RtlLeaveCriticalSection on the queue's lock; called only from the worker loop sub_821E61D0,
// once after it takes jobs and once after it retires them): with guest_job_wait_block, a sleeping waiter is woken after the leave.
extern "C" REX_FUNC(sub_821E5880) {
  __imp__sub_821E5880(ctx, base);
  static const bool block = REXCVAR_GET(guest_job_wait_block) != 0u;
  if (block) JobDone::Get().Notify();
  // guest_job_idle_block: a leave after this thread ran jobs is the leave after their retire (their slots freed, their groups' counts
  // decremented), which can make a waiting job takeable.
  static const bool idle_block = REXCVAR_GET(guest_job_idle_block) != 0u;
  if (idle_block && t_job_ran_since_leave) {
    t_job_ran_since_leave = false;
    JobChanged::Get().Signal();
  }
}

// guest_anim_inline: the lookup the anim dispatcher makes (r3 = 0x4A8E6BFC, r4 = 0, returning to 0x823760EC) is its only one of that checksum.
extern "C" REX_FUNC(sub_82216E58) {
  static const bool inline_anim = REXCVAR_GET(guest_anim_inline);
  if (inline_anim && ctx.r3.u32 == 0x4A8E6BFCu && static_cast<std::uint32_t>(ctx.lr) == 0x823760ECu) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_82216E58(ctx, base);
}
// guest_cull_inline: only sub_82365858 and sub_82365788 read the switch; it is stored before each cull, so nothing else that sets it wins.
namespace {
// guest_cull_census: sub_82365858(r3 = cull tree, r4 = view). The view (cand_c1_c1b_82365858.cpp's view_block): +520 occluder_count (-1 for a
// view that takes none), +548 heads[5] (output_cell {object, next}; the list is heads[i].next ...), +588 kind (3 = the main view, which may
// share its nodes with the helper; its lists are complete when the call returns).
struct CullCensus {
  std::mutex mutex;
  struct Kind {
    std::uint64_t calls = 0, lists[5] = {}, occluders = 0, occluder_views = 0, at_cap = 0;
  } kinds[8];
  std::uint64_t main_calls = 0;
};
CullCensus& GetCullCensus() {
  static CullCensus census;
  return census;
}
void CountCull(std::uint8_t* base, std::uint32_t view) {
  const std::uint32_t kind = REX_LOAD_U32(view + 588u);
  std::uint32_t lengths[5] = {};
  for (std::uint32_t i = 0; i < 5u; ++i) {
    std::uint32_t cell = REX_LOAD_U32(view + 548u + i * 8u + 4u);
    while (cell != 0u && lengths[i] < 200000u) {
      ++lengths[i];
      cell = REX_LOAD_U32(cell + 4u);
    }
  }
  const std::int32_t occluders = static_cast<std::int32_t>(REX_LOAD_U32(view + 520u));
  const std::uint32_t cap = REX_LOAD_U32(0x826E5E84u);
  const float threshold = std::bit_cast<float>(REX_LOAD_U32(0x826E5F94u));
  CullCensus& c = GetCullCensus();
  std::lock_guard<std::mutex> lock(c.mutex);
  CullCensus::Kind& k = c.kinds[kind & 7u];
  ++k.calls;
  for (std::uint32_t i = 0; i < 5u; ++i) k.lists[i] += lengths[i];
  if (occluders >= 0) {
    ++k.occluder_views;
    k.occluders += static_cast<std::uint32_t>(occluders);
    if (cap != 0u && static_cast<std::uint32_t>(occluders) >= cap) ++k.at_cap;
  }
  if (kind != 3u || ++c.main_calls % 600u != 0u) return;
  for (std::uint32_t i = 0; i < 8u; ++i) {
    CullCensus::Kind& s = c.kinds[i];
    if (s.calls == 0u) continue;
    const double n = double(s.calls);
    REXLOG_INFO("guest cull census: kind={} calls={} lists={:.1f}/{:.1f}/{:.1f}/{:.1f}/{:.1f} occluders mean={:.2f} at cap={:.1f}% "
                "max_occluders={} size threshold={:.4f}",
                i, s.calls, s.lists[0] / n, s.lists[1] / n, s.lists[2] / n, s.lists[3] / n, s.lists[4] / n,
                s.occluder_views ? double(s.occluders) / double(s.occluder_views) : 0.0,
                s.occluder_views ? 100.0 * double(s.at_cap) / double(s.occluder_views) : 0.0, cap, threshold);
    s = CullCensus::Kind{};
  }
}
}  // namespace

// native_water_cull_log (diagnostic, off): why the Suburbia pond's water reaches the walk at some views and not at others. The water walks
// (sub_8235AA00, r5 = 6) read bin 6 of the view's bins (byte +92 of the bin = the +668 gate byte); sub_8235A6C0 files a renderable into the
// bins sub_8235A3B0 returns for it. Bin 6 also takes other views' renderables (characters), so only the main view's filings count (the bins'
// view, *(r3) of sub_8235A6C0, is one of the main walks' views). The object being drawn at such a filing is one of the arguments of the render calls
// above it (sub_823526A0, sub_8235DD48, sub_8235D948/D748/D4A0/D200), kept per thread; each is remembered as a water candidate. After
// each main-view cull (sub_82365858, view kind 3) the whole cull tree is walked again, read-only, and every cull entry whose object is a
// water candidate is put through the title's per-entry tests (cand_c1_c1b_82365858.cpp): the node visit (sub_82363A00's list),
// the layer mask, the screen-size threshold, the view planes (the title's own sub_82363AC8, with the view's planes in v64-v69 as the cull
// keeps them) and the occluders, and looked up in the view's visible list for its kind. A line is logged whenever an entry's outcome changes.
REXCVAR_DEFINE_BOOL(native_water_cull_log, false, "Native",
                    "Diagnostic: log the title's per-entry view-cull outcome (node visit, layer mask, screen size, view planes, occluders, "
                    "visible) for the cull entries around the renderables the title files into the water bin (6), at each change.");
REX_EXTERN(__imp__sub_8235A6C0);
REX_EXTERN(__imp__sub_8235A3B0);
REX_EXTERN(__imp__sub_82363A00);
REX_EXTERN(sub_82363AC8);
namespace thps::water_cull {
namespace {
struct State {
  std::mutex mutex;
  std::unordered_map<std::uint32_t, std::uint32_t> candidates;   // render-call argument -> the renderable it was seen with
  std::unordered_map<std::uint32_t, std::uint64_t> outcome;   // cull entry -> last logged outcome
  std::uint64_t bin6_adds = 0, culls = 0;
};
State& Get() {
  static State state;
  return state;
}
thread_local std::uint32_t t_renderable = 0;
thread_local std::uint32_t t_visits = 0;
thread_local std::uint32_t t_args[32];   // the render calls' arguments in effect (a stack, three a call)
thread_local std::uint32_t t_depth = 0;
thread_local std::uint32_t t_register_object = 0;   // sub_82364998 registering a water candidate
std::atomic<std::uint32_t> g_main_views[16];   // the main jobs' views (the title cycles its jobs, each with its own view)
float LoadF(std::uint8_t* base, std::uint32_t address) { return std::bit_cast<float>(REX_LOAD_U32(address)); }
struct V4 { float v[4]; };
V4 LoadV(std::uint8_t* base, std::uint32_t address) {
  return V4{{LoadF(base, address), LoadF(base, address + 4u), LoadF(base, address + 8u), LoadF(base, address + 12u)}};
}
float Dot4(const V4& a, const V4& b) { return a.v[0] * b.v[0] + a.v[1] * b.v[1] + a.v[2] * b.v[2] + a.v[3] * b.v[3]; }
float Len3(float x, float y, float z) { return std::sqrt(x * x + y * y + z * z); }
void StoreV(std::uint8_t* base, std::uint32_t address, const V4& value) {
  for (int i = 0; i < 4; ++i) REX_STORE_U32(address + 4u * i, std::bit_cast<std::uint32_t>(value.v[i]));
}
void LoadVReg(std::uint8_t* base, PPCVRegister& reg, std::uint32_t address) {   // lvx128: the 16 guest bytes reversed into the register
  const std::uint8_t* raw = static_cast<const std::uint8_t*>(REX_RAW_ADDR(address & ~0xFu));
  for (int i = 0; i < 16; ++i) reg.u8[i] = raw[15 - i];
}
std::int32_t S16(std::uint8_t* base, std::uint32_t address) { return static_cast<std::int16_t>(REX_LOAD_U16(address)); }
}  // namespace

void NoteMainView(std::uint32_t view) {
  for (auto& slot : g_main_views) {
    std::uint32_t seen = slot.load(std::memory_order_relaxed);
    if (seen == view) return;
    if (seen == 0u && slot.compare_exchange_strong(seen, view, std::memory_order_relaxed)) return;
  }
}
bool IsCandidate(std::uint32_t object) {
  State& s = Get();
  std::lock_guard lock(s.mutex);
  return s.candidates.count(object) != 0u;
}
bool IsTracedEntry(std::uint32_t entry) {
  State& s = Get();
  std::lock_guard lock(s.mutex);
  return s.outcome.count(entry) != 0u;
}
bool IsMainView(std::uint32_t view) {
  for (const auto& slot : g_main_views)
    if (slot.load(std::memory_order_relaxed) == view) return view != 0u;
  return false;
}
struct ArgScope {   // the render call's arguments, for NoteBins
  explicit ArgScope(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    if (t_depth + 3u <= 32u) { t_args[t_depth] = a; t_args[t_depth + 1u] = b; t_args[t_depth + 2u] = c; }
    t_depth += 3u;
  }
  ~ArgScope() { t_depth -= 3u; }
};

void NoteBins(std::uint8_t* base, std::uint32_t context, std::uint32_t out, std::uint32_t count) {
  if (t_renderable == 0u || count > 16u || context == 0u) return;
  if (!IsMainView(REX_LOAD_U32(context))) return;
  bool water = false;
  for (std::uint32_t i = 0; i < count; ++i) water |= REX_LOAD_U32(out + 4u * i) == 6u;
  if (!water) return;
  State& s = Get();
  std::lock_guard lock(s.mutex);
  ++s.bin6_adds;
  const std::uint32_t depth = std::min<std::uint32_t>(t_depth, 32u);
  for (std::uint32_t i = 0; i < depth; ++i) {
    const std::uint32_t value = t_args[i];
    if (value < 0x40000000u || s.candidates.size() >= 512u) continue;
    if (s.candidates.try_emplace(value, t_renderable).second)
      REXLOG_INFO("water cull: candidate {:08X} (render-call argument {} of {}) with renderable {:08X} type {} bounds@{:08X}", value, i, depth,
                  t_renderable, REX_LOAD_U16(t_renderable), REX_LOAD_U32(t_renderable + 12u));
  }
}

// After a main-view cull: r3 was the tree, r4 the view; ctx is the cull's caller's (its stack below r1 is free scratch).
void AfterMainCull(PPCContext& ctx, std::uint8_t* base, std::uint32_t tree, std::uint32_t view) {
  State& s = Get();
  std::unordered_map<std::uint32_t, std::uint32_t> candidates;
  {
    std::lock_guard lock(s.mutex);
    ++s.culls;
    candidates = s.candidates;
  }
  if (candidates.empty() || tree == 0u) return;
  // The node visits sub_82363A00 wrote for this cull ({node, flags}, ending at node 0; flags & 8: wholly inside the view).
  std::unordered_map<std::uint32_t, std::uint32_t> visited;
  for (std::uint32_t v = t_visits; v != 0u && visited.size() < 100000u; v += 8u) {
    const std::uint32_t node = REX_LOAD_U32(v);
    if (node == 0u) break;
    visited[node] = REX_LOAD_U32(v + 4u);
  }
  const V4 eye = LoadV(base, view + 496u);
  const std::uint32_t mask = REX_LOAD_U32(view + 544u);
  const float threshold = LoadF(base, 0x826E5F94u);
  const std::int32_t occluder_count = static_cast<std::int32_t>(REX_LOAD_U32(view + 520u));
  const std::uint32_t occluders = REX_LOAD_U32(view + 524u);
  const bool box_occlusion = REX_LOAD_U32(0x82800024u) != 0u;
  const std::uint32_t frame = REX_LOAD_U32(0x827F7660u + 15008u);
  const float w_lane = LoadF(base, 0x8280015Cu);   // the centre's w, as the cull selects it in (0x82800150; -1 in the run)
  // The guest's plane test, called as the cull calls it: planes in v64-v69, bounds in four vectors on the (free) stack below the caller's.
  PPCContext call = ctx;
  LoadVReg(base, call.v64, view + 192u); LoadVReg(base, call.v65, view + 208u); LoadVReg(base, call.v66, view + 224u);
  LoadVReg(base, call.v67, view + 240u); LoadVReg(base, call.v68, view + 256u); LoadVReg(base, call.v69, view + 272u);
  const std::uint32_t scratch = (ctx.r1.u32 - 0x800u) & ~0xFu;
  std::vector<std::uint32_t> stack;
  stack.push_back(REX_LOAD_U32(tree + 64u));
  std::size_t nodes = 0, logged = 0;
  std::vector<std::string> lines;
  while (!stack.empty() && nodes < 200000u) {
    const std::uint32_t node = stack.back();
    stack.pop_back();
    if (node == 0u) continue;
    ++nodes;
    const std::uint32_t children = REX_LOAD_U32(node + 16u);
    if (children != 0u && REX_LOAD_U16(node + 28u) != 0u)
      for (std::uint32_t c = 0; c < 4u; ++c) stack.push_back(children + 32u * c);
    const auto visit = visited.find(node);
    for (std::uint32_t entry = REX_LOAD_U32(node + 20u), guard = 0; entry != 0u && guard < 100000u; entry = REX_LOAD_U32(entry + 4u), ++guard) {
      const std::uint32_t kind = REX_LOAD_U8(entry + 10u), flags = REX_LOAD_U8(entry + 11u);
      if (kind == 1u || kind > 4u) continue;   // occluder objects (kind 1) are not drawn
      V4 C{}, A{}, B{};
      float R = 0.0f;
      switch (flags & 7u) {
        case 4: {
          const V4 c = LoadV(base, entry + 16u), e = LoadV(base, entry + 32u);
          C = V4{{c.v[0], c.v[1], c.v[2], w_lane}};
          R = Len3(e.v[0], e.v[1], e.v[2]);
          break;
        }
        case 2: {
          A = V4{{S16(base, entry + 12u) / 32.0f, S16(base, entry + 14u) / 32.0f, S16(base, entry + 16u) / 32.0f, w_lane}};
          B = V4{{REX_LOAD_U16(entry + 18u) / 32.0f, REX_LOAD_U16(entry + 20u) / 32.0f, REX_LOAD_U16(entry + 22u) / 32.0f, 0.0f}};
          R = Len3(B.v[0], B.v[1], B.v[2]) * 0.5f;
          C = V4{{A.v[0] + B.v[0] * 0.5f, A.v[1] + B.v[1] * 0.5f, A.v[2] + B.v[2] * 0.5f, w_lane}};
          break;
        }
        case 1:
          C = V4{{S16(base, entry + 16u) / 32.0f, S16(base, entry + 18u) / 32.0f, S16(base, entry + 20u) / 32.0f, w_lane}};
          R = S16(base, entry + 22u) / 32.0f;
          break;
        default:
          continue;   // the title reuses the previous entry's bounds: not ours to judge
      }
      if (candidates.count(REX_LOAD_U32(entry)) == 0u) continue;
      // The title's tests, in its order.
      const bool in_visit = visit != visited.end();
      const bool inside = in_visit && (visit->second & 8u) != 0u;
      const bool layer = (REX_LOAD_U32(0x8201AE8Cu + 4u * kind) & mask) != 0u;
      const float distance = Len3(C.v[0] - eye.v[0], C.v[1] - eye.v[1], C.v[2] - eye.v[2]);
      const bool size = (flags & 0x48u) != 0u || !(distance > 0.0f) || R / distance >= threshold;
      bool planes = true;
      if (!inside) {
        StoreV(base, scratch, C);
        StoreV(base, scratch + 16u, V4{{R, R, R, R}});
        StoreV(base, scratch + 32u, A);
        StoreV(base, scratch + 48u, B);
        call.r3.u64 = entry; call.r4.u64 = view; call.r5.u64 = scratch; call.r6.u64 = scratch + 16u;
        call.r7.u64 = scratch + 32u; call.r8.u64 = scratch + 48u;
        sub_82363AC8(call, base);
        planes = (call.r3.u32 & 0xFFu) != 0u;
      }
      int occluder = -1;
      if (occluders != 0u)
        for (std::int32_t i = 0; i < occluder_count && i < 256; ++i) {
          const std::uint32_t o = occluders + 80u * static_cast<std::uint32_t>(i);
          const float d0 = Dot4(C, LoadV(base, o));
          float side = d0;
          bool all = d0 >= R;
          if (all) {
            side = INFINITY;
            for (std::uint32_t p = 1; p < 5u; ++p) side = std::min(side, Dot4(C, LoadV(base, o + 16u * p)));
            all = side >= R;
          }
          if (all) { occluder = i; break; }
          if (kind == 2u && box_occlusion && side >= R * 0.5f) {   // the title tries the box against this occluder only, then stops
            bool behind = true;
            for (std::uint32_t p = 0; p < 5u && behind; ++p) {
              const V4 n = LoadV(base, o + 16u * p);
              for (std::uint32_t k = 0; k < 8u && behind; ++k) {
                const V4 corner{{A.v[0] + ((k & 1u) ? B.v[0] : 0.0f), A.v[1] + ((k & 2u) ? B.v[1] : 0.0f),
                                 A.v[2] + ((k & 4u) ? B.v[2] : 0.0f), w_lane}};
                behind = Dot4(n, corner) > 0.0f;
              }
            }
            if (behind) occluder = 1000 + i;
            break;
          }
        }
      const std::uint32_t object = REX_LOAD_U32(entry);
      bool visible = false;
      for (std::uint32_t cell = REX_LOAD_U32(view + 548u + 8u * kind + 4u), n = 0; cell != 0u && n < 400000u; cell = REX_LOAD_U32(cell + 4u), ++n)
        if (REX_LOAD_U32(cell) == object) { visible = true; break; }
      const std::uint64_t key = (in_visit ? 1u : 0u) | (inside ? 2u : 0u) | (layer ? 4u : 0u) | (size ? 8u : 0u) | (planes ? 16u : 0u) |
                                (visible ? 32u : 0u) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(occluder + 1)) << 8);
      {
        std::lock_guard lock(s.mutex);
        auto [it, fresh] = s.outcome.try_emplace(entry, ~0ull);
        if (!fresh && it->second == key) continue;
        it->second = key;
      }
      if (++logged > 48u) continue;
      const V4 local = LoadV(base, object + 80u), origin = LoadV(base, object + 48u);
      lines.push_back(std::format("water cull: f{} entry {:08X} obj {:08X} kind {} flags {:02X} node {:08X} c ({:.2f}, {:.2f}, {:.2f}) r {:.2f} "
                                  "dist {:.2f} size {:.5f}/{:.5f} | visit {} inside {} layer {} size {} planes {} occluder {} -> visible {} "
                                  "(eye {:.2f}, {:.2f}, {:.2f}; occluders {}) obj+80 ({:.2f}, {:.2f}, {:.2f}, {:.2f}) obj+48 ({:.2f}, {:.2f}, {:.2f}) "
                                  "obj+152 {:08X} {:08X} {:08X}",
                                  frame, entry, object, kind, flags, node, C.v[0], C.v[1], C.v[2], R, distance,
                                  distance > 0.0f ? R / distance : 0.0f, threshold, int(in_visit), int(inside), int(layer), int(size),
                                  int(planes), occluder, int(visible), eye.v[0], eye.v[1], eye.v[2], occluder_count, local.v[0], local.v[1],
                                  local.v[2], local.v[3], origin.v[0], origin.v[1], origin.v[2], REX_LOAD_U32(object + 152u),
                                  REX_LOAD_U32(object + 156u), REX_LOAD_U32(object + 160u)));
    }
  }
  for (const auto& line : lines) REXLOG_INFO("{}", line);
  std::uint64_t adds = 0, culls = 0;
  {
    std::lock_guard lock(s.mutex);
    adds = s.bin6_adds; culls = s.culls;
  }
  if (culls % 300u == 0u) REXLOG_INFO("water cull: {} main culls, {} main-view bin-6 filings, {} candidates, {} nodes", culls, adds, candidates.size(), nodes);
  if (culls % 120u == 0u) {   // the view's position (+496, the size test's and the occluders' eye) against its six planes (+192)
    std::string planes;
    for (std::uint32_t i = 0; i < 6u; ++i) {
      const V4 p = LoadV(base, view + 192u + 16u * i);
      planes += std::format(" ({:.3f} {:.3f} {:.3f} {:.2f}) eye.p={:.3f}", p.v[0], p.v[1], p.v[2], p.v[3],
                            p.v[0] * eye.v[0] + p.v[1] * eye.v[1] + p.v[2] * eye.v[2] - p.v[3]);
    }
    REXLOG_INFO("water cull: view {:08X} eye ({:.2f}, {:.2f}, {:.2f}, {:.2f}) planes{}", view, eye.v[0], eye.v[1], eye.v[2], eye.v[3], planes);
  }
}
}  // namespace thps::water_cull

extern "C" REX_FUNC(sub_8235A6C0) {
  static const bool log = REXCVAR_GET(native_water_cull_log);
  if (!log) return __imp__sub_8235A6C0(ctx, base);
  const std::uint32_t saved = thps::water_cull::t_renderable;
  thps::water_cull::t_renderable = ctx.r4.u32;
  __imp__sub_8235A6C0(ctx, base);
  thps::water_cull::t_renderable = saved;
}
extern "C" REX_FUNC(sub_8235A3B0) {
  static const bool log = REXCVAR_GET(native_water_cull_log);
  const std::uint32_t out = ctx.r5.u32, context = ctx.r3.u32;
  __imp__sub_8235A3B0(ctx, base);
  if (log) thps::water_cull::NoteBins(base, context, out, ctx.r3.u32);
}
#define THPS_WATER_CULL_ARGS(address)                                                    \
  REX_EXTERN(__imp__sub_##address);                                                      \
  extern "C" REX_FUNC(sub_##address) {                                                   \
    static const bool log = REXCVAR_GET(native_water_cull_log);                          \
    if (!log) return __imp__sub_##address(ctx, base);                                    \
    thps::water_cull::ArgScope scope(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);                \
    __imp__sub_##address(ctx, base);                                                     \
  }
THPS_WATER_CULL_ARGS(823526A0)
THPS_WATER_CULL_ARGS(8235DD48)
THPS_WATER_CULL_ARGS(8235D948)
THPS_WATER_CULL_ARGS(8235D748)
THPS_WATER_CULL_ARGS(8235D4A0)
THPS_WATER_CULL_ARGS(8235D200)
#undef THPS_WATER_CULL_ARGS
// Who writes a traced entry's bounds: sub_82364998 (registers an object's cull entry; r4 = the object, r5 = the record type) and
// sub_82361B88 (packs a sphere into an entry: r3 = the entry, r4 = the sphere). Logged for the water candidates, with the guest callers.
REX_EXTERN(__imp__sub_82364998);
REX_EXTERN(__imp__sub_82361B88);
extern "C" REX_FUNC(sub_82364998) {
  static const bool log = REXCVAR_GET(native_water_cull_log);
  if (!log || !thps::water_cull::IsCandidate(ctx.r4.u32)) return __imp__sub_82364998(ctx, base);
  const std::uint32_t object = ctx.r4.u32, type = ctx.r5.u32, flags = ctx.r6.u32, lr = static_cast<std::uint32_t>(ctx.lr);
  const std::uint32_t caller = ctx.r1.u32 != 0u && REX_LOAD_U32(ctx.r1.u32) != 0u ? REX_LOAD_U32(REX_LOAD_U32(ctx.r1.u32) - 8u) : 0u;
  thps::water_cull::t_register_object = object;
  __imp__sub_82364998(ctx, base);
  thps::water_cull::t_register_object = 0;
  REXLOG_INFO("water cull: register obj {:08X} type {} flags {:X} -> {:08X} (lr {:08X} {:08X}) f{}", object, type, flags, ctx.r3.u32, lr, caller,
              REX_LOAD_U32(0x827F7660u + 15008u));
  // Once per object: its skinned model's parts (sub_82351338 bounds the skinned parts only: part+96 = skin, 0 for an unskinned part).
  static std::mutex parts_mutex;
  static std::unordered_map<std::uint32_t, int> parts_logged;
  std::lock_guard lock(parts_mutex);
  if (parts_logged[object]++ != 0) return;
  const std::uint32_t model = REX_LOAD_U32(object + 128u);
  const std::uint32_t parts = model != 0u ? REX_LOAD_U32(model + 72u) : 0u;
  const std::int32_t count = model != 0u ? static_cast<std::int32_t>(REX_LOAD_U32(model + 76u)) : 0;
  REXLOG_INFO("water cull: obj {:08X} flags+102 {:04X} scale+96 {:.3f} model {:08X} parts {} (+800150 w {:.3f})", object, REX_LOAD_U16(object + 102u),
              std::bit_cast<float>(REX_LOAD_U32(object + 96u)), model, count, std::bit_cast<float>(REX_LOAD_U32(0x8280015Cu)));
  for (std::int32_t i = 0; i < count && i < 64 && parts != 0u; ++i) {
    const std::uint32_t part = REX_LOAD_U32(parts + 4u * static_cast<std::uint32_t>(i));
    if (part == 0u) continue;
    REXLOG_INFO("water cull: obj {:08X} part {} {:08X} vertices {} skin {:08X} target {}", object, i, part, REX_LOAD_U16(part + 38u),
                REX_LOAD_U32(part + 96u), REX_LOAD_U32(part + 100u));
  }
}
// sub_82351338 (the CPU skinning of an object's model, r3 = the object, r4 = its targets or 0): its sphere (+64 after sub_82351290) is the
// box of the vertices it wrote. For a water candidate the box of what it actually wrote is measured here from the targets' buffers.
REX_EXTERN(__imp__sub_82351338);
extern "C" REX_FUNC(sub_82351338) {
  static const bool log = REXCVAR_GET(native_water_cull_log);
  if (!log || !thps::water_cull::IsCandidate(ctx.r3.u32)) return __imp__sub_82351338(ctx, base);
  const std::uint32_t object = ctx.r3.u32;
  const std::uint32_t targets = ctx.r4.u32 != 0u ? ctx.r4.u32 : REX_LOAD_U32(object + 172u);
  __imp__sub_82351338(ctx, base);
  static std::atomic<std::uint32_t> calls{0};
  if ((calls.fetch_add(1, std::memory_order_relaxed) % 30u) != 0u) return;
  const std::uint32_t model = REX_LOAD_U32(object + 128u);
  const std::uint32_t parts = REX_LOAD_U32(model + 72u);
  const std::int32_t count = static_cast<std::int32_t>(REX_LOAD_U32(model + 76u));
  float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
  std::string per_part;
  for (std::int32_t i = 0; i < count && i < 64; ++i) {
    const std::uint32_t part = REX_LOAD_U32(parts + 4u * static_cast<std::uint32_t>(i));
    if (part == 0u || REX_LOAD_U32(part + 96u) == 0u) continue;
    const std::uint32_t target = targets + 28u * REX_LOAD_U32(part + 100u);
    const std::uint32_t buffer = REX_LOAD_U32(target + 4u * REX_LOAD_U8(target + 27u));
    const std::uint32_t data = REX_LOAD_U32(buffer + 24u) - 3u;
    const std::uint32_t stride = REX_LOAD_U8(target + 26u), vertices = REX_LOAD_U16(part + 38u);
    float plo[3] = {INFINITY, INFINITY, INFINITY}, phi[3] = {-INFINITY, -INFINITY, -INFINITY};
    for (std::uint32_t v = 0; v < vertices; ++v)
      for (std::uint32_t k = 0; k < 3u; ++k) {
        const float x = std::bit_cast<float>(REX_LOAD_U32(data + stride * v + 4u * k));
        plo[k] = std::min(plo[k], x); phi[k] = std::max(phi[k], x);
      }
    for (std::uint32_t k = 0; k < 3u; ++k) { lo[k] = std::min(lo[k], plo[k]); hi[k] = std::max(hi[k], phi[k]); }
    per_part += std::format(" p{}[{:.1f},{:.1f},{:.1f}..{:.1f},{:.1f},{:.1f}]", i, plo[0], plo[1], plo[2], phi[0], phi[1], phi[2]);
  }
  REXLOG_INFO("water cull: skinned obj {:08X} sphere+64 ({:.2f}, {:.2f}, {:.2f}) r {:.2f}; written box ({:.2f}, {:.2f}, {:.2f})..({:.2f}, {:.2f}, {:.2f}){}",
              object, std::bit_cast<float>(REX_LOAD_U32(object + 64u)), std::bit_cast<float>(REX_LOAD_U32(object + 68u)),
              std::bit_cast<float>(REX_LOAD_U32(object + 72u)), std::bit_cast<float>(REX_LOAD_U32(object + 76u)), lo[0], lo[1], lo[2], hi[0],
              hi[1], hi[2], per_part);
}
extern "C" REX_FUNC(sub_82361B88) {
  static const bool log = REXCVAR_GET(native_water_cull_log);
  if (log && (thps::water_cull::t_register_object != 0u || thps::water_cull::IsTracedEntry(ctx.r3.u32))) {
    const float x = std::bit_cast<float>(REX_LOAD_U32(ctx.r4.u32)), y = std::bit_cast<float>(REX_LOAD_U32(ctx.r4.u32 + 4u)),
                z = std::bit_cast<float>(REX_LOAD_U32(ctx.r4.u32 + 8u)), r = std::bit_cast<float>(REX_LOAD_U32(ctx.r4.u32 + 12u));
    const std::uint32_t caller = ctx.r1.u32 != 0u && REX_LOAD_U32(ctx.r1.u32) != 0u ? REX_LOAD_U32(REX_LOAD_U32(ctx.r1.u32) - 8u) : 0u;
    REXLOG_INFO("water cull: sphere into entry {:08X} ({:.2f}, {:.2f}, {:.2f}) r {:.2f} (lr {:08X} {:08X}) f{}", ctx.r3.u32, x, y, z, r,
                static_cast<std::uint32_t>(ctx.lr), caller, REX_LOAD_U32(0x827F7660u + 15008u));
  }
  __imp__sub_82361B88(ctx, base);
}
extern "C" REX_FUNC(sub_82363A00) {
  static const bool log = REXCVAR_GET(native_water_cull_log);
  if (log && static_cast<std::uint32_t>(ctx.lr) == 0x823658FCu) thps::water_cull::t_visits = REX_LOAD_U32(0x8280004Cu);
  __imp__sub_82363A00(ctx, base);
}

// guest_cull_inline: only sub_82365858 and sub_82365788 read the switch; it is stored before each cull, so nothing else that sets it wins.
// guest_cull_size_scale: the threshold is re-derived from the title's value before each cull; a value the title (or a script) stores in
// between is taken as the new base.
extern "C" REX_FUNC(sub_82365858) {
  static const bool inline_cull = REXCVAR_GET(guest_cull_inline);
  static const bool census = REXCVAR_GET(guest_cull_census);
  static const double size_scale = REXCVAR_GET(guest_cull_size_scale);
  if (inline_cull) REX_STORE_U32(0x826E5F90u, 0u);
  if (size_scale > 0.0) {
    static std::uint32_t base_bits = 0u, written_bits = 0u;
    const std::uint32_t now = REX_LOAD_U32(0x826E5F94u);
    if (now != written_bits || written_bits == 0u) base_bits = now;
    written_bits = std::bit_cast<std::uint32_t>(static_cast<float>(std::bit_cast<float>(base_bits) * size_scale));
    REX_STORE_U32(0x826E5F94u, written_bits);
  }
  static const bool water_cull = REXCVAR_GET(native_water_cull_log);
  const std::uint32_t view = ctx.r4.u32, tree = ctx.r3.u32;
  __imp__sub_82365858(ctx, base);
  if (census && view != 0u) CountCull(base, view);
  // r1 is the caller's again; AfterMainCull calls the guest's plane test on a copy of this context.
  if (water_cull && view != 0u && REX_LOAD_U32(view + 588u) == 3u) thps::water_cull::AfterMainCull(ctx, base, tree, view);
}

// native_water_gate_log (diagnostic, off): the main render job (sub_8235CBC0) runs the two water walks (ordinals 3/4, flags 0x40800, the
// pair family CB6752C3 and the full-screen composite after them) only while sub_8235A348 reads the global count at 0x827630C0 as <= 0.
// That count is the live number of one component class (checksum 0xF5012F52): +1 in its constructor sub_822CC250, -1 in its destructor
// sub_822CC398. Each change is logged with the object and four guest return addresses, so a pack whose pond is dry can be matched to
// the components alive at its time.
REXCVAR_DEFINE_BOOL(native_water_pass_always, false, "Native",
                    "Experiment: run the title's water walks (the pond's CB6752C3 surfaces and their full-screen composite) in every main view, "
                    "by setting the view's water byte (+668 of job->vtable[40](job)+12) that sub_8235CBC0 otherwise finds 0 at some camera "
                    "positions (the Suburbia pond goes dry). The walks still test their own items.");
REXCVAR_DEFINE_BOOL(native_water_gate_log, false, "Native",
                    "Diagnostic: log each change of the title's water-pass gate count (0x827630C0, the live 0xF5012F52 components; a count above "
                    "0 skips the water walks) with the component and its guest callers.");
namespace {
struct WaterGateCallers {
  std::uint32_t chain[4] = {};
  WaterGateCallers() = default;
  WaterGateCallers(const PPCContext& ctx, std::uint8_t* base) {   // taken before the call: the body clobbers LR
    chain[0] = static_cast<std::uint32_t>(ctx.lr);
    std::uint32_t frame = ctx.r1.u32;
    for (int level = 1; level < 4 && frame != 0u; ++level) {
      frame = REX_LOAD_U32(frame);   // the caller's back chain
      if (frame == 0u) break;
      chain[level] = REX_LOAD_U32(frame - 8u);   // its saved LR
    }
  }
};
void LogWaterGateChange(const char* what, std::uint32_t object, const WaterGateCallers& callers, std::uint8_t* base) {
  REXLOG_INFO("water gate: {} component {:08X} count={} id={:08X} callers {:08X} {:08X} {:08X} {:08X}", what, object,
              static_cast<std::int32_t>(REX_LOAD_U32(0x827630C0u)), object != 0u ? REX_LOAD_U32(object + 76u) : 0u, callers.chain[0],
              callers.chain[1], callers.chain[2], callers.chain[3]);
}
}  // namespace

extern "C" REX_FUNC(sub_822CC250) {
  const bool log = REXCVAR_GET(native_water_gate_log);
  const std::uint32_t object = ctx.r3.u32;
  const WaterGateCallers callers = log ? WaterGateCallers(ctx, base) : WaterGateCallers{};
  __imp__sub_822CC250(ctx, base);
  if (log) LogWaterGateChange("+", object, callers, base);
}

extern "C" REX_FUNC(sub_822CC398) {
  const bool log = REXCVAR_GET(native_water_gate_log);
  const std::uint32_t object = ctx.r3.u32;
  const WaterGateCallers callers = log ? WaterGateCallers(ctx, base) : WaterGateCallers{};
  __imp__sub_822CC398(ctx, base);
  if (log) LogWaterGateChange("-", object, callers, base);
}

// The gate's other two inputs, read where sub_8235CBC0 makes its main walk (sub_8235AA00 returning to 0x8235CE9C, r3 = the render queue):
// the job (queue+104) must not carry flag 0x40 at +24, and the byte at +668 of (job->vtable[40](job))+12 must be set. Called from the
// walk hook (guest_render_workload.h); logs whenever the triple (byte, flag, cutscene count) changes, and a count of jobs every 600.
namespace thps::water_gate {
void NoteMainWalk(PPCContext& ctx, std::uint8_t* base) {
  const bool force = REXCVAR_GET(native_water_pass_always);
  static const bool water_cull = REXCVAR_GET(native_water_cull_log);
  if ((!REXCVAR_GET(native_water_gate_log) && !force && !water_cull) || ctx.r3.u32 == 0u) return;
  const std::uint32_t job = REX_LOAD_U32(ctx.r3.u32 + 104u);
  if (job == 0u) return;
  const std::uint32_t flags = REX_LOAD_U32(job + 24u);
  const std::uint32_t getter = REX_LOAD_U32(REX_LOAD_U32(job) + 40u);
  auto* runtime = rex::Runtime::instance();
  auto* dispatcher = runtime != nullptr ? runtime->function_dispatcher() : nullptr;
  ::PPCFunc* function = dispatcher != nullptr ? dispatcher->GetFunction(getter) : nullptr;
  if (function == nullptr) return;
  PPCContext call = ctx;   // the title calls this getter several times a job; a copy keeps the walk's registers
  call.r3.u64 = job;
  function(call, base);
  const std::uint32_t view = call.r3.u32;
  if (water_cull && (flags & 0x40u) == 0u) thps::water_cull::NoteMainView(view);
  const std::uint32_t holder = view != 0u ? REX_LOAD_U32(view + 12u) : 0u;
  std::uint32_t water = holder != 0u ? REX_LOAD_U8(holder + 668u) : 0xFFu;
  // native_water_pass_always: the main view's (no flag 0x40) water byte set before sub_8235CBC0 reads it, its only reader.
  if (force && holder != 0u && water == 0u && (flags & 0x40u) == 0u) {
    REX_STORE_U8(holder + 668u, 1u);
    static std::atomic<std::uint64_t> forced{0};
    if ((forced.fetch_add(1, std::memory_order_relaxed) & 0x3FFu) == 0u) REXLOG_INFO("water gate: forced the water walks open (x1024)");
  }
  if (!REXCVAR_GET(native_water_gate_log)) return;
  const std::int32_t cutscenes = static_cast<std::int32_t>(REX_LOAD_U32(0x827630C0u));
  static std::uint32_t last_by_class[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};   // the main view and the 0x40 job (a frame has one of each)
  std::uint32_t& last = last_by_class[(flags & 0x40u) != 0u ? 1 : 0];
  static std::uint64_t jobs = 0, open = 0;
  const bool runs = water != 0u && water != 0xFFu && (flags & 0x40u) == 0u && cutscenes <= 0;
  ++jobs;
  if (runs) ++open;
  const std::uint32_t key = (water & 0xFFu) | ((flags & 0x40u) << 2) | (cutscenes > 0 ? 0x10000u : 0u);
  if (key != last) {
    last = key;
    REXLOG_INFO("water gate: job {:08X} flags {:08X} getter {:08X} view {:08X} holder {:08X} byte668={} cutscenes={} -> water walks {}", job,
                flags, getter, view, holder, water, cutscenes, runs ? "run" : "skipped");
  }
  if (jobs % 600u == 0u) REXLOG_INFO("water gate: {} main walks, the water walks open in {}", jobs, open);
}
}  // namespace thps::water_gate

// guest_max_occluders: sub_822163F0 is the title's integer script-global lookup (r3 = checksum, r4 = fallback); only sub_82361030's call
// (returning to 0x82361068) is answered, with the cap clamped to the title's 80-entry table.
extern "C" REX_FUNC(sub_822163F0) {
  static const std::uint32_t max_occluders = std::min<std::uint32_t>(REXCVAR_GET(guest_max_occluders), 80u);
  if (max_occluders != 0u && ctx.r3.u32 == 0x01E400EFu && static_cast<std::uint32_t>(ctx.lr) == 0x82361068u) {
    ctx.r3.u64 = max_occluders;
    return;
  }
  __imp__sub_822163F0(ctx, base);
}

// guest_async_poll_block_ms: the title's loop, `do sub_823A3228(mgr) while (sub_823A9DE8(stop, 0) != 0); sub_823AA258();`, with the stop wait
// given a timeout when the poll found the queue empty ([[mgr+560]+12] == 0, the test sub_823A3228 returns on at once). A request queued while
// the thread waits is polled at most that late; a busy queue polls as before. 2 by default (ab389, ab390: +0.7 fps on the heavy views).
extern "C" REX_FUNC(sub_823A4700) {
  static const std::uint32_t block_ms = REXCVAR_GET(guest_async_poll_block_ms);
  if (block_ms == 0u) {
    __imp__sub_823A4700(ctx, base);
    return;
  }
  for (;;) {
    const std::uint32_t mgr = REX_LOAD_U32(0x82974C54u);
    ctx.r3.u64 = mgr;
    sub_823A3228(ctx, base);
    bool empty = false;
    if (mgr != 0u) {
      const std::uint32_t queue = REX_LOAD_U32(mgr + 560u);
      empty = queue != 0u && REX_LOAD_U32(queue + 12u) == 0u;
    }
    ctx.r3.u64 = REX_LOAD_U32(0x826E6CFCu);
    ctx.r4.u64 = empty ? block_ms : 0u;
    sub_823A9DE8(ctx, base);
    if (ctx.r3.u32 == 0u) break;   // the stop event is set
  }
  sub_823AA258(ctx, base);   // the thread's exit; does not return
}

std::atomic<std::uint64_t> g_thps_job_pulses{0};
extern "C" REX_FUNC(sub_821E6590) {
  g_thps_job_pulses.fetch_add(1, std::memory_order_relaxed);
  static const bool idle_block = REXCVAR_GET(guest_job_idle_block) != 0u;
  if (idle_block) JobChanged::Get().Signal();   // a submit (inside the queue lock): a new job to take
  static const bool wake_one = REXCVAR_GET(guest_job_wake_one);
  if (wake_one) {
    JobWake::Get().Post();
    ctx.r3.u64 = 1;   // sub_823A9E68's return for a pulse that succeeded
    return;
  }
  static const bool async = REXCVAR_GET(guest_job_pulse_async);
  if (async) {
    // The event object, looked up once on the guest's thread (the handle is created once, at the job system's start) and kept referenced.
#if defined(THPS_P8_SDK_UPSTREAM)
    static rex::kernel::Pinned<rex::kernel::EventObject> event;
#else
    static rex::system::object_ref<rex::system::XEvent> event;
#endif
    static std::uint32_t handle = 0;
    const std::uint32_t now = REX_LOAD_U32(0x82732038u);
    if (now != handle || !event) {
#if defined(THPS_P8_SDK_UPSTREAM)
      event = REX_RUNTIME()->GetObjectTable().Get<rex::kernel::EventObject>(now);
#else
      event = REX_KERNEL_OBJECTS()->LookupObject<rex::system::XEvent>(now);
#endif
      handle = now;
    }
    if (event) {
#if defined(THPS_P8_SDK_UPSTREAM)
      JobPulseResetter::Get().Pulse(&*event);
#else
      JobPulseResetter::Get().Pulse(event.get());
#endif
      ctx.r3.u64 = 1;   // sub_823A9E68's return for a pulse that succeeded
      return;
    }
  }
  __imp__sub_821E6590(ctx, base);
}

// The job system's start (sub_821E5818): allocates the job queue's critical section, initialises it with a spin count of 4096 and stores it at
// 0x82731F28. guest_job_lock_spin: afterwards, its spin byte (X_DISPATCH_HEADER.absolute, offset 1: the count / 256) is rewritten - a
// performance hint the title never reads back; the lock's protocol is the SDK's either way.
extern "C" REX_FUNC(sub_821E5818) {
  __imp__sub_821E5818(ctx, base);
  static const std::uint32_t spin = REXCVAR_GET(guest_job_lock_spin);
  if (spin == 0u) return;
  const std::uint32_t cs = REX_LOAD_U32(0x82731F28u);
  if (cs == 0u) return;
  const std::uint32_t packed = std::min<std::uint32_t>((spin + 255u) >> 8, 255u);
  REX_STORE_U8(cs + 1u, static_cast<std::uint8_t>(packed));
  REXLOG_INFO("job queue lock: spin byte {} (was 16, the title's 4096)", packed);
}

// guest_native_inflate (engine-render-hook-scoping section 36): the title's raw-deflate inflate natively.
//
// sub_821E5410(src r3, src_len r4, dst r5, dst_size r6) -> r3 = bytes written, or the block decoder's error (1 / 2) - its one caller,
// the inflate job sub_8239F020 (src / dst / sizes from the archive directory entry, sub_8239F170), discards it. It takes a 0x24440-byte
// state from the pool at 0x82731EF4 (sub_821E5328 pops it under the pool's lock and re-initialises the header fields), sets +16 src,
// +20 dst, +28 src_len, flags the in-place case (src within [dst, dst + dst_size], 32-bit), runs gzip 1.2.4's inflate() (sub_821E5188:
// inflate_block until the last block, undo the lookahead, flush) one-shot - no yield, no partial return, no other guest memory than
// dst[0..n), the state and its stack - and returns the state to the pool (sub_821E5398). The state's window, tables and input copy are
// never read by a later call except through a distance past the output, which zlib refuses. native_inflate.h has the decoder side.
REXCVAR_DEFINE_UINT32(guest_native_inflate, 0, "Native",
                      "The title's raw-deflate inflate (sub_821E5410: gzip 1.2.4's inflate on a pooled state; the job workers inflate a level's "
                      "streamed files with it at the load screen and in the first 500 ms after a zone entry, engine-render-hook-scoping sections "
                      "35-36) natively with zlib. 1: native, and the title's function for any stream zlib rejects or where the title's own "
                      "decoder would differ (huft area overrun, an in-place source tail past its 72 KB copy buffer, an overlap it would clobber). 2: "
                      "check - both run, the title's result is kept, output bytes, return values and the title's table offsets are compared "
                      "and logged. 0: off.");
namespace {
namespace ni = thps::native_inflate;
// Fallback reasons: native_inflate's statuses, then the guest-memory rules.
enum : unsigned { kInflateOverlap = unsigned(ni::Status::kCount), kInflateRange, kInflateReasons };
constexpr const char* kInflateReasonNames[kInflateReasons] = {"ok",        "zlib",          "header",  "huft_space", "huft_records",
                                                              "too_large", "in_place_copy", "overlap", "range"};
struct InflateStats {
  static InflateStats& Get() {
    static auto* stats = new InflateStats();
    return *stats;
  }
  std::atomic<std::uint64_t> calls{0}, native{0}, in_place{0}, out_bytes{0}, native_ns{0}, guest_ns{0}, checked{0}, byte_diffs{0},
      ret_diffs{0}, huft_diffs{0}, huft_checked{0}, diff_lines{0};
  std::atomic<std::uint32_t> huft_peak{0};
  std::array<std::atomic<std::uint64_t>, kInflateReasons> fallback{};
};
thread_local ni::Output t_inflate_out;
thread_local std::vector<std::uint32_t>* t_guest_huft_trace = nullptr;   // check mode: the title's table offset after each huft_build

// [addr, addr + len) as one plain guest range: no 4 GB wrap, no MMIO, one side of the physical view's host offset.
bool InflatePlainRange(std::uint32_t addr, std::uint64_t len) {
  const std::uint64_t end = std::uint64_t(addr) + len;
  if (end > 0x100000000ull) return false;
  if (addr < 0x80000000u && end > 0x7F000000u) return false;
  if (addr < 0xE0000000u && end > 0xE0000000u) return false;
  return true;
}

// The native inflate into t_inflate_out; 0, or the reason the title's function must run instead.
unsigned NativeInflate(std::uint8_t* base, std::uint32_t src, std::uint32_t src_len, std::uint32_t dst, std::uint32_t dst_size, ni::Result& r,
                       bool& in_place, std::vector<std::uint32_t>* trace) {
  // The title's in-place test (32-bit unsigned): src within [dst, dst + dst_size]. Its flush then copies the unread source tail into
  // the state (+0x20, 0x12000 bytes, no bound) before the output reaches it, so the decode reads a pristine source - when the tail fits,
  // which Inflate() checks at each of the title's flush points (kInPlaceCopy otherwise).
  in_place = !(src < dst) && !(src > std::uint32_t(dst + dst_size));
  if (!InflatePlainRange(src, src_len)) return kInflateRange;
  r = ni::Inflate(REX_RAW_ADDR(src), src_len, dst_size, t_inflate_out, trace, in_place ? std::int64_t(src - dst) : -1);
  if (r.status != ni::Status::kOk) return unsigned(r.status);
  if (!InflatePlainRange(dst, r.out_bytes)) return kInflateRange;
  // Not in place: an output that covers the source would be read back by the title after it wrote it.
  if (!in_place && std::uint64_t(dst) < std::uint64_t(src) + src_len && std::uint64_t(src) < std::uint64_t(dst) + r.out_bytes)
    return kInflateOverlap;
  return 0u;
}

void LogInflateStats(bool check) {
  auto& st = InflateStats::Get();
  std::string fallbacks;
  for (unsigned i = 1; i < kInflateReasons; ++i) {
    const std::uint64_t n = st.fallback[i].load(std::memory_order_relaxed);
    if (n != 0u) fallbacks += std::format(" {}={}", kInflateReasonNames[i], n);
  }
  if (check)
    REXLOG_INFO("guest native inflate check: calls={} checked={} byte_diffs={} ret_diffs={} huft_checked={} huft_diffs={} in_place={} "
                "out_mb={:.2f} native_ms={:.1f} guest_ms={:.1f} huft_peak={} fallback:{}",
                st.calls.load(), st.checked.load(), st.byte_diffs.load(), st.ret_diffs.load(), st.huft_checked.load(), st.huft_diffs.load(),
                st.in_place.load(), double(st.out_bytes.load()) / 1048576.0, double(st.native_ns.load()) / 1e6,
                double(st.guest_ns.load()) / 1e6, st.huft_peak.load(), fallbacks.empty() ? " none" : fallbacks);
  else
    REXLOG_INFO("guest native inflate: calls={} native={} in_place={} out_mb={:.2f} native_ms={:.1f} huft_peak={} fallback:{}", st.calls.load(),
                st.native.load(), st.in_place.load(), double(st.out_bytes.load()) / 1048576.0, double(st.native_ns.load()) / 1e6,
                st.huft_peak.load(), fallbacks.empty() ? " none" : fallbacks);
}
}  // namespace

// The title's huft_build (gzip 1.2.4, r3 = the inflate state): in check mode, its table offset (+0x1243C) after each build.
extern "C" REX_FUNC(sub_821E44F8) {
  const std::uint32_t state = ctx.r3.u32;
  __imp__sub_821E44F8(ctx, base);
  if (auto* trace = t_guest_huft_trace) trace->push_back(REX_LOAD_U32(state + 0x1243Cu));
}

extern "C" REX_FUNC(sub_821E5410) {
  static const std::uint32_t mode = REXCVAR_GET(guest_native_inflate);
  if (mode == 0u) {
    __imp__sub_821E5410(ctx, base);
    return;
  }
  const bool check = mode >= 2u;
  const std::uint32_t src = ctx.r3.u32, src_len = ctx.r4.u32, dst = ctx.r5.u32, dst_size = ctx.r6.u32;
  auto& st = InflateStats::Get();
  const std::uint64_t call = st.calls.fetch_add(1, std::memory_order_relaxed) + 1;
  std::vector<std::uint32_t> native_trace, guest_trace;
  ni::Result r;
  bool in_place = false;
  const auto t0 = std::chrono::steady_clock::now();
  const unsigned reason = NativeInflate(base, src, src_len, dst, dst_size, r, in_place, check ? &native_trace : nullptr);
  if (in_place) st.in_place.fetch_add(1, std::memory_order_relaxed);
  if (reason == 0u) {
    std::uint32_t seen = st.huft_peak.load(std::memory_order_relaxed);
    while (r.peak_huft_bytes > seen && !st.huft_peak.compare_exchange_weak(seen, r.peak_huft_bytes)) {}
  } else if (st.fallback[reason].fetch_add(1, std::memory_order_relaxed) == 0u) {
    REXLOG_INFO("guest native inflate: first '{}' fallback: src={:08X} src_len={} dst={:08X} dst_size={} in_place={} peak_huft={}",
                kInflateReasonNames[reason], src, src_len, dst, dst_size, in_place, r.peak_huft_bytes);
  }
  if (!check) {
    if (reason == 0u) {
      std::memcpy(REX_RAW_ADDR(dst), t_inflate_out.data.get(), r.out_bytes);
      ctx.r3.u64 = r.out_bytes;
      st.native.fetch_add(1, std::memory_order_relaxed);
      st.out_bytes.fetch_add(r.out_bytes, std::memory_order_relaxed);
      st.native_ns.fetch_add(std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()),
                             std::memory_order_relaxed);
    } else {
      __imp__sub_821E5410(ctx, base);
    }
    if ((call & 127u) == 0u) LogInflateStats(false);
    return;
  }
  // Check: the title's function writes dst and returns as always; the native result (taken first, from the untouched source) is compared.
  const auto t1 = std::chrono::steady_clock::now();
  t_guest_huft_trace = &guest_trace;
  __imp__sub_821E5410(ctx, base);
  t_guest_huft_trace = nullptr;
  const auto t2 = std::chrono::steady_clock::now();
  if (reason == 0u) {
    const std::uint32_t guest_ret = ctx.r3.u32, n = r.out_bytes;
    st.checked.fetch_add(1, std::memory_order_relaxed);
    st.out_bytes.fetch_add(n, std::memory_order_relaxed);
    st.native_ns.fetch_add(std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()), std::memory_order_relaxed);
    st.guest_ns.fetch_add(std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(t2 - t1).count()), std::memory_order_relaxed);
    const std::uint8_t* guest = REX_RAW_ADDR(dst);
    const std::uint8_t* native = t_inflate_out.data.get();
    std::int64_t first = -1;
    if (std::memcmp(guest, native, n) != 0)
      for (std::uint32_t i = 0; i < n; ++i)
        if (guest[i] != native[i]) {
          first = i;
          break;
        }
    const bool ret_diff = guest_ret != n, huft_diff = guest_trace != native_trace;
    if (first >= 0) st.byte_diffs.fetch_add(1, std::memory_order_relaxed);
    if (ret_diff) st.ret_diffs.fetch_add(1, std::memory_order_relaxed);
    st.huft_checked.fetch_add(1, std::memory_order_relaxed);
    if (huft_diff) st.huft_diffs.fetch_add(1, std::memory_order_relaxed);
    if ((first >= 0 || ret_diff || huft_diff) && st.diff_lines.fetch_add(1, std::memory_order_relaxed) < 200u) {
      auto head = [](const std::vector<std::uint32_t>& v) {
        std::string s;
        for (std::size_t i = 0; i < v.size() && i < 12u; ++i) s += std::format("{}{}", i ? "," : "", v[i]);
        return std::format("[{}{}]", s, v.size() > 12u ? ",..." : "");
      };
      REXLOG_INFO("guest native inflate check DIFF: src={:08X} src_len={} dst={:08X} dst_size={} in_place={} native_n={} guest_ret={} "
                  "first_byte_diff={} blocks={} huft native={} ({}) guest={} ({})",
                  src, src_len, dst, dst_size, in_place, n, guest_ret, first, r.blocks, head(native_trace), native_trace.size(),
                  head(guest_trace), guest_trace.size());
    }
  }
  if ((call & 31u) == 0u) LogInflateStats(true);
}
