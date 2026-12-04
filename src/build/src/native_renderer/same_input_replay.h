#pragma once

#include "renderer.h"
#include <span>

namespace thps::native_renderer {

// Select from the full archive's owned packets, never a legacy lossy export.
inline DrawPacket& same_input_scene_draw(std::span<DrawPacket> scene,uint64_t order) {
    if(!order)throw Error(ErrorCode::invalid_input,"Same-input draw order must be positive");
    DrawPacket* selected=nullptr;
    for(auto& packet:scene)if(packet.draw_id==order) {
        if(selected)throw Error(ErrorCode::invalid_input,"Same-input draw order is ambiguous");
        selected=&packet;
    }
    if(!selected)throw Error(ErrorCode::invalid_input,"Same-input draw order is absent");
    return *selected;
}

// A single draw can inherit color/depth from the supplied snapshot, but cannot
// reconstruct other native passes, history, stencil, or deferred resolves.
inline uint64_t same_input_attachment_bytes(const DrawPacket& packet) {
    if(!packet.frame_id || !packet.width || !packet.height ||
       packet.width>4096 || packet.height>4096 ||
       (packet.samples!=1 && packet.samples!=2))
        throw Error(ErrorCode::invalid_input,"Same-input attachment extent is invalid");
    if(packet.native_texture_mask || packet.depth_resolve_order ||
       packet.postfx_source_draws || packet.postfx_graph || packet.exposure_history ||
       packet.stencil_equal || packet.abi==DrawPacket::Abi::postfx_downsample_v1 ||
       packet.abi==DrawPacket::Abi::scene_fog_v1)
        throw Error(ErrorCode::unsupported,"Same-input draw has unsupported inherited resource links");
    const uint64_t bytes=uint64_t(packet.width)*packet.height*packet.samples*8;
    if(bytes>32*1024*1024)
        throw Error(ErrorCode::invalid_input,"Same-input attachments exceed 32 MiB");
    return bytes;
}

} // namespace thps::native_renderer
