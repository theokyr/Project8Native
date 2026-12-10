// Native replacements for the guest D3D runtime's submission path.
//
// Option 2 replaces the D3D surface itself rather than faking the signals it waits on. A wait inside
// the runtime - `sub_823A4040`'s `while (*(r31+212) != 0)` is one - means the emulated GPU would have
// cleared that word on completion. Answering the word alone would be whack-a-mole: the function would
// still look up an event, call the submit, and hand back a result read from a structure nothing had
// filled in. So the function is replaced whole, and what it does is what a device with nothing to
// submit would do.
//
// `sub_823A4040`, read from the generated code (145 lines, `thps_p8_recomp.11.cpp`):
//   1. two atomic increments - a global at `0x82970000+15576` and the structure's `+204` - retried
//      until the `lwarx/stwcx` pair lands;
//   2. `r29 = r5 * r6` (a size), `*(r31+184) = r4`, `*(r31+188) = r29`;
//   3. `*(r31+212) = (*(r31+165) != 0)` - it *sets* the very flag its own tail then waits to clear;
//   4. an event lookup (`sub_823A03E8` against a name at `-2110128128+15624`), then the submission
//      itself (`sub_823A2810` on the device at `0x82970000+19540`);
//   5. if `*(r31+165) != 0`: `sub_82397698`, enter `sub_82396F08`, spin until `*(r31+212) == 0`,
//      leave `sub_82396F18`, and return `*(r31+216)`.
//
// Natively there is no submission and so no completion to wait for: the same bookkeeping happens, the
// completion word is left cleared, and the function returns a success status. Nothing here reads or
// writes GPU memory - under Option 2 the native path reads guest memory for its own residency when it
// draws, which is a different layer with its own evidence.

#pragma once

#include <atomic>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(guest_native_d3d_submit, false, "Guest",
                    "Replace the guest D3D runtime's submission path natively. Part of the Option 2 "
                    "surface: with no GPU emulation there is nothing to submit and nothing to wait "
                    "for. Measurement until the whole surface is in.");

// Whether the submission hooks force the device's asynchronous-submission flag (`+165`) clear for the
// duration of the body. Switchable because it is the one thing in this file that changes the *guest's
// own control flow* rather than surrounding state, and a guest function that takes a path it would not
// otherwise take can return without running its register-restore block - which leaves a callee-saved
// guest register stale, and a stale `r29` in the frame loop makes it read its field from the wrong
// object and fault on a null. Default true so existing configurations are unchanged; `--set` it false
// to compare against a body that runs entirely as written.
REXCVAR_DEFINE_BOOL(guest_native_d3d_submit_force_async_clear, false, "Guest",
                    "Force the D3D submission async flag clear while a native replacement runs the "
                    "guest body (to compare for the callee-saved register question).");

// Whether the submission hooks take their own native path, or run the guest body as written. The
// distinction matters because the two kinds of hook in this file are not equally risky: some only
// substitute a *result* (a completion word, a status word, an instant return) while the rest run the
// body and merely neutralise a flag. A fault that survives with every other native cvar off, and that
// `guest_native_d3d_submit` alone reproduces, has to be narrowed to one of the two kinds before any
// more guessing - this is that switch.
REXCVAR_DEFINE_BOOL(guest_native_d3d_submit_native_paths, false, "Guest",
                    "Let the D3D submission hooks substitute their own results instead of running the "
                    "guest body (false = bodies only, for bisection).");

#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them

REX_HOOK_RAW(sub_823A4040) {
  REX_FUNC_PROLOGUE();

  if (!(REXCVAR_GET(guest_native_d3d_submit) && REXCVAR_GET(guest_native_d3d_submit_native_paths))) {
    __imp__sub_823A4040(ctx, base);
    return;
  }

  const uint32_t device_queued_counter = 0x82970000u + 15576u;

  // The two increments this function performs before it does anything else. Kept because other code
  // may read the counters, and they are ordinary increments here rather than the guest's
  // load-reserve/store-conditional pair: this path has no other thread racing it for the same word,
  // because nothing is submitted anywhere.
  REX_STORE_U32(device_queued_counter, REX_LOAD_U32(device_queued_counter) + 1);
  REX_STORE_U32(ctx.r3.u32 + 204u, REX_LOAD_U32(ctx.r3.u32 + 204u) + 1);

  const uint32_t device = ctx.r3.u32;
  const uint32_t source = ctx.r4.u32;
  const uint32_t size = static_cast<uint32_t>(ctx.r5.u32 * ctx.r6.u32);
  REX_STORE_U32(device + 184u, source);
  REX_STORE_U32(device + 188u, size);

  // The flag the original sets and then waits on. A device with nothing outstanding is already
  // complete, so it stays cleared and the tail's spin is a single test that passes.
  REX_STORE_U32(device + 212u, 0);

  // The event lookup is **kept**, and it is not a detail: it is what produces the completion object
  // the rest of the title refers to, and skipping it left the guest dispatching through a null vtable
  // three million times. It is called exactly as the original calls it - same arguments, same local
  // slot at `r1+80` - so the object it returns is the one everything else already expects. Only the
  // submission and the wait are replaced, because those are the parts that exist to talk to a GPU.
  {
    const uint32_t event_name = 0x8271CC00u + 15624u;  // -2110128128 + 15624
    ctx.r4.s64 = event_name;
    ctx.r5.u64 = device;
    ctx.r6.u64 = REX_LOAD_U32(device + 220u);
    ctx.r3.s64 = ctx.r1.s64 + 80;
    ctx.lr = 0x823A40D4;
    __imp__sub_823A03E8(ctx, base);
  }

  static std::atomic<uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
    REXLOG_INFO("native d3d submit: sub_823A4040 completed natively (device=0x820... args r4={:08X} "
                "size={} bytes) - nothing is submitted, so there is nothing to wait for",
                ctx.r4.u32, size);
  }

  // Success. The original returns `*(r31+216)`, which on this path nothing has written.
  ctx.r3.s64 = 0;
}

// The function that writes the packet, and therefore the one that would have filled the structure the
// dispatcher later calls through.
//
// `sub_823A2810` read out in full (160 lines, `thps_p8_recomp.91.cpp`) is an allocator and a queue:
// it takes the device in `r3`, descriptors in `r4`/`r5`/`r6` and a source in `r7`; enters the critical
// section at `r3+576` (`sub_821F09E0` is `RtlEnterCriticalSection`, `sub_821F09E8` is the leave);
// pops a slot from the pool free list at `*(r29+568)`, walking `+0`/`+4`/`+12`/`+16` and trapping on
// the guards it carries; leaves the section; stamps the slot (`*(r31+0) = 4`, sixteen descriptor bytes
// copied to `+284`, and `+268`/`+272`/`+276` set from the arguments); then branches on
// `*(r27+288) & 0x10` - if clear it takes a space reading through `sub_823A60F8` and **returns 0**, and
// if set it hands the slot to `sub_823A1F28` (392 lines, eleven callees, the packet writer) and returns
// that.
//
// Option 2 queues nothing, so the slot has nowhere to go and the writer has nothing to write. The
// replacement is the function's own already-complete path: the bookkeeping the caller can observe is
// nothing more than the status, and the status of "nothing was queued because nothing is submitted" is
// success. `sub_823A1F28` is therefore not called, and no ring word is written - which is the point of
// the exercise rather than an omission.
// The writer, and the only part of the path that must not happen.
//
// The first attempt replaced `sub_823A2810` whole, on the reasoning that its caller observes nothing
// but a status. The retry storm that survived said otherwise: `sub_823990A0` dispatches through a
// pointer that is non-null but whose vtable field is zero, which is an object that exists and was
// never constructed - and the slot `sub_823A2810` allocates and stamps is exactly such an object. The
// allocation and the stamping are therefore real work the title depends on, and only the queueing is
// the part that exists to talk to a GPU.
//
// So this replaces `sub_823A1F28` - 392 lines, eleven callees, reached only from `sub_823A2810`'s
// `*(r27+288) & 0x10` branch - with the "nothing was written" outcome. `sub_823A2810` then runs its
// own body unchanged, so the free list, the slot and every field it stamps are the guest's, and the
// packet that would have carried PM4 to an emulated GPU is what disappears.
REX_HOOK_RAW(sub_823A1F28) {
  REX_FUNC_PROLOGUE();

  // **Let the writer run.** This was a no-op, and no-op'ing it was the reason the class pools drained:
  // `sub_8239A1F0` looks up a resource by probing the free lists at `0x82971218` and returns 0 when
  // none has a block, which is exactly the null the frame loop then dereferences. The completion path
  // inside this function is what returns its block, and skipping it leaks one per frame.
  //
  // The only thing this function does that a GPU-less build does not want is write packet dwords into
  // the ring - plain guest memory that nothing consumes. Suppressing *that* is a proof obligation for
  // the "PM4 = 0" step, and it is not worth breaking the allocator to get it early.
  //
  // The counter below is what makes the decision measurable: if the pool hypothesis is right, the
  // resource lookup stops returning null and the guest gets further than it did with the no-op.
  static std::atomic<uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
    REXLOG_INFO("native d3d submit: sub_823A1F28 runs its body (device={:08X} slot={:08X}) - the slot is "
                "allocated, written and completed normally, so its block returns to the free list",
                ctx.r3.u32, ctx.r4.u32);
  }

  __imp__sub_823A1F28(ctx, base);
}

// The other submission path, same shape, found by sampling rather than by reading the inventory.
//
// `sub_823A3D98` (233 lines, `thps_p8_recomp.72.cpp`) sets `*(r31+220) = 0` and
// `*(r31+212) = (*(r31+165) != 0)`, packs `r6`'s bits into a mode (`& 1` -> 1, `& 0x10` -> |2,
// `& 0x20` -> |4), picks 512 or 256 from `r5`, performs the same two atomic refcount bumps
// (`0x82970000+15576` and the structure's `+204`), calls `sub_823A03D0` and `sub_823A21D0`, and then
// spins on `*(r31+212)` between `sub_82396F08` and `sub_82396F18`. It is reached from the game's own
// frame path (`sub_8239DF78` <- `sub_823D848`'s caller chain from `sub_820911C0`), which is why the
// title stops here rather than in initialisation.
//
// Replaced whole for the same reason as `sub_823A4040`, and with the same outcome: a device with
// nothing submitted is never busy, so the completion word stays clear and every spin in this function
// is a single test that passes. The refcount increments are kept because other code reads those
// counters; the mode computation is kept because it feeds the stores the caller made; only the packet
// builder and the wait are dropped, and those are the GPU.
REX_HOOK_RAW(sub_823A3D98) {
  REX_FUNC_PROLOGUE();

  if (!REXCVAR_GET(guest_native_d3d_submit)) {
    __imp__sub_823A3D98(ctx, base);
    return;
  }

  // This function's body does real work - the refcount bumps, `sub_823A03D0`, `sub_823A21D0`, the
  // stores the caller reads back - and replacing it whole brought the retry storm straight back, which
  // is the same lesson `sub_823A2810` taught: skipping a D3D runtime body that allocates or creates
  // objects breaks the title elsewhere, far from the function being replaced.
  //
  // So the body runs, and the one thing that is not true without a GPU is neutralised instead: the
  // asynchronous-submission flag at `+165`. The function reads it once to decide whether to mark itself
  // outstanding (`*(r31+212) = (*(r31+165) != 0)`) and again later to choose its completion path, so
  // with no emulated GPU - where a submission is never in flight - the honest value is 0 for the
  // duration of the call. Every store, allocation and call in the body still happens; what cannot
  // happen is the spin, because the word it spins on is set to "already complete".
  const uint32_t device = ctx.r3.u32;
  uint8_t saved_async_flag = 0;
  if (REXCVAR_GET(guest_native_d3d_submit_force_async_clear)) {
    saved_async_flag = REX_LOAD_U8(device + 165u);
    if (saved_async_flag != 0) {
      REX_STORE_U8(device + 165u, 0);
    }
  }

  __imp__sub_823A3D98(ctx, base);

  if (saved_async_flag != 0) {
    REX_STORE_U8(device + 165u, saved_async_flag);
  }

  static std::atomic<uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
    // The message reports which mode actually ran. Claiming a forced clear while the body ran as
    // written would be a log that lies about the code path, and the log is the only evidence a
    // bisection has.
    if (saved_async_flag != 0) {
      REXLOG_INFO("native d3d submit: sub_823A3D98 ran with the device's async flag forced clear "
                  "(device={:08X}, was {}) - the body does its work, and the completion spin cannot"
                  " start", device, unsigned(saved_async_flag));
    } else {
      REXLOG_INFO("native d3d submit: sub_823A3D98 ran its body as written (device={:08X}) - no flag "
                  "was touched", device);
    }
  }
}
// The initiator behind the status wait, found the same way.
//
// `sub_823A4578` (110 lines, `thps_p8_recomp.9.cpp`) calls
// `sub_823A2C80(r3 = *(0x82970000+19540), r4 = *(r31+208), r5 = 0)` - the same device global
// `sub_823A4040` submits through - and then spins at `loc_823A45FC` while `*(r31+176) < 0`, returning
// that word when it turns non-negative. So the initiator is the GPU part, and the status word is its
// result: with no emulated GPU nothing would ever move it.
//
// This replaces the initiator rather than the waiter, which is the shape that has worked twice now -
// keep the caller's body (it does the bookkeeping the rest of the title reads) and replace only the
// piece whose whole purpose is to talk to a GPU. A submission that completes instantly sets the status
// it would have set, so the caller's own spin passes on its first test.
REX_HOOK_RAW(sub_823A2C80) {
  REX_FUNC_PROLOGUE();

  if (!(REXCVAR_GET(guest_native_d3d_submit) && REXCVAR_GET(guest_native_d3d_submit_native_paths))) {
    __imp__sub_823A2C80(ctx, base);
    return;
  }

  // The completion status the caller waits on. `r4` is the structure it passed in, and a non-negative
  // word is what its loop is looking for - zero is the ordinary "completed, no error" value.
  if (ctx.r4.u32 != 0) {
    REX_STORE_U32(ctx.r4.u32 + 176u, 0);
  }

  static std::atomic<uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
    REXLOG_INFO("native d3d submit: sub_823A2C80 completed instantly (device={:08X} structure={:08X}) - "
                "the caller's status spin passes on its first test", ctx.r3.u32, ctx.r4.u32);
  }

  ctx.r3.s64 = 0;
}

// The status wait, replaced with its own event lookup kept.
//
// `sub_823A4578` (110 lines, `thps_p8_recomp.9.cpp`) bumps the two refcounts, looks up an event with
// `sub_823A03D0(r3 = r1+80, r4 = name at -2110128128+15624, r5 = r31)`, calls
// `sub_823A2C80(device, *(r31+208), 0, event)`, and then spins while `*(r31+176) < 0`, returning that
// word. Replacing the initiator alone did not work: it never sees `r31`, so it cannot write the word
// the caller actually tests - a reminder that the status belongs to the caller's structure and not to
// whatever the submit was handed.
//
// Here the body's two observable effects are kept - the refcount increments and the event lookup,
// because on this title an event lookup creates the object the rest of the frame refers to, which is
// exactly what the retry storm was made of - and the submission itself is the part that is replaced.
// With nothing submitted there is nothing pending, so the status the caller spins on is already
// complete and its loop passes on the first test.
REX_HOOK_RAW(sub_823A4578) {
  REX_FUNC_PROLOGUE();

  if (!(REXCVAR_GET(guest_native_d3d_submit) && REXCVAR_GET(guest_native_d3d_submit_native_paths))) {
    __imp__sub_823A4578(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;

  REX_STORE_U32(0x82970000u + 15576u, REX_LOAD_U32(0x82970000u + 15576u) + 1);
  REX_STORE_U32(device + 204u, REX_LOAD_U32(device + 204u) + 1);

  {
    const uint32_t event_name = 0x823A3D08u;  // -2110128128 + 15624
    ctx.r5.u64 = device;
    ctx.r4.s64 = event_name;
    ctx.r3.s64 = ctx.r1.s64 + 80;
    ctx.lr = 0x823A45E4;
    __imp__sub_823A03D0(ctx, base);
  }

  // Nothing is submitted, so nothing is pending: the word the loop below tests is already complete.
  REX_STORE_U32(device + 176u, 0);

  static std::atomic<uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
    REXLOG_INFO("native d3d submit: sub_823A4578 completed natively (device={:08X}) - event looked up, "
                "status word 0, nothing submitted", device);
  }

  ctx.r3.s64 = 0;
}

// The third of the family: same completion spin, same answer.
//
// `sub_823A43A0` (160 lines, `thps_p8_recomp.40.cpp`) looks the event up (`sub_823A03D0`), builds its
// packet (`sub_823A23A0`), then spins `while (*(r31+212) != 0)` between `sub_82396F08` and
// `sub_82396F18`, storing `*(r31+208)` and returning 1. It is the same shape as `sub_823A3D98`, so it
// gets the same treatment for the same reason: the body runs - it allocates and looks objects up, and
// skipping that is what produced the retry storm twice - and the asynchronous-submission flag at `+165`
// is forced clear for the duration, so the word the tail spins on is set to already-complete and every
// store, call and allocation still happens.
// The writer for that family, replaced instead of the flag that feeds it.
//
// Forcing `sub_823A43A0`'s async flag clear brought the retry storm back a third time, reading
// `0x00000008` this time: the flag does not merely decide whether the tail waits, it selects a
// completion path that something downstream depends on having run. So the body is left completely
// alone, and the part that exists to talk to a GPU is replaced instead - the packet builder, which is
// the same choice that worked for `sub_823A1F28`.
//
// `sub_823A23A0` is called with the device and the structure, and it runs before its caller's
// completion spin; marking the submission complete is what a GPU would have done, so the caller's own
// loop passes on its first test while every event lookup, allocation and store around it still happens.
REX_HOOK_RAW(sub_823A23A0) {
  REX_FUNC_PROLOGUE();

  // Same reasoning as `sub_823A1F28`: this was a no-op, its body is the allocator's completion path,
  // and skipping it is a leak. It runs; the packet it writes lands in guest memory nothing reads.
  static std::atomic<uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
    REXLOG_INFO("native d3d submit: sub_823A23A0 runs its body (device={:08X}) - completion and free "
                "bookkeeping happen, the packet goes to memory nothing consumes", ctx.r3.u32);
  }

  __imp__sub_823A23A0(ctx, base);
}

// Restored, with the reason it was briefly removed.
//
// Forcing this function's async flag clear was reverted once, because a storm followed. Reading that
// storm correctly changes the conclusion: it read `0x00000008`, not `0x00000000` - a *different* fault,
// one layer further on, in code that assumed the completion data. A storm of null reads at the same
// address as before would mean the fix failed; a different address means the fix worked and the guest
// moved. So the neutralisation goes back in and that next blocker is walked the same way.
//
// The body runs with `+165` (asynchronous submission) forced clear for its duration: every event
// lookup, allocation and store still happens, and the word the tail spins on is set to
// already-complete because with nothing submitted there is nothing outstanding.
REX_HOOK_RAW(sub_823A43A0) {
  REX_FUNC_PROLOGUE();

  if (!REXCVAR_GET(guest_native_d3d_submit)) {
    __imp__sub_823A43A0(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  uint8_t saved_async_flag = 0;
  if (REXCVAR_GET(guest_native_d3d_submit_force_async_clear)) {
    saved_async_flag = REX_LOAD_U8(device + 165u);
    if (saved_async_flag != 0) {
      REX_STORE_U8(device + 165u, 0);
    }
  }

  __imp__sub_823A43A0(ctx, base);

  if (saved_async_flag != 0) {
    REX_STORE_U8(device + 165u, saved_async_flag);
  }
  static std::atomic<uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 2) {
    if (saved_async_flag != 0) {
      REXLOG_INFO("native d3d submit: sub_823A43A0 ran with the async flag forced clear (device={:08X}, "
                  "was {}) - the completion spin cannot start", device, unsigned(saved_async_flag));
    } else {
      REXLOG_INFO("native d3d submit: sub_823A43A0 ran its body as written (device={:08X}) - no flag "
                  "was touched", device);
    }
  }
}

#endif
