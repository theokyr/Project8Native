#include "native_renderer/renderer.h"
#include "native_renderer/scene_color_capture_adapter.h"
#include <cstring>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string_view>
using namespace thps::native_renderer;
namespace {
// Expected observations from the owner 8ACF/B994 programs, evaluated on the
// synthetic inputs below with independently executed texture coordinates.
// No proprietary program instructions or textures are part of this fixture.
constexpr uint8_t expected[][5]={
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,22,1},
    {32,39,63,33,1},
    {47,55,87,45,1},
    {12,17,31,18,1},
    {9,23,39,22,1},
    {18,39,63,33,1},
    {26,55,87,45,1},
    {6,17,31,18,1},
    {17,23,39,22,1},
    {32,39,63,33,1},
    {47,55,87,45,1},
    {12,17,31,18,1},
    {9,23,39,22,1},
    {18,39,63,33,1},
    {26,55,87,45,1},
    {6,17,31,18,1},
    {31,79,151,173,0},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {31,79,151,173,0},
    {29,70,133,152,1},
    {31,69,130,146,1},
    {36,71,130,144,1},
    {29,71,135,155,1},
    {28,70,133,152,1},
    {28,69,130,146,1},
    {29,71,130,144,1},
    {28,71,135,155,1},
    {29,70,133,152,1},
    {31,69,130,146,1},
    {36,71,130,144,1},
    {29,71,135,155,1},
    {28,70,133,152,1},
    {28,69,130,146,1},
    {29,71,130,144,1},
    {28,71,135,155,1},
    {17,23,39,40,1},
    {25,31,51,51,1},
    {32,39,63,62,1},
    {27,33,55,55,1},
    {9,23,39,40,1},
    {13,31,51,51,1},
    {17,39,63,62,1},
    {15,33,55,55,1},
    {17,23,39,40,1},
    {25,31,51,51,1},
    {32,39,63,62,1},
    {27,33,55,55,1},
    {9,23,39,40,1},
    {13,31,51,51,1},
    {17,39,63,62,1},
    {15,33,55,55,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
    {17,23,39,40,1},
    {32,39,63,62,1},
    {47,55,87,84,1},
    {12,17,31,33,1},
    {9,23,39,40,1},
    {18,39,63,62,1},
    {26,55,87,84,1},
    {6,17,31,33,1},
};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Biased texture shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Biased texture shader read");return s;
}
void word(std::vector<uint8_t>& b,uint32_t v) {for(int shift=24;shift>=0;shift-=8)b.push_back(uint8_t(v>>shift));}

DrawPacket fixture(const std::filesystem::path& dir,unsigned test) {
    const auto mode=test/16;
    SceneEnvironmentCapture c;c.frame=1;c.order=1;c.vertex_shader_hash=0x8ACF7AAA9CA51833ull;c.pixel_shader_hash=0xB994B31B816FDB77ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.mode_control=4;c.color_control=mode==4?0x8700000c:0x87000004;
    c.blend_control=mode==5?0x07060706:0x10001;c.alpha_reference_bits=std::bit_cast<uint32_t>(.23f);
    c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    c.vertex_constants[0][0]=std::bit_cast<uint32_t>(1.f);
    c.vertex_constants[255][0]=std::bit_cast<uint32_t>(mode==1?.0625f:mode==10?.375f:mode==11?-.125f:-.0625f);
    if(mode==7)for(unsigned i=216;i<220;++i)c.vertex_constants[i].fill(0x7fc00000);
    if(mode==8){c.vertex_constants[0][0]=0x7fc00000;c.vertex_constants[255][0]=0;}
    if(mode==9){c.vertex_constants[0][0]=0x00400000;c.vertex_constants[255][0]=0x7f800000;}
    const float positions[4][3]={{-1,-1,.5f},{1,-1,.5f},{-1,1,.5f},{1,1,.5f}};
    for(const auto& position:positions) {
        for(float x:position)word(c.guest_vertices,std::bit_cast<uint32_t>(x));
        word(c.guest_vertices,511u<<22);
        word(c.guest_vertices,((mode==2 || !(test&8)?0u:224u)<<24)|((test&4?96u:176u)<<16)|(160u<<8)|192u);
        uint32_t uv=0;
        for(unsigned k=0;k<2;++k) {
            const bool high=test&(1u<<k);const uint32_t half=mode==6?(high?0x37fc:0x9419):(high?0x3a00:0x3400);
            uv=(uv<<16)|half;
        }
        word(c.guest_vertices,uv);
    }
    auto constant=[&](unsigned i,std::array<float,4> value){c.pixel_constants[i]=std::bit_cast<std::array<uint32_t,4>>(value);};
    constant(0,{.75f,.9f,1.1f,mode==3?.4f:.75f});
    for(unsigned slot=0;slot<1;++slot) {
        TexturePacket t;t.width=t.height=2;t.row_bytes=8;
        if(mode==6)t.min_filter=t.mag_filter=TexturePacket::Filter::linear;
        for(unsigned texel=0;texel<4;++texel)for(unsigned channel=0;channel<4;++channel)
            t.rgba.push_back(uint8_t(16+(17+slot*13+texel*29+channel*7)%97));
        c.textures.push_back(std::move(t));
    }
    auto p=adapt_scene_environment_capture(std::move(c),shader(dir,"scene_textured.vert.spv"),shader(dir,"scene_material_b994.frag.spv"));
    p.initial_color.clear();p.initial_depth.clear();p.initial_clear=DrawPacket::AttachmentClear{{31,79,151,173},.75f,0};return p;
}
}
int main(int argc,char** argv) {try {
    const auto* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
    RenderSession session;unsigned failed=0;
    for(unsigned test=0;test<std::size(expected);++test) {
        auto packet=fixture(argv[1],test);const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"Biased texture readback shape");
        unsigned wrong=0;
        for(unsigned sample=0;sample<128;++sample) {
            const auto mode=test/16;const float bias=mode==1?.0625f:mode==10?.375f:mode==11?-.125f:(mode==8||mode==9)?0.f:-.0625f;
            bool differs=image.depth[sample]!=(expected[test][4]?.5f+bias:.75f);
            for(unsigned channel=0;channel<4;++channel)differs|=std::abs(int(image.sample_rgba[sample*4+channel])-expected[test][channel])>1;
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<"Biased texture case="<<test<<" wrong_samples="<<wrong<<" first_depth="<<image.depth[0]<<" first_rgba=";
            for(unsigned k=0;k<4;++k)std::cerr<<unsigned(image.sample_rgba[k])<<',';std::cerr<<'\n';}
    }
    std::cout<<"Biased texture GPU cases="<<std::size(expected)<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
