// The guest's own clear colour, published for the presented frame.
//
// Step 2 slice 1: the window should show the title's own clear per pass rather than the bringup covering triangle.
// The clear state is already recovered by the title-state bridge (`TitleClearInputs`), so this only carries the colour
// across translation units: the bridge publishes, the presenter reads.
//
// A static header rather than a cvar: a cvar defined in a header included twice collides on its FLAGS_..._storage_.
#ifndef THPS_GUEST_CLEAR_COLOR_H_
#define THPS_GUEST_CLEAR_COLOR_H_

#include <atomic>
#include <cstdint>

namespace thps::guest_clear {

// RGBA8 bytes packed as 0xRRGGBBAA.
inline std::atomic<std::uint32_t>& Color() {
  static std::atomic<std::uint32_t> color{0};
  return color;
}

inline std::atomic<bool>& Seen() {
  static std::atomic<bool> seen{false};
  return seen;
}

inline std::uint32_t ToByte(float v) {
  if (!(v > 0.f)) return 0u;
  if (v >= 1.f) return 255u;
  return static_cast<std::uint32_t>(v * 255.f + 0.5f);
}

inline void Publish(float r, float g, float b, float a) {
  Color().store((ToByte(r) << 24) | (ToByte(g) << 16) | (ToByte(b) << 8) | ToByte(a),
                std::memory_order_release);
  Seen().store(true, std::memory_order_release);
}

// The guest's clear colour arrives as a D3D ARGB dword from the packet builder that emits it, so this is the conversion
// the presenter needs: ARGB -> the packet clear's RGBA byte order.
inline void PublishArgb(std::uint32_t argb) {
  const std::uint32_t r = (argb >> 16) & 0xFFu, g = (argb >> 8) & 0xFFu, b = argb & 0xFFu, a = (argb >> 24) & 0xFFu;
  Color().store((r << 24) | (g << 16) | (b << 8) | a, std::memory_order_release);
  Seen().store(true, std::memory_order_release);
}

inline std::uint32_t Current() { return Color().load(std::memory_order_acquire); }
inline bool HasColor() { return Seen().load(std::memory_order_acquire); }

}  // namespace thps::guest_clear

#endif  // THPS_GUEST_CLEAR_COLOR_H_
