#include "native_renderer/renderer.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string_view>
using namespace thps::native_renderer;
static std::vector<uint32_t> shader(const char* path) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size>1048576 || size%4)throw Error(ErrorCode::invalid_input,"History test shader size");
    std::vector<uint32_t> s(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"History test shader read");return s;
}
int main(int argc,char** argv) {try {
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=3)throw Error(ErrorCode::invalid_input,"Expected exposure shader pair");
    const auto vs=shader(argv[1]),ps=shader(argv[2]);unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* label){++cases;failed+=!ok;std::cout<<"exposure history: "<<label<<" passed="<<ok<<'\n';};
    const auto packet=[&](uint64_t frame,uint8_t color,uint8_t history,uint32_t device=0x40005000) {
        DrawPacket p;p.abi=DrawPacket::Abi::postfx_downsample_v1;p.frame_id=frame;p.draw_id=10;p.resource_generation=1;
        p.width=p.height=p.samples=1;p.stride=24;p.viewport={0,0,1,1,0,1};p.scissor={0,0,1,1};
        p.initial_clear=DrawPacket::AttachmentClear{};p.vertex_shader.spirv=vs;p.pixel_shader.spirv=ps;
        p.pixel_shader.source_hash=0xB483156AEF85FDEAull;
        const float quad[][6]={{-1,-1,1,1,0,0},{1,-1,1,1,1,0},{-1,1,1,1,0,1},{1,1,1,1,1,1}};
        p.vertices.resize(sizeof(quad));std::memcpy(p.vertices.data(),quad,sizeof(quad));p.indices={0,1,2,2,1,3};
        TexturePacket t;t.width=t.height=2;t.row_bytes=8;t.rgba.assign(16,color);p.textures={t};
        t.width=t.height=1;t.row_bytes=4;t.rgba.assign(4,history);p.textures.push_back(t);
        p.pixel_constants={{0,0,0x3f800000,0x3e800000},{0x3f800000,0,0,0x3f800000}};
        p.postfx_source_draws=std::array<uint64_t,2>{0,0};
        p.exposure_history=DrawPacket::ExposureHistory{{device,frame-1,frame*100,10},
            DrawPacket::PostfxOperationIdentity{device,frame-2,(frame-1)*100,10}};return p;
    };
    const auto expected_alpha=[](uint8_t history){return int(std::lround((std::exp2(double(history)/255)-1)*255));};
    const auto pixels=[&](const Image& image,uint8_t color,uint8_t history) {
        return image.rgba.size()==4 && image.rgba[0]==color && image.rgba[1]==color && image.rgba[2]==color &&
            std::abs(int(image.rgba[3])-expected_alpha(history))<=1;
    };
    {RenderSession session;
    auto first=packet(7,64,0);auto result=session.render_exposure_stage(first,0,true);
    check(!result.native_history && !result.discontinuity_seed && pixels(result.image,64,0),"cold diagnostic seed");
    session.retire_frame();auto second=packet(8,32,255);
    for(unsigned change=0;change<5;++change) {
        auto wrong=second;
        switch(change) {
        case 0:++wrong.exposure_history->input->call;break;
        case 1:++wrong.exposure_history->input->order;break;
        case 2:wrong.exposure_history->input.reset();break;
        case 3:wrong.exposure_history->output.call=1;break;
        case 4:wrong.frame_id=7;break;
        }
        bool rejected=false;try{session.render_exposure_stage(wrong,0,true);}catch(const Error& e){rejected=e.code==ErrorCode::invalid_input;}
        check(rejected && session.completed_submissions()==1,"wrong identity rejected without submitting or poisoning retry");
    }
    result=session.render_exposure_stage(second,0,true);
    check(result.native_history && !result.discontinuity_seed && pixels(result.image,32,64),"native previous value replaces conflicting captured history");
    session.retire_frame();result=session.render_exposure_stage(packet(9,96,255),0,true);
    check(result.native_history && pixels(result.image,96,32),"history advances to newest native producer");
    session.retire_frame();result=session.render_exposure_stage(packet(11,80,255),0,true);
    check(!result.native_history && result.discontinuity_seed && pixels(result.image,80,255),"frame gap uses explicit captured seed");
    session.retire_frame();result=session.render_exposure_stage(packet(12,16,255),0,true);
    check(result.native_history && pixels(result.image,16,80),"native history resumes after gap seed");
    session.retire_frame();result=session.render_exposure_stage(packet(13,48,0,0x40006000),0,true);
    check(!result.native_history && result.discontinuity_seed && pixels(result.image,48,0),"new CPU device cannot inherit old history");
    check(session.completed_submissions()==6,"six completed exposure draws without history copy submissions");
    }
    // Positive sensitivity control: previous history changes current alpha,
    // but not RGB. The next native frame is identical for both extreme seeds.
    std::array<Image,2> initial,following;
    for(unsigned i=0;i<2;++i) {
        RenderSession session;
        initial[i]=session.render_exposure_stage(packet(7,64,i?255:0),0,true).image;
        session.retire_frame();following[i]=session.render_exposure_stage(packet(8,32,0),0,true).image;
    }
    check(pixels(initial[0],64,0) && pixels(initial[1],64,255) && initial[0].rgba!=initial[1].rgba,
        "extreme diagnostic seeds change first alpha with identical RGB");
    check(following[0].rgba==following[1].rgba && pixels(following[0],32,64),
        "second native exposure is independent of both first seeds");
    {
        RenderSession session;
        auto first=packet(7,64,0);first.exposure_history->native_startup=true;
        auto result=session.render_exposure_stage(first,0,true);
        check(result.priming && !result.native_history && session.exposure_priming_required() && pixels(result.image,64,0),
            "authored bootstrap primes RGB and requires presentation to wait");
        bool rejected=false;try{session.present_window(0);}catch(const Error& e){rejected=e.code==ErrorCode::invalid_input;}
        check(rejected,"priming cannot create a native presentation window");
        rejected=false;try{session.primed_title_submission(7);}catch(const Error& e){rejected=e.code==ErrorCode::invalid_input;}
        check(rejected,"exposure alone cannot claim a completed title graph");
        session.retire_frame();auto second=packet(8,32,0);second.exposure_history->native_startup=true;
        result=session.render_exposure_stage(second,0,true);
        check(!result.priming && result.native_history && !session.exposure_priming_required() && pixels(result.image,32,64),
            "consecutive native history removes the priming requirement");
        session.retire_frame();auto gap=packet(10,48,0);gap.exposure_history->native_startup=true;
        result=session.render_exposure_stage(gap,0,true);
        check(result.priming && result.discontinuity_seed && session.exposure_priming_required(),"gap requires fresh unpresented priming");
        session.retire_frame();auto device=packet(11,80,0,0x40006000);device.exposure_history->native_startup=true;
        result=session.render_exposure_stage(device,0,true);
        check(result.priming && result.discontinuity_seed,"new CPU device requires fresh unpresented priming");
    }
    {
        RenderSession session;auto first=packet(7,64,0);first.exposure_history->native_startup=true;
        const auto image=session.render_pass(std::span(&first,1));
        check(pixels(image,64,0) && session.exposure_priming_required(),"generic submission also marks bootstrap output unpresentable");
        bool rejected=false;try{session.present_window(0);}catch(const Error& e){rejected=e.code==ErrorCode::invalid_input;}
        check(rejected,"generic submission cannot bypass the priming presentation guard");
    }
    std::cout<<"exposure history GPU cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
