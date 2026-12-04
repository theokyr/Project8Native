#pragma once
#include "title_shader_resources.h"
#include <memory>

namespace thps::native_renderer {
// The current authored scene adapters consume float32 xyz from stream95.
// This owns that fetch's decoded data, not shader ALU results or its W register.
struct TitleScenePositions {
    TitleVertexFetch declaration;
    uint32_t endian=0,stride=0;
    uint64_t fingerprint=0;
    std::vector<std::array<float,3>> values;
    size_t byte_size() const {return sizeof(*this)+values.size()*sizeof(values[0]);}
};
std::shared_ptr<const TitleScenePositions> prepare_title_scene_positions(
    const TitleShaderResources&,std::span<const uint8_t>,uint32_t endian);
// CPU-owned values for live draws; the raw pointer is used only by legacy
// standalone capture files. W=1 is the existing adapter's transform input.
std::array<float,4> scene_position(const std::shared_ptr<const TitleScenePositions>&,
    const uint8_t* legacy,uint32_t stride,size_t vertex);
}
