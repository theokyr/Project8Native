#pragma once

#include "draw_packet.h"
#include "renderer.h"
#include <algorithm>

namespace thps::native_renderer {
struct TitleDrawShaderVerification {
    uint64_t frame,order,vertex_source,pixel_source;
    size_t vertex_bytes,pixel_bytes;
};

// Qualification only: archive loading and experimental replay remain unchanged.
// Source hashes label the result; exact complete SPIR-V equality proves which
// authored artifacts are embedded even when stale code has the same labels.
inline TitleDrawShaderVerification verify_title_draw_shaders(std::span<const DrawPacket> scene,
    uint64_t order,std::span<const uint32_t> vertex,std::span<const uint32_t> pixel) {
    if(!order)throw Error(ErrorCode::invalid_input,"Shader verification requires a positive draw order");
    for(const auto expected:{vertex,pixel})
        if(expected.size()<5 || expected.size()>262144 || expected.front()!=0x07230203)
            throw Error(ErrorCode::invalid_input,"Shader verification expected artifact is not bounded SPIR-V");
    const DrawPacket* selected=nullptr;
    for(const auto& packet:scene)if(packet.draw_id==order) {
        if(selected)throw Error(ErrorCode::invalid_input,"Shader verification draw order is ambiguous");
        selected=&packet;
    }
    if(!selected || !selected->frame_id)
        throw Error(ErrorCode::invalid_input,"Shader verification draw is absent or has no frame");
    const auto exact=[](const auto& actual,std::span<const uint32_t> expected) {
        return actual.size()==expected.size() && std::equal(actual.begin(),actual.end(),expected.begin());
    };
    if(!exact(selected->vertex_shader.spirv,vertex))
        throw Error(ErrorCode::invalid_input,"Embedded vertex shader differs from expected artifact");
    if(!exact(selected->pixel_shader.spirv,pixel))
        throw Error(ErrorCode::invalid_input,"Embedded pixel shader differs from expected artifact");
    return {selected->frame_id,order,selected->vertex_shader.source_hash,selected->pixel_shader.source_hash,
        vertex.size_bytes(),pixel.size_bytes()};
}
}
