#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace thps8::native_render {

enum class RetailClearPayloadKind : uint32_t { kFreshSameDraw, kProvenStaging };
struct RetailClearStagingProof {
  // SDK source values: 1=fresh staging within this draw, 2=retained staging.
  uint32_t source = 0;
  uint64_t current_draw_serial = 0, original_upload_serial = 0;
  // Zero means the actual staging copy had no eligible observed clear draw;
  // original_upload_serial still identifies its real upload transaction.
  uint64_t original_upload_draw_serial = 0, buffer_generation = 0;
  uint64_t registration_serial = 0, page_write_sequence = 0;
  uint32_t guest_base = 0, descriptor_0 = 0, descriptor_1 = 0;
};

// A synchronous, owned snapshot of the retail clear draw. The bridge must
// copy proven GPU staging bytes, not read guest memory later. Retained bytes
// preserve their original upload identity and are revalidated for this draw.
struct RetailClearSnapshot {
  uint64_t vertex_shader = 0, pixel_shader = 0;
  uint64_t draw_serial = 0, capture_serial = 0;
  RetailClearPayloadKind payload_kind = RetailClearPayloadKind::kFreshSameDraw;
  RetailClearStagingProof staging_proof{};
  uint32_t width = 0, height = 0;
  uint32_t primitive = 0, vertex_count = 0, host_vertex_shader_type = 0;
  uint32_t processed_index_buffer_type = 0;
  bool indexed = false;
  uint32_t index_offset = 0, min_index = 0, max_index = 0;
  uint32_t fetch_count = 0, fetch_type = 0, fetch_endian = 0;
  uint32_t payload_size = 0, stride = 0;
  std::array<uint8_t, 84> payload{};
  uint32_t rb_modecontrol = 0, rb_surface_info = 0;
  std::array<uint32_t, 4> rb_color_info{}, rb_blendcontrol{};
  uint32_t rb_color_mask = 0, rb_colorcontrol = 0;
  uint32_t rb_depth_info = 0, rb_depthcontrol = 0;
  uint32_t rb_stencilrefmask = 0;
  uint32_t vte = 0, clip = 0, vertex_control = 0, sc_mode = 0;
  uint32_t window_offset = 0;
  bool half_pixel_offset = false;
  uint32_t scissor_x = 0, scissor_y = 0;
  uint32_t scissor_width = 0, scissor_height = 0;
  // Query/conditional-rendering must be excluded by the bridge explicitly.
  bool unconditional = false;
};

// Full-attachment overwrite: no old attachment content is imported. The
// consumer owns GPU allocations and must publish their write before subsequent
// guest consumers; this POD alone does not transfer EDRAM ownership.
struct RetailClearCommand {
  uint64_t draw_serial = 0;
  uint32_t width = 0, height = 0;
  uint32_t color_base_tiles = 0, depth_base_tiles = 0, msaa_samples = 0;
  std::array<float, 4> color{};
  float depth = 0;
  uint8_t stencil = 0;
};

inline bool RetailClearPayloadProofValid(const RetailClearSnapshot& s) noexcept {
  if (!s.draw_serial) return false;
  if (s.payload_kind == RetailClearPayloadKind::kFreshSameDraw)
    return s.capture_serial == s.draw_serial;
  if (s.payload_kind != RetailClearPayloadKind::kProvenStaging || s.capture_serial)
    return false;
  const auto& p = s.staging_proof;
  if (!p.original_upload_serial ||
      !p.buffer_generation || !p.registration_serial || !p.page_write_sequence ||
      p.current_draw_serial != s.draw_serial ||
      (p.descriptor_0 & 3u) != 3 || (p.descriptor_1 & 3u) != 2 ||
      (p.descriptor_0 & ~3u) != p.guest_base ||
      (((p.descriptor_1 >> 2) & 0xFFFFFFu) * 4) != 84 ||
      p.guest_base > 0x20000000u - 84) return false;
  // Upload serials are a separate namespace, never compared to draw serials.
  // Retained copies may have no clear-draw association (zero), never relabel
  // that absence as fresh. Positive associations must precede this draw.
  return (p.source == 1 && p.original_upload_draw_serial == s.draw_serial) ||
         (p.source == 2 && p.original_upload_draw_serial < s.draw_serial);
}

inline bool RecognizeRetailClear(const RetailClearSnapshot& s,
                                RetailClearCommand& out) noexcept {
  out = {};
  if (s.vertex_shader != 0x0A6D1DD7767FDF27ull ||
      s.pixel_shader != 0x2E372EA28CC404B7ull ||
      !RetailClearPayloadProofValid(s) || !s.unconditional ||
      // Scope to the observed target. Extreme aspect ratios can round the
      // rectangle GS diagonal length equal to an edge in float32, changing
      // which corner it synthesizes even with three distinct input corners.
      s.width != 1040 || s.height != 584 ||
      s.primitive != 8 || s.vertex_count != 3 || s.indexed ||
      s.host_vertex_shader_type != 0 || s.processed_index_buffer_type != 0 ||
      s.index_offset != 0 || s.min_index != 0 ||
      // The observed raw 16-bit ceiling and historical 24-bit ceiling both
      // leave the exact nonindexed vertex IDs 0,1,2 unchanged by SDK UClamp.
      (s.max_index != 0xFFFF && s.max_index != 0xFFFFFF) ||
      s.fetch_count != 1 || s.fetch_type != 3 || s.fetch_endian != 2 ||
      s.payload_size != 84 || s.stride != 28) return false;

  // Known screen-space clear path: viewport disabled, predivided XY/Z, W=1
  // synthesized by the audited VS. Exclude clipping/offset/culling variants.
  if (s.vte != 0x300 || (s.clip != 0x10000 && s.clip != 0x90000) ||
      s.sc_mode != 0x10000 || s.window_offset != 0 ||
      (s.vertex_control & ~uint32_t(0x3F)) != 0 ||
      !s.half_pixel_offset || (s.vertex_control & 1) != 0 ||
      s.scissor_x || s.scissor_y || s.scissor_width != s.width ||
      s.scissor_height != s.height) return false;

  // RGBA8 overwrite + D24S8 ALWAYS/write + stencil ALWAYS/REPLACE.
  // All endpoints are exact in either normalized backend format; arbitrary
  // colors/depth need an explicit quantization-equivalence proof first.
  // The audited PS exports only oC0. SDK GetNormalizedColorMask eliminates
  // unwritten targets, so observed raw FFFF and normalized F both mean RGBA0.
  // Other raw masks remain outside this evidence-bound recognizer.
  if (s.rb_modecontrol != 4 ||
      (s.rb_color_mask != 0xF && s.rb_color_mask != 0xFFFF) ||
      s.rb_colorcontrol != 0 || s.rb_color_info[0] != 0 ||
      s.rb_blendcontrol[0] != 0x10001 ||
      s.rb_depthcontrol != 0x8777 || s.rb_stencilrefmask != 0x00FF0000 ||
      (s.rb_depth_info & ~uint32_t(0x7FF)) != 0 ||
      (s.rb_surface_info & 0x3FFF) != s.width ||
      ((s.rb_surface_info >> 16) & 3) > 2) return false;

  const auto read = [&](uint32_t vertex, uint32_t component) {
    const uint32_t i = vertex * 28 + component * 4;
    const uint32_t bits = (uint32_t(s.payload[i]) << 24) |
                          (uint32_t(s.payload[i + 1]) << 16) |
                          (uint32_t(s.payload[i + 2]) << 8) |
                          uint32_t(s.payload[i + 3]);
    return std::bit_cast<float>(bits);
  };
  std::array<float, 4> color{};
  for (uint32_t c = 0; c < 4; ++c) {
    color[c] = read(0, 3 + c);
    if (color[c] != 0.0f && color[c] != 1.0f) return false;
  }
  const float depth = read(0, 2);
  if (depth != 0.0f && depth != 1.0f) return false;
  uint32_t corners = 0;
  for (uint32_t v = 0; v < 3; ++v) {
    // Require exact half-pixel-adjusted integer target corners, not an AABB
    // heuristic. Three distinct corners define this rectangle-list primitive.
    const float x = read(v, 0), y = read(v, 1);
    if (!std::isfinite(x) || !std::isfinite(y) ||
        (x != -0.5f && x != float(s.width) - 0.5f) ||
        (y != -0.5f && y != float(s.height) - 0.5f) || read(v, 2) != depth)
      return false;
    const uint32_t corner = (x != -0.5f ? 1u : 0u) | (y != -0.5f ? 2u : 0u);
    if (corners & (1u << corner)) return false;
    corners |= 1u << corner;
    for (uint32_t c = 0; c < 4; ++c)
      if (read(v, 3 + c) != color[c]) return false;
  }
  out.draw_serial = s.draw_serial;
  out.width = s.width;
  out.height = s.height;
  out.color_base_tiles = 0;
  out.depth_base_tiles = s.rb_depth_info;
  out.msaa_samples = 1u << ((s.rb_surface_info >> 16) & 3);
  out.color = color;
  out.depth = depth;
  out.stencil = 0;
  return true;
}

}  // namespace thps8::native_render
