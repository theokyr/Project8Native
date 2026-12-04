// Read-only call census over candidate D3D9-X renderer entry points.
//
// WHY THIS EXISTS
//
// `risks.md` R5 records the port's foundational fork: *emulate* the Xenos
// command processor (the path taken) or *hook* the statically-linked D3D9-X
// code by address and drive a host backend. The frontier work has now measured
// that the emulate path's command-processor thread is 95.5% of a busy frame,
// memory-stalled at IPC 1.04, and that its cost is diffuse - 93 of 112 symbols
// under 0.24 ms each. That shape is not reachable by leaf tuning, which is why
// forty experiments have returned 0.5-3%.
//
// Before anyone spends weeks on the hook path, one question decides whether it
// exists at all: **does the title's geometry actually flow through D3D9-X draw
// entry points, or does it write PM4 into the ring itself?** 360 titles do the
// latter on hot paths often enough that this cannot be assumed. If a hooked
// entry point fires about once per host draw - `draw_calls` is ~2,665/frame on
// `funpark-probe` - the lane is real. If it fires a small fraction of that, the
// game bypasses D3D9-X and the lane dies here, for the cost of one bench run.
//
// WHAT THIS DOES, AND WHAT IT DOES NOT
//
// It counts. Every hook increments a relaxed atomic and immediately chains to
// the generated body; no argument is interpreted, no guest state is read or
// written, and nothing is skipped. With `guest_d3d_census` off (the default)
// each hook is one cvar load. This is deliberately not a step toward a
// renderer - it is the cheap falsification R5 never had.
//
// CANDIDATE SELECTION
//
// D3D9-X is statically linked (`xex-facts.md`), so there are no import names to
// key on; candidates come from address neighbourhood plus profile weight. The
// library is anchored by three functions this port already hooks for other
// reasons - the ring wait `sub_8235DF50` (guest_ring_wait.h) and the swap pair
// `sub_82397688` / `sub_823975B8` (guest_swap_wait.h) - placing D3D9-X across
// roughly 0x82350000-0x823C0000. The candidates below are the guest functions
// in that span carrying the most `cycles:u` weight on the guest threads in the
// accepted p0p16 profile. `sub_82351338` is listed first because it appears at
// four separate sample sites, which is what a low-level packet writer called
// from many entry points looks like.
//
// Addresses already hooked elsewhere are deliberately absent: re-hooking one
// would collide with its existing owner.

#pragma once

#include "native_hot_log.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

// The census bodies and the draw queue call these recompiled functions through their `__imp__`
// alias. `main.cpp` gets the declarations from the generated headers it includes; the bridge
// includes this header without them, so they are declared here. `DECLARE_REX_FUNC` declares
// both the function and its alias, and the PCH must be included first in either case.
DECLARE_REX_FUNC(sub_823B5ED8);
DECLARE_REX_FUNC(sub_823C12C0);

#include "guest_native_draw_queue.h"


// Declared here, defined once in `guest_d3d_census_hooks.h`. This header is included by more
// than one translation unit - `main.cpp` for the hooks and
// `title_constant_order_bridge.cpp` for the five hook functions - so the cvar storage must
// be defined in exactly one of them. These must be at global scope: the storage accessor is
// a global function, so a declaration inside the namespace names a different symbol.

REXCVAR_DECLARE(bool, guest_d3d_census_args);
REXCVAR_DECLARE(bool, guest_d3d_census);
REXCVAR_DECLARE(bool, guest_d3d_suppress_draws);
REXCVAR_DECLARE(bool, guest_ordered_draw_marker_census);
REXCVAR_DECLARE(bool, guest_ordered_reset_marker_census);
REXCVAR_DECLARE(bool, guest_ordered_pass_marker_census);
REXCVAR_DECLARE(bool, guest_render_scope_census);
REXCVAR_DECLARE(bool, native_trim_census_draw);

namespace thps::d3d_census {

// Keep in sync with kNames. Index order is the log's column order.
enum Slot : uint32_t {
  // The draw submission chain, recovered from the generated sources by walking
  // callers up from the PM4 emitter. Listed leaf-first:
  //   sub_823C19C8  reserves ring space and advances the write pointer
  //   sub_823B4710  packet assembly
  //   sub_82359E88  per-object, r3 differs every call
  //   sub_8235A0F8  sole caller of the above
  //   sub_8235AA00  five callers, the fan-in point
  // plus the surrounding functions, so the per-draw ratio can be read along
  // the whole chain rather than at one guessed point.
  kSub823C19C8,
  kSub823B4710,
  kSub82359E88,
  kSub8235A0F8,
  kSub8235AA00,
  kSub8235AF68,
  kSub8235B378,
  kSub8235BB88,
  kSub8235CBC0,
  kSub82331008,
  kSub8234E680,
  kSub8234EA58,
  // The two functions the first census measured at ~0.97 calls per draw and
  // then dropped from the second census's slot list, so their arguments have
  // never been sampled. That matters more than the ratio: the "hook point
  // hands you a scene node, not API arguments" verdict - which sizes R5 as
  // scene-graph reconstruction rather than command translation - was drawn
  // from sub_8235A0F8 alone. If either of these is DrawIndexedVertices-shaped
  // under the recognition rule above (device in r3, small primitive-type enum
  // in r4, a count that scales with the frame's vertex work), R5 is a
  // different and much smaller job.
  kSub8235A8F8,
  kSub82358D50,
  // M31 partitions the direct children of the remaining M28 monolith,
  // sub_8235CBC0. Keep these semantic-free until the runtime draw/time census
  // proves which branches actually own work.
  kSub821E6928,
  kSub8234AE60,
  kSub8236FA38,
  kSub823B7548,
  kSub82329308,
  kSub823BC4B8,
  kSub82374BA8,
  kSub82330E40,
  kSub8235A348,
  kSub8236DC90,
  kSub8236E2B8,
  kSub823B2CE0,
  kSub8222C0E0,
  kSlotCount,
};

inline constexpr const char *kNames[kSlotCount] = {
    "823C19C8", "823B4710", "82359E88", "8235A0F8", "8235AA00", "8235AF68",
    "8235B378", "8235BB88", "8235CBC0", "82331008", "8234E680", "8234EA58",
    "8235A8F8", "82358D50", "821E6928", "8234AE60", "8236FA38", "823B7548",
    "82329308", "823BC4B8", "82374BA8", "82330E40", "8235A348", "8236DC90",
    "8236E2B8", "823B2CE0", "8222C0E0",
};
inline std::atomic<uint64_t> g_counts[kSlotCount];
inline std::atomic<uint64_t> g_report_gate{0};
inline std::atomic<uint64_t> g_suppressed_draws{0};

// The render gate probe.
//
// `sub_8234E680` returns before its render call (`sub_8235CBC0`) when either the byte at the fixed
// global `0x827F0000` is zero or the render-state pointer at `*(0x827F0050 + 15104)` is null, and the
// loading question reduces to which of the two is closed. A debugger cannot answer it - the loop runs
// at about 5 kHz and every breakpoint stops the world - so the app reports it, bounded.
//
// The address is read through the recompiled function's own guest base, because guest memory is
// big-endian and `REX_LOAD_*` lives in the generated precompiled header rather than in the SDK.
REXCVAR_DEFINE_BOOL(guest_native_render_gate_probe, false, "Guest",
                    "Log the render gate's two fields from sub_8234E680 at bounded intervals, to see "
                    "whether the gate the loading path waits on is open.");

template <Slot kSlot>
inline void RenderGateProbe(PPCContext &ctx, uint8_t *base) {
  if constexpr (kSlot == kSub8234E680) {
    if (REXCVAR_GET(guest_native_render_gate_probe)) {
      static std::atomic<uint32_t> calls{0};
      const uint32_t index = calls.fetch_add(1, std::memory_order_relaxed) + 1;
      if (index <= 12 || index % 200 == 0) {
        uint32_t raw = 0;
        std::memcpy(&raw, base + 0x827F3B50u, sizeof(raw));
        const uint32_t state = __builtin_bswap32(raw);
        uint32_t word = 0;
        if (state != 0) {
          std::memcpy(&word, base + state + 176u, sizeof(word));
          word = __builtin_bswap32(word);
        }
        // Byte *and* word at both fields: the title stores some of these as big-endian 32-bit `stw`, so
        // a byte read at offset 0 sees the most significant byte and reports 0 for a stored 1. The latch
        // was misread exactly that way.
        uint32_t gate_word = 0;
        std::memcpy(&gate_word, base + 0x827F0000u, sizeof(gate_word));
        uint32_t latch_word = 0;
        std::memcpy(&latch_word, base + 0x82779C10u, sizeof(latch_word));
        REXLOG_INFO("render gate: call {} gate_byte={} gate_word={:08X} latch_byte={} latch_word={:08X} "
                    "state_ptr={:08X} state_word={}", index, unsigned(base[0x827F0000u]),
                    __builtin_bswap32(gate_word), unsigned(base[0x82779C10u]),
                    __builtin_bswap32(latch_word), state, word);
      }
      (void)ctx;
    }
  }
}

// M28 starts above the D3D9-X draw boundary. These functions form the observed
// outer render chain and its four recurring child paths:
//
//   8234EA58 -> 8234E680 -> 8235CBC0
//                              |-> 8235AF68
//                              |-> 8235B378
//                              |-> 8235BB88
//                              `-> 82331008
//
// The generated callers establish this hierarchy; the census does not assign
// semantic names before runtime evidence does. Inclusive draw deltas make a
// nested child visible without one packet or log line per draw, while direct
// attribution prevents a parent from being mistaken for an independent pass.
inline constexpr Slot kScopeSlots[] = {
    kSub8234EA58, kSub8234E680, kSub8235CBC0, kSub8235AF68, kSub8235B378,
    kSub8235BB88, kSub82331008, kSub8235AA00, kSub821E6928, kSub8234AE60,
    kSub8236FA38, kSub823B7548, kSub82329308, kSub823BC4B8, kSub82374BA8,
    kSub82330E40, kSub8235A348, kSub8236DC90, kSub8236E2B8, kSub823B2CE0,
    kSub8222C0E0,
};
inline std::atomic<uint64_t> g_scope_calls[kSlotCount];
inline std::atomic<uint64_t> g_scope_inclusive_draws[kSlotCount];
inline std::atomic<uint64_t> g_scope_direct_draws[kSlotCount];
inline std::atomic<uint64_t> g_scope_inclusive_ns[kSlotCount];
inline std::atomic<uint64_t> g_scope_report_gate{0};
inline std::atomic<uint64_t> g_scope_last_report_ns{0};
inline std::atomic<uint64_t> g_scope_last_guest_frame{0};
inline thread_local uint64_t g_scope_thread_draws = 0;

// M31 localized virtually all remaining draw submission to six calls of
// sub_8235AA00 inside one sub_8235CBC0 callback. M32 keeps those calls
// separate by invocation order. Eight slots leave room for non-Funpark paths
// without allocating or logging per draw.
inline constexpr uint32_t kAaOrdinalCount = 8;
inline std::atomic<uint64_t> g_aa_ordinal_calls[kAaOrdinalCount];
inline std::atomic<uint64_t> g_aa_ordinal_draws[kAaOrdinalCount];
inline std::atomic<uint64_t> g_aa_ordinal_ns[kAaOrdinalCount];
inline thread_local int32_t g_aa_active_ordinal = -1;

struct ScopeFrame {
  Slot slot = kSub8234EA58;
  uint64_t start_ns = 0;
  uint64_t start_draws = 0;
};
inline thread_local ScopeFrame g_scope_stack[16];
inline thread_local uint32_t g_scope_depth = 0;

inline bool ScopeEnabled() { return // Declared here, defined in `guest_d3d_census_hooks.h`. This header is included by more than
// one translation unit - `main.cpp` for the hooks and `title_constant_order_bridge.cpp` for
// the five hook functions - so a definition of the cvar storage belongs in exactly one of
// them.

REXCVAR_GET(guest_render_scope_census); }

inline uint64_t ScopeNowNs() {
  using clock = std::chrono::steady_clock;
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      clock::now().time_since_epoch())
                      .count());
}

class ScopeGuard {
public:
  explicit ScopeGuard(Slot slot) : enabled_(ScopeEnabled()) {
    if (!enabled_ || g_scope_depth >= 16) {
      enabled_ = false;
      return;
    }
    ScopeFrame &frame = g_scope_stack[g_scope_depth++];
    frame.slot = slot;
    frame.start_draws = g_scope_thread_draws;
    frame.start_ns = ScopeNowNs();
  }

  ~ScopeGuard() {
    if (!enabled_) {
      return;
    }
    const uint64_t end_ns = ScopeNowNs();
    const ScopeFrame frame = g_scope_stack[--g_scope_depth];
    g_scope_calls[frame.slot].fetch_add(1, std::memory_order_relaxed);
    g_scope_inclusive_draws[frame.slot].fetch_add(
        g_scope_thread_draws - frame.start_draws, std::memory_order_relaxed);
    g_scope_inclusive_ns[frame.slot].fetch_add(end_ns - frame.start_ns,
                                               std::memory_order_relaxed);
  }

private:
  bool enabled_ = false;
};

class AaOrdinalGuard {
public:
  explicit AaOrdinalGuard(uint32_t ordinal)
      : enabled_(ScopeEnabled() ||
                 REXCVAR_GET(guest_ordered_pass_marker_census) ||
                 REXCVAR_GET(guest_native_replace_main_pass_draws)),
        track_stats_(ScopeEnabled()) {
    ordinal_ = std::min(ordinal, kAaOrdinalCount - 1);
    if (!enabled_) {
      return;
    }
    previous_ = g_aa_active_ordinal;
    g_aa_active_ordinal = int32_t(ordinal_);
    if (track_stats_) {
      start_ns_ = ScopeNowNs();
    }
  }

  ~AaOrdinalGuard() {
    if (!enabled_) {
      return;
    }
    g_aa_active_ordinal = previous_;
    if (track_stats_) {
      g_aa_ordinal_calls[ordinal_].fetch_add(1, std::memory_order_relaxed);
      g_aa_ordinal_ns[ordinal_].fetch_add(ScopeNowNs() - start_ns_,
                                          std::memory_order_relaxed);
    }
  }

private:
  bool enabled_ = false;
  bool track_stats_ = false;
  uint32_t ordinal_ = 0;
  int32_t previous_ = -1;
  uint64_t start_ns_ = 0;
};

inline void NoteScopedDraw() {
  if (!ScopeEnabled()) {
    return;
  }
  ++g_scope_thread_draws;
  if (g_aa_active_ordinal >= 0) {
    g_aa_ordinal_draws[uint32_t(g_aa_active_ordinal)].fetch_add(
        1, std::memory_order_relaxed);
  }
  if (g_scope_depth) {
    g_scope_direct_draws[g_scope_stack[g_scope_depth - 1].slot].fetch_add(
        1, std::memory_order_relaxed);
  }
}

inline void MaybeReportScopes(uint8_t *base) {
  if (!ScopeEnabled() ||
      (g_scope_report_gate.fetch_add(1, std::memory_order_relaxed) & 0xFFFu) !=
          0) {
    return;
  }
  const uint64_t now_ns = ScopeNowNs();
  uint64_t previous_ns = g_scope_last_report_ns.load(std::memory_order_relaxed);
  if (previous_ns != 0 && now_ns - previous_ns < 1'000'000'000ull) {
    return;
  }
  if (!g_scope_last_report_ns.compare_exchange_strong(
          previous_ns, now_ns, std::memory_order_relaxed)) {
    return;
  }
  const uint64_t guest_frame = REX_LOAD_U64(0x82970A10u);
  const uint64_t previous_frame =
      g_scope_last_guest_frame.exchange(guest_frame, std::memory_order_relaxed);
  if (previous_ns == 0) {
    for (Slot slot : kScopeSlots) {
      g_scope_calls[slot].store(0, std::memory_order_relaxed);
      g_scope_inclusive_draws[slot].store(0, std::memory_order_relaxed);
      g_scope_direct_draws[slot].store(0, std::memory_order_relaxed);
      g_scope_inclusive_ns[slot].store(0, std::memory_order_relaxed);
    }
    for (uint32_t ordinal = 0; ordinal < kAaOrdinalCount; ++ordinal) {
      g_aa_ordinal_calls[ordinal].store(0, std::memory_order_relaxed);
      g_aa_ordinal_draws[ordinal].store(0, std::memory_order_relaxed);
      g_aa_ordinal_ns[ordinal].store(0, std::memory_order_relaxed);
    }
    return;
  }
  if (guest_frame <= previous_frame) {
    return;
  }
  const uint64_t frames = guest_frame - previous_frame;
  for (Slot slot : kScopeSlots) {
    const uint64_t calls =
        g_scope_calls[slot].exchange(0, std::memory_order_relaxed);
    const uint64_t inclusive_draws =
        g_scope_inclusive_draws[slot].exchange(0, std::memory_order_relaxed);
    const uint64_t direct_draws =
        g_scope_direct_draws[slot].exchange(0, std::memory_order_relaxed);
    const uint64_t inclusive_ns =
        g_scope_inclusive_ns[slot].exchange(0, std::memory_order_relaxed);
    if (!calls && !inclusive_draws && !direct_draws) {
      continue;
    }
    REXLOG_INFO(
        "guest-render-scope: sub_{} frames={} calls={:.2f}/f "
        "inclusive_draws={:.2f}/f direct_draws={:.2f}/f inclusive_us={:.2f}/f",
        kNames[slot], frames, double(calls) / double(frames),
        double(inclusive_draws) / double(frames),
        double(direct_draws) / double(frames),
        double(inclusive_ns) / (1000.0 * double(frames)));
  }
  for (uint32_t ordinal = 0; ordinal < kAaOrdinalCount; ++ordinal) {
    const uint64_t calls =
        g_aa_ordinal_calls[ordinal].exchange(0, std::memory_order_relaxed);
    const uint64_t draws =
        g_aa_ordinal_draws[ordinal].exchange(0, std::memory_order_relaxed);
    const uint64_t elapsed_ns =
        g_aa_ordinal_ns[ordinal].exchange(0, std::memory_order_relaxed);
    if (!calls && !draws) {
      continue;
    }
    REXLOG_INFO("guest-render-ordinal: sub_8235AA00 ordinal={} frames={} "
                "calls={:.2f}/f draws={:.2f}/f inclusive_us={:.2f}/f",
                ordinal, frames, double(calls) / double(frames),
                double(draws) / double(frames),
                double(elapsed_ns) / (1000.0 * double(frames)));
  }
}

inline bool Enabled() { return REXCVAR_GET(guest_d3d_census); }

// native_trim_census_draw: true when no consumer of the draw hooks' counts is configured (read once, at the first draw). The draw-queue
// probe reads the family counters and the snapshots (OnGuestOutput, installed only with it), the scope census reads its scope counts,
// the ordered-draw markers write the command buffer, and the d3d census its call table; nothing else reads what the hooks note.
inline bool TrimCensusDraw() {
  static const bool trim = REXCVAR_GET(native_trim_census_draw) && !REXCVAR_GET(guest_native_draw_queue_probe) &&
                           !REXCVAR_GET(guest_render_scope_census) && !REXCVAR_GET(guest_ordered_draw_marker_census) &&
                           !REXCVAR_GET(guest_ordered_reset_marker_census) && !REXCVAR_GET(guest_ordered_pass_marker_census) &&
                           !REXCVAR_GET(guest_d3d_census);
  return trim;
}

inline void NoteSuppressedDraw() {
  const uint64_t count =
      g_suppressed_draws.fetch_add(1, std::memory_order_relaxed) + 1;
  // One line on engagement, then one per 2^20 calls. This proves that the
  // boundary fired without turning the timing arm into a logging benchmark.
  if (count == 1 || (count & ((1u << 20) - 1)) == 0) {
    REXLOG_INFO("guest-d3d-suppress: draws={}", count);
  }
}

// Periodic dump. The gate keeps the clock read off all but one call in 4096;
// the census is a diagnostic, but a diagnostic that perturbs the thread it is
// measuring tells you about itself instead of the title.
inline void MaybeReport() {
  if ((g_report_gate.fetch_add(1, std::memory_order_relaxed) & 0xFFF) != 0) {
    return;
  }
  using clock = std::chrono::steady_clock;
  static std::atomic<int64_t> last_ns{0};
  const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          clock::now().time_since_epoch())
                          .count();
  int64_t previous = last_ns.load(std::memory_order_relaxed);
  if (previous != 0 && now - previous < 2'000'000'000LL) {
    return;
  }
  if (!last_ns.compare_exchange_strong(previous, now,
                                       std::memory_order_relaxed)) {
    return;
  }
  if (previous == 0) {
    return;
  }
  for (uint32_t i = 0; i < kSlotCount; ++i) {
    const uint64_t total = g_counts[i].load(std::memory_order_relaxed);
    if (total) {
      REXLOG_INFO("guest-d3d-census: sub_{} calls={}", kNames[i], total);
    }
  }
}

// Argument sampling. The first attempt printed only the first calls, which all
// land during boot and menu - the wrong draws entirely. Instead take a short
// burst every kArgStride calls, so samples fall across the whole run including
// the busy window, while the total printed stays tiny.
inline constexpr uint64_t kArgSamples = 4;
inline constexpr uint64_t kArgStride = 250000;

// Words read from the object a draw-submission call is handed. Read-only, and
// only for a sampled call. If the draw parameters live in this object rather
// than in registers, a host backend has to understand its layout, and that is
// a materially bigger job than reading arguments - so it is worth knowing.
inline constexpr uint32_t kObjectWords = 8;

// D3D9-X on Xbox 360 passes the device in r3 and the rest in r4..r9. A draw
// entry point is recognisable without symbols: r4 is a small primitive-type
// enum (D3DPT_TRIANGLELIST = 4, D3DPT_TRIANGLESTRIP = 5) and a later register
// carries a primitive count that scales with the frame's vertex work, whereas
// a shared submit helper further down the chain shows neither.
// One-frame bounding-sphere dump. The batching census asked whether draws can
// be *merged* and answered no; it never asked whether they should be
// *submitted*. Every render node carries a sphere at offset 0, so one frame of
// them says whether the title is submitting geometry too small or too far to
// matter. Bounded to a single frame's worth of calls so the log stays finite.
inline constexpr uint64_t kSphereFirst = 5000000;
inline constexpr uint64_t kSphereCount = 2700;

inline float BitsToFloat(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, sizeof(f));
  return f;
}

inline void NoteSphere(Slot slot, uint64_t call_index, const auto &ctx,
                       uint8_t *base) {
  if (slot != kSub8235A0F8 || call_index < kSphereFirst ||
      call_index >= kSphereFirst + kSphereCount ||
      !REXCVAR_GET(guest_d3d_census_args)) {
    return;
  }
  const uint32_t object = ctx.r3.u32;
  if (object < 0x1000u || object >= 0xC0000000u) {
    return;
  }
  REXLOG_INFO(
      "guest-d3d-sphere: {} {:.3f} {:.3f} {:.3f} {:.3f} geom={:08X} mat={:08X}",
      call_index - kSphereFirst, BitsToFloat(REX_LOAD_U32(object + 0)),
      BitsToFloat(REX_LOAD_U32(object + 4)),
      BitsToFloat(REX_LOAD_U32(object + 8)),
      BitsToFloat(REX_LOAD_U32(object + 12)), REX_LOAD_U32(object + 20),
      REX_LOAD_U32(object + 28));
}

inline void NoteArgs(Slot slot, uint64_t call_index, const auto &ctx,
                     uint8_t *base) {
  if ((call_index % kArgStride) >= kArgSamples ||
      !REXCVAR_GET(guest_d3d_census_args)) {
    return;
  }
  REXLOG_INFO("guest-d3d-census-args: sub_{} #{} r3={:08X} r4={:08X} r5={:08X} "
              "r6={:08X} "
              "r7={:08X} r8={:08X} r9={:08X} r10={:08X}",
              kNames[slot], call_index, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
              ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32);
  // Guest pointers on this title live in the low 32 bits; anything outside the
  // guest arena is not an object and must not be dereferenced.
  const uint32_t object = ctx.r3.u32;
  if (object < 0x1000u || object >= 0xC0000000u) {
    return;
  }
  std::string words;
  for (uint32_t i = 0; i < kObjectWords; ++i) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08X ", REX_LOAD_U32(object + i * 4));
    words += buf;
  }
  REXLOG_INFO("guest-d3d-census-obj:  sub_{} #{} [r3]= {}", kNames[slot],
              call_index, words);
}

inline uint64_t Note(Slot slot) {
  const uint64_t index = g_counts[slot].fetch_add(1, std::memory_order_relaxed);
  MaybeReport();
  return index;
}


// Hook bodies for the five addresses `title_constant_order_bridge.cpp` also defines.
//
// A `REX_HOOK_RAW` and a `REX_FUNC` for one address are two definitions of one symbol, which
// is a link error - and it is why `THPS_PERF_DIAGNOSTICS` could not be enabled at all: four of
// these collide at link time and the fifth shared a translation unit with another hook. They
// are functions rather than hooks so there can be exactly one definition of each symbol, and so
// that definition does both jobs - the census token production and the bridge's operation-scope
// accounting - instead of one replacing the other.
//
// They take the bridge's `ctx`/`base` rather than running their own prologue, and do not call
// `__imp__<addr>`: the bridge makes the real call. The two draw entry points return whether the
// guest call should be suppressed, which is what the census's `guest_d3d_suppress_draws` early
// return becomes once the body is a function.


void hook_sub_82359E88(PPCContext& ctx, uint8_t* base) {
  if (thps::d3d_census::Enabled()) {
    const uint64_t call_index =
        thps::d3d_census::Note(thps::d3d_census::kSub82359E88);
    thps::d3d_census::NoteArgs(thps::d3d_census::kSub82359E88, call_index, ctx, base);
    thps::d3d_census::NoteSphere(thps::d3d_census::kSub82359E88, call_index, ctx, base);
  }
}


// The trimmed hooks' body: the suppression switch, read every draw as the full hooks read it.
inline bool TrimmedDrawHook() {
  if (REXCVAR_GET(guest_d3d_suppress_draws)) {
    NoteSuppressedDraw();
    return true;
  }
  return false;
}

bool hook_sub_823B4308(PPCContext& ctx, uint8_t* base) {
  if (thps::d3d_census::TrimCensusDraw()) return thps::d3d_census::TrimmedDrawHook();   // native_trim_census_draw
  thps::d3d_census::NoteScopedDraw();
  thps::d3d_census::MaybeReportScopes(base);
  const uint32_t nonindexed_ordinal =
      thps::d3d_census::g_aa_active_ordinal >= 0
          ? uint32_t(thps::d3d_census::g_aa_active_ordinal)
          : UINT32_MAX;
  // Non-indexed draws never take the marker path, so they can never carry a token and can never be
  // replaced. Counted here so the family census shows them rather than leaving them invisible.
  thps::native_draw_queue::NoteFamilyDraw(nonindexed_ordinal, false, false);
  // Measurement: how many non-indexed draws the title issues, by primitive type (r4), logged every 4096 calls. The scene path
  // captures indexed draws only, so this is the draw population it does not see.
  {
    static std::atomic<uint64_t> calls{0};
    static std::atomic<uint64_t> by_primitive[8]{};
    const uint64_t n = calls.fetch_add(1, std::memory_order_relaxed) + 1;
    const uint32_t primitive = ctx.r4.u32;
    if (primitive < 8) by_primitive[primitive].fetch_add(1, std::memory_order_relaxed);
    if ((n & 4095u) == 0)
      REXLOG_INFO("non-indexed draws: {} total; primitive 1-7: {} {} {} {} {} {} {}", n,
                  by_primitive[1].load(), by_primitive[2].load(), by_primitive[3].load(), by_primitive[4].load(),
                  by_primitive[5].load(), by_primitive[6].load(), by_primitive[7].load());
  }
  thps::native_draw_queue::NoteDrawNonIndexed(ctx, base, nonindexed_ordinal);
  if (REXCVAR_GET(guest_d3d_suppress_draws)) {
    thps::d3d_census::NoteSuppressedDraw();
    return true;
  }
  return false;
}


bool hook_sub_823B4710(PPCContext& ctx, uint8_t* base) {
  if (thps::d3d_census::TrimCensusDraw()) return thps::d3d_census::TrimmedDrawHook();   // native_trim_census_draw
  // Does this body run at all, and does its marker path fire? The ordered-draw token is the first
  // link in the chain that reaches the main-pass gate - token, then catalog entry, then
  // `matched_snapshot`, then the gate - and `THP8 ordered draw token:` never appears in a log, so
  // whether the token is being produced here is the question the counters above cannot answer.
  // Rate-limited so a 700k-call run stays readable.
  {
    // Per thread (the draws come from the render worker): a shared atomic add on every draw of the walk fed this log line only.
    static thread_local uint64_t calls = 0;
    static std::atomic<uint64_t> markers{0};
    static const bool marker = REXCVAR_GET(guest_ordered_draw_marker_census) ||
                               REXCVAR_GET(guest_ordered_reset_marker_census) ||
                               REXCVAR_GET(guest_ordered_pass_marker_census);
    const uint64_t call = ++calls;
    if (marker) {
      markers.fetch_add(1, std::memory_order_relaxed);
    }
    if ((call & 0xFFFFu) == 0u) {
      THPS_HOT_LOG("THP8 census 823B4710: calls={} marker_enabled={} markers={}", call,
                  marker, markers.load(std::memory_order_relaxed));
    }
  }
  thps::d3d_census::NoteScopedDraw();
  thps::d3d_census::MaybeReportScopes(base);
  static const bool ordered_reset_marker =
      REXCVAR_GET(guest_ordered_reset_marker_census);
  static const bool ordered_pass_marker =
      REXCVAR_GET(guest_ordered_pass_marker_census);
  static const bool ordered_draw_marker =
      REXCVAR_GET(guest_ordered_draw_marker_census) || ordered_reset_marker ||
      ordered_pass_marker;
  static std::atomic<uint32_t> marker_ordinal{0};
  const uint32_t draw_token =
      ordered_draw_marker
          ? marker_ordinal.fetch_add(1, std::memory_order_relaxed)
          : UINT32_MAX;
  const uint32_t indexed_ordinal =
      thps::d3d_census::g_aa_active_ordinal >= 0
          ? uint32_t(thps::d3d_census::g_aa_active_ordinal)
          : UINT32_MAX;
  thps::native_draw_queue::NoteFamilyDraw(indexed_ordinal, true,
                                          draw_token != UINT32_MAX);
  thps::native_draw_queue::NoteDrawIndexed(ctx, base, indexed_ordinal,
                                          draw_token);
  if (REXCVAR_GET(guest_d3d_suppress_draws)) {
    thps::d3d_census::NoteSuppressedDraw();
    return true;
  }
  if (ordered_draw_marker) {
    // The retail assembler treats device+40 as the last written dword and
    // device+48 as its checked write watermark. Reserve our six dwords with
    // the same flush helper it uses before emitting any packet. Preserve the
    // draw call's complete PPC state across that helper call.
    constexpr uint32_t kIdentityPayloadWords = 5;
    constexpr uint32_t kResetPayloadWords = 8;
    const uint32_t payload_words =
        (ordered_reset_marker ? kResetPayloadWords : kIdentityPayloadWords) +
        uint32_t(ordered_pass_marker);
    const uint32_t packet_words = 1u + payload_words;
    const uint32_t nop_header =
        (3u << 30) | ((payload_words - 1u) << 16) | (0x10u << 8);
    constexpr uint32_t kMagic = 0x54485038u; // "THP8"

    const uint32_t device = ctx.r3.u32;
    uint32_t write = REX_LOAD_U32(device + 40u);
    const uint32_t watermark = REX_LOAD_U32(device + 48u);
    if (write + packet_words * 4u > watermark) {
      PPCContext saved_ctx;
      std::memcpy(&saved_ctx, &ctx, sizeof(saved_ctx));
      __imp__sub_823B5ED8(ctx, base);
      write = ctx.r3.u32;
      std::memcpy(&ctx, &saved_ctx, sizeof(ctx));
    }

    // A flush normally returns the start of a fresh retail buffer. If that
    // invariant ever changes, fail closed rather than writing through the
    // watermark. The backend will simply see the untouched retail draw.
    if (write + packet_words * 4u > REX_LOAD_U32(device + 48u)) {
      static std::atomic<uint64_t> marker_write_failures{0};
      const uint64_t failures =
          marker_write_failures.fetch_add(1, std::memory_order_relaxed) + 1;
      if (failures == 1) {
        REXLOG_ERROR(
            "ordered-draw-marker: no room after retail command-buffer flush");
      }
      goto skip_ordered_draw_marker;
    }

    // Both sides are physical now: the title-side snapshot takes the physical address, as the command processor's
    // IndexBufferInfo::guest_base does, so no bias is subtracted here.
    const uint32_t index_base =
        thps::native_draw_queue::g_snapshot_index_base +
        ctx.r6.u32 * thps::native_draw_queue::g_snapshot_index_element_size;
    REX_STORE_U32(write + 4u, nop_header);
    REX_STORE_U32(write + 8u, kMagic);
    REX_STORE_U32(write + 12u, draw_token);
    REX_STORE_U32(write + 16u, ctx.r4.u32);
    REX_STORE_U32(write + 20u, index_base);
    REX_STORE_U32(write + 24u, ctx.r7.u32);
    if (ordered_reset_marker) {
      const uint32_t mode = REX_LOAD_U32(device + 10440u);
      const uint32_t reset_index = REX_LOAD_U32(device + 10328u) & 0x00FFFFFFu;
      uint32_t facts = 0;
      const bool title_eligible =
          (mode & (1u << 21)) != 0 &&
          thps::native_draw_queue::g_snapshot_index_element_size == 2u &&
          ctx.r4.u32 == 0x06u && reset_index < UINT16_MAX;
      if (title_eligible) {
        facts |= 1u << 3;
        const uint16_t reset_raw = uint16_t(reset_index);
        const uint16_t reset_swapped = __builtin_bswap16(reset_raw);
        // The payload's index base is already in the backend's physical
        // address domain. Read that exact physical range without applying the
        // PPC load helper's byte swap.
        const auto *indices = reinterpret_cast<const volatile uint16_t *>(
            REX_RAW_ADDR(index_base));
        bool raw_reset_used = false;
        bool swapped_reset_used = false;
        bool ffff_used = false;
        for (uint32_t index = 0; index < ctx.r7.u32; ++index) {
          const uint16_t value = indices[index];
          raw_reset_used |= value == reset_raw;
          swapped_reset_used |= value == reset_swapped;
          ffff_used |= value == UINT16_MAX;
        }
        facts |= uint32_t(raw_reset_used) << 0;
        facts |= uint32_t(swapped_reset_used) << 1;
        facts |= uint32_t(ffff_used) << 2;
      }
      REX_STORE_U32(write + 28u, mode);
      REX_STORE_U32(write + 32u, reset_index);
      REX_STORE_U32(write + 36u, facts);
    }
    if (ordered_pass_marker) {
      const uint32_t pass_offset = ordered_reset_marker ? 40u : 28u;
      REX_STORE_U32(write + pass_offset,
                    thps::d3d_census::g_aa_active_ordinal >= 0
                        ? uint32_t(thps::d3d_census::g_aa_active_ordinal)
                        : UINT32_MAX);
    }
    REX_STORE_U32(device + 40u, write + packet_words * 4u);
  }
skip_ordered_draw_marker:
  if (thps::d3d_census::Enabled()) {
    const uint64_t call_index =
        thps::d3d_census::Note(thps::d3d_census::kSub823B4710);
    thps::d3d_census::NoteArgs(thps::d3d_census::kSub823B4710, call_index, ctx,
                               base);
  }
  return false;
}


void hook_sub_823BC4B8(PPCContext& ctx, uint8_t* base) {
  thps::d3d_census::ScopeGuard scope(thps::d3d_census::kSub823BC4B8);
}


void hook_sub_823C1788(PPCContext& ctx, uint8_t* base) {
  thps::native_draw_queue::NoteDirectContextRegisterRuns(ctx, base);
}
} // namespace thps::d3d_census

// Generated guest functions expose their original bodies through weak ELF
// aliases; Mach-O has no equivalent, matching guest_u8x4_unpack.h.
