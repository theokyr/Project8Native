// The in-level cutscene clock, measured (owner rc8 pass 2026-11-21: "some cutscenes like Rodney Mullen played very sped up ... video
// running faster than audio"). recomp/facts/cutscene-speed-2026-11-22.md.
//
// sub_822C9798 (decomp bulk/cutscene_advance_time_822c9798.cpp) runs once a frame while a streamed cutscene (DATA/COMPRESSED/CUTSCENES
// c_*_cam0 / c_*_main) plays and sets its clock:
//   output_cutscene_video   time = frame / 30
//   fixed_step (+21584)     time += step_scale (+21580) / 60 per call
//   otherwise               time = (vblank counter 0x82970A08 - paused (+21624) - start (+21616)) / data_826E6D20 (60)
// cutscene_clock_probe logs, per cutscene, which of the three it is on and how its time advances against the wall clock and the
// guest vblank counter, so "fast" is a number. Off: the hook is one atomic load before the guest body.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(cutscene_clock_probe, false, "Guest",
                    "Measurement: log the in-level cutscene clock (sub_822C9798) once a second of wall time: its mode (timer / fixed step / "
                    "frame), the cutscene time, the guest vblank counter and the wall clock since the cutscene began "
                    "(recomp/facts/cutscene-speed-2026-11-22.md).");

namespace thps::cutscene_clock {
inline float LoadF32(std::uint8_t* base, std::uint32_t address) {
  const std::uint32_t bits = REX_LOAD_U32(address);
  float value;
  std::memcpy(&value, &bits, sizeof value);
  return value;
}
}  // namespace thps::cutscene_clock

#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them
REX_HOOK_RAW(sub_822C9798) {
  REX_FUNC_PROLOGUE();
  const std::uint32_t self = ctx.r3.u32;
  __imp__sub_822C9798(ctx, base);
  if (!REXCVAR_GET(cutscene_clock_probe)) return;
  using clock = std::chrono::steady_clock;
  namespace cc = thps::cutscene_clock;
  static std::uint32_t last_self = 0;
  static std::uint64_t last_start = ~0ull;
  static clock::time_point began, last_log;
  static std::uint64_t vblank0 = 0, calls = 0;
  static float time0 = 0.f;
  static bool ended = false;
  const std::uint64_t start = REX_LOAD_U64(self + 21616u);
  const std::uint64_t vblank = REX_LOAD_U64(0x82970A08u);
  const float time = cc::LoadF32(base, self + 21592u), frame_time = cc::LoadF32(base, self + 21596u);
  const float end = cc::LoadF32(base, self + 21576u), step = cc::LoadF32(base, self + 21580u);
  const unsigned fixed = REX_LOAD_U8(self + 21584u), stalled = REX_LOAD_U8(self + 21640u);
  const std::uint64_t paused = REX_LOAD_U64(self + 21624u);
  const std::uint32_t frame = REX_LOAD_U32(self + 22008u), rate = REX_LOAD_U32(0x826E6D20u);
  const auto now = clock::now();
  ++calls;
  const bool fresh = self != last_self || (start != last_start && !fixed && calls > 1 && time < 0.5f);
  if (fresh) {
    last_self = self;
    began = last_log = now;
    vblank0 = vblank;
    time0 = time;
    calls = 1;
    ended = false;
  }
  last_start = start;
  const double wall = std::chrono::duration<double>(now - began).count();
  const bool at_end = !ended && end > 0.f && time >= end;
  if (fresh || at_end || now - last_log >= std::chrono::seconds(1)) {
    last_log = now;
    if (at_end) ended = true;
    REXLOG_INFO("cutscene clock: {} self={:08X} mode={} time={:.3f} shown={:.3f} end={:.3f} wall={:.3f} dtime/dwall={:.3f} "
                "vblank={} (+{}, {:.1f}/s) calls={} ({:.1f}/s) step={:.3f} rate={} start={} paused={} frame={} stalled={}",
                fresh ? "begin" : (at_end ? "end" : "tick"), self, fixed ? "fixed" : "timer", time, frame_time, end, wall,
                wall > 0.0 ? double(time - time0) / wall : 0.0, vblank, vblank - vblank0, wall > 0.0 ? double(vblank - vblank0) / wall : 0.0,
                calls, wall > 0.0 ? double(calls) / wall : 0.0, step, rate, start, paused, frame, stalled);
  }
}
#endif
