#include "native_renderer/renderer.h"
#include "native_renderer/title_scene_passes.h"
#include "native_renderer/title_postfx_sources.h"
#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string_view>
using namespace thps::native_renderer;
static std::vector<uint32_t> shader(const char* path) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size>1048576 || size%4)throw Error(ErrorCode::invalid_input,"Lineage test shader size");
    std::vector<uint32_t> words(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(words.data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Lineage test shader read");return words;
}
int main(int argc,char** argv) {try {
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=5)throw Error(ErrorCode::invalid_input,"Expected bringup and postfx-copy shader pairs");
    const auto vertex=shader(argv[1]),pixel=shader(argv[2]),copy_vertex=shader(argv[3]),copy_pixel=shader(argv[4]);
    unsigned cases=0,failed=0;
    for(uint32_t samples:{1u,2u})for(bool stale:{false,true}) {
        RenderSession session;DrawPacket p;p.frame_id=7;p.draw_id=1;p.resource_generation=1;
        p.abi=samples==1?DrawPacket::Abi::authored_color_v1:DrawPacket::Abi::scene_color_v1;
        p.width=p.height=8;p.samples=samples;p.stride=28;p.viewport={0,0,8,8,0,1};p.scissor={0,0,8,8};
        p.initial_clear=DrawPacket::AttachmentClear{{0,0,0,255},1.f,0};
        p.vertex_shader.spirv=vertex;p.pixel_shader.spirv=pixel;
        const float vertices[][7]={{-1,-1,.5,1,0,0,1},{1,-1,.5,1,0,0,1},{-1,1,.5,1,0,0,1},{1,1,.5,1,0,0,1}};
        p.vertices.resize(sizeof(vertices));std::memcpy(p.vertices.data(),vertices,sizeof(vertices));p.indices={0,1,2,2,1,3};
        session.render_pass(std::span(&p,1));
        if(samples==1)session.retain_postfx_target(9);else session.retain_resolved_target(9);
        DrawPacket copy=p;copy.abi=DrawPacket::Abi::postfx_downsample_v1;copy.frame_id=stale?8:7;
        copy.draw_id=2;copy.samples=1;copy.stride=24;copy.vertex_shader.spirv=copy_vertex;copy.pixel_shader.spirv=copy_pixel;
        const float quad[][6]={{-1,-1,.5,1,0,0},{1,-1,.5,1,1,0},{-1,1,.5,1,0,1},{1,1,.5,1,1,1}};
        copy.vertices.resize(sizeof(quad));std::memcpy(copy.vertices.data(),quad,sizeof(quad));
        TexturePacket t;t.width=t.height=8;t.row_bytes=32;t.rgba.resize(256);copy.textures={t};
        bool rejected=false;Image result{};
        try{result=session.render_postfx_stage_from(copy,9,true);}catch(const Error& e){
            if(e.code!=ErrorCode::invalid_input)throw;rejected=true;
        }
        bool ok=rejected==stale && session.completed_submissions()==(stale?1u:2u);
        // Rejected stale input must not mutate or terminalize the source.
        if(stale && rejected){copy.frame_id=7;result=session.render_postfx_stage_from(copy,9,true);}
        if(!stale || rejected) {
            const std::array<uint8_t,4> red{255,0,0,255};
            ok=ok && result.rgba.size()==256 && session.completed_submissions()==2;
            for(size_t i=0;i<result.rgba.size();i+=4)ok=ok && std::memcmp(result.rgba.data()+i,red.data(),4)==0;
            session.retire_frame();bool retired_rejected=false;
            try{session.render_postfx_stage_from(copy,9,true);}catch(const Error& e){retired_rejected=e.code==ErrorCode::invalid_input;}
            ok=ok && retired_rejected && session.completed_submissions()==2;
        }
        ++cases;if(!ok)++failed;
        std::cout<<"attachment lineage: samples="<<samples<<" stale="<<stale<<" rejected="<<rejected<<" passed="<<ok<<'\n';
    }
    for(uint32_t samples:{1u,2u}) {
        DrawPacket p;p.frame_id=8;p.draw_id=2;p.resource_generation=1;p.abi=samples==1?DrawPacket::Abi::authored_color_v1:DrawPacket::Abi::scene_color_v1;
        p.width=p.height=8;p.samples=samples;p.stride=28;p.viewport={0,0,8,8,0,1};p.scissor={0,0,8,8};
        p.color_write_mask=0;p.initial_clear=DrawPacket::AttachmentClear{{255,0,0,255},1.f,0};
        p.attachment_target=DrawPacket::AttachmentTarget{samples==1?8u:0x10008u,0,64};p.initial_clear_order=1;
        p.vertex_shader.spirv=vertex;p.pixel_shader.spirv=pixel;
        const float vertices[][7]={{-1,-1,.5,1,0,0,1},{1,-1,.5,1,0,0,1},{-1,1,.5,1,0,0,1}};
        p.vertices.resize(sizeof(vertices));std::memcpy(p.vertices.data(),vertices,sizeof(vertices));p.indices={0,1,2};
        auto second=p;second.draw_id=4;second.initial_clear_order=3;second.attachment_target->color=32;second.initial_clear->color={0,255,0,255};
        auto third=second;third.draw_id=6;third.initial_clear_order=5;third.initial_clear->color={0,0,255,255};
        std::vector<DrawPacket> draws={p,second,third};auto legacy=draws;
        bool ok=true;
        {
            RenderSession session;const auto groups=prepare_title_scene_passes(draws);ok=groups.size()==3;
            for(size_t i=0;i<groups.size();++i) {
                const auto [first,end]=groups[i];const auto result=session.render_pass(std::span(draws).subspan(first,end-first));
                for(size_t px=0;px<result.rgba.size();px+=4)
                    ok=ok && result.rgba[px+i]==255 && result.rgba[px+(i+1)%3]==0 && result.rgba[px+(i+2)%3]==0;
                ok=ok && result.rgba.size()==256 && session.completed_submissions()==i+1;
            }
            auto wrong=third;wrong.draw_id=7;wrong.initial_clear.reset();wrong.initial_clear_order=0;wrong.attachment_target->color=0;
            bool rejected=false;try{session.render_pass(std::span(&wrong,1),true);}catch(const Error& e){rejected=e.code==ErrorCode::invalid_input;}
            ok=ok && rejected && session.completed_submissions()==3;
            wrong.attachment_target=third.attachment_target;
            const auto recovered=session.render_pass(std::span(&wrong,1),true);
            ok=ok && recovered.rgba.size()==256 && recovered.rgba[2]==255 && session.completed_submissions()==4;
        }
        {
            RenderSession session;for(auto& draw:legacy){draw.attachment_target.reset();draw.initial_clear_order=0;}
            const auto groups=prepare_title_scene_passes(legacy);const auto control=session.render_pass(legacy);
            ok=ok && groups.size()==1 && control.rgba.size()==256 && session.completed_submissions()==1;
            for(size_t px=0;px<control.rgba.size();px+=4)ok=ok && control.rgba[px]==255 && control.rgba[px+1]==0 && control.rgba[px+2]==0;
        }
        ++cases;if(!ok)++failed;
        std::cout<<"CPU target grouping: samples="<<samples<<" equal_extents=true distinct_targets=2 clears=3 legacy_control_red=true passed="<<ok<<'\n';
    }
    for(uint32_t samples:{1u,2u}) {
        DrawPacket producer;producer.frame_id=12;producer.draw_id=1;producer.resource_generation=1;
        producer.abi=samples==1?DrawPacket::Abi::authored_color_v1:DrawPacket::Abi::scene_color_v1;
        producer.width=producer.height=8;producer.samples=samples;producer.stride=28;
        producer.viewport={0,0,8,8,0,1};producer.scissor={0,0,8,8};producer.color_write_mask=0;
        producer.initial_clear=DrawPacket::AttachmentClear{{255,0,0,255},1.f,0};
        producer.vertex_shader.spirv=vertex;producer.pixel_shader.spirv=pixel;
        const float triangle[][7]={{-1,-1,.5,1,0,0,1},{1,-1,.5,1,0,0,1},{-1,1,.5,1,0,0,1}};
        producer.vertices.resize(sizeof(triangle));std::memcpy(producer.vertices.data(),triangle,sizeof(triangle));producer.indices={0,1,2};
        auto copy=producer;copy.abi=DrawPacket::Abi::postfx_downsample_v1;copy.draw_id=3;copy.samples=1;copy.stride=24;copy.color_write_mask=15;
        copy.vertex_shader.spirv=copy_vertex;copy.pixel_shader.spirv=copy_pixel;
        const float quad[][6]={{-1,-1,.5,1,0,0},{1,-1,.5,1,1,0},{-1,1,.5,1,0,1},{1,1,.5,1,1,1}};
        copy.vertices.resize(sizeof(quad));std::memcpy(copy.vertices.data(),quad,sizeof(quad));copy.indices={0,1,2,2,1,3};
        TexturePacket texture;texture.width=texture.height=8;texture.row_bytes=32;texture.rgba.resize(256);
        for(size_t i=0;i<256;i+=4){texture.rgba[i+1]=255;texture.rgba[i+3]=255;}
        copy.textures={texture};copy.postfx_source_draws=std::array<uint64_t,2>{1,0};
        bool ok=true;
        {
            RenderSession session;session.render_pass(std::span(&producer,1));
            if(samples==1)session.retain_postfx_target(1);else session.retain_resolved_target(1);
            auto wrong=copy;(*wrong.postfx_source_draws)[0]=2;bool rejected=false;
            try{session.render_postfx_stage_from(wrong,title_postfx_source_key(wrong,0,1),true);}
            catch(const Error& e){rejected=e.code==ErrorCode::invalid_input;}
            ok=rejected && session.completed_submissions()==1;
            const auto image=session.render_postfx_stage_from(copy,title_postfx_source_key(copy,0,1),true);
            ok=ok && image.rgba.size()==256 && session.completed_submissions()==2;
            for(size_t i=0;i<image.rgba.size();i+=4)ok=ok && image.rgba[i]==255 && image.rgba[i+1]==0;
        }
        {
            RenderSession session;copy.postfx_source_draws.reset();
            const auto image=session.render_postfx_stage(copy,false,true);
            ok=ok && image.rgba.size()==256;
            for(size_t i=0;i<image.rgba.size();i+=4)ok=ok && image.rgba[i]==0 && image.rgba[i+1]==255;
        }
        ++cases;if(!ok)++failed;
        std::cout<<"CPU postfx dependency: samples="<<samples<<" native_red=true captured_control_green=true mismatch_recovery=true passed="<<ok<<'\n';
    }
    std::cout<<"attachment lineage GPU cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
