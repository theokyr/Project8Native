#pragma once

#if !defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
#error "Retail UI GPU state probing is diagnostic-only"
#endif

#include "retail_ui_gpu_sample_budget.h"
#include "retail_ui_gpu_payload_log.h"
#include <bit>
#include <cstdint>
#include <rex/cvar.h>
#include <rex/graphics/native_guest_output.h>
#include <rex/logging.h>

// This header is shared by the app and CPU capture bridge: one registration,
// one storage object, and one budget across translation units.
inline bool& FLAGS_retail_ui_gpu_state_probe_storage_() {
  static bool value = false;
  return value;
}
inline auto retail_ui_gpu_state_probe_registration = ::rex::cvar::FlagRegistrar({
    "retail_ui_gpu_state_probe", ::rex::cvar::FlagType::Boolean, "Guest",
    "Diagnostic only: bounded read-only draw-time UI vertex constants and raster state",
    [](std::string_view value) {
      FLAGS_retail_ui_gpu_state_probe_storage_() =
          ::rex::string::from_string<bool>(value, false);
      return true;
    },
    []() { return FLAGS_retail_ui_gpu_state_probe_storage_() ? "true" : "false"; },
    [](std::string_view) {}, ::rex::cvar::Lifecycle::kInitOnly, {}, "false", false});

inline bool& FLAGS_retail_ui_gpu_payload_required_storage_() {
  static bool value = false;
  return value;
}
inline auto retail_ui_gpu_payload_required_registration = ::rex::cvar::FlagRegistrar({
    "retail_ui_gpu_payload_required", ::rex::cvar::FlagType::Boolean, "Guest",
    "Diagnostic only: reserve UI sample quota for naturally fresh staged payloads",
    [](std::string_view value) {
      FLAGS_retail_ui_gpu_payload_required_storage_() =
          ::rex::string::from_string<bool>(value, false);
      return true;
    },
    []() { return FLAGS_retail_ui_gpu_payload_required_storage_() ? "true" : "false"; },
    [](std::string_view) {}, ::rex::cvar::Lifecycle::kInitOnly, {}, "false", false});

namespace thps8::retail_ui {
namespace gpu_state_detail {
inline GpuSampleBudget budget;
// Only the command-processor callback accesses these, never the CPU arm path.
inline uint32_t last_payload_miss[2]{};
inline uint32_t Bits(float value) noexcept { return std::bit_cast<uint32_t>(value); }
}  // namespace gpu_state_detail

// An arm is a temporal sampling window, NOT a command, vertex, widget or frame
// ownership join. A newer arm replaces any unconsumed older budget.
inline void ArmGpuStateCapture(uint32_t sequence) noexcept {
  if (REXCVAR_GET(retail_ui_gpu_state_probe)) gpu_state_detail::budget.Arm(sequence);
}

inline bool RetailUiGpuStateProbe(
    const rex::graphics::NativeGuestOutputProbeContext& context, void*) noexcept {
  uint32_t sample = 0, observation = 0;
  try {
    if (!REXCVAR_GET(retail_ui_gpu_state_probe) || !context.current_draw_valid ||
        context.current_primitive_type != 13 ||
        (context.current_vertex_ucode_hash != 0xDD3D2FB34BD5D585ull &&
         context.current_vertex_ucode_hash != 0x8AD8A17EC2D63185ull)) return false;
    const uint32_t family = context.current_vertex_ucode_hash == 0xDD3D2FB34BD5D585ull ? 0 : 1;
    if (REXCVAR_GET(retail_ui_gpu_payload_required)) {
      const uint32_t pending = gpu_state_detail::budget.PendingObservation(family);
      if (!pending) return false;
      bool fresh = false;
      const char* miss_status = "sdk_api_unavailable";
#if defined(REX_NATIVE_GUEST_VERTEX_PAYLOAD_VERSION) && REX_NATIVE_GUEST_VERTEX_PAYLOAD_VERSION >= 1
      rex::graphics::NativeGuestVertexPayload payload{};
      miss_status = "no_fresh_payload";
      try {
        fresh = context.read_current_vertex_payload &&
            context.read_current_vertex_payload(context.command_context, &payload);
      } catch (...) {
        // Preserve both quota and bounded miss logging on a query exception.
      }
#endif
      if (!fresh) {
        if (gpu_state_detail::last_payload_miss[family] != pending) {
          gpu_state_detail::last_payload_miss[family] = pending;
          REXLOG_INFO("retail-ui-upload-search: observation={} family={} status={}",
              pending, family, miss_status);
        }
        return false;
      }
    }
    const auto admission = gpu_state_detail::budget.Take(family);
    observation = admission.observation;
    sample = admission.sample;
    if (!sample) return false;
    const auto& geometry = context.current_geometry;
    REXLOG_INFO("retail-ui-gpu-draw: sample={} observation={} frame={} backend={} "
        "vs={:016X} ps={:016X} primitive={} count={} indexed={} index_element_size={} "
        "reset_scan_valid={} reset_used={} ffff_used={} index_base={:08X} index_bytes={} "
        "bindings={} guest_output=({},{}) display=({},{}) contract=temporal_sample_not_widget_join",
        sample, observation, context.current_frame, uint32_t(context.backend),
        context.current_vertex_ucode_hash, context.current_pixel_ucode_hash,
        context.current_primitive_type, context.current_index_count, context.current_indexed,
        context.current_index_element_size, context.current_primitive_reset_scan_valid,
        context.current_primitive_reset_used, context.current_ffff_vertex_index_used,
        geometry.index_guest_base, geometry.index_size_bytes, geometry.vertex_binding_count,
        context.guest_output_width, context.guest_output_height,
        context.display_width, context.display_height);
    for (uint32_t i = 0; i < 4; ++i)
      REXLOG_INFO("retail-ui-gpu-binding: sample={} slot={} fetch={} base={:08X} bytes={}",
          sample, i, geometry.vertex_fetch_constants[i], geometry.vertex_guest_bases[i],
          geometry.vertex_size_bytes[i]);
#if defined(REX_NATIVE_GUEST_VERTEX_STATE_VERSION) && REX_NATIVE_GUEST_VERTEX_STATE_VERSION >= 1
    rex::graphics::NativeGuestVertexState state{};
    constexpr uint32_t indices[] = {154, 255};
    const bool valid = context.read_current_vertex_state &&
        context.read_current_vertex_state(context.command_context, indices, 2, &state);
    if (!valid || state.constant_count != 2 || state.constant_used_mask != 3 ||
        state.constant_indices[0] != 154 ||
        state.constant_indices[1] != 255) {
      REXLOG_INFO("retail-ui-gpu-state: sample={} status=unavailable query_valid={} "
          "constant_count={} constant_used_mask={:08X}", sample, valid,
          state.constant_count, state.constant_used_mask);
      return false;
    }
    REXLOG_INFO("retail-ui-gpu-state: sample={} status=complete sq_vs_const={:08X} "
        "constant_count={} constant_used_mask={:08X} "
        "vte={:08X} clip={:08X} vtx={:08X} sc_mode={:08X} window_offset={:08X} "
        "half_pixel={} resolution_scale=({},{}) scissor_offset=({},{}) scissor_extent=({},{})",
        sample, state.sq_vs_const, state.constant_count, state.constant_used_mask,
        state.pa_cl_vte_cntl, state.pa_cl_clip_cntl,
        state.pa_su_vtx_cntl, state.pa_su_sc_mode_cntl, state.pa_sc_window_offset,
        state.half_pixel_offset, state.resolution_scale[0], state.resolution_scale[1],
        state.scissor_offset[0], state.scissor_offset[1],
        state.scissor_extent[0], state.scissor_extent[1]);
    for (uint32_t i = 0; i < 2; ++i)
      REXLOG_INFO("retail-ui-gpu-constant: sample={} index={} bits=({:08X},{:08X},{:08X},{:08X})",
          sample, state.constant_indices[i], state.constant_bits[i][0],
          state.constant_bits[i][1], state.constant_bits[i][2], state.constant_bits[i][3]);
    REXLOG_INFO("retail-ui-gpu-viewport: sample={} guest_bits=({:08X},{:08X},{:08X},{:08X},{:08X},{:08X}) "
        "host_offset=({},{}) host_extent=({},{}) host_z_bits=({:08X},{:08X}) "
        "ndc_scale_bits=({:08X},{:08X},{:08X}) ndc_offset_bits=({:08X},{:08X},{:08X})",
        sample, state.guest_viewport_bits[0], state.guest_viewport_bits[1],
        state.guest_viewport_bits[2], state.guest_viewport_bits[3],
        state.guest_viewport_bits[4], state.guest_viewport_bits[5],
        state.host_viewport_offset[0], state.host_viewport_offset[1],
        state.host_viewport_extent[0], state.host_viewport_extent[1],
        gpu_state_detail::Bits(state.host_z_min), gpu_state_detail::Bits(state.host_z_max),
        gpu_state_detail::Bits(state.ndc_scale[0]), gpu_state_detail::Bits(state.ndc_scale[1]),
        gpu_state_detail::Bits(state.ndc_scale[2]), gpu_state_detail::Bits(state.ndc_offset[0]),
        gpu_state_detail::Bits(state.ndc_offset[1]), gpu_state_detail::Bits(state.ndc_offset[2]));
    REXLOG_INFO("retail-ui-gpu-dynamic: sample={} viewport_bits=({:08X},{:08X},{:08X},{:08X},{:08X},{:08X}) "
        "scissor_offset=({},{}) scissor_extent=({},{})",
        sample, gpu_state_detail::Bits(state.dynamic_viewport[0]),
        gpu_state_detail::Bits(state.dynamic_viewport[1]),
        gpu_state_detail::Bits(state.dynamic_viewport[2]),
        gpu_state_detail::Bits(state.dynamic_viewport[3]),
        gpu_state_detail::Bits(state.dynamic_viewport[4]),
        gpu_state_detail::Bits(state.dynamic_viewport[5]),
        state.dynamic_scissor_offset[0], state.dynamic_scissor_offset[1],
        state.dynamic_scissor_extent[0], state.dynamic_scissor_extent[1]);
    REXLOG_INFO("retail-ui-gpu-route: sample={} host_primitive={} host_vs_type={} "
        "processed_index_buffer_type={} vgt_indx_offset={:08X} vgt_min_vtx_indx={:08X} "
        "vgt_max_vtx_indx={:08X} vertex_fetch_count={} captured_vertex_fetch_count={}",
        sample, state.host_primitive_type, state.host_vertex_shader_type,
        state.processed_index_buffer_type, state.vgt_indx_offset, state.vgt_min_vtx_indx,
        state.vgt_max_vtx_indx, state.vertex_fetch_count, state.captured_vertex_fetch_count);
    for (uint32_t i = 0; i < state.captured_vertex_fetch_count && i < 4; ++i)
      REXLOG_INFO("retail-ui-gpu-fetch: sample={} slot={} index={} words=({:08X},{:08X})",
          sample, i, state.vertex_fetch_indices[i], state.vertex_fetch_words[i][0],
          state.vertex_fetch_words[i][1]);
    REXLOG_INFO("retail-ui-gpu-target: sample={} path={} surface={:08X} "
        "color=({:08X},{:08X},{:08X},{:08X}) depth={:08X} colorcontrol={:08X} "
        "depthcontrol={:08X} color_mask={:08X}",
        sample, state.render_target_path, state.rb_surface_info,
        state.rb_color_info[0], state.rb_color_info[1], state.rb_color_info[2],
        state.rb_color_info[3], state.rb_depth_info, state.rb_colorcontrol,
        state.rb_depthcontrol, state.rb_color_mask);
    LogGpuVertexPayload(context, sample);
#else
    REXLOG_INFO("retail-ui-gpu-state: sample={} status=sdk_api_unavailable", sample);
#endif
  } catch (...) {
    try {
      REXLOG_INFO("retail-ui-gpu-state: sample={} observation={} status=exception", sample, observation);
    } catch (...) {}
  }
  // True can suppress a backend draw: never return it, including on failures.
  return false;
}

}  // namespace thps8::retail_ui
