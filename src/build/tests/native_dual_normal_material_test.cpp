#include "native_renderer/renderer.h"
#include "native_renderer/scene_color_capture_adapter.h"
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
// Expected observations from the owner A670/D730 programs, evaluated on the
// synthetic inputs below with independently executed texture coordinates.
// No proprietary program instructions or textures are part of this fixture.
constexpr uint8_t expected[][4]={
    {6,16,28,84},
    {4,11,20,62},
    {7,17,28,84},
    {4,11,20,62},
    {6,17,28,84},
    {4,11,20,62},
    {7,17,29,84},
    {4,11,20,62},
    {5,14,24,84},
    {3,9,16,62},
    {5,14,24,84},
    {3,9,17,62},
    {5,14,24,84},
    {3,9,17,62},
    {5,14,24,84},
    {3,9,17,62},
    {6,16,28,84},
    {4,11,19,62},
    {6,16,28,84},
    {4,11,19,62},
    {6,16,28,84},
    {4,11,19,62},
    {6,17,28,84},
    {4,11,20,62},
    {5,13,23,84},
    {3,9,16,62},
    {5,14,24,84},
    {3,9,16,62},
    {5,13,24,84},
    {3,9,16,62},
    {5,14,24,84},
    {3,9,16,62},
    {6,17,29,84},
    {4,11,20,62},
    {6,17,29,84},
    {4,11,20,62},
    {6,17,29,84},
    {4,11,20,62},
    {6,17,29,84},
    {4,11,20,62},
    {5,14,25,84},
    {3,9,17,62},
    {5,14,25,84},
    {3,9,17,62},
    {5,14,25,84},
    {3,9,17,62},
    {5,14,25,84},
    {3,9,17,62},
    {6,17,29,84},
    {4,11,20,62},
    {6,17,29,84},
    {4,11,20,62},
    {6,17,29,84},
    {4,11,20,62},
    {6,17,29,84},
    {4,11,20,62},
    {5,14,24,84},
    {3,9,17,62},
    {5,14,24,84},
    {3,9,17,62},
    {5,14,24,84},
    {3,9,17,62},
    {5,14,24,84},
    {3,9,17,62},
    {6,15,26,84},
    {4,10,18,62},
    {7,17,27,84},
    {4,11,19,62},
    {6,16,27,84},
    {4,11,19,62},
    {7,17,28,84},
    {4,11,19,62},
    {5,12,22,84},
    {3,8,16,62},
    {6,14,23,84},
    {4,9,16,62},
    {5,13,23,84},
    {3,9,16,62},
    {5,14,24,84},
    {3,9,16,62},
    {6,15,26,84},
    {4,10,18,62},
    {7,16,27,84},
    {4,11,19,62},
    {6,15,27,84},
    {4,10,19,62},
    {6,16,27,84},
    {4,11,19,62},
    {5,12,22,84},
    {3,8,15,62},
    {5,13,23,84},
    {3,9,16,62},
    {5,13,23,84},
    {3,8,16,62},
    {5,14,23,84},
    {3,9,16,62},
    {6,15,26,84},
    {4,10,18,62},
    {6,16,27,84},
    {4,10,19,62},
    {6,15,27,84},
    {4,10,19,62},
    {6,16,27,84},
    {4,10,19,62},
    {5,12,22,84},
    {3,8,15,62},
    {5,13,22,84},
    {3,8,15,62},
    {5,13,22,84},
    {3,8,15,62},
    {5,13,23,84},
    {3,8,16,62},
    {6,15,26,84},
    {4,10,18,62},
    {6,16,27,84},
    {4,10,19,62},
    {6,15,27,84},
    {4,10,19,62},
    {6,16,27,84},
    {4,10,19,62},
    {5,12,22,84},
    {3,8,15,62},
    {5,13,22,84},
    {3,8,15,62},
    {5,13,22,84},
    {3,8,15,62},
    {5,13,23,84},
    {3,8,16,62},
    {6,16,28,84},
    {4,11,20,62},
    {7,17,29,84},
    {5,12,20,62},
    {6,17,29,84},
    {4,12,21,62},
    {7,17,29,84},
    {4,12,21,62},
    {5,14,24,84},
    {4,9,17,62},
    {5,14,24,84},
    {4,10,17,62},
    {5,14,24,84},
    {4,10,17,62},
    {5,14,24,84},
    {4,10,17,62},
    {6,16,28,84},
    {4,11,20,62},
    {6,17,28,84},
    {4,11,20,62},
    {6,16,28,84},
    {4,11,20,62},
    {6,17,28,84},
    {4,11,20,62},
    {5,13,23,84},
    {3,9,17,62},
    {5,14,24,84},
    {3,9,17,62},
    {5,14,24,84},
    {3,9,17,62},
    {5,14,24,84},
    {3,9,17,62},
    {4,11,21,68},
    {3,8,16,54},
    {4,12,21,68},
    {3,9,16,54},
    {4,12,21,68},
    {3,8,16,54},
    {4,12,21,68},
    {3,9,16,54},
    {3,9,17,68},
    {2,7,13,54},
    {4,10,17,68},
    {2,7,13,54},
    {3,10,18,68},
    {2,7,13,54},
    {4,10,18,68},
    {2,7,13,54},
    {4,11,21,68},
    {3,8,16,54},
    {4,12,21,68},
    {3,8,16,54},
    {4,11,21,68},
    {3,8,16,54},
    {4,12,21,68},
    {3,8,16,54},
    {3,9,17,68},
    {2,7,13,54},
    {3,9,17,68},
    {2,7,13,54},
    {3,9,17,68},
    {2,7,13,54},
    {3,9,17,68},
    {2,7,13,54},
};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Dual normal shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Dual normal shader read");return s;
}
void word(std::vector<uint8_t>& b,uint32_t v) {for(int shift=24;shift>=0;shift-=8)b.push_back(uint8_t(v>>shift));}
DrawPacket fixture(const std::filesystem::path& dir,unsigned test) {
    const auto mode=test/32;
    SceneEnvironmentCapture c;c.frame=1;c.order=1;c.vertex_shader_hash=0xA67094102B3B810Aull;c.pixel_shader_hash=0xD730066814D6E6F3ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.mode_control=4;c.color_control=0x87000004;
    c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    const float positions[4][3]={{-1,-1,.5f},{1,-1,.5f},{-1,1,.5f},{1,1,.5f}};
    for(const auto& position:positions) {
        for(float x:position)word(c.guest_vertices,std::bit_cast<uint32_t>(x));
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,1023);word(c.guest_vertices,1023u<<11);
        word(c.guest_vertices,0xe060a0c0);
        for(unsigned uv=0;uv<5;++uv)word(c.guest_vertices,(test&(1u<<uv))?0x3a003400:0x34003a00);
    }
    auto constant=[&](unsigned i,std::array<float,4> value){c.pixel_constants[i]=std::bit_cast<std::array<uint32_t,4>>(value);};
    constant(0,{mode==4?0.f:mode==5?4.f:2.f,0,0,0});
    constant(1,{.3f,.4f,.5f,.75f});constant(2,{.75f,1.25f,1.75f,0});constant(3,{.1f,.2f,.3f,0});
    constant(4,{.4f,.25f,.35f,mode==1?0.f:mode==2?3.f:1.f});constant(5,{1.5f,.5f,2,0});
    constant(6,{.2f,.1f,.3f,0});
    constant(177,{0,0,mode==3?1.f:-1.f,0});constant(178,{.12f,.1f,.08f,0});constant(207,{.15f,.2f,.25f,0});
    for(unsigned i=208;i<216;++i)constant(i,{(i-207)*.007f,(i-206)*.005f,(i-205)*.003f,0});
    constant(243,{3,4,5,0});constant(254,{mode==5?.07f:0.f,mode==5?1.7f:2.f,0,0});
    constant(255,{mode==5?2.5f:3.f,mode==5?1.2f:1.f,mode==5?.1f:0.f,-1});
    // Distinct pixels in every slot expose UV aliasing, sampler binding
    // overlap with constants, and mixing either tangent basis incorrectly.
    for(unsigned slot=0;slot<9;++slot) {
        TexturePacket t;t.width=t.height=2;t.row_bytes=8;
        if(mode==5)t.min_filter=t.mag_filter=TexturePacket::Filter::linear;
        for(unsigned texel=0;texel<4;++texel)for(unsigned channel=0;channel<4;++channel)
            t.rgba.push_back(uint8_t(16+(17+slot*13+texel*29+channel*7)%97));
        c.textures.push_back(std::move(t));
    }
    auto p=adapt_scene_environment_capture(std::move(c),shader(dir,"scene_material_a670.vert.spv"),shader(dir,"scene_material_d730.frag.spv"));
    // Keep pixel inputs uniform while testing nonzero specular exponents.
    // Source-to-native world-position transport is covered by CPU/live proofs.
    for(size_t start=0;start<p.vertices.size();start+=p.stride)for(size_t offset:{96u,112u,128u})
        std::fill_n(p.vertices.begin()+start+offset,4,0);
    p.initial_color.clear();p.initial_depth.clear();p.initial_clear=DrawPacket::AttachmentClear{};return p;
}
}
int main(int argc,char** argv) {try {
    const auto* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
    RenderSession session;unsigned failed=0;
    for(unsigned test=0;test<std::size(expected);++test) {
        auto packet=fixture(argv[1],test);const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"Dual normal readback shape");
        unsigned wrong=0;
        for(unsigned sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=.5f;
            for(unsigned channel=0;channel<4;++channel)differs|=std::abs(int(image.sample_rgba[sample*4+channel])-expected[test][channel])>1;
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<"Dual normal case="<<test<<" wrong_samples="<<wrong<<" first_rgba=";
            for(unsigned k=0;k<4;++k)std::cerr<<unsigned(image.sample_rgba[k])<<',';std::cerr<<'\n';}
    }
    std::cout<<"Dual normal GPU cases="<<std::size(expected)<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
