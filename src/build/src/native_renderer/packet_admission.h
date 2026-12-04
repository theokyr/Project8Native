#pragma once
#include "renderer.h"
#include <map>

namespace thps::native_renderer {
// Called after packet schema validation. Only a new admission transfers the
// producer's storage. Rejection or an identical retry leaves it untouched.
inline bool admit_frame_packet(std::map<uint64_t,DrawPacket>& accepted,DrawPacket& incoming,
                               bool allow_identical_retry=false) {
    if(!incoming.frame_id || !incoming.draw_id || !incoming.resource_generation)
        throw Error(ErrorCode::invalid_input,"Native packet admission requires frame/draw/generation");
    const auto existing=accepted.find(incoming.draw_id);
    if(existing!=accepted.end()) {
        if(!allow_identical_retry || !same_draw_packet(existing->second,incoming))
            throw Error(ErrorCode::invalid_input,"Divergent or disallowed duplicate native packet");
        return false;
    }
    if(!accepted.empty() && accepted.begin()->second.frame_id!=incoming.frame_id)
        throw Error(ErrorCode::invalid_input,"Native packet admission mixed frames");
    accepted.emplace(incoming.draw_id,std::move(incoming));return true;
}
}
