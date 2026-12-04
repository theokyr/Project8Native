#pragma once
#include "title_raster_state.h"
#include <optional>

namespace thps::native_renderer {
// Explicit native raster policy, independent of an oracle command processor.
struct TitleViewportPolicy {
    std::array<uint32_t,2> resolution_scale{1,1},maximum_extent{8192,8192};
    bool half_pixel_offset=true,origin_bottom_left=false,allow_reverse_depth=true;
    bool round_float24=false,pack_float24=true;
};
struct TitleViewportState {
    std::array<uint32_t,2> viewport_offset{},viewport_extent{},scissor_offset{},scissor_extent{};
    std::array<float,6> viewport{};
    std::array<float,3> ndc_scale{},ndc_offset{};
    // True only when unknown pixel depth exports cannot change the result.
    bool depth_export_independent=false;
};
// A missing pixel-depth fact is permitted only if both possible export modes
// give identical depth transforms. It is never interpreted as "no export".
TitleViewportState derive_title_viewport(const TitleRasterState&,const TitleViewportPolicy&,
    std::optional<bool> pixel_writes_depth);
}
