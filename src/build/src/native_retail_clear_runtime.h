#pragma once

#include <rex/graphics/native_guest_output.h>

// Older accepted SDKs can still build the independent C/D experiments.
#if defined(REX_NATIVE_GUEST_CURRENT_CLEAR_VERSION) && \
    REX_NATIVE_GUEST_CURRENT_CLEAR_VERSION >= 1

#include "native_retail_clear.h"
#include "native_retail_clear_counters.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(native_retail_clear_probe, false, "Guest",
    "Diagnostic only: observe the exact retail clear draw with bounded state "
    "and fresh staging evidence; requires gpu_vertex_payload_probe")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
#if defined(REX_NATIVE_GUEST_RETAINED_CLEAR_PAYLOAD_VERSION) && REX_NATIVE_GUEST_RETAINED_CLEAR_PAYLOAD_VERSION >= 1
REXCVAR_DEFINE_BOOL(native_retail_clear_retained_payload, false, "Guest",
    "Experimental: allow exact revalidated retained GPU staging proof after "
    "fresh clear payload miss; requires gpu_retained_clear_payload_probe")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
#endif
REXCVAR_DEFINE_BOOL(native_retail_clear_substitute, false, "Guest",
    "Experimental: substitute only exactly recognized retail clear draws in "
    "the existing SDK target cache; requires gpu_vertex_payload_probe")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::native_render {

// All state below belongs to the command-processor callback. No guest-memory
// reads, frame-delayed references, allocations, or readback are introduced.
struct RetailClearProbeBudget {
  std::array<uint32_t, 8> payload_results{};
  uint32_t initial = 0, recognized = 0, issued = 0, backend_rejected = 0;

  bool Take(uint32_t payload_result, bool candidate, bool success,
            bool attempted) noexcept {
    bool report = initial < 12;
    if (report) ++initial;
    if (payload_result < payload_results.size() &&
        payload_results[payload_result] < 4) {
      ++payload_results[payload_result];
      report = true;
    }
    if (candidate && recognized < 8) { ++recognized; report = true; }
    if (success && issued < 8) { ++issued; report = true; }
    if (attempted && !success && backend_rejected < 8) {
      ++backend_rejected;
      report = true;
    }
    return report;
  }
};

// Distinguish the expected rectangle-GS route from expansion/index variants,
// with a separate bank for non-1040x584 extents. Startup targets and rejected
// routes must not exhaust the observed full-target payload-reason evidence.
inline std::array<RetailClearProbeBudget, 8> retail_clear_probe_budgets;
inline RetailClearCounters retail_clear_counters;

inline void MaybePublishRetailClearCounters(uint64_t frame) {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point epoch = Clock::now();
  static Clock::time_point previous = epoch;
  static uint32_t publications = 0;
  if (publications >= 128) return;
  const auto now = Clock::now();
  if (now - previous < std::chrono::seconds(1)) return;
  previous = now;
  const auto& c = retail_clear_counters;
  const auto& p = c.payload_reasons;
  const auto& b = c.backend_reasons;
  const auto& r = c.retained_reasons;
  const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - epoch).count();
  REXLOG_INFO("native-retail-clear-cumulative: schema=2 publication={} elapsed_ms={} frame={} "
      "observed_rectangles={} state_available={} payload_available={} full_target_candidates={} "
      "fresh_full_target_candidates={} recognized={} attempts={} issued={} full_target_issued={} "
      "issued_percent_of_observed_full_target={:.3f} saturated={} "
      "fresh_payload_available={} retained_payload_available={} retained_full_target_candidates={} "
      "retained_issued={} retained_query_attempts={} retained_proof_rejected={} "
      "contract=published_prefix_lower_bound_not_shutdown_complete_not_all_gpu_draws",
      ++publications, elapsed_ms, frame, c.observed_rectangles, c.state_available,
      c.payload_available, c.full_target, c.fresh_full_target, c.recognized, c.attempted,
      c.issued, c.full_target_issued,
      c.full_target ? 100.0 * double(c.full_target_issued) / double(c.full_target) : 0.0,
      c.saturated, c.fresh_payload_available, c.retained_payload_available,
      c.retained_full_target, c.retained_issued, c.retained_query_attempts, c.retained_proof_rejected);
  REXLOG_INFO("native-retail-clear-cumulative-reasons: schema=2 publication={} "
      "payload_not_read={} payload_complete={} payload_not_armed={} payload_unsupported_route={} "
      "payload_geometry_mismatch={} payload_fetch_changed={} payload_no_fresh_staging={} payload_unknown={} "
      "attempt_not_attempted={} attempt_issued={} attempt_invalid_request={} attempt_binding_mismatch={} "
      "attempt_unsupported_targets={} attempt_unsupported_msaa={} attempt_aliased_or_wrapped_edram={} "
      "attempt_invalid_rectangle={} attempt_already_issued={} attempt_unsupported_draw={} attempt_unknown={} "
      "retained_not_read={} retained_disabled={} retained_unsupported_draw={} retained_not_registered={} "
      "retained_no_publication={} retained_page_sequence_changed={} retained_identity_mismatch={} "
      "retained_complete_fresh={} retained_complete_retained={} retained_unknown={}",
      publications, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7],
      b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10],
      r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9]);
}

inline bool RetailClearProbeEnabled() {
  return REXCVAR_GET(native_retail_clear_probe) ||
         REXCVAR_GET(native_retail_clear_substitute);
}

inline bool NativeRetailClearProbe(
    const rex::graphics::NativeGuestOutputProbeContext& context, void*) noexcept {
  bool issued = false;
  try {
    if (!RetailClearProbeEnabled() || !context.current_draw_valid ||
        context.current_draw_prepare ||
        context.backend != rex::graphics::NativeGuestOutputBackend::kVulkan ||
        context.current_vertex_ucode_hash != 0x0A6D1DD7767FDF27ull ||
        context.current_pixel_ucode_hash != 0x2E372EA28CC404B7ull ||
        // Startup point draws share the shaders but are not clear candidates.
        // Exclude them BEFORE queries and budget consumption.
        context.current_primitive_type != 8 || context.current_index_count != 3 ||
        context.current_indexed) return false;

    rex::graphics::NativeGuestVertexState state{};
    rex::graphics::NativeGuestVertexPayload payload{};
    const bool state_ok = context.read_current_vertex_state &&
        context.read_current_vertex_state(context.command_context, nullptr, 0, &state);
    const bool fresh_payload_ok = context.read_current_vertex_payload &&
        context.read_current_vertex_payload(context.command_context, &payload);
    bool payload_ok = fresh_payload_ok;
    uint32_t payload_origin = 0, retained_reason = 0;
    bool retained_query_attempted = false, retained_payload_ok = false;
    const auto payload_result = context.current_vertex_payload_result
        ? context.current_vertex_payload_result(context.command_context)
        : rex::graphics::NativeGuestVertexPayloadResult::kNotRead;

    RetailClearSnapshot snapshot{};
    snapshot.vertex_shader = context.current_vertex_ucode_hash;
    snapshot.pixel_shader = context.current_pixel_ucode_hash;
    snapshot.draw_serial = context.current_vertex_payload_capture_serial;
    snapshot.capture_serial = payload.draw_serial;
#if defined(REX_NATIVE_GUEST_RETAINED_CLEAR_PAYLOAD_VERSION) && REX_NATIVE_GUEST_RETAINED_CLEAR_PAYLOAD_VERSION >= 1
    rex::graphics::NativeGuestRetainedClearPayload retained{};
    if (!fresh_payload_ok && REXCVAR_GET(native_retail_clear_retained_payload) &&
        context.read_current_retained_clear_payload) {
      retained_query_attempted = true;
      retained_payload_ok = context.read_current_retained_clear_payload(context.command_context, &retained);
      retained_reason = context.current_retained_clear_payload_result
          ? uint32_t(context.current_retained_clear_payload_result(context.command_context)) : 0;
      if (retained_payload_ok) {
        snapshot.payload_kind = RetailClearPayloadKind::kProvenStaging;
        snapshot.capture_serial = 0; // Never relabel retained bytes as same-draw capture.
        snapshot.staging_proof = {uint32_t(retained.source), retained.current_draw_serial,
            retained.original_upload_serial, retained.original_upload_draw_serial,
            retained.buffer_generation, retained.registration_serial, retained.page_write_sequence,
            retained.guest_base, retained.descriptor_0, retained.descriptor_1};
        payload_origin = uint32_t(retained.source);
        // Normalize only the scalar layout carrier; provenance stays separate.
        payload.guest_base = retained.guest_base;
        payload.size_bytes = 84;
        payload.stride_bytes = 28;
        payload.fetch_constant = 0;
        payload.endian = retained.descriptor_1 & 3u;
        payload.vertex_count = 3;
        std::copy_n(retained.bytes, 84, payload.bytes);
        payload_ok = RetailClearPayloadProofValid(snapshot);
      }
    }
#endif
    // Output dimensions are not supplied at draw phase. The recognizer fixes
    // the extent to the observed 1040x584 draw, and the backend independently
    // validates that rectangle against CURRENT targets and dynamic scissor.
    snapshot.width = state.scissor_extent[0];
    snapshot.height = state.scissor_extent[1];
    snapshot.primitive = context.current_primitive_type;
    snapshot.vertex_count = context.current_index_count;
    snapshot.host_vertex_shader_type = state.host_vertex_shader_type;
    snapshot.processed_index_buffer_type = state.processed_index_buffer_type;
    snapshot.indexed = context.current_indexed;
    snapshot.index_offset = state.vgt_indx_offset;
    snapshot.min_index = state.vgt_min_vtx_indx;
    snapshot.max_index = state.vgt_max_vtx_indx;
    snapshot.fetch_count = state.vertex_fetch_count;
    snapshot.fetch_type = state.vertex_fetch_words[0][0] & 3u;
    snapshot.fetch_endian = payload.endian;
    snapshot.payload_size = payload.size_bytes;
    snapshot.stride = payload.stride_bytes;
    if (payload_ok && payload.size_bytes == snapshot.payload.size())
      std::copy_n(payload.bytes, snapshot.payload.size(), snapshot.payload.begin());
    snapshot.rb_modecontrol = state.rb_modecontrol;
    snapshot.rb_surface_info = state.rb_surface_info;
    std::copy_n(state.rb_color_info, 4, snapshot.rb_color_info.begin());
    std::copy_n(state.rb_blendcontrol, 4, snapshot.rb_blendcontrol.begin());
    snapshot.rb_color_mask = state.rb_color_mask;
    snapshot.rb_colorcontrol = state.rb_colorcontrol;
    snapshot.rb_depth_info = state.rb_depth_info;
    snapshot.rb_depthcontrol = state.rb_depthcontrol;
    snapshot.rb_stencilrefmask = state.rb_stencilrefmask;
    snapshot.vte = state.pa_cl_vte_cntl;
    snapshot.clip = state.pa_cl_clip_cntl;
    snapshot.vertex_control = state.pa_su_vtx_cntl;
    snapshot.sc_mode = state.pa_su_sc_mode_cntl;
    snapshot.window_offset = state.pa_sc_window_offset;
    snapshot.half_pixel_offset = state.half_pixel_offset;
    snapshot.scissor_x = state.scissor_offset[0];
    snapshot.scissor_y = state.scissor_offset[1];
    snapshot.scissor_width = state.scissor_extent[0];
    snapshot.scissor_height = state.scissor_extent[1];
    snapshot.unconditional = state.unconditional;

    RetailClearCommand command{};
    // Preserve the SDK's staging identity/route checks and independently bind
    // the owned payload to the copied fetch state before semantic recognition.
    const bool joined = state_ok && payload_ok &&
        state.captured_vertex_fetch_count == 1 &&
        state.vertex_fetch_indices[0] == payload.fetch_constant &&
        // SDK disassembly labels are reversed: "vf95" is physical fetch0
        // (translator_disasm.cpp prints 95 - storage_index). Both query and
        // staging identity use the physical register index observed live.
        payload.fetch_constant == 0 && payload.vertex_count == 3 &&
        (state.vertex_fetch_words[0][1] & 3u) == payload.endian &&
        (!retained_payload_ok ||
            (state.vertex_fetch_words[0][0] == snapshot.staging_proof.descriptor_0 &&
             state.vertex_fetch_words[0][1] == snapshot.staging_proof.descriptor_1 &&
             context.current_geometry.vertex_binding_count == 1 &&
             context.current_geometry.vertex_fetch_constants[0] == 0 &&
             context.current_geometry.vertex_guest_bases[0] == snapshot.staging_proof.guest_base &&
             context.current_geometry.vertex_size_bytes[0] == 84)) &&
        state.host_primitive_type == 8 &&
        context.current_textures.used_fetch_mask == 0;
    const bool recognized = joined && RecognizeRetailClear(snapshot, command);
    const bool attempted = recognized && REXCVAR_GET(native_retail_clear_substitute) &&
        context.clear_current_render_targets;
    if (attempted) {
      rex::graphics::NativeGuestClearRequest request{};
      request.draw_serial = command.draw_serial;
      request.width = command.width;
      request.height = command.height;
      request.color_base_tiles = command.color_base_tiles;
      request.depth_base_tiles = command.depth_base_tiles;
      request.msaa_samples = command.msaa_samples;
      std::copy(command.color.begin(), command.color.end(), request.color);
      request.depth = command.depth;
      request.stencil = command.stencil;
#if defined(REX_NATIVE_GUEST_RETAINED_CLEAR_PAYLOAD_VERSION) && REX_NATIVE_GUEST_RETAINED_CLEAR_PAYLOAD_VERSION >= 1
      if (retained_payload_ok) request.retained_payload = retained;
#endif
      issued = context.clear_current_render_targets(context.command_context, &request);
    }
    const auto backend_result = context.current_clear_result
        ? context.current_clear_result(context.command_context)
        : rex::graphics::NativeGuestClearResult::kNotAttempted;
    const bool full_target = state_ok && snapshot.width == 1040 && snapshot.height == 584 &&
        snapshot.scissor_x == 0 && snapshot.scissor_y == 0;
    retail_clear_counters.Observe({state_ok, payload_ok, full_target, recognized,
        attempted, issued, uint32_t(payload_result), uint32_t(backend_result),
        payload_origin, retained_query_attempted, retained_reason, retained_payload_ok && !payload_ok});
    MaybePublishRetailClearCounters(context.current_frame);
    const uint32_t host_route = !state_ok ? 3u :
        state.host_vertex_shader_type != 0 ? 1u :
        state.host_primitive_type != 8 || state.processed_index_buffer_type != 0 ? 2u : 0u;
    const uint32_t route = host_route +
        (snapshot.width == 1040 && snapshot.height == 584 ? 0u : 4u);
    if (retail_clear_probe_budgets[route].Take(
            uint32_t(payload_result), recognized, issued, attempted)) {
      REXLOG_INFO("native-retail-clear: frame={} route={} serial={} capture={} state={} payload={} "
          "payload_result={} joined={} recognized={} attempted={} issued={} backend_result={} "
          "primitive={} host_primitive={} count={} indexed={} host_vs={} index_route={} "
          "fetch_count={} captured_fetches={} fetch={} type={} endian={} stride={} bytes={} "
          "unconditional={} contract=current_sdk_targets_not_independent_renderer",
          context.current_frame, route, snapshot.draw_serial, snapshot.capture_serial,
          state_ok, payload_ok, uint32_t(payload_result), joined, recognized, attempted,
          issued, uint32_t(backend_result), snapshot.primitive, state.host_primitive_type,
          snapshot.vertex_count, snapshot.indexed, snapshot.host_vertex_shader_type,
          snapshot.processed_index_buffer_type, snapshot.fetch_count,
          state.captured_vertex_fetch_count, payload.fetch_constant, snapshot.fetch_type,
          snapshot.fetch_endian, snapshot.stride, snapshot.payload_size, snapshot.unconditional);
      REXLOG_INFO("native-retail-clear-state: serial={} vte={:08X} clip={:08X} vtx={:08X} "
          "sc_mode={:08X} window_offset={:08X} half_pixel={} scissor=({},{},{},{}) "
          "mode={:08X} surface={:08X} color0={:08X} blend0={:08X} mask={:08X} "
          "colorcontrol={:08X} depthinfo={:08X} depthcontrol={:08X} stencil={:08X} "
          "index_offset={} min_index={} max_index={} scale=({},{}) target_path={}",
          snapshot.draw_serial, snapshot.vte, snapshot.clip, snapshot.vertex_control,
          snapshot.sc_mode, snapshot.window_offset, snapshot.half_pixel_offset,
          snapshot.scissor_x, snapshot.scissor_y, snapshot.scissor_width, snapshot.scissor_height,
          snapshot.rb_modecontrol, snapshot.rb_surface_info, snapshot.rb_color_info[0],
          snapshot.rb_blendcontrol[0], snapshot.rb_color_mask, snapshot.rb_colorcontrol,
          snapshot.rb_depth_info, snapshot.rb_depthcontrol, snapshot.rb_stencilrefmask,
          snapshot.index_offset, snapshot.min_index, snapshot.max_index,
          state.resolution_scale[0], state.resolution_scale[1], state.render_target_path);
      REXLOG_INFO("native-retail-clear-fetch: serial={} state_fetch={} words=({:08X},{:08X}) "
          "geometry_fetch={} base={:08X} bytes={} textures={:08X}",
          snapshot.draw_serial, state.vertex_fetch_indices[0], state.vertex_fetch_words[0][0],
          state.vertex_fetch_words[0][1], context.current_geometry.vertex_fetch_constants[0],
          context.current_geometry.vertex_guest_bases[0],
          context.current_geometry.vertex_size_bytes[0], context.current_textures.used_fetch_mask);
      if (retained_query_attempted) {
        const auto& p = snapshot.staging_proof;
        REXLOG_INFO("native-retail-clear-retained-proof: current_draw={} query_valid={} reason={} "
            "source={} original_upload={} original_upload_draw={} generation={} registration={} "
            "page_sequence={} base={:08X} descriptor=({:08X},{:08X}) "
            "contract=original_gpu_staging_revalidated_not_fresh_guest_memory",
            snapshot.draw_serial, retained_payload_ok, retained_reason, p.source,
            p.original_upload_serial, p.original_upload_draw_serial, p.buffer_generation,
            p.registration_serial, p.page_write_sequence, p.guest_base, p.descriptor_0, p.descriptor_1);
      }
      if (payload_ok && payload.size_bytes == 84 && payload.stride_bytes == 28) {
        for (uint32_t vertex = 0; vertex < 3; ++vertex) {
          const auto bits = [&](uint32_t component) {
            const auto* b = payload.bytes + vertex * 28 + component * 4;
            return (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) |
                   (uint32_t(b[2]) << 8) | uint32_t(b[3]);
          };
          REXLOG_INFO("native-retail-clear-vertex: serial={} vertex={} "
              "xyz_bits=({:08X},{:08X},{:08X}) rgba_bits=({:08X},{:08X},{:08X},{:08X})",
              snapshot.draw_serial, vertex, bits(0), bits(1), bits(2), bits(3),
              bits(4), bits(5), bits(6));
        }
      }
    }
  } catch (...) {
    // An observation/logging failure must neither lose an issued clear nor
    // authorize suppression if no backend operation succeeded.
  }
  return issued;
}

}  // namespace thps8::native_render
#endif
