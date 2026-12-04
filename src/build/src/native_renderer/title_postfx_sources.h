#pragma once
#include "renderer.h"
namespace thps::native_renderer {
// The current graph shape remains qualified separately. CPU source ordinals
// must agree with each native link; a mismatch cannot choose a convenient key.
inline uint64_t title_postfx_source_key(const DrawPacket& packet,size_t slot,uint64_t legacy_key) {
    if(slot>=packet.textures.size() || slot>=2 || !legacy_key || legacy_key>=packet.draw_id)
        throw Error(ErrorCode::invalid_input,"Postfx source binding slot/order");
    if(!packet.postfx_source_draws)return legacy_key;
    const auto key=(*packet.postfx_source_draws)[slot];
    if(key!=legacy_key)throw Error(ErrorCode::invalid_input,"CPU postfx source differs from native graph");
    return key;
}
}
