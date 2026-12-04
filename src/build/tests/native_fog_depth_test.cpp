#include "native_renderer/renderer.h"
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
    if(!in || size<20 || size>1048576 || size%4)throw Error(ErrorCode::invalid_input,"Fog test shader size");
    std::vector<uint32_t> words(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(words.data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Fog test shader read");return words;
}
static std::array<uint32_t,4> bits(std::array<float,4> v) {
    std::array<uint32_t,4> out;for(size_t i=0;i<4;++i)out[i]=std::bit_cast<uint32_t>(v[i]);return out;
}
int main(int argc,char** argv) {try {
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=5)throw Error(ErrorCode::invalid_input,"Expected prefix and fog shader pairs");
    unsigned count=0,failed=0;
    for(float first:{.2f,.8f})for(float distance:{1.f,2.f})for(bool stale:{false,true})for(unsigned mode=0;mode<4;++mode) {
        RenderSession session;DrawPacket p;p.abi=DrawPacket::Abi::scene_color_v1;
        p.frame_id=7;p.draw_id=1;p.resource_generation=1;p.width=p.height=8;p.samples=2;p.stride=28;
        p.viewport={0,0,8,8,0,1};p.scissor={0,0,8,8};p.color_write_mask=0;
        p.initial_color.assign(8*8*2*4,0);p.initial_depth.resize(8*8*2);
        for(size_t i=0;i<p.initial_depth.size();++i)p.initial_depth[i]=i%2?1.f-first:first;
        p.vertex_shader.spirv=shader(argv[1]);p.pixel_shader.spirv=shader(argv[2]);
        const float vertices[][7]={{-1,-1,.5,1,0,0,1},{1,-1,.5,1,0,0,1},{-1,1,.5,1,0,0,1},{1,1,.5,1,0,0,1}};
        p.vertices.resize(sizeof(vertices));std::memcpy(p.vertices.data(),vertices,sizeof(vertices));p.indices={0,1,2,2,1,3};
        session.render_pass_for_fog(std::span(&p,1),mode?3:2,mode?2:0);
        auto fog=p;fog.abi=DrawPacket::Abi::scene_fog_v1;fog.draw_id=mode?3:2;fog.depth_resolve_order=mode?2:0;
        if(mode==2)fog.depth_resolve_order=0;
        if(mode==3){fog.draw_id=5;fog.depth_resolve_order=4;}
        fog.frame_id=stale?8:7;fog.stride=48;
        fog.initial_color.clear();fog.initial_depth.clear();fog.color_write_mask=15;fog.blend=true;
        fog.color_blend={DrawPacket::BlendFactor::source_alpha,DrawPacket::BlendFactor::inverse_source_alpha,DrawPacket::BlendOperation::add};
        fog.vertex_shader.source_hash=0xD29F793A3627368Full;fog.pixel_shader.source_hash=0x871053C761F556B8ull;
        fog.vertex_shader.spirv=shader(argv[3]);fog.pixel_shader.spirv=shader(argv[4]);
        fog.pixel_constants={bits({.6f,0,0,0}),bits({0,0,-1,2}),bits({0,distance,.125f,.125f}),bits({0,0,0,0})};
        const float quad[][12]={{-1,-1,.5,1,1,0,0,0,0,0,0,0},{1,-1,.5,1,1,0,0,0,0,0,0,0},{-1,1,.5,1,1,0,0,0,0,0,0,0},{1,1,.5,1,1,0,0,0,0,0,0,0}};
        fog.vertices.resize(sizeof(quad));std::memcpy(fog.vertices.data(),quad,sizeof(quad));
        bool rejected=false;Image result;
        try{result=session.render_pass(std::span(&fog,1),true);}catch(const Error& e){if(e.code!=ErrorCode::invalid_input)throw;rejected=true;}
        const bool mismatch=stale || mode>=2;bool ok=rejected==mismatch;
        if(mismatch && rejected){fog.frame_id=7;fog.draw_id=mode?3:2;fog.depth_resolve_order=mode?2:0;result=session.render_pass(std::span(&fog,1),true);}
        const auto depth24=uint32_t(std::nearbyint((1.f-first)*16777215.f));
        const float depth=float(depth24+(depth24>>23))*(1.f/16777216.f);
        const int red=int(std::lround(255.f*(.6f/(2.f-depth))/distance));
        ok=ok && result.rgba.size()==8*8*4 && result.depth.size()==8*8*2 && session.completed_submissions()==2;
        for(size_t i=0;i<result.rgba.size();i+=4)ok=ok && std::abs(int(result.rgba[i])-red)<=1 && result.rgba[i+1]==0 && result.rgba[i+2]==0;
        for(size_t i=0;i<result.depth.size();++i)ok=ok && std::abs(result.depth[i]-p.initial_depth[i])<1e-6f;
        ++count;if(!ok)++failed;
        std::cout<<"native fog GPU: sample0="<<first<<" sample1="<<(1.f-first)<<" distance="<<distance<<" stale="<<stale<<" dependency_mode="<<mode<<" expected_red="<<red<<" actual_red="<<(result.rgba.empty()?-1:int(result.rgba[0]))<<" passed="<<ok<<'\n';
    }
    std::cout<<"native fog GPU cases="<<count<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
