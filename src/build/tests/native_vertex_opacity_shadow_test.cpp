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
// Expected observations from the owner 1230/DEDA programs, evaluated on the
// synthetic inputs below with independently executed texture coordinates.
// No proprietary program instructions or textures are part of this fixture.
constexpr uint8_t expected[][5]={
    {17,30,37,0,1},
    {11,21,27,0,1},
    {23,44,60,0,1},
    {16,31,43,0,1},
    {18,32,37,0,1},
    {12,22,27,0,1},
    {24,46,60,0,1},
    {17,33,43,0,1},
    {17,31,38,17,1},
    {11,22,28,9,1},
    {24,45,61,17,1},
    {16,32,44,9,1},
    {20,35,37,17,1},
    {14,25,27,9,1},
    {27,50,60,17,1},
    {18,35,43,9,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,44,60,30,1},
    {16,31,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,45,60,30,1},
    {16,31,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,44,60,30,1},
    {16,31,43,16,1},
    {17,31,37,30,1},
    {12,22,27,16,1},
    {24,46,60,30,1},
    {16,32,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,45,61,30,1},
    {16,31,44,16,1},
    {19,33,37,30,1},
    {13,23,27,16,1},
    {26,48,60,30,1},
    {17,34,43,16,1},
    {17,30,38,30,1},
    {11,21,28,16,1},
    {24,45,61,30,1},
    {16,32,44,16,1},
    {20,35,37,30,1},
    {13,24,27,16,1},
    {26,49,60,30,1},
    {18,35,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,44,60,30,1},
    {16,31,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,44,60,30,1},
    {16,31,43,16,1},
    {17,31,38,30,1},
    {11,22,28,16,1},
    {24,45,61,30,1},
    {16,32,44,16,1},
    {20,35,37,30,1},
    {14,25,27,16,1},
    {27,50,60,30,1},
    {18,35,43,16,1},
    {11,20,27,0,1},
    {8,14,19,0,1},
    {18,35,50,0,1},
    {12,25,36,0,1},
    {11,20,27,0,1},
    {8,14,19,0,1},
    {18,35,50,0,1},
    {12,25,36,0,1},
    {11,20,27,17,1},
    {8,14,19,9,1},
    {18,35,50,17,1},
    {12,25,36,9,1},
    {11,20,27,17,1},
    {8,14,19,9,1},
    {18,35,50,17,1},
    {12,25,36,9,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {11,20,27,30,1},
    {8,14,19,16,1},
    {18,35,50,30,1},
    {12,25,36,16,1},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {31,79,151,173,0},
    {15,28,35,17,1},
    {31,79,151,173,0},
    {22,43,58,17,1},
    {31,79,151,173,0},
    {15,28,35,17,1},
    {31,79,151,173,0},
    {22,43,58,17,1},
    {31,79,151,173,0},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {15,28,35,30,1},
    {10,20,25,16,1},
    {22,43,58,30,1},
    {15,30,42,16,1},
    {31,79,151,173,1},
    {31,79,151,173,1},
    {31,79,151,173,1},
    {31,79,151,173,1},
    {31,79,151,173,1},
    {31,79,151,173,1},
    {31,79,151,173,1},
    {31,79,151,173,1},
    {30,76,145,165,1},
    {30,77,147,168,1},
    {30,77,146,165,1},
    {30,77,148,168,1},
    {30,76,145,165,1},
    {30,77,147,168,1},
    {30,77,146,165,1},
    {31,78,148,168,1},
    {29,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {29,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {29,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {29,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {29,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {30,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {29,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {30,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {29,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {29,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {29,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {29,74,140,160,1},
    {30,76,144,165,1},
    {30,75,142,160,1},
    {30,76,145,165,1},
    {17,30,37,0,1},
    {11,21,27,0,1},
    {23,44,60,0,1},
    {16,31,43,0,1},
    {18,32,37,0,1},
    {12,22,27,0,1},
    {24,46,60,0,1},
    {17,33,43,0,1},
    {17,31,38,0,1},
    {11,22,28,0,1},
    {24,45,61,0,1},
    {16,32,44,0,1},
    {20,35,37,0,1},
    {14,25,27,0,1},
    {27,50,60,0,1},
    {18,35,43,0,1},
    {17,30,37,0,1},
    {11,21,27,0,1},
    {23,44,60,0,1},
    {16,31,43,0,1},
    {17,30,37,0,1},
    {11,21,27,0,1},
    {23,45,60,0,1},
    {16,31,43,0,1},
    {17,30,37,0,1},
    {11,21,27,0,1},
    {23,44,60,0,1},
    {16,31,43,0,1},
    {17,31,37,0,1},
    {12,22,27,0,1},
    {24,46,60,0,1},
    {16,32,43,0,1},
    {17,30,37,0,1},
    {11,21,27,0,1},
    {23,45,61,0,1},
    {16,31,44,0,1},
    {19,33,37,0,1},
    {13,23,27,0,1},
    {26,48,60,0,1},
    {17,34,43,0,1},
    {17,30,38,0,1},
    {11,21,28,0,1},
    {24,45,61,0,1},
    {16,32,44,0,1},
    {20,35,37,0,1},
    {13,24,27,0,1},
    {26,49,60,0,1},
    {18,35,43,0,1},
    {17,30,37,0,1},
    {11,21,27,0,1},
    {23,44,60,0,1},
    {16,31,43,0,1},
    {17,30,37,0,1},
    {11,21,27,0,1},
    {23,44,60,0,1},
    {16,31,43,0,1},
    {17,31,38,0,1},
    {11,22,28,0,1},
    {24,45,61,0,1},
    {16,32,44,0,1},
    {20,35,37,0,1},
    {14,25,27,0,1},
    {27,50,60,0,1},
    {18,35,43,0,1},
    {17,30,37,0,1},
    {11,21,27,0,1},
    {23,44,60,0,1},
    {16,31,43,0,1},
    {17,30,37,0,1},
    {11,21,27,0,1},
    {23,44,60,0,1},
    {16,31,43,0,1},
    {17,30,37,17,1},
    {11,21,27,9,1},
    {23,44,60,17,1},
    {16,31,43,9,1},
    {17,30,37,17,1},
    {11,21,27,9,1},
    {23,44,60,17,1},
    {16,31,43,9,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,44,60,30,1},
    {16,31,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,45,60,30,1},
    {16,31,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,44,60,30,1},
    {16,31,43,16,1},
    {17,31,37,30,1},
    {12,22,27,16,1},
    {24,46,60,30,1},
    {16,32,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,45,61,30,1},
    {16,31,44,16,1},
    {19,33,37,30,1},
    {13,23,27,16,1},
    {26,48,60,30,1},
    {17,34,43,16,1},
    {17,30,38,30,1},
    {11,21,28,16,1},
    {24,45,61,30,1},
    {16,32,44,16,1},
    {20,35,37,30,1},
    {13,24,27,16,1},
    {26,49,60,30,1},
    {18,35,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,44,60,30,1},
    {16,31,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,44,60,30,1},
    {16,31,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,44,60,30,1},
    {16,31,43,16,1},
    {17,30,37,30,1},
    {11,21,27,16,1},
    {23,44,60,30,1},
    {16,31,43,16,1},
    {17,30,37,0,1},
    {11,21,27,0,1},
    {23,44,60,0,1},
    {16,31,43,0,1},
    {18,32,37,0,1},
    {12,22,27,0,1},
    {24,46,60,0,1},
    {17,33,43,0,1},
    {17,31,38,92,1},
    {11,22,28,49,1},
    {24,45,61,92,1},
    {16,32,44,49,1},
    {20,35,37,92,1},
    {14,25,27,49,1},
    {27,50,60,92,1},
    {18,35,43,49,1},
    {17,30,37,161,1},
    {11,21,27,86,1},
    {23,44,60,161,1},
    {16,31,43,86,1},
    {17,30,37,161,1},
    {11,21,27,86,1},
    {23,45,60,161,1},
    {16,31,43,86,1},
    {17,30,37,161,1},
    {11,21,27,86,1},
    {23,44,60,161,1},
    {16,31,43,86,1},
    {17,31,37,161,1},
    {12,22,27,86,1},
    {24,46,60,161,1},
    {16,32,43,86,1},
    {17,30,37,161,1},
    {11,21,27,86,1},
    {23,45,61,161,1},
    {16,31,44,86,1},
    {19,33,37,161,1},
    {13,23,27,86,1},
    {26,48,60,161,1},
    {17,34,43,86,1},
    {17,30,38,161,1},
    {11,21,28,86,1},
    {24,45,61,161,1},
    {16,32,44,86,1},
    {20,35,37,161,1},
    {13,24,27,86,1},
    {26,49,60,161,1},
    {18,35,43,86,1},
    {17,30,37,161,1},
    {11,21,27,86,1},
    {23,44,60,161,1},
    {16,31,43,86,1},
    {17,30,37,161,1},
    {11,21,27,86,1},
    {23,44,60,161,1},
    {16,31,43,86,1},
    {17,31,38,161,1},
    {11,22,28,86,1},
    {24,45,61,161,1},
    {16,32,44,86,1},
    {20,35,37,161,1},
    {14,25,27,86,1},
    {27,50,60,161,1},
    {18,35,43,86,1},
    {25,45,53,0,1},
    {17,32,38,0,1},
    {32,60,76,0,1},
    {22,42,55,0,1},
    {26,47,53,0,1},
    {18,33,38,0,1},
    {33,61,76,0,1},
    {22,43,55,0,1},
    {25,46,55,17,1},
    {17,32,40,9,1},
    {32,61,78,17,1},
    {22,43,56,9,1},
    {28,50,53,17,1},
    {19,35,38,9,1},
    {35,65,76,17,1},
    {24,46,55,9,1},
    {25,45,53,30,1},
    {17,32,38,16,1},
    {32,60,76,30,1},
    {22,42,55,16,1},
    {25,45,53,30,1},
    {17,32,38,16,1},
    {32,60,76,30,1},
    {22,42,55,16,1},
    {25,45,53,30,1},
    {17,32,38,16,1},
    {32,60,76,30,1},
    {22,42,55,16,1},
    {26,46,53,30,1},
    {18,33,38,16,1},
    {33,61,76,30,1},
    {22,43,55,16,1},
    {25,45,54,30,1},
    {17,32,39,16,1},
    {32,60,77,30,1},
    {22,42,56,16,1},
    {27,48,53,30,1},
    {19,34,38,16,1},
    {34,63,76,30,1},
    {23,45,55,16,1},
    {25,46,54,30,1},
    {17,32,39,16,1},
    {32,60,78,30,1},
    {22,43,56,16,1},
    {28,50,53,30,1},
    {19,35,38,16,1},
    {35,65,76,30,1},
    {24,45,55,16,1},
    {25,45,53,30,1},
    {17,32,38,16,1},
    {32,60,76,30,1},
    {22,42,55,16,1},
    {25,45,53,30,1},
    {17,32,38,16,1},
    {32,60,76,30,1},
    {22,42,55,16,1},
    {25,46,55,30,1},
    {17,32,40,16,1},
    {32,61,78,30,1},
    {22,43,56,16,1},
    {28,50,53,30,1},
    {19,35,38,16,1},
    {35,65,76,30,1},
    {24,46,55,16,1},

};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Vertex opacity shadow shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Vertex opacity shadow shader read");return s;
}
void word(std::vector<uint8_t>& b,uint32_t v) {for(int shift=24;shift>=0;shift-=8)b.push_back(uint8_t(v>>shift));}
std::optional<DrawPacket> fixture(const std::filesystem::path& dir,unsigned test,
    uint32_t faces=0,bool reverse=false) {
    const auto mode=test/64;const auto variant=(test>>3)&7;
    SceneShadowLayeredCapture c;c.frame=1;c.order=3;c.vertex_shader_hash=0x12302B5403455E79ull;c.pixel_shader_hash=0xDEDA5BD9E1D0DE98ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.mode_control=4;c.color_control=mode==2?0x8700000c:0x87000004;
    c.blend_control=mode==3?0x07060706:0x10001;c.scissor={0,0,8,8};
    c.alpha_reference_bits=std::bit_cast<uint32_t>((variant&1)?.06f:.015f);
    c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000|faces;
    c.guest_indices=reverse?std::vector<uint8_t>{0,0,0,2,0,1,0,3}:
        std::vector<uint8_t>{0,0,0,1,0,2,0,3};
    for(unsigned base:{144u,148u,216u,220u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    c.vertex_constants[255]=std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{.5f,-.5f,0,0});
    if(mode==7)c.vertex_constants[218]=std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{.2f,.4f,1.7f,0});
    const float positions[4][3]={{-1,-1,.5f},{1,-1,.5f},{-1,1,.5f},{1,1,.5f}};
    for(const auto& position:positions) {
        for(float x:position)word(c.guest_vertices,std::bit_cast<uint32_t>(x));
        word(c.guest_vertices,mode==1?0:511u<<22);word(c.guest_vertices,1023u<<11);word(c.guest_vertices,1023);
        word(c.guest_vertices,((mode==4 || variant==0?0u:variant==1?128u:224u)<<24)|0x60a0c0u);
        for(unsigned uv=0;uv<3;++uv)word(c.guest_vertices,(test&(1u<<uv))?0x3a003400:0x34003a00);
    }
    auto constant=[&](unsigned i,std::array<float,4> value){c.pixel_constants[i]=std::bit_cast<std::array<uint32_t,4>>(value);};
    constant(0,{.75f,.9f,1.1f,mode==6?4.f:.75f});constant(1,{.75f,1.25f,0,0});
    constant(177,{0,0,mode==2?1.f:-1.f,0});constant(178,{.45f,.3f,.2f,0});constant(207,{.4f,.3f,.2f,0});
    for(unsigned i=208;i<216;++i)constant(i,{(i-207)*.007f,(i-206)*.005f,(i-205)*.003f,0});
    constant(243,{3,4,5,0});constant(141,{0,0,mode==1?1.f:10.f,mode==1?10.f:20.f});constant(143,{4,2,0,0});
    constant(254,{.1f,mode==3?3.3f:3.f,mode==3?1.7f:2.f,0});constant(255,{mode==5?.125f:0.f,-.5f,5,mode==3?1.2f:1.f});
    // Distinct pixels in every slot expose UV aliasing, sampler binding
    // overlap with constants, and the separate opacity coordinates.
    for(unsigned slot=0;slot<4;++slot) {
        TexturePacket t;t.width=t.height=2;t.row_bytes=8;
        if(mode==3)t.min_filter=t.mag_filter=TexturePacket::Filter::linear;
        for(unsigned texel=0;texel<4;++texel)for(unsigned channel=0;channel<4;++channel)
            t.rgba.push_back(uint8_t(16+(17+slot*13+texel*29+channel*7)%97));
        c.textures.push_back(std::move(t));
    }
    auto prepared=prepare_scene_shadow_layered_capture(std::move(c),shader(dir,"scene_material_96b1.vert.spv"),shader(dir,"scene_material_deda.frag.spv"));
    if(!prepared)return {};
    auto& p=*prepared;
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
    p.initial_color.clear();p.initial_depth.clear();p.initial_clear=DrawPacket::AttachmentClear{{31,79,151,173},.75f,0};return prepared;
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
DrawPacket constant_shadow(const std::filesystem::path& dir,unsigned cascade,float depth) {
    auto p=shadow(dir,cascade);p.samples=1;
    for(size_t offset=0;offset<p.vertices.size();offset+=p.stride)
        std::memcpy(p.vertices.data()+offset+8,&depth,sizeof(depth));
    return p;
}
DrawPacket precision_fixture(const std::filesystem::path& dir,unsigned cascade,float reference) {
    auto prepared=fixture(dir,8);
    if(!prepared)throw Error(ErrorCode::invalid_input,"Unculled precision fixture became a no-op");
    auto p=std::move(*prepared);std::fill(p.pixel_constants.begin(),p.pixel_constants.end(),std::array<uint32_t,4>{});
    const auto constant=[&](unsigned row,std::array<float,4> value){p.pixel_constants[row]=std::bit_cast<std::array<uint32_t,4>>(value);};
    constant(0,{1,1,1,1});constant(1,{1,1,0,0});
    constant(141,{0,0,1,2});constant(143,{4,2,0,0});
    constant(177,{0,0,-1,0});constant(178,{1,1,1,0});
    constant(254,{0,3,2,0});constant(255,{0,-.5f,5,1});
    for(unsigned slot=0;slot<4;++slot) {
        TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
        texture.rgba=slot==2?std::vector<uint8_t>{0,0,0,255}:std::vector<uint8_t>{255,255,255,255};
        p.textures[slot]=std::move(texture);
    }
    for(size_t offset=0;offset<p.vertices.size();offset+=p.stride) {
        ShadowLayeredVertex v;std::memcpy(&v,p.vertices.data()+offset,sizeof(v));
        v.color=0xffffffff;v.normal={0,0,1};v.world={};
        v.shadow[0]={cascade?-.25f:.5f,.5f,reference};v.shadow[1]={.5f,.5f,reference};
        std::memcpy(p.vertices.data()+offset,&v,sizeof(v));
    }
    // Unit diffuse, opacity, vertex color and direct light; zero ambient,
    // emissive, minimum light and distance fade make RGB equal visibility.
    return p;
}

}
int main(int argc,char** argv) {try {
    const auto* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
    RenderSession session;unsigned failed=0,cull_cases=0,cull_failed=0,precision_cases=0,precision_failed=0;
    for(unsigned test=0;test<std::size(expected);++test) {
        for(unsigned cascade=0;cascade<2;++cascade){auto depth=shadow(argv[1],cascade);session.render_pass(std::span(&depth,1));}
        auto packet=fixture(argv[1],test);
        if(!packet)throw Error(ErrorCode::invalid_input,"Unculled opacity fixture became a no-op");
        const auto image=session.render_pass(std::span(&*packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"Vertex opacity shadow readback shape");
        unsigned wrong=0;
        for(unsigned sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=(expected[test][4]?.5f:.75f);
            for(unsigned channel=0;channel<4;++channel)differs|=std::abs(int(image.sample_rgba[sample*4+channel])-expected[test][channel])>1;
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<"Vertex opacity shadow case="<<test<<" wrong_samples="<<wrong<<" first_rgba=";
            for(unsigned k=0;k<4;++k)std::cerr<<unsigned(image.sample_rgba[k])<<',';std::cerr<<'\n';}
    }
    for(bool reverse:{false,true})for(uint32_t faces=0;faces<8;++faces) {
        constexpr unsigned test=8;
        auto packet=fixture(argv[1],test,faces,reverse);
        const bool front=bool(faces&4)==reverse,drawn=!(front?(faces&1):(faces&2));
        bool wrong=bool(packet)!=drawn;
        if(packet) {
            for(unsigned cascade=0;cascade<2;++cascade){auto depth=shadow(argv[1],cascade);session.render_pass(std::span(&depth,1));}
            const auto image=session.render_pass(std::span(&*packet,1));session.retire_frame();
            if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"Opacity culling readback shape");
            for(unsigned sample=0;sample<128;++sample) {
                wrong|=image.depth[sample]!=(expected[test][4]?.5f:.75f);
                for(unsigned channel=0;channel<4;++channel)
                    wrong|=std::abs(int(image.sample_rgba[sample*4+channel])-expected[test][channel])>1;
            }
        }
        if(wrong){++failed;++cull_failed;std::cerr<<"DEDA cull bits="<<faces<<" reverse="<<reverse<<'\n';}
        ++cull_cases;
    }
    // These exact normalized 20e4 boundaries are packed as 100000, B00000,
    // D00000, E00000: 2^-14, 1/16, 1/4, 1/2. A D32 depth five ULPs above
    // each boundary resolves down to it. Literal expected comparisons test
    // below/equal/boundary+one ULP/raw+one ULP without a native conversion oracle.
    constexpr uint32_t boundaries[]={0x38800000u,0x3d800000u,0x3e800000u,0x3f000000u};
    constexpr int offsets[]={-1,0,1,6};
    constexpr uint8_t visibility[]={255,255,0,0};
    for(unsigned cascade=0;cascade<2;++cascade)for(uint32_t boundary:boundaries)
        for(unsigned comparison=0;comparison<std::size(offsets);++comparison) {
            const float raw=std::bit_cast<float>(boundary+5u);
            const float reference=std::bit_cast<float>(uint32_t(int64_t(boundary)+offsets[comparison]));
            for(unsigned target=0;target<2;++target) {
                auto depth=constant_shadow(argv[1],target,raw);
                // Ordinary shadow passes retain GPU targets without host
                // readback. This diagnostic API copies the single-sample
                // D32 attachment directly, and leaves it bound for sampling.
                const auto image=session.render_shadow_pass_with_depth_readback(std::span(&depth,1));
                const size_t expected_samples=size_t(depth.width)*depth.height;
                if(image.width!=depth.width || image.height!=depth.height || image.samples!=1 ||
                   image.depth.size()!=expected_samples)
                    throw Error(ErrorCode::readback,"DEDA precision shadow readback shape: target="+
                        std::to_string(target)+" depth="+std::to_string(image.depth.size())+
                        " expected="+std::to_string(expected_samples));
                const auto mismatch=std::find_if(image.depth.begin(),image.depth.end(),
                    [&](float v){return std::bit_cast<uint32_t>(v)!=std::bit_cast<uint32_t>(raw);});
                if(mismatch!=image.depth.end())
                    throw Error(ErrorCode::readback,"DEDA precision shadow lost raw D32 bits: target="+
                        std::to_string(target)+" sample="+std::to_string(mismatch-image.depth.begin())+
                        " expected_bits="+std::to_string(std::bit_cast<uint32_t>(raw))+
                        " actual_bits="+std::to_string(std::bit_cast<uint32_t>(*mismatch)));
            }
            auto packet=precision_fixture(argv[1],cascade,reference);
            const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
            if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"Opacity precision readback shape");
            unsigned wrong=0;
            for(unsigned sample=0;sample<128;++sample) {
                bool differs=image.depth[sample]!=.5f || image.sample_rgba[sample*4+3]!=255;
                for(unsigned channel=0;channel<3;++channel)
                    differs|=image.sample_rgba[sample*4+channel]!=visibility[comparison];
                wrong+=differs;
            }
            if(wrong){++failed;++precision_failed;std::cerr<<"DEDA precision cascade="<<cascade
                <<" boundary="<<boundary<<" comparison="<<comparison<<" wrong_samples="<<wrong<<'\n';}
            ++precision_cases;
        }
    std::cout<<"Vertex opacity shadow GPU cases="<<std::size(expected)<<" cull_cases="<<cull_cases
        <<" precision_cases="<<precision_cases<<" cull_failed="<<cull_failed<<" precision_failed="<<precision_failed
        <<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
