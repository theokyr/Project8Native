#pragma once
#include "renderer.h"
#include <utility>

namespace thps::native_renderer {
// CPU target identity and explicit CPU clears determine pass boundaries.
// A target switch without initialization needs retained attachment ownership,
// which this assembly path must not invent. Legacy archives keep their old
// dimension-based grouping, and cannot be mixed with CPU-owned packets.
inline std::vector<std::pair<size_t,size_t>> prepare_title_scene_passes(std::span<DrawPacket> packets) {
    if(packets.empty())throw Error(ErrorCode::invalid_input,"Empty scene pass assembly");
    const bool owned=packets.front().attachment_target.has_value();
    std::vector<std::pair<size_t,size_t>> groups;
    for(size_t i=0;i<packets.size();++i) {
        const auto& p=packets[i];
        if(p.attachment_target.has_value()!=owned || p.frame_id!=packets.front().frame_id ||
           !p.draw_id || (i && packets[i-1].draw_id>=p.draw_id))
            throw Error(ErrorCode::invalid_input,"Scene pass target provenance/frame/order mismatch");
        const bool boundary=!i || p.width!=packets[i-1].width || p.height!=packets[i-1].height ||
            p.samples!=packets[i-1].samples || p.attachment_target!=packets[i-1].attachment_target ||
            p.initial_clear_order;
        if(owned) {
            if(p.samples!=(1u<<((p.attachment_target->surface>>16)&3)))
                throw Error(ErrorCode::invalid_input,"Scene CPU target sample count mismatch");
            if(boundary) {
                if(!p.initial_clear_order || p.initial_clear_order>=p.draw_id ||
                   (i && p.initial_clear_order<=packets[i-1].draw_id) || !p.initial_clear ||
                   !p.initial_color.empty() || !p.initial_depth.empty())
                    throw Error(ErrorCode::invalid_input,("Scene CPU target lacks explicit clear initialization draw="+
                        std::to_string(p.draw_id)+" clear="+std::to_string(p.initial_clear_order)+
                        " previous="+std::to_string(i?packets[i-1].draw_id:0)+
                        " surface="+std::to_string(p.attachment_target->surface)+
                        " color="+std::to_string(p.attachment_target->color)+
                        " depth="+std::to_string(p.attachment_target->depth)).c_str());
            } else if(!p.initial_clear || p.initial_clear->color!=std::array<uint8_t,4>{} ||
                      p.initial_clear->depth!=1.f || p.initial_clear->stencil ||
                      !p.initial_color.empty() || !p.initial_depth.empty())
                throw Error(ErrorCode::invalid_input,"Scene continuation would discard unowned initialization");
        }
        if(boundary)groups.emplace_back(i,i+1);else groups.back().second=i+1;
    }
    // Commit only after every boundary has qualified; rejection is atomic.
    for(const auto [first,end]:groups)for(size_t i=first+1;i<end;++i) {
        packets[i].initial_color.clear();packets[i].initial_depth.clear();packets[i].initial_clear.reset();
    }
    return groups;
}
}
