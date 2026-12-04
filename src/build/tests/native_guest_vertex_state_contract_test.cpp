#include <rex/graphics/native_guest_output.h>

#if defined(REX_NATIVE_GUEST_VERTEX_STATE_VERSION) && REX_NATIVE_GUEST_VERTEX_STATE_VERSION >= 1

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
using namespace rex::graphics;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "native_guest_vertex_state_contract_test: " << message << '\n';
    std::exit(1);
  }
}

template <typename T, size_t N>
void CheckZero(const T (&values)[N]) {
  for (const auto value : values) Check(value == T{}, "default array is zero");
}

void Requests() {
  constexpr std::array<uint32_t, 2> maps{0, 0x000ff000};
  constexpr uint32_t maximum = std::numeric_limits<uint32_t>::max();
  for (const uint32_t map : maps) {
    std::array<uint32_t, 8> indices{0, 154, 255, 154, 0, 255, 1, 254};
    for (uint32_t count = 0; count <= indices.size(); ++count) {
      Check(NativeGuestVertexConstantRequestValid(map, indices.data(), count),
            "all bounded request counts accepted");
      Check(NativeGuestVertexConstantRequestValid(map, nullptr, count) == (count == 0),
            "null indices allowed only for raster-only request");
    }
    // Every address in the fixed VS bank is independently eligible.
    for (uint32_t index = 0; index < 256; ++index) {
      Check(NativeGuestVertexConstantRequestValid(map, &index, 1),
            "every fixed-bank constant index accepted");
    }
    for (const uint32_t invalid : {256u, maximum}) {
      for (size_t slot = 0; slot < indices.size(); ++slot) {
        auto bad = indices;
        bad[slot] = invalid;
        Check(!NativeGuestVertexConstantRequestValid(map, bad.data(), 8),
              "invalid index rejected in every requested slot");
        Check(NativeGuestVertexConstantRequestValid(map, bad.data(),
                                                   static_cast<uint32_t>(slot)),
              "unrequested suffix is not validated");
      }
    }
    for (const uint32_t count : {9u, maximum}) {
      Check(!NativeGuestVertexConstantRequestValid(map, nullptr, count),
            "excess capacity rejected without index access");
      Check(!NativeGuestVertexConstantRequestValid(map, indices.data(), count),
            "excess capacity rejected before reading beyond bounded array");
    }
  }
  // Both supported raw encodings are exact exceptions, not arbitrary
  // base/size combinations. Flipping any single bit must fail closed.
  const uint32_t index = 154;
  for (const uint32_t map : maps) {
    for (uint32_t bit = 0; bit < 32; ++bit) {
      const uint32_t changed = map ^ (uint32_t{1} << bit);
      Check(!NativeGuestVertexConstantRequestValid(changed, &index, 1),
            "changed mapping control rejected");
      Check(!NativeGuestVertexConstantRequestValid(changed, nullptr, 0),
            "unsupported mapping rejected even for raster-only request");
    }
  }
  for (const uint32_t map : {0x000fe000u, 0x00100000u, 0x000fefffu,
                              0x000ff001u, maximum}) {
    Check(!NativeGuestVertexConstantRequestValid(map, &index, 1),
          "nearby or combined unsupported base/size mapping rejected");
  }
}

void Defaults() {
  const NativeGuestOutputProbeContext context{};
  Check(context.read_current_vertex_state == nullptr,
        "draw-state query unavailable by default");
#if defined(REX_NATIVE_GUEST_SHADER_CONSTANTS_VERSION)
  Check(context.read_current_pixel_constants == nullptr,
        "pixel-constant query unavailable by default");
  const NativeGuestShaderConstants pixel{};
  Check(pixel.constant_count == 0 && pixel.constant_used_mask == 0,
        "default pixel constant state is zero");
  CheckZero(pixel.constant_indices);
  for (const auto& constant : pixel.constant_bits) CheckZero(constant);
#endif
  const NativeGuestVertexState state{};
  Check(state.sq_vs_const == 0 && state.constant_count == 0 &&
            state.constant_used_mask == 0 &&
            state.pa_cl_vte_cntl == 0 && state.pa_cl_clip_cntl == 0 &&
            state.pa_su_vtx_cntl == 0 && state.pa_su_sc_mode_cntl == 0 &&
            state.pa_sc_window_offset == 0 && !state.half_pixel_offset &&
            state.host_z_min == 0 && state.host_z_max == 0,
        "default scalar state is zero");
#if defined(REX_NATIVE_GUEST_VERTEX_STATE_VERSION) && REX_NATIVE_GUEST_VERTEX_STATE_VERSION >= 4
  Check(state.pa_su_poly_offset_front_scale_bits == 0 &&
            state.pa_su_poly_offset_front_offset_bits == 0 &&
            state.pa_su_poly_offset_back_scale_bits == 0 &&
            state.pa_su_poly_offset_back_offset_bits == 0,
        "default polygon-offset state is zero");
#endif
  Check(state.host_primitive_type == 0 && state.host_vertex_shader_type == 0 &&
            state.processed_index_buffer_type == 0 && state.vgt_indx_offset == 0 &&
            state.vgt_min_vtx_indx == 0 && state.vgt_max_vtx_indx == 0 &&
            state.vertex_fetch_count == 0 && state.captured_vertex_fetch_count == 0 &&
            state.render_target_path == 0 && state.rb_surface_info == 0 &&
            state.rb_depth_info == 0 && state.rb_colorcontrol == 0 &&
            state.rb_alpha_ref_bits == 0 &&
            state.rb_depthcontrol == 0 && state.rb_color_mask == 0,
        "default primitive, fetch, and render-target state is zero");
  CheckZero(state.constant_indices);
  for (const auto& constant : state.constant_bits) CheckZero(constant);
  CheckZero(state.guest_viewport_bits);
  CheckZero(state.resolution_scale);
  CheckZero(state.host_viewport_offset);
  CheckZero(state.host_viewport_extent);
  CheckZero(state.ndc_scale);
  CheckZero(state.ndc_offset);
  CheckZero(state.scissor_offset);
  CheckZero(state.scissor_extent);
  CheckZero(state.dynamic_viewport);
  CheckZero(state.dynamic_scissor_offset);
  CheckZero(state.dynamic_scissor_extent);
  CheckZero(state.vertex_fetch_indices);
  for (const auto& fetch : state.vertex_fetch_words) CheckZero(fetch);
  CheckZero(state.rb_color_info);
}
}  // namespace

int main() {
  Requests();
  Defaults();
  // This validates the public request contract and defaults only, not the
  // command-processor callback's state copying or any raster-space mapping.
  std::cout << "native_guest_vertex_state_contract_test: passed\n";
}
#else
int main() { return 77; }  // Explicitly skipped with the accepted older SDK.
#endif
