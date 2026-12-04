#pragma once
#include "title_raster_state.h"
#include "title_shader_constants.h"

namespace thps::native_renderer {
struct TitleUiState {
    TitleShaderConstants constants;
    TitleRasterState raster;
    uint32_t vertex_shader=0,pixel_shader=0;
};
// Read the title's pending UI state before 823B42A8 executes. The previous
// native state supplies unchanged constants and direct-window setter state.
// No guest writes, command emission, allocator call or GPU register query.
// Shader variants outside the audited compatible UI route reject explicitly.
TitleUiState prepare_title_ui_state(uint32_t device,uint32_t stride,
    const TitleShaderConstants& previous_constants,const TitleRasterState& previous_raster,
    ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context);
}
