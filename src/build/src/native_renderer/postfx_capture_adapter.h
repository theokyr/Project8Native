#pragma once

#include "draw_packet.h"

#include <array>
#include <optional>

namespace thps::native_renderer {

struct PostfxRasterCapture {
    std::uint32_t color_mask = 0;
    std::uint32_t depth_control = 0;
    std::uint32_t color_control = 0;
    std::uint32_t alpha_reference_bits = 0;
    std::uint32_t blend_control = 0;
};

struct PostfxCapture {
    std::uint64_t frame = 0;
    std::uint64_t order = 0;
    // Position in the authored 17-stage graph. UINT32_MAX retains legacy
    // order-derived fixtures; live title capture sets this explicitly.
    std::uint32_t graph_index = UINT32_MAX;
    // The five CPU-owned exposure producers precede the historical graph.
    std::uint32_t exposure_prefix_index = UINT32_MAX;
    bool material_leading = false;
    // CPU-owned geometry and raster state determine extent and blend directly.
    // Graph ordinals are only for historical captures.
    bool cpu_geometry = false;
    std::uint32_t native_texture_mask = 0;
    std::uint64_t vertex_shader_hash = 0;
    std::uint64_t pixel_shader_hash = 0;
    std::array<std::uint8_t, 72> guest_vertices{};
    std::vector<TexturePacket> textures;
    std::array<std::optional<std::array<std::uint32_t, 4>>, 256> pixel_constants{};
    PostfxRasterCapture raster;
};

// Convert the audited title postfx graph directly from owned capture state.
// Guest pointers, JSON metadata and Python conversion are outside this API.
DrawPacket adapt_postfx_capture(PostfxCapture capture,
                                ShaderArtifact vertex_shader,
                                ShaderArtifact pixel_shader);

}
