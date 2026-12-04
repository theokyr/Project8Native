// The title's current shader objects, recorded where its own setters set them: SetVertexShader (sub_823B39B8) and SetPixelShader
// (sub_823B36F8), in guest_d3d_census_hooks.h. The draw entry points live in other translation units, so the record is header-only
// and atomic. The census reads it now; the native draw builder reads the same record when it is written.
#ifndef THPS_GUEST_D3D_STATE_H_
#define THPS_GUEST_D3D_STATE_H_

#include <atomic>
#include <cstdint>

namespace thps::guest_d3d_state {

struct Shaders {
  std::atomic<std::uint32_t> vertex{0};  // the vertex shader object the title set last (SetVertexShader r4)
  std::atomic<std::uint32_t> pixel{0};   // the pixel shader object the title set last (SetPixelShader r4)
};

inline Shaders& State() {
  static Shaders shaders;
  return shaders;
}

}  // namespace thps::guest_d3d_state

#endif  // THPS_GUEST_D3D_STATE_H_
