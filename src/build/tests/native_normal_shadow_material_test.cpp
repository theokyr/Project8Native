#include "native_renderer/renderer.h"
#include "native_renderer/scene_shadow_layered_capture.h"
#include <cstring>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>
using namespace thps::native_renderer;
namespace {
// Expected observations from the owner F32F/F969 programs, evaluated on the
// synthetic inputs below with independently executed texture coordinates.
// No proprietary program instructions or textures are part of this fixture.
constexpr uint8_t expected[][5]={
    {18,32,41,84,1},
    {12,21,28,62,1},
    {25,46,31,84,1},
    {16,31,20,62,1},
    {18,32,40,84,1},
    {12,21,27,62,1},
    {25,46,30,84,1},
    {16,31,20,62,1},
    {19,34,43,84,1},
    {13,22,30,62,1},
    {26,48,33,84,1},
    {18,33,22,62,1},
    {18,32,41,84,1},
    {12,21,28,62,1},
    {25,46,31,84,1},
    {16,31,21,62,1},
    {18,32,40,84,1},
    {12,21,27,62,1},
    {25,46,30,84,1},
    {16,31,20,62,1},
    {18,32,40,84,1},
    {12,21,27,62,1},
    {25,46,30,84,1},
    {16,31,20,62,1},
    {18,32,40,84,1},
    {12,21,27,62,1},
    {25,46,30,84,1},
    {16,31,20,62,1},
    {18,32,40,84,1},
    {12,21,27,62,1},
    {25,46,30,84,1},
    {16,31,20,62,1},
    {18,33,42,84,1},
    {12,21,29,62,1},
    {25,47,32,84,1},
    {17,32,21,62,1},
    {18,32,40,84,1},
    {12,21,27,62,1},
    {25,46,30,84,1},
    {16,31,20,62,1},
    {19,33,43,84,1},
    {13,22,29,62,1},
    {26,48,33,84,1},
    {17,32,22,62,1},
    {18,32,41,84,1},
    {12,21,28,62,1},
    {25,46,31,84,1},
    {16,31,20,62,1},
    {18,32,40,84,1},
    {12,21,27,62,1},
    {25,46,30,84,1},
    {16,31,20,62,1},
    {18,32,40,84,1},
    {12,21,27,62,1},
    {25,46,30,84,1},
    {16,31,20,62,1},
    {19,34,43,84,1},
    {13,22,30,62,1},
    {26,48,33,84,1},
    {18,33,22,62,1},
    {18,32,41,84,1},
    {12,21,28,62,1},
    {25,46,31,84,1},
    {16,31,21,62,1},
    {19,34,44,84,1},
    {16,24,33,62,1},
    {26,49,34,84,1},
    {21,35,25,62,1},
    {18,32,41,84,1},
    {14,22,29,62,1},
    {25,47,31,84,1},
    {18,32,22,62,1},
    {19,34,44,84,1},
    {16,24,33,62,1},
    {26,49,34,84,1},
    {21,35,25,62,1},
    {18,32,41,84,1},
    {14,22,29,62,1},
    {25,47,31,84,1},
    {18,32,22,62,1},
    {19,34,44,84,1},
    {16,24,33,62,1},
    {26,49,34,84,1},
    {21,35,25,62,1},
    {18,32,41,84,1},
    {14,22,29,62,1},
    {25,47,31,84,1},
    {18,32,22,62,1},
    {19,34,44,84,1},
    {16,24,33,62,1},
    {26,49,34,84,1},
    {21,35,25,62,1},
    {18,32,41,84,1},
    {14,22,29,62,1},
    {25,47,31,84,1},
    {18,32,22,62,1},
    {19,34,44,84,1},
    {16,24,33,62,1},
    {26,49,34,84,1},
    {21,35,25,62,1},
    {18,32,41,84,1},
    {14,22,29,62,1},
    {25,47,31,84,1},
    {18,32,22,62,1},
    {19,34,44,84,1},
    {16,24,33,62,1},
    {26,49,34,84,1},
    {21,35,25,62,1},
    {18,32,41,84,1},
    {14,22,29,62,1},
    {25,47,31,84,1},
    {18,32,22,62,1},
    {18,33,42,84,1},
    {15,23,31,62,1},
    {25,48,32,84,1},
    {19,33,24,62,1},
    {18,32,41,84,1},
    {14,22,29,62,1},
    {25,47,31,84,1},
    {18,32,21,62,1},
    {19,34,44,84,1},
    {16,24,33,62,1},
    {26,49,34,84,1},
    {21,35,25,62,1},
    {18,32,41,84,1},
    {14,22,29,62,1},
    {25,47,31,84,1},
    {18,32,22,62,1},
    {16,30,38,84,1},
    {10,19,26,62,1},
    {23,45,28,84,1},
    {15,30,19,62,1},
    {16,30,38,84,1},
    {10,19,26,62,1},
    {23,45,28,84,1},
    {15,30,19,62,1},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {16,30,38,84,1},
    {10,19,26,62,1},
    {23,45,28,84,1},
    {15,30,19,62,1},
    {16,30,38,84,1},
    {10,19,26,62,1},
    {23,45,28,84,1},
    {15,30,19,62,1},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {16,30,38,84,1},
    {10,19,26,62,1},
    {23,45,28,84,1},
    {15,30,19,62,1},
    {16,30,38,84,1},
    {10,19,26,62,1},
    {23,45,28,84,1},
    {15,30,19,62,1},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {16,30,38,84,1},
    {10,19,26,62,1},
    {23,45,28,84,1},
    {15,30,19,62,1},
    {16,30,38,84,1},
    {10,19,26,62,1},
    {23,45,28,84,1},
    {15,30,19,62,1},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {26,65,119,145,1},
    {26,66,124,148,1},
    {28,68,117,145,1},
    {27,68,123,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
    {26,65,120,145,1},
    {26,66,124,148,1},
    {28,68,117,145,1},
    {27,68,123,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
    {26,65,119,145,1},
    {26,66,124,148,1},
    {28,68,117,145,1},
    {27,68,123,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
    {26,65,120,145,1},
    {26,66,124,148,1},
    {28,68,117,145,1},
    {27,68,123,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
    {26,64,119,145,1},
    {26,66,124,148,1},
    {28,67,117,145,1},
    {27,68,122,148,1},
};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Normal shadow shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Normal shadow shader read");return s;
}
void word(std::vector<uint8_t>& b,uint32_t v) {for(int shift=24;shift>=0;shift-=8)b.push_back(uint8_t(v>>shift));}
DrawPacket fixture(const std::filesystem::path& dir,unsigned test) {
    const auto mode=test/64;const auto variant=(test>>3)&7;
    SceneShadowLayeredCapture c;c.frame=1;c.order=3;c.vertex_shader_hash=0xF32F76C4903921CAull;c.pixel_shader_hash=0xF96977A860B352F2ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.mode_control=4;c.color_control=mode==2?0x8700000c:0x87000004;
    c.blend_control=mode==3?0x07060706:0x10001;c.scissor={0,0,8,8};
    c.alpha_reference_bits=std::bit_cast<uint32_t>((variant&1)?.5f:.1f);
    c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{144u,148u,216u,220u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    c.vertex_constants[255]=std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{.5f,-.5f,0,0});
    const float positions[4][3]={{-1,-1,.5f},{1,-1,.5f},{-1,1,.5f},{1,1,.5f}};
    for(const auto& position:positions) {
        for(float x:position)word(c.guest_vertices,std::bit_cast<uint32_t>(x));
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,1023);word(c.guest_vertices,0xdeadc0de);
        word(c.guest_vertices,0xe060a0c0);
        for(unsigned uv=0;uv<3;++uv)word(c.guest_vertices,(test&(1u<<uv))?0x3a003400:0x34003a00);
    }
    auto constant=[&](unsigned i,std::array<float,4> value){c.pixel_constants[i]=std::bit_cast<std::array<uint32_t,4>>(value);};
    constant(0,{mode==1?0.f:mode==3?4.f:2.f,0,0,0});
    constant(1,{.75f,.9f,1.1f,.75f});constant(2,{.75f,1.25f,1.75f,0});constant(3,{.7f,.5f,.9f,0});
    constant(177,{0,0,mode==2?1.f:-1.f,0});constant(178,{.45f,.3f,.2f,0});constant(207,{.4f,.3f,.2f,0});
    for(unsigned i=208;i<216;++i)constant(i,{(i-207)*.007f,(i-206)*.005f,(i-205)*.003f,0});
    constant(243,{3,4,5,0});constant(141,{0,0,mode==1?1.f:10.f,mode==1?10.f:20.f});constant(143,{4,2,0,0});
    constant(254,{mode==3?-.07f:0.f,-.5f,mode==3?1.7f:2.f,.1f});constant(255,{mode==3?3.3f:3.f,mode==3?1.2f:1.f,5,-1});
    // Distinct pixels in every slot expose UV aliasing, sampler binding
    // overlap with constants, and mixing either tangent basis incorrectly.
    for(unsigned slot=0;slot<5;++slot) {
        TexturePacket t;t.width=t.height=2;t.row_bytes=8;
        if(mode==3)t.min_filter=t.mag_filter=TexturePacket::Filter::linear;
        for(unsigned texel=0;texel<4;++texel)for(unsigned channel=0;channel<4;++channel)
            t.rgba.push_back(uint8_t(16+(17+slot*13+texel*29+channel*7)%97));
        c.textures.push_back(std::move(t));
    }
    auto p=adapt_scene_shadow_layered_capture(std::move(c),shader(dir,"scene_material_f32f.vert.spv"),shader(dir,"scene_material_f969.frag.spv"));
    // Isolate source pixel behavior with uniform projected inputs. CPU/live
    // proofs independently verify the world and shadow projection transforms.
    constexpr float points[8][3]={{.5f,.5f,.5f},{.375f,.625f,.375f},{0,.5f,.625f},{1,.5f,.875f},
        {.25f,-.125f,.5f},{.75f,.375f,1},{.3749f,.6249f,.625f},{.625f,.375f,-.125f}};
    for(size_t start=0;start<p.vertices.size();start+=p.stride) {
        ShadowLayeredVertex vertex;std::memcpy(&vertex,p.vertices.data()+start,sizeof(vertex));vertex.world={};
        std::copy_n(points[variant],3,vertex.shadow[0].begin());
        vertex.shadow[1]={.25f+.125f*(variant%4),.375f+.25f*((variant/2)%2),(variant&1)?.375f:.625f};
        std::memcpy(p.vertices.data()+start,&vertex,sizeof(vertex));
    }
    p.initial_color.clear();p.initial_depth.clear();p.initial_clear=DrawPacket::AttachmentClear{{31,79,151,173},.75f,0};return p;
}
DrawPacket shadow(const std::filesystem::path& dir,unsigned cascade) {
    const unsigned size=cascade?2:4;
    DrawPacket p;p.abi=DrawPacket::Abi::scene_depth_v1;p.frame_id=1;p.draw_id=cascade+1;p.resource_generation=1;
    p.width=p.height=size;p.samples=2;p.stride=28;p.viewport={0,0,float(size),float(size),0,1};p.scissor={0,0,int(size),int(size)};
    p.initial_clear=DrawPacket::AttachmentClear{};p.depth_test=p.depth_write=true;p.color_write_mask=0;
    p.vertex_shader=shader(dir,"scene_depth.vert.spv");p.pixel_shader=shader(dir,"scene_depth.frag.spv");
    std::vector<std::array<float,7>> vertices;
    for(unsigned y=0;y<size;++y)for(unsigned x=0;x<size;++x) {
        const float z=.125f+.25f*((cascade?3-x+2*y:x+2*y)%4);
        const uint32_t first=uint32_t(vertices.size());
        for(unsigned corner=0;corner<4;++corner)vertices.push_back({2.f*(x+(corner&1))/size-1,1-2.f*(y+(corner>>1))/size,z,0,0,0,0});
        for(unsigned index:{0u,1u,2u,2u,1u,3u})p.indices.push_back(first+index);
    }
    p.vertices.resize(vertices.size()*28);std::memcpy(p.vertices.data(),vertices.data(),p.vertices.size());return p;
}

}
int main(int argc,char** argv) {try {
    const auto* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
    RenderSession session;unsigned failed=0;
    for(unsigned test=0;test<std::size(expected);++test) {
        for(unsigned cascade=0;cascade<2;++cascade){auto depth=shadow(argv[1],cascade);session.render_pass(std::span(&depth,1));}
        auto packet=fixture(argv[1],test);const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"Normal shadow readback shape");
        unsigned wrong=0;
        for(unsigned sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=(expected[test][4]?.5f:.75f);
            for(unsigned channel=0;channel<4;++channel)differs|=std::abs(int(image.sample_rgba[sample*4+channel])-expected[test][channel])>1;
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<"Normal shadow case="<<test<<" wrong_samples="<<wrong<<" first_rgba=";
            for(unsigned k=0;k<4;++k)std::cerr<<unsigned(image.sample_rgba[k])<<',';std::cerr<<'\n';}
    }
    std::cout<<"Normal shadow GPU cases="<<std::size(expected)<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
