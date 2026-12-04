#pragma once
#include "title_frame_identity.h"
#include <algorithm>
#include <deque>
#include <map>
#include <istream>
#include <string>

namespace thps::native_renderer {
inline bool title_present_caller(uint32_t caller) noexcept {
    return caller==0x8235df08 || caller==0x82327f54 || caller==0x823ca37c ||
        caller==0x8235fa80 || caller==0x8235fb30;
}
// Explicit end of the admitted packet stream. CPU present has returned and
// the oracle has consumed its draw/resolve tail at presentation. Neither fact
// is native GPU completion or proof that every retail operation was admitted.
struct TitleFrameClose {
    uint64_t frame=0,last_order=0,packet_count=0,packet_hash=0;
    TitleFrameIdentity title_frame;
    uint32_t present_caller=0,present_count_after=0;
    bool operator==(const TitleFrameClose&) const = default;
};
inline void validate_title_frame_close(const TitleFrameClose& close) {
    if(!close.frame || !close.last_order || close.last_order>4096 ||
       !close.packet_count || close.packet_count>4096 || !close.title_frame.device ||
       close.title_frame.present_count==UINT32_MAX ||
       close.present_count_after!=close.title_frame.present_count+1 || !title_present_caller(close.present_caller))
        throw Error(ErrorCode::invalid_input,"Title frame close identity/bounds");
}
enum class TitleFrameDisposition : uint32_t { presented=1,incomplete=2,not_requested=3,primed=4 };
// Reply to one exact close, never to a later frame with similar contents.
// Presented and primed carry native completion. Primed is never presented;
// releasing it preserves the original present and cannot authorize suppression.
// Releasing a rejected/skipped capture does not certify source coverage.
struct TitleFrameReply {
    TitleFrameClose close;
    TitleFrameDisposition disposition=TitleFrameDisposition::incomplete;
    uint64_t completed_submission=0;
    bool operator==(const TitleFrameReply&) const = default;
};
inline void validate_title_frame_reply(const TitleFrameReply& reply) {
    validate_title_frame_close(reply.close);
    switch(reply.disposition) {
    case TitleFrameDisposition::presented:
    case TitleFrameDisposition::primed:
        if(reply.completed_submission)return;
        break;
    case TitleFrameDisposition::incomplete:
    case TitleFrameDisposition::not_requested:
        if(!reply.completed_submission)return;
        break;
    }
    throw Error(ErrorCode::invalid_input,"Title frame reply disposition/completion");
}
// The native consumer ends a bounded request at an actually presented frame.
// A stale marker, priming frame or incomplete reply cannot end another request.
inline void verify_title_frame_request_end(std::istream& in,const TitleFrameReply& reply) {
    validate_title_frame_reply(reply);
    std::string tag,trailing;uint64_t frame=0,device=0,present=0;
    if(!(in>>tag>>frame>>device>>present) || tag!="THP8END1" || (in>>trailing) ||
       reply.disposition!=TitleFrameDisposition::presented || frame!=reply.close.frame ||
       device!=reply.close.title_frame.device || present!=reply.close.title_frame.present_count)
        throw Error(ErrorCode::invalid_input,"Native frame request end differs from completed presentation");
}
// Ordered transport receipt, including identical retries. The packet codec
// still validates the complete payload; this checksum detects missing,
// reordered or misidentified messages, not adversarial payload tampering.
struct FramePacketSequence {
    uint64_t frame=0,count=0,hash=1469598103934665603ull,last_order=0;
    void append(const DrawPacket& packet) {
        if(!packet.frame_id || !packet.draw_id || !packet.resource_generation ||
           packet.draw_id>4096 || count>=4096 || (frame && frame!=packet.frame_id))
            throw Error(ErrorCode::invalid_input,"Frame packet sequence identity/bounds");
        frame=packet.frame_id;++count;last_order=std::max(last_order,packet.draw_id);
        for(uint64_t value:{packet.frame_id,packet.draw_id,packet.resource_generation,uint64_t(packet.abi)})
            for(unsigned byte=0;byte<8;++byte){hash=(hash^uint8_t(value))*1099511628211ull;value>>=8;}
    }
    void verify(const TitleFrameClose& close) const {
        validate_title_frame_close(close);
        if(close.frame!=frame || close.packet_count!=count || close.packet_hash!=hash || close.last_order<last_order)
            throw Error(ErrorCode::invalid_input,"Title frame close packet sequence mismatch");
    }
};
// The caller serializes this join. CPU return and GPU consumption may arrive
// in either order. All storage is bounded; missing/overlapping/reset lifetimes
// are errors. UI's independently checked CPU key connects the two domains.
class TitleFrameCloseJoin {
    struct Present {TitleFrameIdentity key;uint32_t caller=0,after=0;};
    struct Frame {FramePacketSequence packets;std::optional<TitleFrameIdentity> key;uint64_t end=0;};
public:
    struct Status {
        size_t frames=0,active=0,completed=0;
        uint64_t packets=0,end=0;
        TitleFrameIdentity key{};
        bool present=false,has_key=false,matching_completed=false;
    };
    Status status(uint64_t frame) const noexcept {
        Status result{frames_.size(),active_.size(),completed_.size()};
        const auto found=frames_.find(frame);
        if(found==frames_.end())return result;
        result.present=true;result.packets=found->second.packets.count;
        result.end=found->second.end;result.has_key=found->second.key.has_value();
        if(result.has_key) {
            result.key=*found->second.key;
            result.matching_completed=std::any_of(completed_.begin(),completed_.end(),
                [&](const auto& completed){return completed.key==result.key;});
        }
        return result;
    }
    void begin(TitleFrameIdentity key,uint32_t caller) {
        if(!key.device || key.present_count==UINT32_MAX || !title_present_caller(caller) ||
           active_.size()>=8 || active_.contains(key.device))
            throw Error(ErrorCode::invalid_input,"Title present begin identity/overlap");
        active_.emplace(key.device,Present{key,caller,0});
    }
    std::optional<TitleFrameClose> returned(TitleFrameIdentity key,uint32_t after) {
        const auto found=active_.find(key.device);
        if(found==active_.end() || found->second.key!=key || after!=key.present_count+1)
            throw Error(ErrorCode::invalid_input,"Title present return identity");
        const Present present{key,found->second.caller,after};active_.erase(found);
        if(std::any_of(completed_.begin(),completed_.end(),[&](const auto& p){return p.key==key;}))
            throw Error(ErrorCode::invalid_input,"Title present counter reused");
        completed_.push_back(present);if(completed_.size()>64)completed_.pop_front();
        for(const auto& [frame,state]:frames_)
            if(state.end && state.key==key)return finish(frame,present);
        return {};
    }
    void packet(const DrawPacket& packet) {get(packet.frame_id).packets.append(packet);}
    void bind(uint64_t frame,TitleFrameIdentity key) {
        auto& state=get(frame);
        if(!key.device || (state.key && state.key!=key))
            throw Error(ErrorCode::invalid_input,"Title frame close CPU cohort mismatch");
        state.key=key;
    }
    std::optional<TitleFrameClose> consumed(uint64_t frame,uint64_t last_order) {
        if(!frame || frame<=closed_ || !last_order || last_order>4096)
            throw Error(ErrorCode::invalid_input,"Title frame close stale frame or capacity");
        const auto found=frames_.find(frame);
        // A presentation with no admitted packets is not a native-frame
        // candidate. Do not create or poison a close lifetime for it.
        if(found==frames_.end())return {};
        auto& state=found->second;
        if(state.end || !last_order || last_order>4096 || !state.key)
            throw Error(ErrorCode::invalid_input,"Title frame close missing CPU cohort or duplicate consumption");
        state.end=last_order;
        for(const auto& present:completed_)if(state.key==present.key)return finish(frame,present);
        return {};
    }
private:
    Frame& get(uint64_t frame) {
        if(!frame || frame<=closed_ || (!frames_.contains(frame) && frames_.size()>=8))
            throw Error(ErrorCode::invalid_input,"Title frame close stale frame or capacity");
        auto& state=frames_[frame];
        if(state.end)throw Error(ErrorCode::invalid_input,"Packet after consumed title frame");
        return state;
    }
    TitleFrameClose finish(uint64_t frame,const Present& present) {
        const auto& state=frames_.at(frame);
        TitleFrameClose close{frame,state.end,state.packets.count,state.packets.hash,
            present.key,present.caller,present.after};
        state.packets.verify(close);
        // The observed title device serializes presents; do not retire an
        // earlier pending frame merely because a later one became available.
        if(frames_.begin()->first!=frame)throw Error(ErrorCode::invalid_input,"Title frame close order");
        frames_.erase(frame);closed_=frame;return close;
    }
    uint64_t closed_=0;
    std::map<uint32_t,Present> active_;
    std::deque<Present> completed_;
    std::map<uint64_t,Frame> frames_;
};
}
