#pragma once

#if !defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
#error "Retail UI upload payload probing is diagnostic-only"
#endif

#include <cstdint>
#include <rex/graphics/native_guest_output.h>
#include <rex/logging.h>

namespace thps8::retail_ui {

// Owned copies of bytes already copied to CPU upload staging, not GPU readback
// or a guest producer, widget, execution or presentation witness.
inline void LogGpuVertexPayload(
    const rex::graphics::NativeGuestOutputProbeContext& context,
    uint32_t sample) noexcept {
  uint64_t capture_serial = 0;
  try {
#if defined(REX_NATIVE_GUEST_VERTEX_PAYLOAD_VERSION) && REX_NATIVE_GUEST_VERTEX_PAYLOAD_VERSION >= 1
    capture_serial = context.current_vertex_payload_capture_serial;
    rex::graphics::NativeGuestVertexPayload payload{};
    if (!context.read_current_vertex_payload ||
        !context.read_current_vertex_payload(context.command_context, &payload)) {
      REXLOG_INFO("retail-ui-upload-state: sample={} status=unavailable capture_serial={} "
          "contract=cpu_staging_copy_not_gpu_readback", sample, capture_serial);
      return;
    }
    const uint32_t expected_stride =
        context.current_vertex_ucode_hash == 0xDD3D2FB34BD5D585ull ? 28 :
        context.current_vertex_ucode_hash == 0x8AD8A17EC2D63185ull ? 36 : 0;
    const auto& geometry = context.current_geometry;
    if (!context.current_draw_valid || !capture_serial ||
        payload.draw_serial != capture_serial || !payload.write_seq ||
        !expected_stride || payload.stride_bytes != expected_stride ||
        payload.vertex_count != 4 || payload.size_bytes != expected_stride * 4 ||
        payload.size_bytes > sizeof(payload.bytes) || payload.endian != 2 ||
        payload.fetch_constant != 95 || geometry.vertex_binding_count != 1 ||
        geometry.vertex_fetch_constants[0] != 95 ||
        geometry.vertex_guest_bases[0] != payload.guest_base ||
        geometry.vertex_size_bytes[0] < payload.size_bytes ||
        uint64_t(payload.guest_base) + payload.size_bytes > 0x20000000ull) {
      REXLOG_INFO("retail-ui-upload-state: sample={} status=invalid capture_serial={} "
          "contract=cpu_staging_copy_not_gpu_readback", sample, capture_serial);
      return;
    }
    REXLOG_INFO("retail-ui-upload-state: sample={} status=complete capture_serial={} "
        "draw_serial={} write_seq={} base={:08X} size={} stride={} fetch={} endian={} vertices={} "
        "contract=cpu_staging_copy_not_gpu_readback",
        sample, capture_serial, payload.draw_serial, payload.write_seq,
        payload.guest_base, payload.size_bytes, payload.stride_bytes,
        payload.fetch_constant, payload.endian, payload.vertex_count);
    for (uint32_t vertex = 0; vertex < 4; ++vertex) {
      uint32_t words[9]{};
      for (uint32_t word = 0; word < expected_stride / 4; ++word) {
        const auto* bytes = payload.bytes + vertex * expected_stride + word * 4;
        // Endian mode 2 is 8-in-32: assemble all lanes explicitly, with no
        // unaligned loads, float aliasing or additional guest memory reads.
        words[word] = (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) |
                      (uint32_t(bytes[2]) << 8) | uint32_t(bytes[3]);
      }
      if (expected_stride == 28) {
        REXLOG_INFO("retail-ui-upload-vertex: sample={} vertex={} "
            "words=({:08X},{:08X},{:08X},{:08X},{:08X},{:08X},{:08X})",
            sample, vertex, words[0], words[1], words[2], words[3],
            words[4], words[5], words[6]);
      } else {
        REXLOG_INFO("retail-ui-upload-vertex: sample={} vertex={} "
            "words=({:08X},{:08X},{:08X},{:08X},{:08X},{:08X},{:08X},{:08X},{:08X})",
            sample, vertex, words[0], words[1], words[2], words[3],
            words[4], words[5], words[6], words[7], words[8]);
      }
    }
#else
    (void)context;
    REXLOG_INFO("retail-ui-upload-state: sample={} status=sdk_api_unavailable capture_serial={} "
        "contract=cpu_staging_copy_not_gpu_readback", sample, capture_serial);
#endif
  } catch (...) {
    try {
      REXLOG_INFO("retail-ui-upload-state: sample={} status=invalid capture_serial={} "
          "reason=exception contract=cpu_staging_copy_not_gpu_readback", sample, capture_serial);
    } catch (...) {
      // Diagnostics must not throw into the backend draw callback.
    }
  }
}

}  // namespace thps8::retail_ui
