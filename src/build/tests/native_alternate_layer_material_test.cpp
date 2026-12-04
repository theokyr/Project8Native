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
#include <string_view>
using namespace thps::native_renderer;
namespace {
// Expected observations from the owner 0C9/B3FC programs, evaluated on the
// synthetic inputs below with independently executed texture coordinates.
// No proprietary program instructions or textures are part of this fixture.
constexpr uint8_t expected[][5]={
    {19,34,43,84,1},
    {13,24,31,62,1},
    {19,34,43,84,1},
    {13,24,31,62,1},
    {19,35,42,84,1},
    {13,25,31,62,1},
    {18,35,42,84,1},
    {13,26,31,62,1},
    {26,49,33,84,1},
    {17,35,24,62,1},
    {25,49,33,84,1},
    {17,35,24,62,1},
    {26,50,33,84,1},
    {18,36,24,62,1},
    {25,50,32,84,1},
    {17,37,24,62,1},
    {18,33,41,84,1},
    {12,23,30,62,1},
    {18,33,41,84,1},
    {12,23,30,62,1},
    {18,33,40,84,1},
    {12,24,29,62,1},
    {17,33,40,84,1},
    {12,24,30,62,1},
    {25,47,31,84,1},
    {17,34,23,62,1},
    {24,47,31,84,1},
    {17,34,23,62,1},
    {25,48,31,84,1},
    {17,34,22,62,1},
    {24,48,30,84,1},
    {17,35,23,62,1},
    {17,31,39,84,1},
    {11,22,28,62,1},
    {17,31,39,84,1},
    {11,22,28,62,1},
    {17,31,38,84,1},
    {11,22,28,62,1},
    {16,31,38,84,1},
    {11,23,28,62,1},
    {23,46,29,84,1},
    {16,32,21,62,1},
    {23,46,29,84,1},
    {16,33,21,62,1},
    {23,46,29,84,1},
    {16,33,21,62,1},
    {23,46,28,84,1},
    {16,34,21,62,1},
    {17,31,39,84,1},
    {11,22,28,62,1},
    {17,31,39,84,1},
    {11,22,28,62,1},
    {17,31,38,84,1},
    {11,22,28,62,1},
    {16,31,38,84,1},
    {11,23,28,62,1},
    {23,46,29,84,1},
    {16,32,21,62,1},
    {23,46,29,84,1},
    {16,33,21,62,1},
    {23,46,29,84,1},
    {16,33,21,62,1},
    {23,46,28,84,1},
    {16,34,21,62,1},
    {12,23,31,84,1},
    {8,16,22,62,1},
    {12,23,31,84,1},
    {8,16,22,62,1},
    {12,23,30,84,1},
    {8,17,22,62,1},
    {12,23,30,84,1},
    {8,17,22,62,1},
    {19,38,21,84,1},
    {13,27,15,62,1},
    {19,38,21,84,1},
    {13,27,15,62,1},
    {19,38,21,84,1},
    {13,28,15,62,1},
    {19,38,20,84,1},
    {13,28,15,62,1},
    {12,23,31,84,1},
    {8,16,22,62,1},
    {12,23,31,84,1},
    {8,16,22,62,1},
    {12,23,30,84,1},
    {8,17,22,62,1},
    {12,23,30,84,1},
    {8,17,22,62,1},
    {19,38,21,84,1},
    {13,27,15,62,1},
    {19,38,21,84,1},
    {13,27,15,62,1},
    {19,38,21,84,1},
    {13,28,15,62,1},
    {19,38,20,84,1},
    {13,28,15,62,1},
    {19,35,41,84,1},
    {13,26,30,62,1},
    {17,35,40,84,1},
    {13,27,31,62,1},
    {18,39,34,84,1},
    {14,31,25,62,1},
    {13,38,28,84,1},
    {12,37,27,62,1},
    {25,51,32,84,1},
    {18,37,23,62,1},
    {24,50,31,84,1},
    {17,39,24,62,1},
    {25,56,26,84,1},
    {19,45,19,62,1},
    {18,54,22,84,1},
    {17,53,21,62,1},
    {18,33,39,84,1},
    {12,24,29,62,1},
    {17,33,38,84,1},
    {12,26,29,62,1},
    {17,37,32,84,1},
    {13,30,24,62,1},
    {12,36,27,84,1},
    {12,35,26,62,1},
    {25,49,30,84,1},
    {17,36,22,62,1},
    {23,48,29,84,1},
    {17,37,22,62,1},
    {24,54,24,84,1},
    {18,43,18,62,1},
    {17,52,21,84,1},
    {16,51,20,62,1},
    {19,34,43,84,1},
    {13,24,31,62,1},
    {19,34,43,84,1},
    {13,24,31,62,1},
    {19,35,42,84,1},
    {13,25,31,62,1},
    {18,35,42,84,1},
    {13,26,31,62,1},
    {26,49,33,84,1},
    {17,35,24,62,1},
    {25,49,33,84,1},
    {17,35,24,62,1},
    {26,50,33,84,1},
    {18,36,24,62,1},
    {25,50,32,84,1},
    {17,37,24,62,1},
    {18,33,41,84,1},
    {12,23,30,62,1},
    {18,33,41,84,1},
    {12,23,30,62,1},
    {18,33,40,84,1},
    {12,24,29,62,1},
    {17,33,40,84,1},
    {12,24,30,62,1},
    {25,47,31,84,1},
    {17,34,23,62,1},
    {24,47,31,84,1},
    {17,34,23,62,1},
    {25,48,31,84,1},
    {17,34,22,62,1},
    {24,48,30,84,1},
    {17,35,23,62,1},
    {27,64,116,144,1},
    {27,66,122,146,1},
    {27,64,115,144,1},
    {27,66,122,146,1},
    {27,64,115,144,1},
    {27,66,122,146,1},
    {27,64,115,144,1},
    {27,66,122,146,1},
    {29,69,112,144,1},
    {28,68,120,146,1},
    {29,69,112,144,1},
    {28,68,120,146,1},
    {29,69,112,144,1},
    {28,68,120,146,1},
    {29,69,112,144,1},
    {28,69,120,146,1},
    {27,64,115,144,1},
    {26,65,121,146,1},
    {27,64,115,144,1},
    {26,65,121,146,1},
    {27,64,115,144,1},
    {26,65,121,146,1},
    {26,64,114,144,1},
    {26,66,121,146,1},
    {29,69,112,144,1},
    {28,68,120,146,1},
    {29,69,112,144,1},
    {28,68,120,146,1},
    {29,69,111,144,1},
    {28,68,120,146,1},
    {29,69,111,144,1},
    {28,68,120,146,1},
    {19,34,43,84,1},
    {11,21,27,55,1},
    {19,34,43,84,1},
    {11,21,27,55,1},
    {19,35,43,84,1},
    {11,21,27,55,1},
    {18,34,42,84,1},
    {11,21,27,55,1},
    {22,42,47,84,1},
    {13,25,29,55,1},
    {22,42,46,84,1},
    {13,25,29,55,1},
    {22,42,46,84,1},
    {13,26,29,55,1},
    {22,42,46,84,1},
    {13,26,29,55,1},
    {19,35,44,84,1},
    {11,21,28,55,1},
    {19,35,44,84,1},
    {11,21,28,55,1},
    {19,35,43,84,1},
    {11,22,28,55,1},
    {19,35,43,84,1},
    {11,22,27,55,1},
    {23,42,47,84,1},
    {13,26,30,55,1},
    {22,42,47,84,1},
    {13,26,30,55,1},
    {23,43,47,84,1},
    {13,26,30,55,1},
    {22,42,46,84,1},
    {13,26,30,55,1},
    {20,36,45,84,1},
    {14,26,32,62,1},
    {20,36,44,84,1},
    {14,26,32,62,1},
    {20,37,44,84,1},
    {14,26,32,62,1},
    {20,36,43,84,1},
    {14,27,32,62,1},
    {27,51,35,84,1},
    {19,36,25,62,1},
    {27,51,35,84,1},
    {18,36,25,62,1},
    {27,52,34,84,1},
    {19,37,25,62,1},
    {26,51,34,84,1},
    {18,38,25,62,1},
    {20,36,45,84,1},
    {14,26,32,62,1},
    {20,36,44,84,1},
    {14,26,32,62,1},
    {20,37,44,84,1},
    {14,26,32,62,1},
    {20,36,43,84,1},
    {14,27,32,62,1},
    {27,51,35,84,1},
    {19,36,25,62,1},
    {27,51,35,84,1},
    {18,36,25,62,1},
    {27,52,34,84,1},
    {19,37,25,62,1},
    {26,51,34,84,1},
    {18,38,25,62,1},
};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Alternate layer shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Alternate layer shader read");return s;
}
void word(std::vector<uint8_t>& b,uint32_t v) {for(int shift=24;shift>=0;shift-=8)b.push_back(uint8_t(v>>shift));}

DrawPacket fixture(const std::filesystem::path& dir,unsigned test) {
    const auto mode=test/32;
    SceneEnvironmentCapture c;c.frame=1;c.order=1;c.vertex_shader_hash=0x0C9C861F0B07F49Bull;c.pixel_shader_hash=0xB3FCD145CDF460C1ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.mode_control=4;c.color_control=mode==4?0x8700000c:0x87000004;
    c.blend_control=mode==5?0x07060706:0x10001;c.alpha_reference_bits=std::bit_cast<uint32_t>(.23f);
    c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    const float positions[4][3]={{-1,-1,.5f},{1,-1,.5f},{-1,1,.5f},{1,1,.5f}};
    for(const auto& position:positions) {
        for(float x:position)word(c.guest_vertices,std::bit_cast<uint32_t>(x));
        word(c.guest_vertices,mode==2?0:511u<<22);word(c.guest_vertices,0xe060a0c0);
        for(unsigned uv=0,bit=0;uv<7;++uv) {
            if(uv==1||uv==2){word(c.guest_vertices,0x7e007e00);continue;}
            const bool high=test&(1u<<bit++);
            word(c.guest_vertices,mode==6?(high?0x37fc3802u:0x94193c01u):(high?0x3a003400:0x34003a00));
        }
    }
    auto constant=[&](unsigned i,std::array<float,4> value){c.pixel_constants[i]=std::bit_cast<std::array<uint32_t,4>>(value);};
    constant(0,{.75f,.9f,1.1f,.75f});constant(1,{.6f,1.2f,.8f,mode==3?8.f:.9f});
    constant(177,{0,0,mode==1?1.f:-1.f,0});constant(178,{.45f,.3f,.2f,0});constant(207,{.4f,.3f,.2f,0});
    for(unsigned i=208;i<216;++i)constant(i,{(i-207)*.007f,(i-206)*.005f,(i-205)*.003f,0});
    constant(255,mode==7?std::array<float,4>{3.3f,1.2f,.3f,0}:std::array<float,4>{3,1,.1f,0});
    for(unsigned slot=0;slot<5;++slot) {
        TexturePacket t;t.width=t.height=2;t.row_bytes=8;
        if(mode==6)t.min_filter=t.mag_filter=TexturePacket::Filter::linear;
        for(unsigned texel=0;texel<4;++texel)for(unsigned channel=0;channel<4;++channel)
            t.rgba.push_back(uint8_t(16+(17+slot*13+texel*29+channel*7)%97));
        c.textures.push_back(std::move(t));
    }
    auto p=adapt_scene_environment_capture(std::move(c),shader(dir,"scene_material_0c9_layered.vert.spv"),shader(dir,"scene_material_b3fc.frag.spv"));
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
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"Alternate layer readback shape");
        unsigned wrong=0;
        for(unsigned sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=(expected[test][4]?.5f:.75f);
            for(unsigned channel=0;channel<4;++channel)differs|=std::abs(int(image.sample_rgba[sample*4+channel])-expected[test][channel])>1;
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<"Alternate layer case="<<test<<" wrong_samples="<<wrong<<" first_depth="<<image.depth[0]<<" first_rgba=";
            for(unsigned k=0;k<4;++k)std::cerr<<unsigned(image.sample_rgba[k])<<',';std::cerr<<'\n';}
    }
    std::cout<<"Alternate layer GPU cases="<<std::size(expected)<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
