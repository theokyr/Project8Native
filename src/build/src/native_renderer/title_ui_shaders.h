#pragma once
#include "title_ui_geometry.h"
#include <filesystem>
namespace thps::native_renderer {
// Copies the bounded source selected by the observed title UI object layout.
std::vector<uint32_t> copy_title_ui_shader(uint32_t object,bool pixel,uint32_t expected_words,
    ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context);
// Artifact directory is owner-prepared by the pinned offline cooker. Complete
// source-word equality is required before attaching either cooked stage.
void bind_title_ui_shaders(DrawPacket&,uint32_t vertex_object,uint32_t pixel_object,
    ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context,const std::filesystem::path& artifacts);
// The synchronous GPU join already supplies the exact shader hashes. Attach
// only the prepared source/SPIR-V pair whose audited hashes match that draw.
void bind_prepared_title_ui_shaders(DrawPacket&,uint64_t vertex_hash,uint64_t pixel_hash,
    const std::filesystem::path& artifacts);
}
