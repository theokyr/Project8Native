// The title's projection follows the display's shape (native_aspect=fill).
//
// The title renders its scene into a 1040x584 target and builds every view's projection for a 16:9 screen; the native presenter draws
// that target at the presentation surface's size, so on any other shape (the Deck's 1280x800 panel, a 16:10 or 21:9 desktop window)
// the 3D image was stretched: 11% taller than it should be on the Deck. recomp/facts/display-aspect-2026-11-21.md.
//
// Where the title takes the shape (decomp, retail bytes):
//   sub_82323EC0  viewport aspect: rect width / rect height (viewport +16 / +20). Its six callers are the view's projection
//                 (sub_82368EB8 via sub_82329D88: width = 2 near tan(hfov/2), height = width / aspect), the view frustum the culling uses
//                 (sub_8234AE60 -> sub_82369B38(fov, aspect)), and sub_8234B210 / sub_8236CEF0, which read both again.
//   sub_822EFC88  the camera's effective horizontal FOV in degrees (camera +196, after zoom and the global FOV scale); the same four
//                 render callers and nobody else.
//   viewport rect  +16/+20 are pixels: 1040x584 for the frame (RT0), 520x292 for the pedestrian inset, 1024x1024 / 512x512 for the
//                 shadow cascades (which keep their aspect).
// The title holds the horizontal FOV and derives the vertical one from the aspect. So for a surface narrower than 16:9 (16:10) the
// corrected aspect alone shows more above and below with the same horizontal view (vert+); for a wider one (21:9) the horizontal FOV is
// widened by the same factor so the vertical view stays the 16:9 one (hor+). Projection and frustum read the same two values, so the
// title culls for the view it draws (no objects missing at the new edges).
//
// The UI keeps the title's 1040x584 layout and is stretched with the frame, as before. Inert unless the native path presents and
// native_aspect=fill; each hook then costs one atomic load on calls made a few times a frame.

#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "native_presenter_lifetime.h"

namespace thps::display_aspect {

// The title's frame target (RT0) is 1040x584 and a full-screen viewport's rect is that size, so sub_82323EC0 returns 1040/584 for it.
inline constexpr double kFrameAspect = 1040.0 / 584.0;

// The factor a frame-shaped viewport's aspect is multiplied by: the surface's aspect over the frame's, so the 1040x584 frame drawn at the
// surface's size has square pixels. 1 when off, before a surface exists, and for a 16:9 surface (within 0.5%): a 16:9 window draws the
// frame exactly as before (the 0.17% between 1040x584 and 16:9 is the title's own, on a 360 too).
inline double Factor() {
  const double surface = thps::native_presenter::FillSurfaceAspect();
  if (surface <= 0.0 || std::fabs(surface / (16.0 / 9.0) - 1.0) < 0.005) return 1.0;
  return surface / kFrameAspect;
}

// Viewports of another shape (the shadow cascades' 1024x1024 and 512x512) are drawn into their own targets and never stretched with the
// frame: they keep the title's aspect. The pedestrian inset (520x292) is composited through the UI, which is stretched with the frame,
// so it is corrected like the main view.
inline bool FrameShaped(float w, float h) {
  return w > 0.f && h > 0.f && std::fabs(double(w) / double(h) / kFrameAspect - 1.0) < 0.01;
}

// The cameras of the frame-shaped viewports corrected recently (viewport +36 holds the camera reference, sub_82323F18). sub_822EFC88
// widens the FOV for those only, so a shadow cascade's camera keeps its own.
inline std::array<std::atomic<std::uint32_t>, 8> g_frame_cameras{};
inline std::atomic<std::uint32_t> g_frame_camera_next{0};
inline void NoteFrameCamera(std::uint32_t camera) {
  if (camera == 0) return;
  for (const auto& slot : g_frame_cameras)
    if (slot.load(std::memory_order_relaxed) == camera) return;
  g_frame_cameras[g_frame_camera_next.fetch_add(1, std::memory_order_relaxed) % g_frame_cameras.size()].store(camera,
                                                                                                           std::memory_order_relaxed);
}
inline bool IsFrameCamera(std::uint32_t camera) {
  for (const auto& slot : g_frame_cameras)
    if (camera != 0 && slot.load(std::memory_order_relaxed) == camera) return true;
  return false;
}

inline void LogOnce(std::uint32_t viewport, std::uint32_t camera, float rect_w, float rect_h, double title, double now) {
  static std::atomic<std::uint32_t> logged{0};
  static std::atomic<std::uint32_t> last_viewport{0};
  if (last_viewport.exchange(viewport, std::memory_order_relaxed) == viewport) return;
  if (logged.fetch_add(1, std::memory_order_relaxed) >= 24) return;
  REXLOG_INFO("native aspect: viewport {:08X} camera {:08X} rect {}x{} aspect {:.4f} -> {:.4f}", viewport, camera, rect_w, rect_h, title,
              now);
}

inline void LogFovOnce(std::uint32_t camera, double fov, double widened) {
  static std::atomic<std::uint32_t> logged{0};
  static std::atomic<std::uint32_t> last_camera{0};
  if (last_camera.exchange(camera, std::memory_order_relaxed) == camera) return;
  if (logged.fetch_add(1, std::memory_order_relaxed) >= 16) return;
  REXLOG_INFO("native aspect: camera {:08X} hfov {:.2f} -> {:.2f}", camera, fov, widened);
}

}  // namespace thps::display_aspect

#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them
REX_HOOK_RAW(sub_82323EC0) {
  REX_FUNC_PROLOGUE();
  __imp__sub_82323EC0(ctx, base);
  if (!thps::native_presenter::AspectFillActive()) return;
  const double k = thps::display_aspect::Factor();
  if (k == 1.0) return;
  float w = 0.f, h = 0.f;
  const std::uint32_t wb = REX_LOAD_U32(ctx.r3.u32 + 16), hb = REX_LOAD_U32(ctx.r3.u32 + 20);
  std::memcpy(&w, &wb, sizeof w);
  std::memcpy(&h, &hb, sizeof h);
  const std::uint32_t camera = REX_LOAD_U32(ctx.r3.u32 + 36);
  const double title = ctx.f1.f64;
  if (!thps::display_aspect::FrameShaped(w, h)) {
    thps::display_aspect::LogOnce(ctx.r3.u32, camera, w, h, title, title);
    return;
  }
  ctx.f1.f64 = double(float(title * k));
  if (k > 1.0) thps::display_aspect::NoteFrameCamera(camera);
  thps::display_aspect::LogOnce(ctx.r3.u32, camera, w, h, title, ctx.f1.f64);
}

REX_HOOK_RAW(sub_822EFC88) {
  REX_FUNC_PROLOGUE();
  const std::uint32_t camera = ctx.r3.u32;
  __imp__sub_822EFC88(ctx, base);
  if (!thps::native_presenter::AspectFillActive()) return;
  const double k = thps::display_aspect::Factor();
  if (k <= 1.0) return;   // narrower than the frame: the aspect alone opens the view vertically
  if (!thps::display_aspect::IsFrameCamera(camera)) return;
  constexpr double kHalfDegree = 3.14159265358979323846 / 360.0;
  const double fov = ctx.f1.f64;
  if (!(fov > 0.0 && fov < 179.0)) return;
  const double widened = std::fmin(std::atan(std::tan(fov * kHalfDegree) * k) / kHalfDegree, 170.0);
  ctx.f1.f64 = double(float(widened));
  thps::display_aspect::LogFovOnce(camera, fov, widened);
}
#endif
