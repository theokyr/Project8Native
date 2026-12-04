#pragma once
#include "title_postfx_inputs.h"
#include "title_scene_shaders.h"
#include <functional>

namespace thps::native_renderer {
// The separate postfx source library uses complete CPU shader words, just as
// the scene library does. These recipes contain identities, not owner code.
std::span<const TitleSceneShaderRecipe> title_postfx_shader_recipes();
struct PreparedTitlePostfxPacket {
    TitleOperationIdentity operation;
    DrawPacket packet;
    std::shared_ptr<const TitleSceneShaderPair> shaders;
};
// Called after successful CPU allocation and before guest draw construction.
// Frame 1 is an unbound alias. Resolve descriptors have no captured texels;
// exposure uses an authored bootstrap value and never reads GPU texels.
PreparedTitlePostfxPacket prepare_title_postfx_packet(const TitlePostfxInputs&,
    const TitleSceneShaderLibrary&);
// The same packet, selected by the SDK identity of the two programs (XXH3 over their guest words) instead of the library's source-word
// compare: the postfx programs have no source words on this host. `load` returns the translated SPIR-V for a recipe's file name.
PreparedTitlePostfxPacket prepare_title_postfx_packet_by_identity(const TitlePostfxInputs&,uint64_t vertex_hash,uint64_t pixel_hash,
    const std::function<std::vector<uint32_t>(const char*)>& load);
// Bind only the checked GPU frame alias, compare all packet fields (including
// seed bytes and full shader sources), and return the prepared CPU payload.
DrawPacket bind_title_postfx_packet(const PreparedTitlePostfxPacket&,const DrawPacket& oracle);
}
