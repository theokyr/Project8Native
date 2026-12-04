// The census's `REX_HOOK_RAW` definitions, for the addresses the bridge does not define.
//
// Split out of `guest_d3d_census.h` so that header can be included from more than one translation
// unit: these are definitions, so including it twice would be a duplicate symbol. `main.cpp`
// includes this one; `title_constant_order_bridge.cpp` includes the other, for the five hook
// functions it calls itself.
#pragma once

#include <map>
#include <string>

#include "native_rt_census.h"
#include "native_scene_draw.h"
#include "engine_mesh_carry.h"

#include <utility>
#include <vector>

// Defined in native_presenter_lifetime.cpp; declared here so the bind dump can write beside the mark captures.
REXCVAR_DECLARE(std::string, native_mark_capture_dir);
#include "ui_constants_probe.h"
#include <rex/runtime.h>
#include "ui_texture_object.h"
#include "guest_d3d_state.h"
#include "menu_art_streams.h"
#include "device_bind_sync.h"
#include "guest_d3d_census.h"
#include "flight_recorder.h"

// The cvar storage, defined once. `guest_d3d_census.h` declares them.
REXCVAR_DEFINE_UINT32(
    native_engine_mesh_stamp_check, 0, "Native",
    "Diagnostic for native_engine_mesh_carry 16 (the page clock): every Nth SetStreamSource / SetIndices call runs the generated body instead of the "
    "native one, after recording what the native body would store, and compares the device block and the stamped header word with it "
    "('checks' / 'check_differ' in the 'native engine mesh carry clock' line; the first differences logged). Its stamps take the title's "
    "store (a watched page faults). 0 = off.");
REXCVAR_DEFINE_BOOL(
    guest_d3d_census_args, false, "Guest",
    "With guest_d3d_census, log the first few argument registers of the "
    "first calls to each candidate. Read-only and bounded: it prints "
    "kArgSamples lines per function and then never again, so a signature "
    "can be recognised without perturbing the thread being measured.");
REXCVAR_DEFINE_BOOL(
    guest_d3d_census, false, "Guest",
    "Count calls to candidate D3D9-X renderer entry points and log the "
    "totals periodically. Read-only: every hook chains straight to the "
    "generated body. Decides whether the title's draws flow through "
    "D3D9-X (risks.md R5) before any renderer work is attempted.");
REXCVAR_DEFINE_BOOL(
    guest_d3d_suppress_draws, false, "Guest",
    "Diagnostic only: return at THP8's D3D9-X draw entry instead of "
    "emitting its PM4. Measures the ceiling of a title-aware draw hook; "
    "3D output is intentionally absent and this is never a player mode.");
REXCVAR_DEFINE_BOOL(
    guest_ordered_draw_marker_census, false, "Guest",
    "Diagnostic only: place a private THP8 NOP marker immediately before "
    "each indexed PM4 draw so RexGlue can validate an ordered per-draw "
    "handoff without changing rendering");
REXCVAR_DEFINE_BOOL(
    guest_ordered_reset_marker_census, false, "Guest",
    "Diagnostic only: extend the ordered THP8 draw marker with raw reset "
    "state and independently scanned reset-index facts");
REXCVAR_DEFINE_BOOL(
    guest_ordered_pass_marker_census, false, "Guest",
    "Diagnostic only: extend each ordered THP8 draw marker with the "
    "active sub_8235AA00 invocation ordinal");
REXCVAR_DEFINE_BOOL(
    guest_render_scope_census, false, "Guest",
    "Diagnostic only: attribute title draw calls and inclusive host time "
    "to THP8's nested high-level render scopes");
REXCVAR_DEFINE_BOOL(
    native_trim_census_draw, false, "Native",
    "Trim round (scoping note section 50): the draw census hooks (sub_823B4710 / sub_823B4308) return at once when nothing reads "
    "what they count - no draw-queue probe (guest_native_draw_queue_probe, the only reader of the family counters), no scope census, "
    "no ordered-draw markers, no d3d census (each read once, at the first draw). guest_d3d_suppress_draws is still read every draw. "
    "Off: the census's family atomic add and per-thread counters on every product draw (~0.2-0.35 ms of a 2,450-record walk at "
    "2.42 GHz, section 49). Logs only; the presenter's input is unchanged.");

#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them

#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them

#define THPS_D3D_CENSUS_HOOK(addr, slot)                                       \
  REX_HOOK_RAW(addr) {                                                         \
    REX_FUNC_PROLOGUE();                                                       \
    if (thps::d3d_census::Enabled()) {                                         \
      const uint64_t call_index =                                              \
          thps::d3d_census::Note(thps::d3d_census::slot);                      \
      thps::d3d_census::NoteArgs(thps::d3d_census::slot, call_index, ctx,      \
                                 base);                                        \
      thps::d3d_census::NoteSphere(thps::d3d_census::slot, call_index, ctx,    \
                                   base);                                      \
    }                                                                          \
    __imp__##addr(ctx, base);                                                  \
  }

REX_HOOK_RAW(sub_823C19C8) {
  REX_FUNC_PROLOGUE();
  const bool context_repacked =
      thps::native_draw_queue::HandleContextRegisterRuns(ctx, base);
  if (thps::d3d_census::Enabled()) {
    const uint64_t call_index =
        thps::d3d_census::Note(thps::d3d_census::kSub823C19C8);
    thps::d3d_census::NoteArgs(thps::d3d_census::kSub823C19C8, call_index, ctx,
                               base);
    thps::d3d_census::NoteSphere(thps::d3d_census::kSub823C19C8, call_index,
                                 ctx, base);
  }
  if (!context_repacked) {
    __imp__sub_823C19C8(ctx, base);
  }
}
// This is the API-shaped boundary: (device, primitive type, start/index
// fields, primitive count). Keep its diagnostic suppression separate from the
// generic census macro so every other candidate remains unconditionally
// read-only. With the cvar off, this is the same one-load-plus-chain shape as
// the other hooks.
// Actual device state setters found immediately before the draw in generated
// callers. Unlike the earlier predicate candidates, these bodies consume the
// recorded registers and write the device's vertex/index binding state.
// native_engine_mesh_carry & 16 (the stamp-aware page clock; scoping note section 34): SetStreamSource / SetIndices run as native bodies
// (engine_mesh_carry.h, equal to the generated code store for store) whose fence stamp to the unbound buffer's header (+8) goes through
// native_scene_draw's EngineMeshStampWord - the physical mapping, so the watched page of the header does not fault. The fence-write mark
// path (device fence 0) is declined: the generated body runs. native_engine_mesh_stamp_check=N: every Nth call runs the generated body
// instead and compares the device block and the stamped word with what the native body would have written.
namespace thps::d3d_stamp {
struct GuestMemory {
  uint8_t* base;
  uint32_t Load32(uint32_t a) const { return REX_LOAD_U32(a); }
  uint64_t Load64(uint32_t a) const { return REX_LOAD_U64(a); }
  uint8_t Load8(uint32_t a) const { return REX_LOAD_U8(a); }
  void Store32(uint32_t a, uint32_t v) { REX_STORE_U32(a, v); }
  void Store64(uint32_t a, uint64_t v) { REX_STORE_U64(a, v); }
  void Store8(uint32_t a, uint8_t v) { REX_STORE_U8(a, v); }
  void Stamp(uint32_t a, uint32_t v) {
    if (!thps::native_scene_draw::EngineMeshStampWord(a, v)) REX_STORE_U32(a, v);
  }
};
// The check's recorder: reads guest memory under its own stores, stores nothing.
struct RecordingMemory {
  uint8_t* base;
  std::vector<std::pair<uint32_t, uint8_t>> bytes;   // (address, value) in store order
  uint8_t Byte(uint32_t a) const {
    for (auto it = bytes.rbegin(); it != bytes.rend(); ++it)
      if (it->first == a) return it->second;
    return REX_LOAD_U8(a);
  }
  uint32_t Load32(uint32_t a) const { return uint32_t(Byte(a)) << 24 | uint32_t(Byte(a + 1)) << 16 | uint32_t(Byte(a + 2)) << 8 | Byte(a + 3); }
  uint64_t Load64(uint32_t a) const { return uint64_t(Load32(a)) << 32 | Load32(a + 4); }
  uint8_t Load8(uint32_t a) const { return Byte(a); }
  void Store32(uint32_t a, uint32_t v) {
    for (int i = 0; i < 4; ++i) bytes.emplace_back(a + uint32_t(i), uint8_t(v >> (24 - 8 * i)));
  }
  void Store64(uint32_t a, uint64_t v) {
    Store32(a, uint32_t(v >> 32));
    Store32(a + 4, uint32_t(v));
  }
  void Store8(uint32_t a, uint8_t v) { bytes.emplace_back(a, v); }
  void Stamp(uint32_t a, uint32_t v) { Store32(a, v); }
};
inline bool On() {
  static const bool on = thps::native_scene_draw::EngineMeshStampClock();
  return on;
}
inline bool CheckNow() {
  static const uint32_t every = REXCVAR_GET(native_engine_mesh_stamp_check);
  static thread_local uint32_t tick = 0;
  return every != 0u && ++tick % every == 0u;
}
// Runs `retail` (the generated body) after recording what `native(recorder)` would store; true when guest memory then holds every recorded
// byte and the device block [device, device + 13160) differs from before only where the native body stores. False also when the native
// body declines (nothing to compare: the generated body ran, as it would have).
template <typename Native, typename Retail>
void Check(uint8_t* base, uint32_t device, Native&& native, Retail&& retail) {
  constexpr uint32_t kDeviceBytes = 13160u;
  RecordingMemory rec{base, {}};
  const bool taken = native(rec);
  std::vector<uint8_t> before(kDeviceBytes);
  for (uint32_t i = 0; i < kDeviceBytes; ++i) before[i] = REX_LOAD_U8(device + i);
  retail();
  if (!taken) return;
  bool same = true;
  std::vector<uint8_t> expect = before;
  // Applied in store order (a byte stored twice - the dirty word when bit 51 is ORed in - is compared at its last value).
  for (const auto& [a, v] : rec.bytes)
    if (a - device < kDeviceBytes) expect[a - device] = v;
  for (const auto& [a, v] : rec.bytes)
    if (a - device >= kDeviceBytes && REX_LOAD_U8(a) != rec.Byte(a)) same = false;   // the stamped word
  for (uint32_t i = 0; i < kDeviceBytes && same; ++i)
    if (REX_LOAD_U8(device + i) != expect[i]) same = false;
  thps::native_scene_draw::EngineMeshStampChecked(same);
  if (!same) {
    static std::atomic<uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 8u)
      REXLOG_WARN("native engine mesh carry: the native D3D body DIFFERS from the generated one (device {:08X}, {} recorded bytes)", device,
                  rec.bytes.size());
  }
}
}  // namespace thps::d3d_stamp
REX_HOOK_RAW(sub_823B8E50) {
  REX_FUNC_PROLOGUE();
  thps::native_draw_queue::NoteVertexBuffer(ctx, base);
  thps::menu_art::NoteStream(ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  if (thps::d3d_stamp::On()) {
    const uint32_t device = ctx.r3.u32, stream = ctx.r4.u32, buffer = ctx.r5.u32, offset = ctx.r6.u32, stride = ctx.r7.u32;
    const uint64_t dirty = ctx.r8.u64;
    if (thps::d3d_stamp::CheckNow()) {
      thps::d3d_stamp::Check(
          base, device,
          [&](thps::d3d_stamp::RecordingMemory& m) {
            return thps::engine_mesh_carry::SetStreamSourceNative(m, device, stream, buffer, offset, stride, dirty);
          },
          [&] { __imp__sub_823B8E50(ctx, base); });
      return;
    }
    thps::d3d_stamp::GuestMemory m{base};
    if (thps::engine_mesh_carry::SetStreamSourceNative(m, device, stream, buffer, offset, stride, dirty)) return;
    thps::native_scene_draw::EngineMeshStampDeclined();
  }
  __imp__sub_823B8E50(ctx, base);
}
REX_HOOK_RAW(sub_823B9000) {
  REX_FUNC_PROLOGUE();
  thps::native_draw_queue::NoteIndexBuffer(ctx, base);
  thps::menu_art::NoteIndices(thps::native_draw_queue::g_snapshot_index_base,
                              thps::native_draw_queue::g_snapshot_index_element_size, ctx.r4.u32);
  if (thps::d3d_stamp::On()) {
    const uint32_t device = ctx.r3.u32, indices = ctx.r4.u32;
    if (thps::d3d_stamp::CheckNow()) {
      thps::d3d_stamp::Check(
          base, device, [&](thps::d3d_stamp::RecordingMemory& m) { return thps::engine_mesh_carry::SetIndicesNative(m, device, indices); },
          [&] { __imp__sub_823B9000(ctx, base); });
      return;
    }
    thps::d3d_stamp::GuestMemory m{base};
    if (thps::engine_mesh_carry::SetIndicesNative(m, device, indices)) return;
    thps::native_scene_draw::EngineMeshStampDeclined();
  }
  __imp__sub_823B9000(ctx, base);
}
REX_HOOK_RAW(sub_823B3B80) {
  REX_FUNC_PROLOGUE();
  thps::native_draw_queue::NoteVertexLayout(ctx);
  __imp__sub_823B3B80(ctx, base);
}
REX_HOOK_RAW(sub_823B3DA8) {
  REX_FUNC_PROLOGUE();
  thps::native_draw_queue::NoteFvfLayout(ctx);
  __imp__sub_823B3DA8(ctx, base);
}
REX_HOOK_RAW(sub_823B36F8) {
  REX_FUNC_PROLOGUE();
  thps::guest_d3d_state::State().pixel.store(ctx.r4.u32, std::memory_order_relaxed);
  thps::native_draw_queue::NotePixelShader(ctx, base);
  thps::native_draw_queue::NoteShaderObject(ctx, base, false);
  __imp__sub_823B36F8(ctx, base);
}
REX_HOOK_RAW(sub_823B39B8) {
  REX_FUNC_PROLOGUE();
  thps::guest_d3d_state::State().vertex.store(ctx.r4.u32, std::memory_order_relaxed);
  thps::native_draw_queue::NoteVertexShader(ctx, base);
  thps::native_draw_queue::NoteShaderObject(ctx, base, true);
  __imp__sub_823B39B8(ctx, base);
}
REX_HOOK_RAW(sub_823B2CE0) {
  REX_FUNC_PROLOGUE();
  thps::d3d_census::ScopeGuard scope(thps::d3d_census::kSub823B2CE0);
  const uint32_t device = ctx.r3.u32;
  const uint32_t stage = ctx.r4.u32;
  const uint32_t resource = ctx.r5.u32;
  __imp__sub_823B2CE0(ctx, base);
  thps::native_draw_queue::NoteTexture(device, stage, resource, base);
  thps::ui_texture::RecordBind(device, stage, resource);
  // Every bind, with the bound object's own properties: the tiled bit and base come from the object's embedded fetch
  // constant at +0x1C/+0x20, and the size dword at +0x24 decodes with the guest's own arithmetic
  // (width = ((size >> 14) & 0x3FFF) + 1). Bounded, because the point is to find the font by content rather than by being
  // the first bind - the bind stream has many textures before any text is drawn.
  {
    static std::atomic<std::uint32_t> logged{0};
    if (logged.load(std::memory_order_relaxed) < 48) {
      auto* runtime = rex::Runtime::instance();
      auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
      const auto* object = (memory != nullptr && resource != 0)
                               ? memory->TranslateVirtual<const std::uint8_t*>(resource)
                               : nullptr;
      // Log every bind whose declared width is 1024 (the font atlas), whatever the count, plus the first 48 binds as before. The
      // question this answers: on which *stage* does the font get bound, since the draw's stage-0 bind never reports it.
      bool is_font = false;
      if (object != nullptr) {
        const auto* q = object + 0x24;
        const std::uint32_t size_dword = (std::uint32_t(q[0]) << 24) | (std::uint32_t(q[1]) << 16) |
                                         (std::uint32_t(q[2]) << 8) | std::uint32_t(q[3]);
        is_font = (((size_dword >> 14) & 0x3FFF) + 1) == 1024u;
        if (is_font) {
          static std::atomic<std::uint32_t> font_logged{0};
          if (font_logged.fetch_add(1, std::memory_order_relaxed) < 12) {
            REXLOG_INFO("bind: FONT stage={} resource={:08X} size={:08X}", stage, resource, size_dword);
          }
        }
      }
      if (object != nullptr && (is_font || logged.fetch_add(1, std::memory_order_relaxed) < 48)) {
        const auto word = [&](std::uint32_t offset) -> std::uint32_t {
          const auto* q = object + offset;
          return (std::uint32_t(q[0]) << 24) | (std::uint32_t(q[1]) << 16) | (std::uint32_t(q[2]) << 8) |
                 std::uint32_t(q[3]);
        };
        const std::uint32_t fetch0 = word(0x1C), size_dword = word(0x24);
        REXLOG_INFO("bind: stage={} resource={:08X} fetch0={:08X} tiled={} base={:08X} size={:08X} "
                    "w={}", stage, resource, fetch0, (fetch0 >> 31) != 0, word(0x20), size_dword,
                    ((size_dword >> 14) & 0x3FFF) + 1);
        // Dump each distinct stage-0 texture once, so the font can be identified by content offline instead of by being
        // the first or the current bind. The dumps are bounded and named by resource address.
        const std::string directory = REXCVAR_GET(native_mark_capture_dir);
        if (stage == 0 && !directory.empty()) {
          static std::atomic<std::uint32_t> dumped{0};
          static std::mutex dump_mutex;
          static std::uint32_t seen[6] = {};
          std::lock_guard guard(dump_mutex);
          bool known = false;
          for (auto value : seen) known = known || value == resource;
          if (!known && dumped.load(std::memory_order_relaxed) < 6) {
            for (auto& slot : seen) {
              if (slot == 0) { slot = resource; break; }
            }
            const std::uint32_t index = dumped.fetch_add(1, std::memory_order_relaxed);
            const std::uint32_t bytes = std::min<std::uint32_t>(4u * 1024u * 1024u, 4u * 1024u * 1024u);
            if (const std::uint8_t* base_ptr = memory->TranslateVirtual<const std::uint8_t*>(word(0x20));
                base_ptr != nullptr) {
              const std::string path = directory + "/tex-" + std::to_string(index) + "-" +
                                       std::to_string(resource) + ".bin";
              if (std::FILE* out = std::fopen(path.c_str(), "wb"); out != nullptr) {
                std::fwrite(base_ptr, 1, bytes, out);
                std::fclose(out);
                REXLOG_INFO("bind: dumped {} (4 MiB from {:08X})", path, word(0x20));
              }
            }
          }
        }
      }
    }
  }
}
REX_HOOK_RAW(sub_823B33A0) {
  {
    auto* runtime = rex::Runtime::instance();
    auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
    thps::ui_constants::Probe(memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  }
  // Measurement (native_scene_probe): every constant upload, by start register, in the order stream.
  if (REXCVAR_GET(native_scene_probe)) thps::native_scene_draw::NoteConstantUpload(ctx.r4.u32, ctx.r6.u32, ctx.r5.u32);
  REX_FUNC_PROLOGUE();
  thps::native_draw_queue::NoteConstants(ctx);
  __imp__sub_823B33A0(ctx, base);
}
// The render-target binder.
//
// `sub_823B9440(device, index, surface)` computes `r6 = ((index + 3042) << 2)` and stores `surface` at
// `device + r6` - so **`3042 * 4 = 12168` is RT0** and `+12168 + index*4` are the rest. That is the writer for the slot
// `sub_823BB010` reads, reached through an indexed base rather than a literal offset, which is why a static store scan
// for `+12168` found nothing.
//
// What matters for fault B is therefore whether this is ever called with index 0 and a **null** surface: the present
// path then falls back to the depth slot, and a null depth target faults at `*(0+36)`.
REXCVAR_DEFINE_BOOL(native_target_bind_trace, false, "Native",
                    "Measurement: log every distinct (index, surface) render target the title binds, first sight and every 4096 binds, with its caller - how the pedestrian inset's own "
                    "target is named (the native scene path takes RT0 only).");

REX_HOOK_RAW(sub_823B9440) {
  REX_FUNC_PROLOGUE();
  thps::native_draw_queue::NoteTarget(ctx);
  {
    // Bounded on its own rather than gated on a cvar: the cvar lives in another translation unit and a declared-only
    // copy would read its default, which already made one probe silently inert.
    static std::atomic<std::uint32_t> logged{0};
    const std::uint32_t index = ctx.r4.u32;
    const std::uint32_t surface = ctx.r5.u32;
    if (index == 0u && surface != 0u) thps::native_rt_census::Current().binds.fetch_add(1, std::memory_order_relaxed);
    static std::atomic<std::uint32_t> nulls{0};
    if (surface == 0) {
      const std::uint32_t n = nulls.fetch_add(1, std::memory_order_relaxed) + 1;
      if (n <= 16) {
        REXLOG_INFO("target bind NULL: device={:08X} index={} surface=00000000 caller={:08X} thread={:08X}",
                    ctx.r3.u32, index, ctx.lr,
                    static_cast<std::uint32_t>(rex::thread::current_thread_id()));
      }
    } else if (logged.fetch_add(1, std::memory_order_relaxed) < 6) {
      REXLOG_INFO("target bind: device={:08X} index={} surface={:08X} caller={:08X}", ctx.r3.u32, index,
                  surface, ctx.lr);
    }
    // native_target_bind_trace: every distinct (index, surface) the title binds, when it is first bound and then every 4096 binds, with its caller. This is how the pedestrian
    // inset's own render target is named: the native scene path takes RT0 only, so a second view is invisible to it, but not to this.
    if (REXCVAR_GET(native_target_bind_trace)) {
      static std::mutex trace_mutex;
      static std::map<std::pair<std::uint32_t, std::uint32_t>, std::pair<std::uint64_t, std::uint32_t>> trace_seen;   // (count, first caller)
      const auto key = std::make_pair(index, surface);
      bool first = false;
      std::uint64_t count = 0;
      {
        std::lock_guard lock(trace_mutex);
        auto& entry = trace_seen[key];
        if (entry.first == 0) {
          entry.second = ctx.lr;
          first = true;
        }
        count = ++entry.first;
      }
      if (first || count % 4096 == 0)
        REXLOG_INFO("target bind trace: index={} surface={:08X} caller={:08X} binds={}", index, surface, first ? ctx.lr : 0u, count);
    }
  }
  __imp__sub_823B9440(ctx, base);
}
// The device binding, and the lock that keeps an interrupt out of the middle of it.
//
// `sub_823B9770(owner, device)` stores `device` into `owner+12184` unconditionally and treats a zero device as
// "no device bound". That word is what `sub_823BB010` later dereferences as `*(device+36)`, so a delivery in
// flight across an unbind faults on `+0x24`. The guest's own order is right on hardware, where an interrupt and a
// teardown do not overlap; what is missing natively is that mutual exclusion, so this hook holds the shared mutex
// across the store and publishes the bound state for the delivery loop.
REX_HOOK_RAW(sub_823B9770) {
  REX_FUNC_PROLOGUE();
  thps::native_draw_queue::NoteDepthTarget(ctx);
  const std::uint32_t owner = ctx.r3.u32;
  const std::uint32_t device = ctx.r4.u32;
  {
    std::unique_lock bind_lock(thps::device_bind::Mutex());
    __imp__sub_823B9770(ctx, base);
    thps::device_bind::Bound().store(device, std::memory_order_release);
  }
  // Every *clear* is logged, uncapped: a zero device is what makes `sub_823BB010` dereference null, so who clears it
  // and from which thread is the whole question. Re-binds of the same device are the common case and stay capped.
  if (device == 0) {
    static std::atomic<std::uint32_t> clears{0};
    const std::uint32_t n = clears.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 64) {
      REXLOG_INFO("device bind CLEARED: owner={:08X} caller={:08X} thread={:08X} count={}", owner, ctx.lr,
                  static_cast<std::uint32_t>(rex::thread::current_thread_id()), n);
    }
  } else {
    static std::atomic<std::uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 6) {
      REXLOG_INFO("device bind: owner={:08X} device={:08X} caller={:08X} thread={:08X}", owner, device, ctx.lr,
                  static_cast<std::uint32_t>(rex::thread::current_thread_id()));
    }
  }
}
REX_HOOK_RAW(sub_82356820) {
  REX_FUNC_PROLOGUE();
  thps::native_draw_queue::NoteMaterialDispatchCandidate(ctx, base);
  __imp__sub_82356820(ctx, base);
}
THPS_D3D_CENSUS_HOOK(sub_8235A0F8, kSub8235A0F8)
// sub_8235A8F8 (the walk's item test) is hooked in flight_hooks.h: the census call it made, and the fault B check.
THPS_D3D_CENSUS_HOOK(sub_82358D50, kSub82358D50)

// The flight recorder keeps the consumer's phases and the job waits; the other scopes are per-pass helpers that would only dilute it.
// THPS_RENDER_SCOPE_HOOK_CALL: the scope around a native replacement instead of the title's body.
#define THPS_RENDER_SCOPE_HOOK(addr, slot) THPS_RENDER_SCOPE_HOOK_CALL(addr, slot, __imp__##addr)
#define THPS_RENDER_SCOPE_HOOK_CALL(addr, slot, body)                          \
  REX_HOOK_RAW(addr) {                                                         \
    REX_FUNC_PROLOGUE();                                                       \
    constexpr bool kFlightSlot =                                               \
        thps::d3d_census::slot == thps::d3d_census::kSub8234E680 ||            \
        thps::d3d_census::slot == thps::d3d_census::kSub821E6928 ||            \
        thps::d3d_census::slot == thps::d3d_census::kSub8235AF68 ||            \
        thps::d3d_census::slot == thps::d3d_census::kSub8235B378 ||            \
        thps::d3d_census::slot == thps::d3d_census::kSub8235BB88;              \
    thps::flight::SlotScope flight_scope(kFlightSlot, thps::d3d_census::slot,  \
                                         ctx.r3.u32,                           \
                                         static_cast<uint32_t>(ctx.lr));       \
    thps::d3d_census::ScopeGuard scope(thps::d3d_census::slot);                \
    if (thps::d3d_census::Enabled()) {                                         \
      const uint64_t call_index =                                              \
          thps::d3d_census::Note(thps::d3d_census::slot);                      \
      thps::d3d_census::NoteArgs(thps::d3d_census::slot, call_index, ctx,      \
                                 base);                                        \
    }                                                                          \
    thps::d3d_census::RenderGateProbe<thps::d3d_census::slot>(ctx, base);      \
    body(ctx, base);                                                           \
  }
// The job-group wait, natively with guest_job_wait_block (title_replacement_hooks.cpp); otherwise the title's.
void ThpsP8JobGroupWait(PPCContext& ctx, uint8_t* base);

THPS_RENDER_SCOPE_HOOK(sub_8235AF68, kSub8235AF68)
THPS_RENDER_SCOPE_HOOK(sub_8235B378, kSub8235B378)
// `sub_8235BB88` is the one address two option sets both hook: the render workload's
// dual-colour branch flag (`guest_render_workload.h`, THPS_UI_GEOMETRY_DIAGNOSTICS) and this
// scope census. In `main.cpp`, which sees both headers, defining both is a redefinition
// error. The workload hook notes this scope instead, so both options can be on together.
#if !defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
THPS_RENDER_SCOPE_HOOK(sub_8235BB88, kSub8235BB88)
#endif
THPS_RENDER_SCOPE_HOOK(sub_8234E680, kSub8234E680)
THPS_RENDER_SCOPE_HOOK(sub_8234EA58, kSub8234EA58)
THPS_RENDER_SCOPE_HOOK_CALL(sub_821E6928, kSub821E6928, ThpsP8JobGroupWait)
// The job's pass: target_race_probe.h checks the job's target first (native_target_race_probe).
void ThpsP8JobPass(PPCContext& ctx, uint8_t* base);
THPS_RENDER_SCOPE_HOOK_CALL(sub_8234AE60, kSub8234AE60, ThpsP8JobPass)
THPS_RENDER_SCOPE_HOOK(sub_8236FA38, kSub8236FA38)
THPS_RENDER_SCOPE_HOOK(sub_823B7548, kSub823B7548)
THPS_RENDER_SCOPE_HOOK(sub_82329308, kSub82329308)
THPS_RENDER_SCOPE_HOOK(sub_82374BA8, kSub82374BA8)
THPS_RENDER_SCOPE_HOOK(sub_82330E40, kSub82330E40)
THPS_RENDER_SCOPE_HOOK(sub_8235A348, kSub8235A348)
THPS_RENDER_SCOPE_HOOK(sub_8236DC90, kSub8236DC90)
THPS_RENDER_SCOPE_HOOK(sub_8236E2B8, kSub8236E2B8)
THPS_RENDER_SCOPE_HOOK(sub_8222C0E0, kSub8222C0E0)

#undef THPS_D3D_CENSUS_HOOK
#undef THPS_RENDER_SCOPE_HOOK
#undef THPS_RENDER_SCOPE_HOOK_CALL

#endif // !__APPLE__

#endif // !__APPLE__
