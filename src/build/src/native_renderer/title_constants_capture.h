#pragma once
#include "title_shader_constants.h"
#include <filesystem>
namespace thps::native_renderer {
// Offline diagnostic: CPU cache plus the selected shader's default ALU section.
// This does not assert that this table was loaded for the captured draw.
TitleShaderConstants load_title_constants_capture(const std::filesystem::path&);
}
