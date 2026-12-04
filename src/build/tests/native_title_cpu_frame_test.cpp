#include "native_renderer/title_cpu_frame.h"
#include <iostream>
using namespace thps::native_renderer;
namespace {
constexpr TitleFrameIdentity frame{0x40010000,10};
TitleOperationIdentity op(uint64_t order,uint32_t entry=0x823B4710) {return {frame,18+order,order,entry,0};}
std::shared_ptr<const DrawPacket> packet(uint64_t order,TitleCpuPacketRole role=TitleCpuPacketRole::scene) {
    DrawPacket p;p.frame_id=role==TitleCpuPacketRole::ui?0:1;p.draw_id=order;p.resource_generation=order;
    p.abi=role==TitleCpuPacketRole::scene?DrawPacket::Abi::scene_depth_v1:
        role==TitleCpuPacketRole::postfx?DrawPacket::Abi::postfx_downsample_v1:DrawPacket::Abi::retail_ui_v1;
    p.width=p.height=8;p.samples=1;p.vertices={1,2,3,4};p.indices={0,1,2};
    p.initial_clear=DrawPacket::AttachmentClear{{0,255,0,255},0,173};p.initial_clear_order=1;
    return std::make_shared<const DrawPacket>(std::move(p));
}
std::vector<TitleOperationEvent> events() {
    std::vector<TitleOperationEvent> e;
    for(uint64_t i=1;i<=8;++i) {
        auto entry=i==1?0x823BA7D8u:i==5||i==7?0x823BC4B8u:i==6||i==8?0x823B3DF8u:0x823B4710u;
        e.push_back({op(i,entry),{entry==0x823B4710,entry==0x823BC4B8,6,3}});
    }
    return e;
}
void prepare(TitleCpuFrames& frames,bool leave_unprepared=false) {
    frames.stage(op(2),TitleCpuPacketRole::scene,packet(2));
    frames.stage(op(3),TitleCpuPacketRole::scene,nullptr,TitleSceneNoOpReason::fully_clipped_color);
    frames.stage(op(4),TitleCpuPacketRole::scene,nullptr,leave_unprepared?TitleSceneNoOpReason::none:TitleSceneNoOpReason::fully_clipped_environment);
    frames.stage(op(6,0x823B3DF8),TitleCpuPacketRole::postfx,packet(6,TitleCpuPacketRole::postfx));
    frames.stage(op(8,0x823B3DF8),TitleCpuPacketRole::ui,packet(8,TitleCpuPacketRole::ui));
}
TitleFrameClose compare(TitleCpuFrames& frames,bool omit=false,bool omit_no_op=false,bool omit_order4=false) {
    FramePacketSequence sequence;
    for(auto [order,role]:{std::pair{2u,TitleCpuPacketRole::scene},{6u,TitleCpuPacketRole::postfx},{8u,TitleCpuPacketRole::ui}}) {
        auto p=*packet(order,role);p.frame_id=91;if(role==TitleCpuPacketRole::scene)p.depth_bias_constant_factor=1200.f;sequence.append(p);
        if(!omit || order!=6)frames.compare(op(order,role==TitleCpuPacketRole::scene?0x823B4710:0x823B3DF8),p);
    }
    if(!omit_no_op)frames.compare_no_op(op(3),TitleSceneNoOpReason::fully_clipped_color,91);
    if(!omit_order4)frames.compare_no_op(op(4),TitleSceneNoOpReason::fully_clipped_environment,91);
    return {91,8,sequence.count,sequence.hash,frame,0x8235df08,11};
}
}
int main(){try {
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* label){++cases;if(!ok){++failed;std::cerr<<label<<'\n';}};
    const auto rejects=[&](auto fn,const char* label){bool rejected=false;try{fn();}catch(const Error&){rejected=true;}check(rejected,label);};
    for(bool compare_first:{false,true}) {
        TitleCpuFrames frames;prepare(frames);TitleFrameClose close;
        if(compare_first)close=compare(frames);
        const auto sealed=frames.seal(frame,events(),true);
        check(sealed && sealed->operations==8 && sealed->scene==1 && sealed->postfx==1 && sealed->ui==1 &&
            sealed->no_ops==2 && sealed->unprepared==0 && sealed->other_operations==3,
            "CPU sealing retains the packet set and explicitly counts uncovered operations");
        if(!compare_first)close=compare(frames);
        const auto batch=frames.take(close);
        check(batch.operations.size()==8 && batch.operations[1].identity==op(2) &&
            batch.operations[4].identity==op(5,0x823BC4B8),"sealed frame owns the complete CPU operation stream, including unrendered operations");
        check(batch.packets.size()==3 && batch.packets[0].operation.order==2 && batch.packets[1].operation.order==6 &&
            batch.packets[2].operation.order==8 && batch.packets[0].packet->frame_id==1 && batch.packets[2].packet->frame_id==0,
            "CPU collection owns ordered scene/postfx/UI payloads regardless of callback timing");
        check(batch.packets[0].packet->initial_clear->stencil==173 && batch.packets[0].packet->depth_bias_constant_factor==1200.f &&
            frames.bytes()==0 && !frames.pending_frames() && frames.peak_bytes()>0,
            "retiring queue storage preserves the returned immutable frame payload and late-owned depth bias");
        rejects([&]{frames.stage(op(2),TitleCpuPacketRole::scene,packet(2));},"retired CPU interval cannot be reused");
    }
    {
        TitleCpuFrames frames;frames.stage(op(2),TitleCpuPacketRole::scene,nullptr,TitleSceneNoOpReason::fully_clipped_color);
        frames.stage(op(2),TitleCpuPacketRole::scene,packet(2));
        auto p=*packet(2);p.frame_id=91;frames.compare(op(2),p);
        rejects([&]{frames.stage(op(2),TitleCpuPacketRole::scene,nullptr);},"CPU finalization cannot revise an already compared draw");
        rejects([&]{frames.compare(op(2),p);},"duplicate oracle cannot manufacture transport multiplicity");
        frames.stage(op(3),TitleCpuPacketRole::scene,nullptr);
        rejects([&]{frames.stage(op(2),TitleCpuPacketRole::scene,packet(2));},"a later CPU operation closes the revision window");
        auto e=events();e.resize(3);const auto s=frames.seal(frame,e,true);
        check(s && s->scene==1 && s->no_ops==0 && s->unprepared==1,"final CPU outcome determines the sealed collection");
        rejects([&]{frames.stage(op(4),TitleCpuPacketRole::scene,packet(4));},"CPU packet after seal rejected");
        rejects([&]{frames.seal(frame,e,true);},"duplicate CPU seal rejected");
    }
    for(unsigned kind=0;kind<10;++kind) {
        TitleCpuFrames frames;prepare(frames);frames.seal(frame,events(),true);auto bad=*packet(2);bad.frame_id=91;
        switch(kind) {
        case 0:bad.vertices[0]^=1;break;case 1:bad.indices[0]++;break;case 2:bad.initial_clear_order=0;break;
        case 3:bad.initial_clear->depth=-0.f;break;case 4:bad.initial_clear->stencil++;break;
        case 5:bad.initial_clear->color[0]++;break;case 6:bad.resource_generation++;break;
        case 7:bad.vertex_shader.source_words.edit().push_back(42);break;case 8:bad.gamma_ramp_256[3]++;break;
        case 9:bad.draw_id++;break;
        }
        if(kind==0) {
            try {frames.compare(op(2),bad);check(false,"CPU packet mismatch must report its order and component");}
            catch(const Error& error) {
                check(std::string_view(error.what()).find("order=2 component=vertices prepared_bytes=4 oracle_bytes=4 first_byte=0")!=std::string_view::npos,
                    "CPU packet mismatch reports its order, component and first byte");
            }
        } else if(kind==7) {
            try {frames.compare(op(2),bad);check(false,"CPU shader mismatch must report its field");}
            catch(const Error& error) {
                check(std::string_view(error.what()).find("order=2 component=vertex-shader shader_field=source-words")!=std::string_view::npos,
                    "CPU shader mismatch reports its field");
            }
        }
        rejects([&]{frames.compare(op(2),bad);},"late callback cannot change CPU frame payload or identity");
        auto p=*packet(2);p.frame_id=91;frames.compare(op(2),p);
        check(true,"rejected comparison does not consume the valid CPU candidate");
    }
    {
        TitleCpuFrames frames;prepare(frames);auto close=compare(frames);
        rejects([&]{frames.take(close);},"GPU comparison cannot seal a CPU frame");
        frames.seal(frame,events(),true);
        for(unsigned kind=0;kind<6;++kind) {
            auto bad=close;switch(kind){case 0:bad.packet_count--;break;case 1:bad.packet_hash++;break;
            case 2:bad.last_order--;break;case 3:bad.title_frame.present_count++;break;
            case 4:bad.frame++;break;case 5:bad.present_count_after++;break;}
            rejects([&]{frames.take(bad);},"foreign or incomplete frame close cannot publish this collection");
        }
        check(frames.take(close).packets.size()==3,"rejected closes leave the exact CPU frame intact");
    }
    {
        TitleCpuFrames frames;prepare(frames,true);frames.seal(frame,events(),true);auto close=compare(frames,false,true,true);
        frames.compare_no_op(op(3),TitleSceneNoOpReason::fully_clipped_color,91);
        rejects([&]{frames.take(close);},"an unprepared CPU scene outcome cannot publish a partial frame");
    }
    {
        TitleCpuFrames frames;prepare(frames);frames.seal(frame,events(),true);auto close=compare(frames,true);
        rejects([&]{frames.take(close);},"an unmatched CPU-prepared packet cannot disappear at publication");
        auto extra=*packet(4);extra.frame_id=91;
        rejects([&]{frames.compare(op(4),extra);},"late callback cannot supply an unprepared CPU packet");
        extra=*packet(3);extra.frame_id=91;
        rejects([&]{frames.compare(op(3),extra);},"late callback cannot convert a CPU no-op into a draw");
    }
    for(unsigned kind=0;kind<4;++kind) {
        TitleCpuFrames frames;prepare(frames);auto e=events();
        switch(kind){case 0:e[1].identity.call++;break;case 1:e[1].identity.frame.device++;break;
        case 2:e[1].identity.order++;break;case 3:e.resize(7);break;}
        rejects([&]{frames.seal(frame,e,true);},"CPU packet must belong to the independently sealed CPU operation stream");
    }
    {
        TitleCpuFrames frames;prepare(frames);
        check(!frames.seal(frame,{},false) && frames.bytes()==0 && !frames.pending_frames(),"partial warmup interval cannot become an owned frame");
        const auto sealed=frames.seal(frame,events(),true);
        check(sealed && sealed->operations==8 && sealed->other_operations==8 && !sealed->scene && !sealed->postfx &&
            !sealed->ui && !sealed->no_ops && !sealed->unprepared,
            "complete CPU interval with no prepared packets retains every operation as uncovered");
    }
    {
        TitleCpuFrames frames;
        for(uint32_t i=0;i<TitleCpuFrames::maximum_pending_present_intervals+3;++i) {
            auto id=op(2);id.frame.present_count+=i;
            auto p=packet(2);auto e=events();
            for(auto& event:e)event.identity.frame=id.frame;
            frames.stage(id,TitleCpuPacketRole::scene,p);
            frames.seal(id.frame,e,true);
        }
        check(frames.pending_frames()==TitleCpuFrames::maximum_pending_present_intervals,
            "unselected warmup CPU frames retain only the explicit GPU-latency window");
        auto stale=op(2);auto oracle=*packet(2);oracle.frame_id=91;
        rejects([&]{frames.compare(stale,oracle);},"late GPU comparison outside the retained window fails closed");
    }
    {
        TitleCpuFrames small(1);rejects([&]{small.stage(op(2),TitleCpuPacketRole::scene,packet(2));},"private CPU frame storage is bounded");
        TitleCpuFrames frames;auto first=std::make_shared<DrawPacket>(*packet(2));
        TexturePacket t;t.shared_rgba=std::make_shared<const std::vector<uint8_t>>(4096,17);first->textures={t,t};
        frames.stage(op(2),TitleCpuPacketRole::scene,first);const auto once=frames.bytes();
        auto second=std::make_shared<DrawPacket>(*first);second->draw_id=3;
        frames.stage(op(3),TitleCpuPacketRole::scene,second);
        check(frames.bytes()-once==once-4096,"shared immutable assets are charged once across packets and bindings");
        for(uint32_t i=1;i<32;++i){auto id=op(2);id.frame.present_count+=i;frames.stage(id,TitleCpuPacketRole::scene,packet(2));}
        auto thirty_third=op(2);thirty_third.frame.present_count+=32;
        rejects([&]{frames.stage(thirty_third,TitleCpuPacketRole::scene,packet(2));},"CPU frame count cannot grow without bound");
    }
    {
        TitleCpuFrames frames;prepare(frames);frames.seal(frame,events(),true);
        const auto close=compare(frames,false,true);
        rejects([&]{frames.take(close);},"an unmatched CPU no-op cannot silently disappear at publication");
        rejects([&]{frames.compare_no_op(op(3),TitleSceneNoOpReason::fully_clipped_environment,91);},"different no-op class rejected");
        rejects([&]{frames.compare_no_op(op(3),TitleSceneNoOpReason::fully_clipped_color,92);},"foreign no-op frame rejected");
        frames.compare_no_op(op(3),TitleSceneNoOpReason::fully_clipped_color,91);
        rejects([&]{frames.compare_no_op(op(3),TitleSceneNoOpReason::fully_clipped_color,91);},"duplicate no-op comparison rejected");
        check(frames.take(close).summary.no_ops==2,"exact no-op comparison completes the CPU frame");
    }
    {
        TitleCpuFrames frames;frames.stage(op(2),TitleCpuPacketRole::scene,packet(2));
        frames.stage(op(3),TitleCpuPacketRole::scene,nullptr,TitleSceneNoOpReason::fully_clipped_environment);
        auto e=events();e.resize(3);frames.seal(frame,e,true);
        auto p=*packet(2);p.frame_id=91;frames.compare(op(2),p);
        frames.compare_no_op(op(3),TitleSceneNoOpReason::fully_clipped_environment,91);
        FramePacketSequence sequence;sequence.append(p);
        check(frames.take({91,3,1,sequence.hash,frame,0x8235df08,11}).summary.no_ops==1,"qualified material clipping stays in the owned frame outcome set");
    }
    {
        TitleCpuFrames frames;auto prepared=std::make_shared<DrawPacket>(*packet(2));
        prepared->abi=DrawPacket::Abi::scene_material_v1;
        prepared->vertex_shader.source_hash=0x24A752FF1236C93Eull;
        prepared->pixel_shader.source_hash=0xEC224AEFF735B6D8ull;
        frames.stage(op(2),TitleCpuPacketRole::scene,prepared);
        auto oracle=*prepared;oracle.frame_id=91;oracle.depth_bias_constant_factor=1200.f;
        frames.compare(op(2),oracle);
        check(true,"late depth-bias oracle completes the CPU-owned wide shadow packet");
    }
    std::cout<<"CPU frame assembly cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
