#pragma once
#include "title_raster_state.h"

namespace thps::native_renderer {
// Project consumed indexed raster fields before 823B4710. Unchanged fields
// retain the CPU emission tracker's values, including direct window setters.
// Does not derive host viewport/scissor or qualify bin-selected state writes.
TitleRasterState prepare_title_scene_raster(uint32_t device,uint32_t base_vertex,
    const TitleRasterState& previous,ReadUiBytes read,void* context);
}
