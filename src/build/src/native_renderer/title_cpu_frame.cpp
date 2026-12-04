#include "title_cpu_frame.h"
#include "title_frame_archive.h"
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <filesystem>
#include <string_view>

namespace thps::native_renderer {
void TitleCpuFrames::stage(const TitleOperationIdentity& id,TitleCpuPacketRole role,
    std::shared_ptr<const DrawPacket> packet,TitleSceneNoOpReason no_op,std::string rejection) {
    if(!id.frame.device || id.frame.present_count==UINT32_MAX || !id.call || !id.order || id.order>4096 || id.segment ||
       (role!=TitleCpuPacketRole::scene && role!=TitleCpuPacketRole::postfx && role!=TitleCpuPacketRole::ui) ||
       (role==TitleCpuPacketRole::scene?id.entry!=0x823B4710:id.entry!=0x823B3DF8) ||
       (no_op!=TitleSceneNoOpReason::none && (role!=TitleCpuPacketRole::scene || packet || !qualified_title_scene_no_op(no_op))) ||
       (packet && (packet->frame_id>1 || packet->draw_id!=id.order || !packet->resource_generation || packet->execution_ticket)))
        throw Error(ErrorCode::invalid_input,"CPU frame packet identity/outcome");
    if(auto it=retired_.find(id.frame.device);it!=retired_.end() && id.frame.present_count<=it->second)
        throw Error(ErrorCode::invalid_input,"CPU frame producer reused a retired interval");
    if(!retired_.contains(id.frame.device) && retired_.size()>=8)
        throw Error(ErrorCode::backpressure,"CPU frame retired device capacity");
    auto f=frames_.find(key(id.frame));
    if(f==frames_.end()) {
        if(frames_.size()>=32)throw Error(ErrorCode::backpressure,"CPU frame queue capacity");
        f=frames_.emplace(key(id.frame),Frame{}).first;
    }
    auto& frame=f->second;auto existing=frame.entries.find(id.order);
    if(frame.sealed || id.call<frame.latest_call || id.order<frame.latest_order ||
       (existing==frame.entries.end() && id.call<=frame.latest_call) ||
       (existing!=frame.entries.end() && (existing->second.value.operation!=id || existing->second.value.role!=role || existing->second.compared)))
        throw Error(ErrorCode::invalid_input,"CPU frame packet revision after consumption or seal");
    const size_t cost=sizeof(Entry)+(packet?draw_packet_owned_bytes(*packet):0);
    const size_t old=existing==frame.entries.end()?0:existing->second.bytes;
    std::map<const void*,std::shared_ptr<const std::vector<uint8_t>>> additions;
    size_t extra=0;
    if(packet)for(const auto& texture:packet->textures)if(texture.shared_rgba && !assets_.contains(texture.shared_rgba.get()) &&
       additions.emplace(texture.shared_rgba.get(),texture.shared_rgba).second)extra+=texture.shared_rgba->capacity();
    const auto retained=bytes()-old;
    if(retained>limit_ || cost>limit_-retained || extra>limit_-retained-cost)
        throw Error(ErrorCode::backpressure,"CPU frame owned packet/asset budget");
    frame.entries[id.order]={{id,role,std::move(packet),no_op},cost,false};
    if(!frame.entries[id.order].value.packet &&
       frame.entries[id.order].value.no_op==TitleSceneNoOpReason::none)
        frame.sealed_unprepared[id.order]={uint32_t(role),uint32_t(id.order),std::move(rejection)};
    else
        frame.sealed_unprepared.erase(id.order);
    frame.latest_call=id.call;frame.latest_order=id.order;
    private_bytes_=private_bytes_-old+cost;asset_bytes_+=extra;assets_.merge(additions);
    peak_bytes_=std::max(peak_bytes_,bytes());
}
void TitleCpuFrames::recount() {
    private_bytes_=asset_bytes_=0;assets_.clear();
    for(const auto& [key,frame]:frames_) {
      private_bytes_+=frame.operations.capacity()*sizeof(TitleOperationEvent);
      for(const auto& [order,entry]:frame.entries) {
        private_bytes_+=entry.bytes;
        if(entry.value.packet)for(const auto& texture:entry.value.packet->textures)
            if(texture.shared_rgba && assets_.emplace(texture.shared_rgba.get(),texture.shared_rgba).second)
                asset_bytes_+=texture.shared_rgba->capacity();
      }
    }
}
void TitleCpuFrames::discard_stale_warmup_frames(TitleFrameIdentity newest) {
    if(newest.present_count<maximum_pending_present_intervals)return;
    const auto first_retained=newest.present_count-(maximum_pending_present_intervals-1);
    bool changed=false;
    for(auto it=frames_.begin();it!=frames_.end();) {
        if(it->first.first==newest.device && it->first.second<first_retained) {
            it=frames_.erase(it);changed=true;
        } else ++it;
    }
    if(changed)recount();
}
std::optional<TitleCpuFrameSummary> TitleCpuFrames::seal(TitleFrameIdentity id,
    std::span<const TitleOperationEvent> events,bool complete) {
    auto f=frames_.find(key(id));
    if(!complete){if(f!=frames_.end())frames_.erase(f);recount();return {};}
    if(events.empty() || events.size()>4096)
        throw Error(ErrorCode::invalid_input,"CPU frame seal unavailable or repeated");
    if(f==frames_.end()) {
        if(frames_.size()>=32)throw Error(ErrorCode::backpressure,"CPU frame queue capacity");
        f=frames_.emplace(key(id),Frame{}).first;
    }
    if(f->second.sealed)throw Error(ErrorCode::invalid_input,"CPU frame seal unavailable or repeated");
    auto& frame=f->second;TitleCpuFrameSummary summary;summary.frame=id;summary.operations=events.size();
    for(size_t i=0;i<events.size();++i)if(events[i].identity.frame!=id || events[i].identity.order!=i+1)
        throw Error(ErrorCode::invalid_input,"CPU frame seal operation sequence");
    for(const auto& [order,entry]:frame.entries) {
        const auto& value=entry.value;
        if(order>events.size() || events[order-1].identity!=value.operation)
            throw Error(ErrorCode::invalid_input,"CPU frame prepared operation absent from sealed stream");
        if(value.packet)switch(value.role) {
        case TitleCpuPacketRole::scene:++summary.scene;break;
        case TitleCpuPacketRole::postfx:++summary.postfx;break;
        case TitleCpuPacketRole::ui:++summary.ui;break;
        }
        else if(value.no_op!=TitleSceneNoOpReason::none)++summary.no_ops;
        else ++summary.unprepared;
    }
    for(const auto& [order,entry]:frame.sealed_unprepared) {
        if(summary.unprepared_entries.size()==16)break;
        summary.unprepared_entries.push_back(entry);
    }
    if(summary.unprepared_entries.size()!=std::min<size_t>(summary.unprepared,16))
        throw Error(ErrorCode::invalid_input,"CPU frame unprepared record differs from sealed count");
    summary.other_operations=events.size()-frame.entries.size();
    std::vector<TitleOperationEvent> owned(events.begin(),events.end());
    const auto cost=owned.capacity()*sizeof(TitleOperationEvent);
    if(bytes()>limit_ || cost>limit_-bytes())throw Error(ErrorCode::backpressure,"CPU frame operation storage budget");
    frame.operations=std::move(owned);private_bytes_+=cost;peak_bytes_=std::max(peak_bytes_,bytes());
    frame.sealed=summary;
    // Capture is armed before the GPU oracle identifies the requested CPU
    // interval. Keep a short latency window, but do not let unselected warmup
    // frames consume the one-frame ownership budget indefinitely. A GPU lag
    // beyond this explicit window fails closed when its late comparison finds
    // no CPU frame.
    discard_stale_warmup_frames(id);
    return summary;
}
void TitleCpuFrames::compare(const TitleOperationIdentity& id,const DrawPacket& oracle) {
    auto f=frames_.find(key(id.frame));
    if(f==frames_.end() || !oracle.frame_id)throw Error(ErrorCode::invalid_input,"Late packet has no CPU frame");
    auto& frame=f->second;auto e=frame.entries.find(id.order);
    if(e==frame.entries.end() || e->second.value.operation!=id || !e->second.value.packet || e->second.compared ||
       (frame.alias && frame.alias!=oracle.frame_id))
        throw Error(ErrorCode::invalid_input,"Late packet has missing, reused or foreign CPU ownership");
    for(const auto& [key,other]:frames_)if(&other!=&frame && other.alias==oracle.frame_id)
        throw Error(ErrorCode::invalid_input,"CPU frames cannot share an oracle alias");
    const auto original_frame_id=e->second.value.packet->frame_id;
    auto prepared=*e->second.value.packet;prepared.frame_id=oracle.frame_id;
    const bool late_depth_bias=prepared.abi==DrawPacket::Abi::scene_depth_v1 || prepared.abi==DrawPacket::Abi::scene_depth_textured_v2 ||
        (prepared.abi==DrawPacket::Abi::scene_material_v1 && is_wide_shadow_depth(prepared.vertex_shader.source_hash,prepared.pixel_shader.source_hash));
    if(late_depth_bias) {
        // Polygon offset registers sit outside the indexed CPU raster cache;
        // the synchronous scene oracle owns these two inputs.
        prepared.depth_bias_constant_factor=oracle.depth_bias_constant_factor;
        prepared.depth_bias_slope_factor=oracle.depth_bias_slope_factor;
    }
    if(!same_draw_packet(prepared,oracle)) {
        const char* component=draw_packet_input_difference(prepared,oracle);
        if(std::string_view(component)=="none")component=
            prepared.initial_clear.has_value()!=oracle.initial_clear.has_value() ||
            (prepared.initial_clear && oracle.initial_clear &&
             (prepared.initial_clear->color!=oracle.initial_clear->color ||
              prepared.initial_clear->stencil!=oracle.initial_clear->stencil ||
              std::bit_cast<uint32_t>(prepared.initial_clear->depth)!=
                  std::bit_cast<uint32_t>(oracle.initial_clear->depth)))?"initial-clear":
            prepared.initial_color!=oracle.initial_color?"initial-color":"initial-depth";
        auto detail="CPU frame packet differs from late oracle order="+
            std::to_string(id.order)+" component="+component;
        if(std::string_view(component)=="vertex-shader") {
            const auto& a=prepared.vertex_shader;const auto& b=oracle.vertex_shader;
            const char* field=a.source_hash!=b.source_hash?"source-hash":
                a.source_words!=b.source_words?"source-words":
                a.spirv!=b.spirv?"spirv":"specialization";
            detail+=" shader_field=";detail+=field;
            detail+=" prepared_hash="+std::to_string(a.source_hash)+
                " oracle_hash="+std::to_string(b.source_hash);
            detail+=" prepared_words="+std::to_string(a.source_words.size())+
                " oracle_words="+std::to_string(b.source_words.size())+
                " prepared_spirv="+std::to_string(a.spirv.size())+
                " oracle_spirv="+std::to_string(b.spirv.size());
        } else if(std::string_view(component)=="vertices") {
            const auto mismatch=std::mismatch(prepared.vertices.begin(),prepared.vertices.end(),
                oracle.vertices.begin(),oracle.vertices.end());
            detail+=" prepared_bytes="+std::to_string(prepared.vertices.size())+
                " oracle_bytes="+std::to_string(oracle.vertices.size())+
                " first_byte="+std::to_string(mismatch.first-prepared.vertices.begin());
        }
        if(const char* directory=std::getenv("THPS_NATIVE_MISMATCH_DIRECTORY");directory && *directory &&
           prepared.abi==DrawPacket::Abi::scene_depth_v1 &&
           (prepared.vertex_shader.source_hash==0x42FB43A9CF72C756ull ||
            oracle.vertex_shader.source_hash==0x42FB43A9CF72C756ull)) {
            try {
                const auto stem=std::to_string(id.frame.device)+"-"+
                    std::to_string(id.frame.present_count)+"-"+std::to_string(id.order);
                PreparedTitleFrame cpu;cpu.scene.push_back(prepared);
                PreparedTitleFrame late;late.scene.push_back(oracle);
                save_title_frame_archive(cpu,std::filesystem::path(directory)/(stem+"-cpu.ntf"));
                save_title_frame_archive(late,std::filesystem::path(directory)/(stem+"-late.ntf"));
            } catch(const std::exception& error) {
                detail+=" archive_error=";detail+=error.what();
            }
        }
        throw Error(ErrorCode::invalid_input,detail.c_str());
    }
    if(late_depth_bias) {
        // The compared packet becomes the immutable frame/archive payload.
        // Retain its CPU placeholder frame identity until frame publication.
        prepared.frame_id=original_frame_id;
        e->second.value.packet=std::make_shared<const DrawPacket>(std::move(prepared));
    }
    frame.alias=oracle.frame_id;e->second.compared=true;
}
void TitleCpuFrames::compare_no_op(const TitleOperationIdentity& id,TitleSceneNoOpReason reason,uint64_t alias) {
    auto f=frames_.find(key(id.frame));
    if(f==frames_.end() || !alias || !qualified_title_scene_no_op(reason))
        throw Error(ErrorCode::invalid_input,"Late no-op has no qualified CPU frame");
    auto& frame=f->second;auto e=frame.entries.find(id.order);
    if(e==frame.entries.end() || e->second.value.operation!=id || e->second.value.packet ||
       e->second.value.no_op!=reason || e->second.compared || (frame.alias && frame.alias!=alias))
        throw Error(ErrorCode::invalid_input,"Late no-op differs from CPU frame outcome");
    for(const auto& [key,other]:frames_)if(&other!=&frame && other.alias==alias)
        throw Error(ErrorCode::invalid_input,"CPU frames cannot share an oracle alias");
    frame.alias=alias;e->second.compared=true;
}
TitleCpuFrameBatch TitleCpuFrames::take(const TitleFrameClose& close) {
    validate_title_frame_close(close);
    auto f=frames_.find(key(close.title_frame));
    if(f==frames_.end() || !f->second.sealed || f->second.alias!=close.frame ||
       f->second.sealed->operations!=close.last_order)
        throw Error(ErrorCode::invalid_input,"CPU frame publication requires its own sealed interval");
    if(f->second.sealed->unprepared)
        throw Error(ErrorCode::invalid_input,"CPU frame publication rejects unprepared packet outcomes");
    TitleCpuFrameBatch result{*f->second.sealed,{}};FramePacketSequence sequence;
    for(const auto& [order,entry]:f->second.entries) {
        if(qualified_title_scene_no_op(entry.value.no_op) && !entry.compared)
            // Which one, and which reason. `qualified_title_scene_no_op` admits four reasons
            // and they are compared at five sites between them, so "an unverified no-op"
            // cannot say whether a call site is missing or the verifier declined to compare.
            throw Error(ErrorCode::invalid_input,("CPU frame contains an unverified no-op order="+
                std::to_string(entry.value.operation.order)+" reason="+std::to_string(uint32_t(entry.value.no_op))+
                " packets="+std::to_string(entry.value.packet?1:0)+" operations="+
                std::to_string(f->second.sealed->operations)).c_str());
        if(!entry.value.packet)continue;
        if(!entry.compared) {
            // A prepared packet whose draw was never issued (the guest's scene
            // submission ran but emitted no matching draw, and its scope
            // terminator stopped the token from being reused) is an orphan, not
            // a mismatch. The surviving sequence is still verified below.
            continue;
        }
        auto packet=*entry.value.packet;packet.frame_id=close.frame;sequence.append(packet);
        result.packets.push_back(entry.value);
    }
    sequence.verify(close);
    result.operations=std::move(f->second.operations);
    // Earlier warmup collections were never selected by the oracle. Retire
    // them only after this exact collection is complete and verified.
    for(auto it=frames_.begin();it!=frames_.end();) {
        if(it->first.first==close.title_frame.device && it->first.second<=close.title_frame.present_count)it=frames_.erase(it);
        else ++it;
    }
    retired_[close.title_frame.device]=close.title_frame.present_count;recount();return result;
}
}
