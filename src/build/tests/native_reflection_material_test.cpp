#include "native_renderer/renderer.h"
#include "native_renderer/scene_color_capture_adapter.h"
#include "native_renderer/scene_shadow_layered_capture.h"
#include "native_renderer/title_scene_shaders.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>
using namespace thps::native_renderer;
namespace {
// Expected observations of the owner reflection programs on these wholly
// synthetic inputs, including independently executed source texture coordinates.
constexpr uint8_t expected[][4]={
    {13,34,55,118},
    {11,28,46,87},
    {8,23,39,127},
    {6,17,29,94},
    {9,25,41,118},
    {7,19,33,87},
    {12,32,52,127},
    {10,26,43,94},
    {11,30,49,118},
    {10,27,45,87},
    {11,30,48,127},
    {10,26,43,94},
    {10,26,43,118},
    {9,23,39,87},
    {10,27,44,127},
    {8,23,38,94},
    {9,23,38,72},
    {6,17,29,54},
    {9,25,41,82},
    {7,19,31,61},
    {9,25,41,72},
    {7,18,31,54},
    {9,24,39,82},
    {6,17,28,61},
    {17,30,49,118},
    {14,25,42,87},
    {13,21,35,127},
    {10,16,27,94},
    {14,22,37,118},
    {10,18,30,87},
    {16,29,47,127},
    {13,23,39,94},
    {16,29,48,118},
    {14,27,44,87},
    {16,29,48,127},
    {13,25,42,94},
    {14,25,42,118},
    {12,23,38,87},
    {14,26,43,127},
    {12,22,38,94},
    {14,25,42,72},
    {10,19,32,54},
    {15,27,45,82},
    {11,20,34,61},
    {15,27,45,72},
    {11,20,33,54},
    {14,26,42,82},
    {10,18,31,61},
    {14,29,48,119},
    {11,25,41,89},
    {10,20,33,128},
    {7,15,25,95},
    {11,21,36,117},
    {8,17,28,86},
    {14,28,45,126},
    {11,22,37,92},
    {13,26,42,117},
    {11,23,39,86},
    {13,26,42,126},
    {11,22,37,93},
    {11,22,37,119},
    {9,20,34,89},
    {11,23,38,128},
    {9,20,33,96},
    {15,26,42,73},
    {11,19,32,57},
    {16,28,45,80},
    {12,21,34,61},
    {11,26,43,73},
    {6,17,29,51},
    {10,25,41,84},
    {7,18,31,62},
    {12,30,50,119},
    {11,28,47,89},
    {8,20,34,128},
    {6,15,26,95},
    {8,22,37,117},
    {6,17,29,86},
    {11,28,47,126},
    {10,24,41,92},
    {9,23,39,117},
    {6,15,26,86},
    {9,23,39,126},
    {6,15,27,93},
    {8,20,34,119},
    {4,12,21,89},
    {8,21,35,128},
    {5,13,23,96},
    {8,20,34,73},
    {5,14,24,57},
    {8,22,36,80},
    {6,16,27,61},
    {9,22,37,73},
    {6,16,28,51},
    {8,20,35,84},
    {6,15,25,62},
    {14,39,61,183},
    {12,34,54,162},
    {10,31,48,183},
    {9,27,42,162},
    {11,33,51,183},
    {10,29,45,162},
    {14,39,60,183},
    {12,33,53,162},
    {12,35,54,157},
    {11,31,49,135},
    {12,35,54,157},
    {11,31,49,135},
    {11,32,49,157},
    {10,28,44,135},
    {11,32,49,157},
    {10,28,44,135},
    {10,31,48,143},
    {9,26,41,132},
    {11,32,49,143},
    {9,27,42,132},
    {11,32,50,143},
    {9,27,42,132},
    {10,31,48,143},
    {9,25,40,132},
    {17,35,53,157},
    {13,29,45,135},
    {13,26,39,157},
    {10,22,34,135},
    {14,28,43,157},
    {11,23,37,135},
    {16,34,52,157},
    {13,28,44,135},
    {16,36,56,183},
    {14,33,52,162},
    {16,36,56,183},
    {14,33,52,162},
    {15,33,52,183},
    {13,30,48,162},
    {15,33,52,183},
    {13,30,48,162},
    {14,31,47,117},
    {11,25,39,106},
    {15,32,49,117},
    {12,26,41,106},
    {15,32,50,117},
    {12,25,40,106},
    {14,30,47,117},
    {11,24,38,106},
    {15,34,54,184},
    {12,29,47,163},
    {11,26,42,184},
    {9,22,37,162},
    {12,28,45,183},
    {10,24,40,161},
    {14,33,53,183},
    {12,28,46,160},
    {13,29,46,156},
    {11,26,42,134},
    {13,29,46,156},
    {11,26,42,134},
    {12,26,42,157},
    {10,24,39,136},
    {12,26,42,157},
    {10,24,39,136},
    {16,34,52,144},
    {13,28,45,134},
    {16,35,54,142},
    {13,29,46,132},
    {12,31,51,144},
    {9,24,41,131},
    {12,29,49,145},
    {10,25,42,133},
    {12,31,52,158},
    {11,28,47,136},
    {8,22,37,157},
    {7,18,32,136},
    {9,24,41,156},
    {8,20,35,134},
    {12,30,50,156},
    {11,27,45,134},
    {11,27,45,183},
    {8,21,36,161},
    {11,27,45,183},
    {8,21,36,161},
    {10,25,42,184},
    {7,19,33,163},
    {10,25,42,184},
    {7,19,33,163},
    {9,22,38,117},
    {7,17,30,108},
    {9,23,39,116},
    {7,18,32,106},
    {9,24,40,117},
    {7,19,32,104},
    {9,22,37,118},
    {7,18,30,106},
    {20,14,22,181},
    {18,12,19,151},
    {16,11,16,192},
    {14,9,13,159},
    {16,11,17,181},
    {14,9,14,151},
    {19,13,21,192},
    {17,12,18,159},
    {17,13,21,173},
    {17,12,19,143},
    {17,13,20,183},
    {16,12,19,150},
    {16,11,18,171},
    {15,11,17,141},
    {16,12,19,180},
    {15,10,16,148},
    {15,26,38,136},
    {13,21,31,117},
    {16,27,40,148},
    {14,22,33,126},
    {16,27,41,139},
    {13,22,32,119},
    {15,26,39,145},
    {13,20,30,124},
    {18,32,49,172},
    {16,28,42,142},
    {14,23,36,182},
    {12,19,28,149},
    {15,25,38,172},
    {13,21,31,142},
    {17,31,47,182},
    {15,26,39,149},
    {30,16,24,183},
    {27,15,23,152},
    {30,16,24,193},
    {27,15,22,159},
    {28,15,22,180},
    {25,13,20,150},
    {28,15,22,190},
    {25,13,20,157},
    {27,15,22,126},
    {22,12,18,108},
    {28,15,23,138},
    {23,12,19,117},
    {27,15,23,129},
    {22,12,18,110},
    {26,15,22,136},
    {22,11,17,115},
    {25,34,51,182},
    {22,30,44,152},
    {21,26,38,192},
    {18,21,30,159},
    {22,27,40,181},
    {19,23,33,150},
    {24,33,49,191},
    {21,28,41,157},
    {22,31,47,173},
    {21,29,44,142},
    {22,31,47,182},
    {20,28,42,149},
    {21,28,42,172},
    {19,26,39,142},
    {21,29,43,181},
    {18,25,38,150},
    {18,11,18,136},
    {15,9,14,120},
    {18,12,19,147},
    {16,10,15,127},
    {17,12,19,139},
    {13,8,13,118},
    {16,11,18,147},
    {14,9,14,125},
    {18,13,22,173},
    {17,13,21,143},
    {14,10,16,183},
    {12,8,12,150},
    {15,10,17,171},
    {13,9,14,141},
    {17,13,21,181},
    {16,11,18,148},
    {15,28,42,182},
    {12,20,30,151},
    {15,28,42,192},
    {12,21,30,159},
    {14,25,37,181},
    {11,17,26,152},
    {14,25,38,190},
    {11,18,27,159},
    {14,25,38,126},
    {11,19,29,111},
    {14,26,40,137},
    {12,21,31,117},
    {14,27,41,129},
    {12,21,32,108},
    {14,25,38,137},
    {11,20,30,116},
};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Reflection shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Reflection shader read");return s;
}
void word(std::vector<uint8_t>& b,uint32_t v) {for(int shift=24;shift>=0;shift-=8)b.push_back(uint8_t(v>>shift));}
DrawPacket fixture(const std::filesystem::path& dir,unsigned kind,unsigned test) {
    constexpr uint64_t hashes[]={0xC3C0321FEDC0B225ull,0x3BE16D6DAB38EC59ull,0x883D66ED23BD21ECull,0xEFA6F49617EB0165ull,0x318B598C9CCBAA80ull};
    constexpr const char* files[]={"scene_material_c3c0.frag.spv","scene_material_3be1.frag.spv","scene_material_883d.frag.spv","scene_material_efa6.frag.spv","scene_material_318b.frag.spv"};
    const auto mode=test/24,choice=test%24,axis=choice/8;const bool negative=(choice/4)%2;
    SceneEnvironmentCapture c;c.frame=1;c.order=1;c.vertex_shader_hash=0x24A752FF1236C93Eull;c.pixel_shader_hash=hashes[kind];
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.mode_control=4;c.color_control=0x87000004;
    // These fixtures compare unblended shader exports. Zero is a real
    // zero/zero blend word, not a spelling of disabled blending.
    c.blend_control=0x00010001;
    c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    const float positions[4][3]={{-1,-1,.5f},{1,-1,.5f},{-1,1,.5f},{1,1,.5f}};
    for(const auto& position:positions) {
        for(float x:position)word(c.guest_vertices,std::bit_cast<uint32_t>(x));
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,1023);word(c.guest_vertices,1023u<<11);word(c.guest_vertices,0xe060a0c0);
        for(unsigned uv=0;uv<6;++uv)word(c.guest_vertices,(test&(1u<<uv))?0x3a003400:0x34003a00);
    }
    auto constant=[&](unsigned i,std::array<float,4> value){c.pixel_constants[i]=std::bit_cast<std::array<uint32_t,4>>(value);};
    constant(0,{mode<2?0.f:2.f,0,0,0});constant(1,{.3f,.4f,.5f,.75f});constant(2,{.75f,1.25f,1.75f,0});
    constant(3,{mode==0?0.f:.6f,.2f,.3f,0});constant(4,{mode==0?0.f:.6f,.7f,.65f,2});
    constant(5,{.7f,.35f,.25f,.8f});constant(6,{.65f,.5f,1.5f,0});constant(7,{2,.2f,.3f,0});
    constant(8,{.8f,0,0,0});constant(9,{.25f,.35f,.45f,.8f});constant(10,{.75f,1.5f,0,0});
    constant(177,{0,0,mode==3?1.f:-1.f,0});constant(178,{.12f,.1f,.08f,0});constant(207,{.25f,.3f,.35f,0});
    if(kind>=3){constant(179,{0,0,-1.f,0});constant(180,{0,0,0,0});}
    for(unsigned i=208;i<216;++i)constant(i,{(i-207)*.007f,(i-206)*.005f,(i-205)*.003f,0});
    std::array<float,4> view{choice&1?.25f:-.25f,choice&2?.25f:-.25f,.25f,0};view[axis]=negative?-1.f:1.f;
    view[0]=-view[0];view[1]=-view[1];constant(243,view);
    const float center=mode<2?1.5f:mode==2?1.4375f:1.5625f;
    constant(254,kind==2?std::array<float,4>{.07f,0,2,0}:std::array<float,4>{2,-256.f/255,0,0});
    constant(255,kind==2?std::array<float,4>{3,1,center,-256.f/255}:std::array<float,4>{3,1,.07f,center});
    if(kind==3)constant(255,{0,1,.07f,center});
    if(kind==4){constant(254,{0,.1f,-1.f,1.f});constant(255,{2,1,.07f,center});}
    for(unsigned slot=0;slot<wide_material_texture_count(c.vertex_shader_hash,c.pixel_shader_hash);++slot) {
        TexturePacket t;t.width=t.height=slot==3?4:2;t.row_bytes=t.width*4;
        if(slot==3 && kind!=4){t.dimension=TexturePacket::Dimension::cube;t.min_filter=t.mag_filter=mode==1?TexturePacket::Filter::linear:TexturePacket::Filter::nearest;}
        const unsigned pixels=slot==3?(kind==4?16:96):4;
        for(unsigned texel=0;texel<pixels;++texel)for(unsigned channel=0;channel<4;++channel) {
            uint8_t value=uint8_t(16+(17+slot*13+texel*29+channel*7)%193);
            if(slot==1 && channel<2)value=mode<2?128:channel==0?96+12*texel:152-8*texel;
            if(kind==2 && slot==6 && channel<2)value=channel==0?128:160;
            t.rgba.push_back(value);
        }
        c.textures.push_back(std::move(t));
    }
    auto p=adapt_scene_environment_capture(std::move(c),shader(dir,"scene_material_24a7.vert.spv"),shader(dir,files[kind]));
    // Keep view direction constant across the quad for independent per-sample
    // color expectations. CPU world-position transforms have separate tests.
    const float zero=0;
    for(size_t offset=0;offset<p.vertices.size();offset+=p.stride)
        for(unsigned component=0;component<3;++component)std::memcpy(p.vertices.data()+offset+96+component*16,&zero,4);
    p.initial_color.clear();p.initial_depth.clear();p.initial_clear=DrawPacket::AttachmentClear{};return p;
}

constexpr std::array<uint8_t,4> alpha_clear{31,79,151,173};
struct AlphaCase {
    const char* name;
    float base_alpha,layer_alpha,reference;
    bool enabled,passes;
    std::array<uint8_t,4> rgba;
    uint8_t vertex_alpha=255;
};
const std::array<AlphaCase,9> alpha_cases{{
    {"zero-rejected",0,0,0,true,false,alpha_clear},
    {"positive-retained",.5f,0,0,true,true,{64,128,192,128}},
    {"equal-rejected",.5f,0,.5f,true,false,alpha_clear},
    {"reference-below",.5f,0,std::nextafter(.5f,0.f),true,true,{64,128,192,128}},
    {"reference-above",.5f,0,std::nextafter(.5f,1.f),true,false,alpha_clear},
    {"disabled-zero-retained",0,0,.5f,false,true,{64,128,192,0}},
    {"layer-only-retained",0,.5f,0,true,true,{128,96,160,128}},
    {"layer-only-equal-rejected",0,.5f,.5f,true,false,alpha_clear},
    {"unclamped-alpha-retained",1.5f,0,1.f,true,true,{64,128,192,255}},
}};

const float captured_c3c0_reference=std::bit_cast<float>(0x3e949495u);
const float captured_small_reference=std::bit_cast<float>(0x3b808081u);
const std::array<AlphaCase,10> c3c0_alpha_cases{{
    {"zero-rejected",0,0,0,true,false,alpha_clear},
    {"positive-retained",.5f,0,0,true,true,{64,128,192,128}},
    {"equal-rejected",.5f,0,.5f,true,false,alpha_clear},
    {"reference-below",.5f,0,std::nextafter(.5f,0.f),true,true,{64,128,192,128}},
    {"reference-above",.5f,0,std::nextafter(.5f,1.f),true,false,alpha_clear},
    {"disabled-zero-retained",0,0,.5f,false,true,{64,128,192,0}},
    {"unclamped-alpha-retained",1.5f,0,1.f,true,true,{64,128,192,255}},
    {"captured-reference-equal",captured_c3c0_reference,0,captured_c3c0_reference,true,false,alpha_clear},
    {"captured-reference-next",std::nextafter(captured_c3c0_reference,1.f),0,captured_c3c0_reference,true,true,{64,128,192,74}},
    {"captured-small-equal",captured_small_reference,0,captured_small_reference,true,false,alpha_clear},
}};

const float captured_883d_reference=std::bit_cast<float>(0x3e48c8cau);
const std::array<AlphaCase,12> reflected_883d_alpha_cases{{
    {"zero-rejected",0,0,0,true,false,alpha_clear},
    {"positive-retained",.5f,0,0,true,true,{64,128,192,128}},
    {"equal-rejected",.5f,0,.5f,true,false,alpha_clear},
    {"reference-below",.5f,0,std::nextafter(.5f,0.f),true,true,{64,128,192,128}},
    {"reference-above",.5f,0,std::nextafter(.5f,1.f),true,false,alpha_clear},
    {"disabled-zero-retained",0,0,.5f,false,true,{64,128,192,0}},
    {"layer-only-retained",0,.5f,0,true,true,{128,96,160,128}},
    {"layer-only-equal-rejected",0,.5f,.5f,true,false,alpha_clear},
    {"unclamped-alpha-retained",1.5f,0,1.f,true,true,{64,128,192,255}},
    {"captured-reference-equal",captured_883d_reference,0,captured_883d_reference,true,false,alpha_clear},
    {"captured-reference-next",std::nextafter(captured_883d_reference,1.f),0,captured_883d_reference,true,true,{64,128,192,50}},
    {"vertex-alpha-gates-layer-only",.5f,.5f,0,true,true,{64,128,192,128},0},
}};

DrawPacket alpha_fixture(const std::filesystem::path& directory,const AlphaCase& test,unsigned kind) {
    auto packet=fixture(directory,kind,0);
    std::fill(packet.pixel_constants.begin(),packet.pixel_constants.end(),std::array<uint32_t,4>{});
    auto constant=[&](unsigned index,std::array<float,4> value) {
        packet.pixel_constants[index]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    // Unit ambient and no sun/reflection make RGB independently predictable.
    // Uniform textures and white vertex RGBA yield binary-exact source alpha
    // base_alpha + layer_alpha, before attachment UNORM conversion.
    constant(0,{1,0,0,0});constant(1,{1,1,1,test.base_alpha});
    constant(2,{1,1,1,0});constant(7,{1,0,0,0});
    constant(9,{1,1,1,test.layer_alpha});constant(10,{1,1,0,0});
    constant(177,{0,0,-1,0});constant(207,{1,1,1,0});
    constant(243,{0,0,1,0});constant(254,{2,-256.f/255,0,0});
    constant(255,{3,1,0,1.5f});
    std::array<std::array<uint8_t,4>,11> texels{{
        {64,128,192,255},{128,128,0,255},{255,255,255,255},{0,0,0,255},
        {192,64,128,255},{255,255,255,255},{0,0,0,255},{255,255,255,255},
    }};
    if(kind==0) {
        // C3C0 has no layer alpha or vertex-alpha multiplier. Zero reflection
        // mask and Fresnel make its independent alpha exactly base_alpha.
        constant(4,{0,0,1,0});
        texels[4]={0,0,0,0};texels[5]={0,0,0,255};texels[6]={255,255,255,255};
    } else if(kind==2) {
        // Both normals are +Z, so Fresnel and reflection mask are zero.
        // The source's layer alpha uses vertex alpha; its base term does not.
        constant(4,{0,0,1,1});constant(5,{1,1,1,test.layer_alpha});
        constant(6,{1,1,1,0});constant(254,{0,0,2,0});
        constant(255,{3,1,1.5f,-256.f/255});
        texels[4]={0,0,0,0};texels[5]={192,64,128,255};
        texels[6]={128,128,0,255};texels[7]={255,255,255,255};
        texels[8]={255,255,255,255};texels[9]={0,0,0,255};texels[10]={255,255,255,255};
    }
    for(size_t slot=0;slot<packet.textures.size();++slot) {
        auto& texture=packet.textures[slot];
        for(size_t offset=0;offset<texture.rgba.size();offset+=4)
            std::copy(texels[slot].begin(),texels[slot].end(),texture.rgba.begin()+offset);
    }
    const uint32_t white=0x00ffffffu|(uint32_t(test.vertex_alpha)<<24);
    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride)
        std::memcpy(packet.vertices.data()+offset+16,&white,sizeof(white));
    packet.alpha_test=test.enabled;packet.alpha_compare=DrawPacket::Compare::greater;
    packet.alpha_reference=test.reference;
    packet.initial_clear=DrawPacket::AttachmentClear{alpha_clear,.75f,0};
    return packet;
}

struct Source4485Case {const char* name;std::array<uint8_t,4> rgba;};
// Independent uniform-input reductions of source 4485 (raw SHA256 88647ff6...e55fc):
// normal reconstruction26-39, SH47/50/54, mask23/61, and Fresnel77-82.
// Expected colors are analytic constants, not results from the authored shader.
constexpr std::array<Source4485Case,9> source_4485_cases{{
    {"normal-flat-independent-of-layer-green",{64,128,191,255}},
    {"normal-oblique-half-strength",{106,106,106,255}},
    {"normal-absolute-radicand",{64,64,64,255}},
    {"normal-nonunit-c255-y",{80,80,80,255}},
    {"sh-c255-z-three",{64,128,191,255}},
    {"sh-c255-z-two",{64,32,16,255}},
    {"directional-mask-c255-w",{16,64,191,255}},
    {"fresnel-layer-normal-power-one",{0,0,0,191}},
    {"fresnel-layer-normal-power-two",{0,0,0,223}},
}};

DrawPacket source_4485_fixture(const std::filesystem::path& directory,unsigned test) {
    SceneEnvironmentCapture c;c.frame=1;c.order=1;
    c.vertex_shader_hash=0xE12F4482848FA2F0ull;c.pixel_shader_hash=0x4485E858BBC173A8ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.color_control=0x87000004;c.blend_control=0x00010001;
    c.mode_control=4;c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    for(const auto& position:std::array<std::array<float,3>,4>{{
            {{-1,-1,.5f}},{{1,-1,.5f}},{{-1,1,.5f}},{{1,1,.5f}}}}) {
        for(float value:position)word(c.guest_vertices,std::bit_cast<uint32_t>(value));
        // Exact E12F stride48: normal+Z, tangent+Y, white RGBA, six UV pairs.
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,1023u<<11);word(c.guest_vertices,0xffffffffu);
        for(unsigned uv=0;uv<6;++uv)word(c.guest_vertices,0x38003800);
    }
    const auto constant=[&](unsigned index,std::array<float,4> value){
        c.pixel_constants[index]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    constant(0,{1,0,0,0});constant(1,{1,1,1,.5f});constant(2,{1,1,1,0});
    constant(4,{0,0,0,1});constant(5,{1,1,1,0});constant(6,{1,1,1,0});
    constant(177,{0,0,-1,0});constant(243,{0,0,1,0});
    constant(254,{0,1.5f,0,0});constant(255,{0,1,3,.25f});
    std::array<std::array<uint8_t,4>,9> texels{{
        {255,255,255,255},{0,0,0,255},{255,255,255,255},{0,0,0,255},
        {0,0,0,255},{255,255,255,255},{255,255,255,255},{0,0,0,255},{255,255,255,255},
    }};
    switch(test) {
    case 0:
        // packedXY=0 reconstructs Z=1 regardless of the unrelated layer RGB.
        constant(4,{1,0,0,1});constant(210,{.25f,.5f,.75f,0});texels[5]={0,0,0,255};break;
    case 1:
        // Z=.5+.5*sqrt(1-.75^2); half-strength linear Z light gives 106/255.
        constant(4,{.5f,0,0,1});constant(254,{.75f,1.5f,0,0});
        constant(210,{.5f,.5f,.5f,0});texels[1]={255,0,0,255};break;
    case 2:
        // sqrt(abs(1-1.25))=.5, with no directional light or SH quadratic term.
        constant(4,{1,0,0,1});constant(255,{1.25f,1,3,.25f});constant(210,{.5f,.5f,.5f,0});break;
    case 3:
        // c255.y=4: Z=4+.5*(sqrt(4)/sqrt(4)-4)=2.5, light=2.5/8.
        constant(4,{.5f,0,0,1});constant(255,{0,4,3,.25f});constant(210,{.125f,.125f,.125f,0});break;
    case 4:
        // Zero normal strength fixes N=+Z; only (3*N.z^2-1)*c214 contributes.
        constant(214,{.125f,.25f,.375f,0});break;
    case 5:
        // Distinct x/z constants prevent accidentally sharing another shader's layout.
        constant(255,{.75f,1,2,.25f});constant(214,{.25f,.125f,.0625f,0});break;
    case 6:
        // Sun facing=1; mask=max((0,128/255,1),.25), never max(mask,c255.z=3).
        constant(178,{.25f,.5f,.75f,0});texels[8]={0,128,255,255};break;
    case 7:case 8:
        // Surface N=0, layer weight=.5, blended N.z=.5. Fresnel=.5/.75;
        // alpha=.5*Fresnel+.5=.75/.875. Black RGB isolates the alpha operand.
        constant(4,{1,0,1,test==7?1.f:2.f});constant(5,{1,1,1,.5f});
        constant(255,{1,1,3,.25f});texels[4]={255,255,255,255};texels[5]={0,0,0,255};break;
    default:throw Error(ErrorCode::invalid_input,"4485 source fixture case");
    }
    for(unsigned slot=0;slot<texels.size();++slot) {
        TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
        if(slot==3)texture.dimension=TexturePacket::Dimension::cube;
        for(unsigned face=0;face<(slot==3?6u:1u);++face)
            texture.rgba.insert(texture.rgba.end(),texels[slot].begin(),texels[slot].end());
        c.textures.push_back(std::move(texture));
    }
    auto packet=adapt_scene_environment_capture(std::move(c),shader(directory,"scene_material_2064.vert.spv"),
        shader(directory,"scene_material_4485.frag.spv"));
    // Fixed world position makes view=+Z at every sample; position recovery has CPU tests.
    const float zero=0;
    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride)
        for(unsigned component=0;component<3;++component)
            std::memcpy(packet.vertices.data()+offset+96+component*16,&zero,sizeof(zero));
    packet.initial_color.clear();packet.initial_depth.clear();packet.initial_clear=DrawPacket::AttachmentClear{};
    return packet;
}

struct Source31d5Case {
    const char* name;
    std::array<uint8_t,4> rgba;
    bool passes=true;
    bool alpha_enabled=false;
    float reference=0;
};
const float captured_31d5_reference=std::bit_cast<float>(0x3ea0a0a1u);
// Independent reductions of 31D5 source (raw SHA256 b80cb8f0...5b2a):
// full SH7-24, tinted base15-16, mask/sun12/25, additive diffuse26,
// and unsaturated alpha15/19/26-27. Expectations are analytic UNORM8 values.
const std::array<Source31d5Case,25> source_31d5_cases{{
    {"base-tint-and-vertex-rgb",{32,12,128,255}},
    {"alpha-base-tint-mask-and-vertex",{64,128,192,8}},
    {"additive-texture2-independent-of-mask",{128,160,192,0}},
    {"directional-texture3-component-floor",{16,64,191,255}},
    {"linear-sh-channel-mapping",{64,96,128,255}},
    {"cross-sh-xz-yz-xy",{96,48,32,255}},
    {"quadratic-sh-z-with-c255-x-y",{32,64,96,255}},
    {"quadratic-sh-x-minus-y-with-c255-y",{64,32,16,255}},
    {"interpolated-normal-not-renormalized",{64,128,191,255}},
    {"directional-dot-negative-clamped",{64,128,191,255}},
    {"directional-dot-above-one-clamped",{32,64,96,255}},
    {"alpha-zero-rejected",alpha_clear,false,true},
    {"alpha-positive-retained",{64,128,192,128},true,true,.25f},
    {"alpha-equal-rejected",alpha_clear,false,true,.5f},
    {"alpha-reference-below",{64,128,192,128},true,true,std::nextafter(.5f,0.f)},
    {"alpha-reference-above",alpha_clear,false,true,std::nextafter(.5f,1.f)},
    {"alpha-disabled-zero-retained",{64,128,192,0},true,false,.5f},
    {"alpha-captured-reference-equal",alpha_clear,false,true,captured_31d5_reference},
    {"alpha-captured-reference-next",{64,128,192,80},true,true,captured_31d5_reference},
    {"alpha-unclamped-above-one",{64,128,192,255},true,true,1.f},
    {"alpha-texture-red-rejected",alpha_clear,false,true,captured_31d5_reference},
    {"alpha-texture-red-retained",{64,128,192,128},true,true,captured_31d5_reference},
    {"alpha-vertex-zero-rejected",alpha_clear,false,true},
    {"alpha-unordered-rejected",alpha_clear,false,true},
    {"blend-uses-complete-source-alpha",{39,91,161,146},true,true},
}};

DrawPacket source_31d5_fixture(const std::filesystem::path& directory,unsigned test) {
    const auto& expected_case=source_31d5_cases.at(test);
    SceneEnvironmentCapture c;c.frame=1;c.order=1;
    c.vertex_shader_hash=0x0C9C861F0B07F49Bull;c.pixel_shader_hash=0x31D59E40C95A7A55ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;
    c.color_control=expected_case.alpha_enabled?0x8700000c:0x87000004;
    c.alpha_reference_bits=std::bit_cast<uint32_t>(expected_case.reference);
    c.blend_control=test==24?0x07060706:0x00010001;
    c.mode_control=4;c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    for(const auto& position:std::array<std::array<float,3>,4>{{
            {{-1,-1,.5f}},{{1,-1,.5f}},{{-1,1,.5f}},{{1,1,.5f}}}}) {
        for(float value:position)word(c.guest_vertices,std::bit_cast<uint32_t>(value));
        // Exact 0C9C stride48: normal+Z, white RGBA, seven half-float UV pairs.
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,0xffffffffu);
        for(unsigned uv=0;uv<7;++uv)word(c.guest_vertices,0x38003800);
    }
    const auto constant=[&](unsigned index,std::array<float,4> value) {
        c.pixel_constants[index]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    constant(0,{1,1,1,1});constant(177,{0,0,-1,0});
    constant(207,{1,1,1,0});constant(255,{3,1,.25f,0});
    std::array<float,4> normal{0,0,1,0};
    uint32_t vertex_color=0xffffffffu;
    std::array<std::array<uint8_t,4>,4> texels{{
        {64,128,192,255},{255,0,0,255},{0,0,0,255},{255,255,255,255},
    }};
    // White base isolates each lighting term from source color modulation.
    if(test>=2 && test<=10)texels[0]={255,255,255,255};
    switch(test) {
    case 0:
        // RGB=(128,192,64)/255 * (.5,.25,2) * (128,64,255)/255.
        texels[0]={128,192,64,255};constant(0,{.5f,.25f,2,1});vertex_color=0xffff4080u;break;
    case 1:
        // Alpha=((128/255*.5)*64/255)*128/255 -> 8.06/255.
        texels[0][3]=128;texels[1]={64,213,17,255};
        constant(0,{1,1,1,.5f});vertex_color=0x80ffffffu;break;
    case 2:
        // (.25,.125,0)+(64,128,192)/255; zero opacity cannot change RGB.
        constant(207,{.25f,.125f,0,0});texels[2]={64,128,192,255};texels[1][0]=0;break;
    case 3:
        // Sun=1, RGB=(.25,.5,.75)*max((0,128/255,1),.25).
        constant(207,{0,0,0,0});constant(178,{.25f,.5f,.75f,0});texels[3]={0,128,255,255};break;
    case 4:
        // Ambient=.125 and channel-isolated linear terms (.125,.25,.375).
        normal={.25f,.5f,.75f,0};constant(207,{.125f,.125f,.125f,0});
        constant(208,{.5f,0,0,0});constant(209,{0,.5f,0,0});constant(210,{0,0,.5f,0});break;
    case 5:
        // XZ=.375, YZ=.1875, XY=.125, with distinct RGB basis coefficients.
        normal={.5f,.25f,.75f,0};constant(207,{0,0,0,0});
        constant(211,{1,0,0,0});constant(212,{0,1,0,0});constant(213,{0,0,1,0});break;
    case 6:
        // ((.5*3)*.5-1)*(-.5,-1,-1.5)=(.125,.25,.375).
        normal={0,0,.5f,0};constant(207,{0,0,0,0});constant(214,{-.5f,-1,-1.5f,0});break;
    case 7:
        // ((.75*.5)*.75-(.25*.5)*.25)=.25, then RGB coefficient (1,.5,.25).
        normal={.75f,.25f,0,0};constant(207,{0,0,0,0});
        constant(255,{3,.5f,.25f,0});constant(215,{1,.5f,.25f,0});break;
    case 8:
        // A nonunit fragment varying N.z=.5 gives half the unit-normal light.
        normal={0,0,.5f,0};constant(207,{0,0,0,0});constant(210,{.5f,1,1.5f,0});break;
    case 9:
        normal={0,0,-1,0};constant(207,{.25f,.5f,.75f,0});constant(178,{1,1,1,0});break;
    case 10:
        normal={0,0,2,0};constant(207,{0,0,0,0});constant(178,{.125f,.25f,.375f,0});break;
    case 11:case 16:constant(0,{1,1,1,0});break;
    case 12:case 13:case 14:case 15:constant(0,{1,1,1,.5f});break;
    case 17:constant(0,{1,1,1,captured_31d5_reference});break;
    case 18:constant(0,{1,1,1,std::nextafter(captured_31d5_reference,1.f)});break;
    case 19:constant(0,{1,1,1,1.5f});break;
    case 20:texels[1]={64,255,255,255};break;
    case 21:texels[1]={128,0,0,255};break;
    case 22:constant(0,{1,1,1,2});vertex_color=0x00ffffffu;break;
    case 23:
        // Ordered GREATER must reject NaN too, preserving both attachments.
        constant(0,{1,1,1,std::bit_cast<float>(0x7fc00000u)});break;
    case 24:
        // Alpha=.5*(128/255)=64/255. SRC_ALPHA/INV_SRC_ALPHA blending:
        // RGB=clear+(base-clear)*64/255; A=(64*64+173*191)/(255*255).
        constant(0,{1,1,1,.5f});texels[1][0]=128;break;
    default:throw Error(ErrorCode::invalid_input,"31D5 source fixture case");
    }
    for(const auto& texel:texels) {
        TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
        texture.rgba.assign(texel.begin(),texel.end());c.textures.push_back(std::move(texture));
    }
    auto packet=adapt_scene_environment_capture(std::move(c),shader(directory,"scene_material_0c9_late.vert.spv"),
        shader(directory,"scene_material_31d5.frag.spv"));
    if(packet.stride!=148 || packet.textures.size()!=8 || packet.alpha_test!=expected_case.alpha_enabled ||
       packet.alpha_compare!=DrawPacket::Compare::greater ||
       std::bit_cast<uint32_t>(packet.alpha_reference)!=std::bit_cast<uint32_t>(expected_case.reference) ||
       packet.blend!=(test==24))throw Error(ErrorCode::invalid_input,"31D5 fixture source transport");
    // Slots 4/5 are unread descriptor padding, not the four shader inputs.
    // The backend requires BC storage here: one authored opaque-white BC1
    // block covers 4x4 texels, with one 8-byte block row and 8 payload bytes.
    for(unsigned slot:{4u,5u}) {
        TexturePacket padding;padding.width=padding.height=4;padding.row_bytes=8;
        padding.format=TexturePacket::Format::bc1_rgba;
        padding.rgba={0xff,0xff,0,0,0,0,0,0};packet.textures[slot]=std::move(padding);
    }
    // Supply fixed fragment varyings to isolate PS algebra. In real triangles,
    // interpolation can yield nonunit normals; CPU vertex recovery is tested separately.
    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
        std::memcpy(packet.vertices.data()+offset+16,&vertex_color,sizeof(vertex_color));
        std::memcpy(packet.vertices.data()+offset+100,normal.data(),sizeof(normal));
    }
    packet.initial_color.clear();packet.initial_depth.clear();
    packet.initial_clear=DrawPacket::AttachmentClear{alpha_clear,.75f,0};validate_packet(packet);return packet;
}

struct Source4f43Case {const char* name;std::array<uint8_t,4> rgba;};
// Independent synthetic-input reductions of exact 4F43 source (raw SHA256
// 8363a8bd207862f2b1dd785ac9b4af095fbf45f552c7b7de8558f1a5c7891523):
// height fetch7/UV10-18, normal basis26-37, SH43-56, mask25/57, additive65-66,
// specular50/58-69 and unchanged tinted base alpha24/70.
// Every expectation is analytic; no authored-shader output is used as an oracle.
constexpr std::array<Source4f43Case,18> source_4f43_cases{{
    {"normal-x-uses-source-r3",{64,128,191,64}},
    {"normal-y-uses-source-r4",{191,64,128,64}},
    {"normal-z-uses-source-r5",{32,96,159,64}},
    {"normal-absolute-radicand-without-renormalizing",{64,128,191,64}},
    {"normal-c255-y-scale",{128,64,32,64}},
    {"quadratic-sh-c255-z-three",{64,128,191,64}},
    {"quadratic-sh-c255-z-two",{64,32,16,64}},
    {"quadratic-sh-x-squared-minus-y-squared",{64,32,16,64}},
    {"mixed-sh-xz-yz-xy",{96,64,223,64}},
    {"directional-mask-c255-w-and-rgb-channels",{19,64,191,64}},
    {"directional-mask-distinct-floor",{8,16,24,64}},
    {"additive-independent-of-directional-mask",{64,128,192,64}},
    {"specular-mask-detail-tint-bypasses-vertex-rgb",{19,16,96,64}},
    {"specular-oblique-half-vector-power-two",{32,64,96,64}},
    {"specular-zero-light-facing-rejects-power-zero",{0,0,0,64}},
    {"base-tint-vertex-rgb-and-independent-alpha",{16,8,192,64}},
    {"parallax-height-red-low-alpha-high",{160,192,224,64}},
    {"parallax-height-red-high-alpha-low",{32,64,96,64}},
}};

DrawPacket source_4f43_fixture(const std::filesystem::path& directory,unsigned test) {
    SceneEnvironmentCapture c;c.frame=1;c.order=1;
    c.vertex_shader_hash=0x24A752FF1236C93Eull;c.pixel_shader_hash=0x4F433AAB7C9B297Dull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.color_control=0x87000004;c.blend_control=0x00010001;
    c.mode_control=4;c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    for(const auto& position:std::array<std::array<float,3>,4>{{
            {{-1,-1,.5f}},{{1,-1,.5f}},{{-1,1,.5f}},{{1,1,.5f}}}}) {
        for(float value:position)word(c.guest_vertices,std::bit_cast<uint32_t>(value));
        // Exact 24A7 stride52: three packed directions, RGBA, six UV pairs.
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,1023u<<11);
        word(c.guest_vertices,1023u);word(c.guest_vertices,0xffffffffu);
        for(unsigned uv=0;uv<6;++uv)word(c.guest_vertices,0x38003800);
    }
    const auto constant=[&](unsigned index,std::array<float,4> value) {
        c.pixel_constants[index]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    constant(0,{2,0,0,0});constant(3,{1,1,1,.5f});constant(4,{1,1,1,0});
    constant(177,{0,0,-1,0});constant(243,{0,0,1,0});
    // Keep the captured c255 component layout. Decode texel128 to zero and
    // texel0 to -1; endpoint normals then have simple exact reductions.
    // c1.x=0 disables parallax so all six uniform texture reads stay independent.
    constant(254,{0,255.f/128,0,0});constant(255,{-1,1,3,.3f});
    uint32_t vertex_color=0xffffffffu;
    std::array<std::array<uint8_t,4>,6> texels{{
        {255,255,255,128},{128,128,0,255},{255,255,255,255},
        {0,0,0,0},{0,0,0,255},{255,255,255,255},
    }};
    switch(test) {
    case 0:
        texels[1]={0,128,0,255};constant(208,{-.25f,-.5f,-.75f,0});break;
    case 1:
        texels[1]={128,0,0,255};constant(209,{-.75f,-.25f,-.5f,0});break;
    case 2:constant(210,{.125f,.375f,.625f,0});break;
    case 3:
        // XY=(-1,-1) gives sqrt(abs(1-2))=1. The source does not normalize N.
        texels[1]={0,0,0,255};constant(210,{.25f,.5f,.75f,0});break;
    case 4:
        // XY=(-1,0), c255.y=4: N.x=-1/sqrt(4)=-.5.
        texels[1]={0,128,0,255};constant(255,{-1,4,3,.3f});constant(208,{-1,-.5f,-.25f,0});break;
    case 5:
        // N=+Z: (c255.z*N.z^2-c255.y)=2, independently of c255.x=-1.
        constant(214,{.125f,.25f,.375f,0});break;
    case 6:
        // Changing only the quadratic coefficient to2 leaves a unit multiplier.
        constant(255,{-1,1,2,.3f});constant(214,{.25f,.125f,.0625f,0});break;
    case 7:
        texels[1]={0,128,0,255};constant(215,{.25f,.125f,.0625f,0});break;
    case 8:
        // N=(-1,-1,1): ambient + (-c211,-c212,+c213) =(.375,.25,.875).
        texels[1]={0,0,0,255};constant(207,{.5f,.5f,.5f,0});
        constant(211,{.125f,0,0,0});constant(212,{0,.25f,0,0});constant(213,{0,0,.375f,0});break;
    case 9:
        // Unit facing: (.25,.5,.75)*max((0,128/255,1),.3).
        constant(178,{.25f,.5f,.75f,0});texels[5]={0,128,255,255};break;
    case 10:
        constant(178,{.25f,.5f,.75f,0});constant(255,{-1,1,3,.125f});texels[5]={0,0,0,255};break;
    case 11:
        // No ambient/sun: additive RGB passes through even with a black mask.
        texels[4]={64,128,192,255};texels[5]={0,0,0,255};break;
    case 12:
        // Unit highlight, black base and vertex: sun*mask*detail*c5 remains.
        texels[0]={0,0,0,128};texels[2]={128,64,255,255};texels[5]={0,128,255,255};
        constant(178,{.25f,.5f,.75f,0});constant(5,{2,1,.5f,0});vertex_color=0;break;
    case 13:
        // N=L=+Z, view=+X: half-vector cosine squared=1/2.
        texels[0]={0,0,0,128};constant(178,{.25f,.5f,.75f,0});
        constant(5,{1,1,1,0});constant(243,{1,0,0,0});break;
    case 14:
        // N dot L=0 must reject specular even when its exponent is zero.
        // Avoid UNORM reciprocal cancellation at this exact predicate boundary.
        texels[0]={0,0,0,128};constant(0,{0,0,0,0});constant(177,{-1,0,0,0});
        constant(254,{0,0,0,0});constant(255,{0,1,3,.3f});
        constant(178,{.25f,.5f,.75f,0});constant(5,{1,1,1,0});break;
    case 15:
        // Unit ambient: base*tint*vertex RGB; alpha=(128/255)*.5 despite vertexA=0.
        texels[0]={64,128,192,128};constant(3,{.5f,.25f,1,.5f});
        constant(207,{1,1,1,0});vertex_color=0x00ff4080u;break;
    case 16:case 17:
        // With view=+X and UV=.875, source red height gives U=.624 or .122.
        // A two-texel nearest base makes choosing alpha instead visibly wrong.
        texels[3]=test==16?std::array<uint8_t,4>{64,0,0,192}:std::array<uint8_t,4>{192,0,0,64};
        constant(1,{1,0,0,0});constant(207,{1,1,1,0});constant(243,{1,0,0,0});break;
    default:throw Error(ErrorCode::invalid_input,"4F43 source fixture case");
    }
    for(const auto& texel:texels) {
        TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
        texture.rgba.assign(texel.begin(),texel.end());c.textures.push_back(std::move(texture));
    }
    if(test>=16) {
        auto& base=c.textures[0];base.width=2;base.row_bytes=8;
        base.rgba={32,64,96,128,160,192,224,128};
    }
    auto packet=adapt_scene_environment_capture(std::move(c),shader(directory,"scene_material_24a7.vert.spv"),
        shader(directory,"scene_material_4f43.frag.spv"));
    if(packet.stride!=148 || packet.textures.size()!=6 || packet.alpha_test || packet.blend)
        throw Error(ErrorCode::invalid_input,"4F43 fixture source transport");
    // Fix world position and an identity source basis at every sample to test
    // PS algebra independently of the CPU vertex/basis recovery tests.
    constexpr std::array<float,4> basis_x{1,0,0,0},basis_y{0,1,0,0},basis_z{0,0,1,0};
    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
        std::memcpy(packet.vertices.data()+offset+16,&vertex_color,sizeof(vertex_color));
        std::memcpy(packet.vertices.data()+offset+84,basis_x.data(),sizeof(basis_x));
        std::memcpy(packet.vertices.data()+offset+100,basis_y.data(),sizeof(basis_y));
        std::memcpy(packet.vertices.data()+offset+116,basis_z.data(),sizeof(basis_z));
        if(test>=16) {
            constexpr std::array<float,2> uv{.875f,.5f};
            std::memcpy(packet.vertices.data()+offset+20,uv.data(),sizeof(uv));
        }
    }
    packet.initial_color.clear();packet.initial_depth.clear();
    packet.initial_clear=DrawPacket::AttachmentClear{alpha_clear,.75f,0};validate_packet(packet);return packet;
}

// Exact 7B90 fetch10 writes texture3.red into r6.w; UV16-24 then use
// (height+c2.x)*c1.x. With view=+X and U=.875, red64/192 selects the right/left
// texel of a two-texel nearest base. Opposing alpha catches the former selector.
constexpr std::array<std::array<uint8_t,4>,2> source_7b90_height_expected{{
    {160,192,224,64},{32,64,96,64},
}};
DrawPacket source_7b90_height_fixture(const std::filesystem::path& directory,unsigned test) {
    SceneEnvironmentCapture c;c.frame=1;c.order=1;
    c.vertex_shader_hash=0x24A752FF1236C93Eull;c.pixel_shader_hash=0x7B9070D31E2EA9D3ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.color_control=0x87000004;c.blend_control=0x00010001;
    c.mode_control=4;c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    for(const auto& position:std::array<std::array<float,3>,4>{{
            {{-1,-1,.5f}},{{1,-1,.5f}},{{-1,1,.5f}},{{1,1,.5f}}}}) {
        for(float value:position)word(c.guest_vertices,std::bit_cast<uint32_t>(value));
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,1023u<<11);
        word(c.guest_vertices,1023u);word(c.guest_vertices,0xffffffffu);
        for(unsigned uv=0;uv<6;++uv)word(c.guest_vertices,0x38003800);
    }
    const auto constant=[&](unsigned index,std::array<float,4> value) {
        c.pixel_constants[index]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    constant(0,{2,0,0,0});constant(1,{1,0,0,0});constant(3,{1,1,1,.5f});
    constant(4,{1,1,1,0});constant(6,{1,1,1,1});constant(7,{1,1,1,0});
    constant(177,{0,0,-1,0});constant(207,{1,1,1,0});constant(243,{1,0,0,0});
    constant(255,{3,1,-1,2});
    std::array<std::array<uint8_t,4>,10> texels{{
        {255,255,255,128},{128,128,0,255},{255,255,255,255},{64,0,0,192},
        {0,0,0,0},{128,128,0,255},{255,255,255,255},{0,0,0,255},
        {0,0,0,255},{255,255,255,255},
    }};
    if(test==1)texels[3]={192,0,0,64};
    for(const auto& texel:texels) {
        TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
        texture.rgba.assign(texel.begin(),texel.end());c.textures.push_back(std::move(texture));
    }
    c.textures[0].width=2;c.textures[0].row_bytes=8;
    c.textures[0].rgba={32,64,96,128,160,192,224,128};
    const auto& recipe=title_scene_shader_recipe(c.vertex_shader_hash,c.pixel_shader_hash);
    auto packet=adapt_scene_environment_capture(std::move(c),shader(directory,recipe.vertex_file),
        shader(directory,recipe.pixel_file));
    if(packet.stride!=148 || packet.textures.size()!=10 || packet.alpha_test || packet.blend)
        throw Error(ErrorCode::invalid_input,"7B90 height fixture source transport");
    constexpr std::array<float,4> basis_x{1,0,0,0},basis_y{0,1,0,0},basis_z{0,0,1,0};
    constexpr std::array<float,2> uv{.875f,.5f};
    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
        std::memcpy(packet.vertices.data()+offset+84,basis_x.data(),sizeof(basis_x));
        std::memcpy(packet.vertices.data()+offset+100,basis_y.data(),sizeof(basis_y));
        std::memcpy(packet.vertices.data()+offset+116,basis_z.data(),sizeof(basis_z));
        std::memcpy(packet.vertices.data()+offset+20,uv.data(),sizeof(uv));
    }
    packet.initial_color.clear();packet.initial_depth.clear();
    packet.initial_clear=DrawPacket::AttachmentClear{alpha_clear,.75f,0};validate_packet(packet);return packet;
}

struct Source6f1dCase {const char* name;std::array<uint8_t,4> rgba;};
// Independent reductions of exact 6F1D source (raw SHA256 d06f36ed...ba6b9c):
// instruction34 overwrites r2.w with normal/light facing, instruction40
// preserves w, and instruction43 predicates specular51-55 on that raw dot.
// Specular RGB56-62 is highlight * sunRGB * maskRGB * detailRGB * c3RGB;
// alpha20/63 is texture0.a*c1.a, independent of vertex alpha.
constexpr std::array<Source6f1dCase,11> source_6f1d_cases{{
    {"positive-facing-positive-eye-z",{64,128,191,64}},
    {"positive-facing-negative-eye-z-power-nine",{64,128,191,64}},
    {"negative-facing-positive-eye-z",{0,0,0,64}},
    {"negative-facing-negative-eye-z",{0,0,0,64}},
    {"zero-facing-positive-eye-z",{0,0,0,64}},
    {"zero-facing-negative-eye-z",{0,0,0,64}},
    {"positive-facing-zero-eye-z",{32,64,96,64}},
    {"positive-facing-negative-oblique-eye-z",{13,26,38,64}},
    {"positive-facing-negative-eye-z-power-fifteen",{64,128,191,64}},
    {"specular-mask-detail-tint-and-zero-vertex-rgb",{16,16,96,64}},
    {"base-tint-and-alpha-independent-of-vertex-alpha",{16,8,192,64}},
}};

DrawPacket source_6f1d_fixture(const std::filesystem::path& directory,unsigned test) {
    SceneEnvironmentCapture c;c.frame=1;c.order=1;
    c.vertex_shader_hash=0x8066E5BA7C82AB10ull;c.pixel_shader_hash=0x6F1D519B2934E7E7ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.color_control=0x87000004;c.blend_control=0x00010001;
    c.mode_control=4;c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    for(const auto& position:std::array<std::array<float,3>,4>{{
            {{-1,-1,.5f}},{{1,-1,.5f}},{{-1,1,.5f}},{{1,1,.5f}}}}) {
        for(float value:position)word(c.guest_vertices,std::bit_cast<uint32_t>(value));
        // Exact 8066 stride36: two packed directions, RGBA, three UV pairs.
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,1023u<<11);
        word(c.guest_vertices,0);
        for(unsigned uv=0;uv<3;++uv)word(c.guest_vertices,0x38003800);
    }
    const auto constant=[&](unsigned index,std::array<float,4> value) {
        c.pixel_constants[index]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    constant(0,{2,0,0,0});constant(1,{1,1,1,.5f});constant(2,{1,1,1,0});
    constant(3,{1,1,1,0});constant(178,{.25f,.5f,.75f,0});
    // XY=0 reconstructs Z=1; this avoids normal-map rounding in a branch test.
    constant(254,{0,0,0,0});constant(255,{3,1,.25f,0});
    std::array<float,4> normal_axis{0,0,1,0};
    std::array<float,4> light{0,0,1,0},eye{0,0,1,0};
    uint32_t vertex_color=0; // Neither vertex RGB nor alpha gates specular.
    std::array<std::array<uint8_t,4>,5> texels{{
        {0,0,0,128},{0,0,0,255},{255,255,255,255},{0,0,0,255},{255,255,255,255},
    }};
    switch(test) {
    case 0:break; // Unit half-vector cosine: highlight=1.
    case 1:case 8:
        normal_axis={0,0,-1,0};light=eye={0,0,-1,0};
        constant(0,{test==1?9.f:15.f,0,0,0});break;
    case 2:
        // Facing=-.6, but the old eye-Z predicate produces cosine^2=.2.
        light={.8f,0,-.6f,0};break;
    case 3:light=eye={.8f,0,-.6f,0};break;
    case 4:
        // Facing=0 must reject; the old predicate produces cosine^2=.5.
        light={1,0,0,0};break;
    case 5:light={1,0,0,0};eye={0,0,-1,0};break;
    case 6:
        // Positive facing with eye-Z=0: half-vector cosine^2=1/2.
        eye={1,0,0,0};break;
    case 7:
        // Positive facing with eye=(.8,0,-.6): cosine^2=.4^2/(.8^2+.4^2)=.2.
        eye={.8f,0,-.6f,0};break;
    case 9:
        normal_axis={0,0,-1,0};light=eye={0,0,-1,0};
        // Highlight=1; source RGB multiplies each channel independently.
        // (.25,.5,.75)*max((0,128/255,1),.25)*(128,64,255)/255*(2,1,.5).
        texels[2]={128,64,255,255};texels[4]={0,128,255,255};
        constant(3,{2,1,.5f,0});break;
    case 10:
        // With no sun, unit ambient leaves base*tint*vertex RGB. Alpha remains
        // (128/255)*.5 despite zero vertex alpha and a black diffuse texture.
        texels[0]={64,128,192,128};constant(1,{.5f,.25f,1,.5f});
        constant(178,{0,0,0,0});constant(207,{1,1,1,0});vertex_color=0x00ff4080u;break;
    default:throw Error(ErrorCode::invalid_input,"6F1D source fixture case");
    }
    constant(177,{-light[0],-light[1],-light[2],0});constant(243,eye);
    for(const auto& texel:texels) {
        TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
        texture.rgba.assign(texel.begin(),texel.end());c.textures.push_back(std::move(texture));
    }
    auto packet=adapt_scene_environment_capture(std::move(c),shader(directory,"scene_material_8066.vert.spv"),
        shader(directory,"scene_material_6f1d.frag.spv"));
    if(packet.stride!=148 || packet.textures.size()!=5 || packet.alpha_test || packet.blend)
        throw Error(ErrorCode::invalid_input,"6F1D fixture source transport");
    // Fixed source varyings isolate the PS predicate from position/basis
    // recovery. All view and half-vector lengths are nonzero in these cases.
    const float zero=0;
    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
        std::memcpy(packet.vertices.data()+offset+16,&vertex_color,sizeof(vertex_color));
        std::memcpy(packet.vertices.data()+offset+96,&zero,sizeof(zero));
        std::memcpy(packet.vertices.data()+offset+112,&zero,sizeof(zero));
        std::memcpy(packet.vertices.data()+offset+116,normal_axis.data(),sizeof(normal_axis));
    }
    packet.initial_color.clear();packet.initial_depth.clear();
    packet.initial_clear=DrawPacket::AttachmentClear{alpha_clear,.75f,0};validate_packet(packet);return packet;
}

struct Source103eCase {
    const char* name;
    std::array<uint8_t,4> rgba;
    bool passes=true;
    bool alpha_enabled=false;
    float reference=0;
};
const float captured_103e_reference=std::bit_cast<float>(0x3f48c8cau);
const float captured_103e_blend_reference=std::bit_cast<float>(0x3ec8c8cau);
const float captured_103e_small_reference=std::bit_cast<float>(0x3c40c0c2u);
// Exact ACF/103E exports texture0.a*c1.a, excluding vertex alpha. Unit
// ambient with zero directional/additive light leaves RGB=(64,128,192)/255.
// Captured GREATER references must be compared before UNORM8 conversion.
const std::array<Source103eCase,18> source_103e_cases{{
    {"base-alpha-texture-times-tint-excludes-vertex-alpha",{64,128,192,64}},
    {"alpha-disabled-zero-retained",{64,128,192,0},true,false,.5f},
    {"alpha-zero-rejected",alpha_clear,false,true},
    {"alpha-positive-retained",{64,128,192,128},true,true,.25f},
    {"alpha-equal-rejected",alpha_clear,false,true,.5f},
    {"alpha-reference-below",{64,128,192,128},true,true,std::nextafter(.5f,0.f)},
    {"alpha-reference-above",alpha_clear,false,true,std::nextafter(.5f,1.f)},
    {"alpha-captured-reference-equal",alpha_clear,false,true,captured_103e_reference},
    {"alpha-captured-reference-next",{64,128,192,200},true,true,captured_103e_reference},
    {"alpha-captured-blend-reference-equal",alpha_clear,false,true,captured_103e_blend_reference},
    {"alpha-captured-blend-reference-next",{64,128,192,100},true,true,captured_103e_blend_reference},
    {"alpha-captured-small-reference-equal",alpha_clear,false,true,captured_103e_small_reference},
    {"alpha-captured-small-reference-next",{64,128,192,3},true,true,captured_103e_small_reference},
    {"alpha-unclamped-above-one",{64,128,192,255},true,true,1.f},
    {"alpha-unordered-rejected",alpha_clear,false,true},
    {"alpha-vertex-zero-retained",{64,128,192,64},true,true,.2f},
    {"blend-uses-complete-source-alpha",{39,91,161,146},true,true},
    {"blend-zero-alpha-preserves-color-and-writes-depth",alpha_clear},
}};

DrawPacket source_103e_fixture(const std::filesystem::path& directory,unsigned test,int boundary_offset=0) {
    const auto& expected_case=source_103e_cases.at(test);
    SceneEnvironmentCapture c;c.frame=1;c.order=1;
    c.vertex_shader_hash=0xACF273A52EE8AC9Aull;c.pixel_shader_hash=0x103EE3B9F99A45FEull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x708736;
    c.color_control=expected_case.alpha_enabled?0x8700000c:0x87000004;
    c.alpha_reference_bits=std::bit_cast<uint32_t>(expected_case.reference);
    c.blend_control=test>=16?0x07060706:0x00010001;
    c.mode_control=4;c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    c.ndc_offset={boundary_offset/8.f,boundary_offset/8.f,0};
    const float extent=boundary_offset?2.f:1.f;
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    for(const auto& position:std::array<std::array<float,3>,4>{{
            {{-extent,-extent,.5f}},{{extent,-extent,.5f}},{{-extent,extent,.5f}},{{extent,extent,.5f}}}}) {
        for(float value:position)word(c.guest_vertices,std::bit_cast<uint32_t>(value));
        // Exact ACF stride40: normal, two tangents, RGBA, three half UV pairs.
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,1023u);
        word(c.guest_vertices,1023u<<11);word(c.guest_vertices,0xffffffffu);
        for(unsigned uv=0;uv<3;++uv)word(c.guest_vertices,0x38003800);
    }
    const auto constant=[&](unsigned index,std::array<float,4> value) {
        c.pixel_constants[index]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    constant(0,{2,0,0,0});constant(1,{1,1,1,.5f});constant(2,{1,1,1,0});
    constant(177,{0,0,1,0});constant(207,{1,1,1,0});constant(243,{0,0,1,0});
    constant(255,{3,1,.25f,0});
    uint32_t vertex_color=0xffffffffu;
    std::array<std::array<uint8_t,4>,5> texels{{
        {64,128,192,255},{0,0,0,255},{255,255,255,255},{0,0,0,255},{255,255,255,255},
    }};
    switch(test) {
    case 0:case 15:case 16:
        // Alpha=(128/255)*.5=64/255 despite vertex A=0. Distinct texture
        // red and blue also detect either being read in place of alpha.
        texels[0][3]=128;vertex_color=0x00ffffffu;break;
    case 1:case 2:case 17:constant(1,{1,1,1,0});break;
    case 3:case 4:case 5:case 6:break;
    case 7:constant(1,{1,1,1,captured_103e_reference});break;
    case 8:constant(1,{1,1,1,std::nextafter(captured_103e_reference,1.f)});break;
    case 9:constant(1,{1,1,1,captured_103e_blend_reference});break;
    case 10:constant(1,{1,1,1,std::nextafter(captured_103e_blend_reference,1.f)});break;
    case 11:constant(1,{1,1,1,captured_103e_small_reference});break;
    case 12:constant(1,{1,1,1,std::nextafter(captured_103e_small_reference,1.f)});break;
    case 13:constant(1,{1,1,1,1.5f});break;
    case 14:
        // Ordered GREATER rejects NaN and preserves both attachments.
        constant(1,{1,1,1,std::bit_cast<float>(0x7fc00000u)});break;
    default:throw Error(ErrorCode::invalid_input,"103E source fixture case");
    }
    // For case16, SRC_ALPHA/INV_SRC_ALPHA blend acts on complete RGBA:
    // RGB=clear+(base-clear)*64/255; A=(64*64+173*191)/(255*255).
    for(const auto& texel:texels) {
        TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
        texture.rgba.assign(texel.begin(),texel.end());c.textures.push_back(std::move(texture));
    }
    auto packet=adapt_scene_environment_capture(std::move(c),shader(directory,"scene_material_acf.vert.spv"),
        shader(directory,"scene_material_103e.frag.spv"));
    if(packet.stride!=148 || packet.textures.size()!=5 || packet.alpha_test!=expected_case.alpha_enabled ||
       packet.alpha_compare!=DrawPacket::Compare::greater ||
       std::bit_cast<uint32_t>(packet.alpha_reference)!=std::bit_cast<uint32_t>(expected_case.reference) ||
       packet.blend!=(test>=16))throw Error(ErrorCode::invalid_input,"103E fixture source transport");
    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride)
        std::memcpy(packet.vertices.data()+offset+16,&vertex_color,sizeof(vertex_color));
    packet.initial_color.clear();packet.initial_depth.clear();
    packet.initial_clear=DrawPacket::AttachmentClear{alpha_clear,.75f,0};validate_packet(packet);return packet;
}

void centroid_strip(DrawPacket& packet,bool right_edge) {
    // A strip inside pixel column zero covers exactly one standard 2x-MSAA
    // sample, while the pixel center lies outside it. Vertex color varies from
    // cyan to yellow across the strip, so center extrapolation is distinguishable
    // from the guest's covered-sample centroid interpolation.
    const float left=right_edge?.625f:0.f,right=right_edge?1.f:.375f;
    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
        float x,w;std::memcpy(&x,packet.vertices.data()+offset,4);
        std::memcpy(&w,packet.vertices.data()+offset+12,4);
        const bool at_right=x>0;
        x=((at_right?right:left)/4.f-1.f)*w;
        const uint32_t color=at_right?0xff00ffffu:0xffffff00u;
        std::memcpy(packet.vertices.data()+offset,&x,4);
        std::memcpy(packet.vertices.data()+offset+16,&color,4);
    }
    validate_packet(packet);
}

DrawPacket source_103e_centroid_fixture(const std::filesystem::path& directory,bool right_edge) {
    auto packet=source_103e_fixture(directory,0);
    centroid_strip(packet,right_edge);return packet;
}

constexpr const char* centroid_names[]={"289A","7B90","3BE1","8933","AA31"};
DrawPacket material_centroid_fixture(const std::filesystem::path& directory,unsigned kind,bool right_edge) {
    if(kind==2) {
        auto packet=alpha_fixture(directory,alpha_cases[1],1);
        centroid_strip(packet,right_edge);return packet;
    }
    // Synthetic native inputs reduce each material to base.rgb * vertex.rgb
    // under unit ambient, with alpha=128/255. This exercises the real vertex
    // interface as well as the fragment interpolation, including 835D's remap.
    constexpr uint64_t vertices[]={0x117ED964325D72C4ull,0x24A752FF1236C93Eull,0,
        0x835D5FD9597702F5ull,0xEF0E19B166E9EA75ull};
    constexpr uint64_t pixels[]={0x289AC59C92E69231ull,0x7B9070D31E2EA9D3ull,0,
        0x89330BA267C186F0ull,0xAA31CCA7AFF6A6C5ull};
    constexpr const char* vertex_files[]={"scene_material_117e.vert.spv","scene_material_24a7.vert.spv",nullptr,
        "scene_material_96b1.vert.spv","scene_material_ef0.vert.spv"};
    constexpr const char* pixel_files[]={"scene_material_289a.frag.spv","scene_material_7b90.frag.spv",nullptr,
        "scene_material_8933.frag.spv","scene_material_aa31.frag.spv"};
    auto packet=source_103e_fixture(directory,0);
    packet.vertex_shader=shader(directory,vertex_files[kind]);packet.vertex_shader.source_hash=vertices[kind];
    packet.pixel_shader=shader(directory,pixel_files[kind]);packet.pixel_shader.source_hash=pixels[kind];
    packet.draw_id=3;
    std::fill(packet.pixel_constants.begin(),packet.pixel_constants.end(),std::array<uint32_t,4>{});
    const auto constant=[&](unsigned index,std::array<float,4> value) {
        packet.pixel_constants[index]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    constant(0,{1,1,1,1});constant(1,{1,1,1,1});constant(2,{1,1,1,0});
    constant(177,{0,0,1,0});constant(207,{1,1,1,0});constant(243,{0,0,1,0});
    constant(255,{3,1,0,0});
    packet.textures.clear();
    for(unsigned slot=0;slot<(kind==1?10u:kind==3?8u:4u);++slot) {
        TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
        texture.rgba=slot==(kind==0?1u:0u)?std::vector<uint8_t>{64,128,192,128}:std::vector<uint8_t>(4);
        if(kind==3 && slot>=6)texture.format=TexturePacket::Format::d24fs8_bits;
        packet.textures.push_back(std::move(texture));
    }
    if(kind==1) {
        constant(1,{0,0,0,0});constant(3,{1,1,1,1});constant(4,{1,1,1,0});
    }
    if(kind==3) {
        constant(141,{0,0,0,10});constant(143,{4,2,0,0});
        constant(254,{0,3,2,0});constant(255,{-.5f,5,1,0});
        for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
            ShadowLayeredVertex vertex;
            std::memcpy(vertex.position.data(),packet.vertices.data()+offset,16);
            vertex.normal={0,0,1};vertex.shadow[0]=vertex.shadow[1]={.5f,.5f,.5f};
            std::memcpy(packet.vertices.data()+offset,&vertex,sizeof(vertex));
        }
    }
    centroid_strip(packet,right_edge);return packet;
}

struct Source83edCase {
    std::array<float,3> inner{.5f,.5f,.5f},outer{.5f,.5f,.5f};
    float inner_depth=0,outer_depth=1,normal_dot=.4f;
    uint8_t expected=0;
};
const auto source_83ed_cases=[] {
    // The source gives the inner cascade priority, falls back to the outer
    // cascade, and returns unscaled full light outside the outer volume.
    // Each volume uses strict bounds on X, Y AND Z. Contradictory constant
    // depths expose selection independently of filtering or image quality.
    std::vector<Source83edCase> cases;
    auto c=Source83edCase{};c.inner_depth=1;c.outer_depth=0;c.expected=128;cases.push_back(c);
    cases.push_back(Source83edCase{});
    c.outer_depth=1;cases.push_back(c);
    for(bool outer:{false,true})for(unsigned axis=0;axis<3;++axis)
        for(float boundary:{0.f,1.f,-.25f,1.25f}) {
            c=Source83edCase{};(outer?c.outer:c.inner)[axis]=boundary;
            c.expected=128;cases.push_back(c);
        }
    // Saturate(2.5*.2)=.5, then u*u*(3-2*u)=.5. Unit diffuse
    // and half-strength sunlight yield 64; outside the outer volume the
    // multiplier is bypassed and the same material still yields 128.
    c=Source83edCase{};c.inner_depth=1;c.outer_depth=0;c.normal_dot=.2f;c.expected=64;cases.push_back(c);
    c=Source83edCase{};c.inner[2]=1.25f;c.normal_dot=.2f;c.expected=64;cases.push_back(c);
    c=Source83edCase{};c.outer[2]=1.25f;c.normal_dot=.2f;c.expected=128;cases.push_back(c);
    c=Source83edCase{};c.inner_depth=1;c.normal_dot=0;cases.push_back(c);
    c.outer[2]=1.25f;c.expected=128;cases.push_back(c);
    for(bool outer:{false,true})for(unsigned boundary=0;boundary<4;++boundary) {
        c=Source83edCase{};
        // A D32 depth five ULPs above a float24 boundary resolves down by
        // five ULPs. A reference three ULPs above it must therefore shadow.
        // Equality remains lit. Below the qualified normal range we retain
        // D32 precision, rather than inventing a denormal conversion.
        const uint32_t base=boundary==2?0x38800000u:boundary==3?0x38000000u:0x3f000000u;
        const float depth=std::bit_cast<float>(base+5u);
        const float reference=std::bit_cast<float>(base+(boundary==1?0u:3u));
        if(outer){c.inner[2]=1.25f;c.outer[2]=reference;c.outer_depth=depth;}
        else {c.inner[2]=reference;c.inner_depth=depth;}
        c.expected=(boundary==1||boundary==3)?128:0;cases.push_back(c);
    }
    return cases;
}();
DrawPacket source_83ed_fixture(const std::filesystem::path& directory,unsigned test) {
    const auto& c=source_83ed_cases.at(test);
    DrawPacket p;p.abi=DrawPacket::Abi::scene_material_v1;
    p.frame_id=1;p.draw_id=1;p.resource_generation=1;p.width=p.height=8;p.samples=2;p.stride=148;
    p.viewport={0,0,8,8,0,1};p.scissor={0,0,8,8};p.depth_test=p.depth_write=true;
    p.initial_clear=DrawPacket::AttachmentClear{alpha_clear,.75f,0};
    p.vertex_shader=shader(directory,"scene_material_a564.vert.spv");p.vertex_shader.source_hash=0x0A56446023493031ull;
    p.pixel_shader=shader(directory,"scene_material_83ed.frag.spv");p.pixel_shader.source_hash=0x83EDDE918C18FD73ull;
    for(const auto& xy:std::array<std::array<float,2>,4>{{{-1,-1},{1,-1},{-1,1},{1,1}}}) {
        std::array<float,37> v{};v[0]=xy[0];v[1]=xy[1];v[2]=.5f;v[3]=1;
        v[4]=std::bit_cast<float>(0xffffffffu);
        std::fill(v.begin()+5,v.begin()+15,.5f);
        std::copy(c.inner.begin(),c.inner.end(),v.begin()+15);
        std::copy(c.outer.begin(),c.outer.end(),v.begin()+18);
        v[21]=v[26]=v[31]=1;v[36]=c.normal_dot;
        const auto offset=p.vertices.size();p.vertices.resize(offset+sizeof(v));
        std::memcpy(p.vertices.data()+offset,v.data(),sizeof(v));
    }
    p.indices={0,1,2,2,1,3};p.vertex_constants.resize(256);p.pixel_constants.resize(256);
    const auto constant=[&](unsigned i,std::array<float,4> value){
        p.pixel_constants[i]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    constant(1,{1,1,1,1});constant(3,{1,0,0,0});constant(142,{0,1,0,0});
    constant(143,{4,2,.25f,.5f});constant(177,{0,0,-1,0});
    constant(178,{.5f,.5f,.5f,0});constant(243,{0,0,1,0});
    constant(254,{-.5f,6,2,2.5f});constant(255,{3,1,0,-1});
    for(unsigned slot=0;slot<8;++slot) {
        TexturePacket texture;texture.width=texture.height=4;texture.row_bytes=8;
        if(slot==0) {
            texture.format=TexturePacket::Format::bc5_unorm;texture.row_bytes=16;
            texture.rgba.assign(16,0);texture.rgba[0]=texture.rgba[1]=texture.rgba[8]=texture.rgba[9]=128;
        } else if(slot<6) {
            texture.format=TexturePacket::Format::bc1_rgba;
            texture.rgba={255,255,255,255,0,0,0,0};
        } else {
            texture.width=texture.height=1;texture.row_bytes=4;
            texture.format=TexturePacket::Format::d24fs8_bits;texture.rgba.resize(4);
        }
        p.textures.push_back(std::move(texture));
    }
    validate_packet(p);return p;
}

DrawPacket centroid_shadow_fixture(const std::filesystem::path& directory,unsigned cascade,float depth=1) {
    const unsigned size=cascade?2:4;
    DrawPacket packet;packet.abi=DrawPacket::Abi::scene_depth_v1;
    packet.frame_id=1;packet.draw_id=cascade+1;packet.resource_generation=1;
    packet.width=packet.height=size;packet.samples=2;packet.stride=28;
    packet.viewport={0,0,float(size),float(size),0,1};packet.scissor={0,0,int(size),int(size)};
    packet.initial_clear=DrawPacket::AttachmentClear{};packet.depth_test=packet.depth_write=true;
    packet.color_write_mask=0;packet.vertex_shader=shader(directory,"scene_depth.vert.spv");
    packet.pixel_shader=shader(directory,"scene_depth.frag.spv");
    const std::array<std::array<float,7>,4> vertices{{
        {{-1,-1,depth,0,0,0,0}},{{1,-1,depth,0,0,0,0}},{{-1,1,depth,0,0,0,0}},{{1,1,depth,0,0,0,0}}}};
    packet.vertices.resize(sizeof(vertices));std::memcpy(packet.vertices.data(),vertices.data(),sizeof(vertices));
    packet.indices={0,1,2,2,1,3};validate_packet(packet);return packet;
}
// Exact B6CE/DD13 source output alpha, followed by the captured greater test.
// The rejected cases must preserve both the clear color and clear depth.
SceneEnvironmentCapture gameplay_alpha_capture(bool layered,unsigned test) {
    SceneEnvironmentCapture c;c.frame=1;c.order=1;
    c.mode_control=4;c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.vertex_shader_hash=0x0C9C861F0B07F49Bull;
    c.pixel_shader_hash=layered?0xDD13F86BD7D13E4Cull:0xB6CE960981B58CC2ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x708736;c.color_control=test==4?0x87000004:0x8700000c;
    c.blend_control=0x00010001;c.alpha_reference_bits=std::bit_cast<uint32_t>(128.f/255.f);
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    for(const auto& position:std::array<std::array<float,3>,4>{{
            {{-1,-1,.5f}},{{1,-1,.5f}},{{-1,1,.5f}},{{1,1,.5f}}}}) {
        for(float value:position)word(c.guest_vertices,std::bit_cast<uint32_t>(value));
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,0xffffffff);
        for(unsigned uv=0;uv<7;++uv)word(c.guest_vertices,0x38003800);
    }
    const auto constant=[&](unsigned index,std::array<float,4> v){c.pixel_constants[index]=std::bit_cast<std::array<uint32_t,4>>(v);};
    constant(0,{1,1,1,1});constant(207,{1,1,1,0});constant(255,{0,1,0,0});
    const uint8_t alpha=std::array<uint8_t,5>{0,64,128,192,64}[test];
    for(unsigned slot=0;slot<(layered?6u:3u);++slot) {
        TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
        texture.rgba=slot==0?std::vector<uint8_t>{128,64,32,alpha}:std::vector<uint8_t>{0,0,0,0};
        if((layered&&(slot==1||slot==5))||(!layered&&slot==2))texture.rgba={255,255,255,255};
        c.textures.push_back(std::move(texture));
    }
    return c;
}
const TitleSceneShaderRecipe& gameplay_recipe(bool layered) {
    // Exercise the production selection, including its vertex input layout.
    // A handwritten fixture shader name previously concealed DD13's mismatch.
    return title_scene_shader_recipe(0x0C9C861F0B07F49Bull,
        layered?0xDD13F86BD7D13E4Cull:0xB6CE960981B58CC2ull);
}

SceneEnvironmentCapture aa31_cull_capture() {
    auto c=gameplay_alpha_capture(false,3);
    c.vertex_shader_hash=0xEF0E19B166E9EA75ull;c.pixel_shader_hash=0xAA31CCA7AFF6A6C5ull;
    // EF0's stride32 holds position, normal, color and three half UV pairs.
    std::vector<uint8_t> vertices;
    for(size_t offset=0;offset<c.guest_vertices.size();offset+=48)
        vertices.insert(vertices.end(),c.guest_vertices.begin()+offset,c.guest_vertices.begin()+offset+32);
    c.guest_vertices=std::move(vertices);
    const auto constant=[&](unsigned index,std::array<float,4> value) {
        c.pixel_constants[index]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    constant(1,{1,1,1,1});constant(2,{1,1,1,0});constant(177,{0,0,1,0});
    constant(243,{0,0,2,0});constant(255,{3,1,0,0});
    c.textures.resize(4,c.textures[0]);
    for(size_t slot=1;slot<c.textures.size();++slot)c.textures[slot].rgba={0,0,0,0};
    return c;
}
SceneEnvironmentCapture material_289a_cull_capture() {
    auto c=aa31_cull_capture();
    c.vertex_shader_hash=0x117ED964325D72C4ull;c.pixel_shader_hash=0x289AC59C92E69231ull;
    // 117E's stride44 adds a packed tangent and two UV pairs to EF0's layout.
    std::vector<uint8_t> vertices;
    for(size_t offset=0;offset<c.guest_vertices.size();offset+=32) {
        vertices.insert(vertices.end(),c.guest_vertices.begin()+offset,c.guest_vertices.begin()+offset+16);
        word(vertices,1023u);
        vertices.insert(vertices.end(),c.guest_vertices.begin()+offset+16,c.guest_vertices.begin()+offset+32);
        word(vertices,0x38003800);word(vertices,0x38003800);
    }
    c.guest_vertices=std::move(vertices);
    // Unit ambient and zero normal-XY scale leave only texture1's base color.
    c.textures[1]=c.textures[0];c.textures[0].rgba={0,0,0,0};
    return c;
}
DrawPacket gameplay_alpha_fixture(const std::filesystem::path& directory,bool layered,unsigned test) {
    const auto& recipe=gameplay_recipe(layered);
    auto packet=adapt_scene_environment_capture(gameplay_alpha_capture(layered,test),shader(directory,recipe.vertex_file),
        shader(directory,recipe.pixel_file));
    packet.initial_color.clear();packet.initial_depth.clear();
    packet.initial_clear=DrawPacket::AttachmentClear{alpha_clear,.75f,0};return packet;
}
// DD13's source applies the complete diffuse-plus-additive light to both
// layers. Overlay alpha, its red-channel mask, and vertex alpha set the weight;
// base alpha and its separate mask set output alpha independently.
constexpr std::array<std::array<uint8_t,4>,13> dd13_lighting_expected{{
    {80,24,48,192}, {16,16,72,192}, {48,20,60,192}, {48,20,60,192},
    {24,20,15,96}, {40,48,48,192}, {40,6,36,192}, {50,39,32,192},
    {40,6,36,192}, {80,24,48,48}, {112,28,36,192},
    {40,6,36,192}, {20,18,24,192},
}};
DrawPacket dd13_lighting_fixture(const std::filesystem::path& directory,unsigned test) {
    auto packet=gameplay_alpha_fixture(directory,true,3);
    packet.alpha_reference=0.f;
    const auto constant=[&](unsigned index,std::array<float,4> value) {
        packet.pixel_constants[index]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    constant(1,{1,1,1,1});constant(207,{.5f,.25f,.75f,0});
    packet.textures[0].rgba={32,64,96,192};
    packet.textures[1].rgba={255,29,37,255};
    packet.textures[2].rgba={160,96,64,255};
    packet.textures[3].rgba={255,41,53,255};
    switch(test) {
    case 0:break; // Full overlay, ambient polynomial only.
    case 1:packet.textures[2].rgba[3]=0;break;
    case 2:constant(1,{1,1,1,.5f});break;
    case 3:packet.textures[3].rgba[0]=128;break;
    case 4: {
        const uint32_t color=0x8040ff80u;
        for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride)
            std::memcpy(packet.vertices.data()+offset+16,&color,sizeof(color));
        break;
    }
    case 5:constant(207,{0,0,0,0});packet.textures[4].rgba={64,128,192,255};break;
    case 6:case 7:
        constant(177,{0,0,-1,0});packet.textures[5].rgba={128,64,192,255};
        if(test==6){constant(207,{0,0,0,0});constant(178,{.5f,.25f,.75f,0});}
        else {constant(207,{.125f,.25f,.125f,0});constant(178,{.25f,.125f,.25f,0});packet.textures[4].rgba={16,32,48,255};}
        break;
    case 8:constant(1,{.5f,.25f,.75f,1});break;
    case 9:packet.textures[1].rgba[0]=64;break;
    case 10:constant(1,{1,1,1,1.5f});break; // Source weight is not saturated.
    case 11:case 12: {
        constant(207,{0,0,0,0});constant(178,{.5f,.25f,.75f,0});
        constant(177,test==11?std::array<float,4>{-1,0,0,0}:std::array<float,4>{0,-1,0,0});
        auto& texture=packet.textures[5];texture.width=texture.height=2;texture.row_bytes=8;
        texture.min_filter=texture.mag_filter=TexturePacket::Filter::nearest;
        texture.rgba={255,0,0,255,128,64,192,255,64,192,128,255,0,0,255,255};
        // Distinct UV6, normal and world values expose adjacent-attribute reads.
        const std::array<float,8> values=test==11?
            std::array<float,8>{.75f,.25f,1,0,0,-2,-3,-4}:
            std::array<float,8>{.25f,.75f,0,1,0,-2,-3,-4};
        for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride)
            std::memcpy(packet.vertices.data()+offset+68,values.data(),sizeof(values));
        break;
    }
    default:throw Error(ErrorCode::invalid_input,"DD13 lighting case");
    }
    validate_packet(packet);return packet;
}
}
int main(int argc,char** argv) {try {
    const auto* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
    RenderSession session;unsigned failed=0;
    for(unsigned kind=0;kind<3;++kind)for(unsigned test=0;test<96;++test) {
        auto packet=fixture(argv[1],kind,test);const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"Reflection readback shape");
        unsigned wrong=0;
        for(unsigned sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=.5f;
            for(unsigned channel=0;channel<4;++channel)differs|=std::abs(int(image.sample_rgba[sample*4+channel])-expected[kind*96+test][channel])>1;
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<"Reflection kind="<<kind<<" case="<<test<<" wrong_samples="<<wrong<<" first_rgba=";
            for(unsigned k=0;k<4;++k)std::cerr<<unsigned(image.sample_rgba[k])<<',';std::cerr<<'\n';}
    }
    for(unsigned kind:{3u,4u}) {
        auto unlit=fixture(argv[1],kind,0);
        auto lit=unlit;
        lit.pixel_constants[180]=std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{4.f,3.f,2.f,0.f});
        const auto dark_image=session.render_pass(std::span(&unlit,1));session.retire_frame();
        const auto lit_image=session.render_pass(std::span(&lit,1));session.retire_frame();
        const auto repeat_image=session.render_pass(std::span(&lit,1));session.retire_frame();
        if(dark_image.sample_rgba.size()!=512 || lit_image.sample_rgba.size()!=512 ||
           dark_image.depth.size()!=128 || lit_image.depth.size()!=128 ||
           lit_image.sample_rgba!=repeat_image.sample_rgba || lit_image.depth!=repeat_image.depth)
            throw Error(ErrorCode::readback,"Two-light material repeat/readback shape");
        unsigned raised=0;
        for(size_t sample=0;sample<128;++sample) {
            if(dark_image.depth[sample]!=lit_image.depth[sample] ||
               dark_image.sample_rgba[sample*4+3]!=lit_image.sample_rgba[sample*4+3])
                throw Error(ErrorCode::readback,"Two-light material changed alpha/depth");
            for(size_t channel=0;channel<3;++channel)
                raised+=lit_image.sample_rgba[sample*4+channel]>dark_image.sample_rgba[sample*4+channel];
        }
        if(!raised)throw Error(ErrorCode::readback,"Two-light material had no visible contribution");
        std::cout<<(kind==3?"EFA6":"318B")<<" GPU secondary-light raised_channels="<<raised<<" repeat=exact\n";
    }
    for(const auto& [kind,cases]:std::array{
            std::pair{1u,std::span<const AlphaCase>(alpha_cases)},
            std::pair{0u,std::span<const AlphaCase>(c3c0_alpha_cases)},
            std::pair{2u,std::span<const AlphaCase>(reflected_883d_alpha_cases)}}) for(const auto& test:cases) {
        auto packet=alpha_fixture(argv[1],test,kind);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
            throw Error(ErrorCode::readback,"Reflection alpha readback shape");
        unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=(test.passes?.5f:.75f);
            for(size_t channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-test.rgba[channel])>(test.passes?1:0);
            wrong+=differs;
        }
        if(wrong) {
            ++failed;std::cerr<<(kind==0?"C3C0":kind==1?"3BE1":"883D")<<" alpha case="<<test.name<<" wrong_samples="<<wrong<<" first_rgba=";
            for(unsigned channel=0;channel<4;++channel)std::cerr<<unsigned(image.sample_rgba[channel])<<',';
            std::cerr<<" first_depth="<<image.depth[0]<<'\n';
        }
    }
    for(unsigned test=0;test<source_4485_cases.size();++test) {
        auto packet=source_4485_fixture(argv[1],test);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
            throw Error(ErrorCode::readback,"4485 source readback shape");
        unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=.5f;
            for(size_t channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-source_4485_cases[test].rgba[channel])>1;
            wrong+=differs;
        }
        if(wrong) {
            ++failed;std::cerr<<"4485 source case="<<source_4485_cases[test].name<<" wrong_samples="<<wrong<<" first_rgba=";
            for(unsigned channel=0;channel<4;++channel)std::cerr<<unsigned(image.sample_rgba[channel])<<',';
            std::cerr<<" first_depth="<<image.depth[0]<<'\n';
        }
    }
    for(unsigned test=0;test<source_31d5_cases.size();++test) {
        auto packet=source_31d5_fixture(argv[1],test);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
            throw Error(ErrorCode::readback,"31D5 source readback shape");
        const auto& expected_case=source_31d5_cases[test];unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=(expected_case.passes?.5f:.75f);
            for(size_t channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-expected_case.rgba[channel])>(expected_case.passes?1:0);
            wrong+=differs;
        }
        if(wrong) {
            ++failed;std::cerr<<"31D5 source case="<<expected_case.name<<" wrong_samples="<<wrong<<" first_rgba=";
            for(unsigned channel=0;channel<4;++channel)std::cerr<<unsigned(image.sample_rgba[channel])<<',';
            std::cerr<<" first_depth="<<image.depth[0]<<'\n';
        }
    }
    for(unsigned test=0;test<source_4f43_cases.size();++test) {
        auto packet=source_4f43_fixture(argv[1],test);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
            throw Error(ErrorCode::readback,"4F43 source readback shape");
        unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=.5f;
            for(size_t channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-source_4f43_cases[test].rgba[channel])>1;
            wrong+=differs;
        }
        if(wrong) {
            ++failed;std::cerr<<"4F43 source case="<<source_4f43_cases[test].name<<" wrong_samples="<<wrong<<" first_rgba=";
            for(unsigned channel=0;channel<4;++channel)std::cerr<<unsigned(image.sample_rgba[channel])<<',';
            std::cerr<<" first_depth="<<image.depth[0]<<'\n';
        }
    }
    for(unsigned test=0;test<source_7b90_height_expected.size();++test) {
        auto packet=source_7b90_height_fixture(argv[1],test);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
            throw Error(ErrorCode::readback,"7B90 height readback shape");
        unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=.5f;
            for(size_t channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-source_7b90_height_expected[test][channel])>1;
            wrong+=differs;
        }
        if(wrong) {
            ++failed;std::cerr<<"7B90 height case="<<test<<" wrong_samples="<<wrong<<" first_rgba=";
            for(unsigned channel=0;channel<4;++channel)std::cerr<<unsigned(image.sample_rgba[channel])<<',';
            std::cerr<<" first_depth="<<image.depth[0]<<'\n';
        }
    }
    for(unsigned test=0;test<source_6f1d_cases.size();++test) {
        auto packet=source_6f1d_fixture(argv[1],test);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
            throw Error(ErrorCode::readback,"6F1D source readback shape");
        unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=.5f;
            for(size_t channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-source_6f1d_cases[test].rgba[channel])>1;
            wrong+=differs;
        }
        if(wrong) {
            ++failed;std::cerr<<"6F1D source case="<<source_6f1d_cases[test].name<<" wrong_samples="<<wrong<<" first_rgba=";
            for(unsigned channel=0;channel<4;++channel)std::cerr<<unsigned(image.sample_rgba[channel])<<',';
            std::cerr<<" first_depth="<<image.depth[0]<<'\n';
        }
    }
    for(unsigned test=0;test<source_103e_cases.size();++test) {
        auto packet=source_103e_fixture(argv[1],test);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
            throw Error(ErrorCode::readback,"103E source readback shape");
        const auto& expected_case=source_103e_cases[test];unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=(expected_case.passes?.5f:.75f);
            for(size_t channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-expected_case.rgba[channel])>(expected_case.passes?1:0);
            wrong+=differs;
        }
        if(wrong) {
            ++failed;std::cerr<<"103E source case="<<expected_case.name<<" wrong_samples="<<wrong<<" first_rgba=";
            for(unsigned channel=0;channel<4;++channel)std::cerr<<unsigned(image.sample_rgba[channel])<<',';
            std::cerr<<" first_depth="<<image.depth[0]<<'\n';
        }
    }
    // The original quad extends beyond every XY clip plane. Both signs of
    // the guest half-pixel tail must still cover all samples in the viewport.
    for(int offset:{-1,1}) {
        auto packet=source_103e_fixture(argv[1],0,offset);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
            throw Error(ErrorCode::readback,"NDC boundary readback shape");
        unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=.5f;
            for(unsigned channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-source_103e_cases[0].rgba[channel])>1;
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<"NDC boundary case="<<offset<<" wrong_samples="<<wrong<<'\n';}
    }
    for(unsigned edge=0;edge<2;++edge) {
        auto packet=source_103e_centroid_fixture(argv[1],edge!=0);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
            throw Error(ErrorCode::readback,"103E centroid readback shape");
        // s0=(.75,.75), s1=(.25,.25). At the covered sample the horizontal
        // weights are 1/3 or 2/3. Unit lighting and base=(64,128,192,64)
        // produce these independently computed RGBA values.
        const std::array<uint8_t,4> expected_color=edge?std::array<uint8_t,4>{21,128,128,64}:
            std::array<uint8_t,4>{43,128,64,64};
        const unsigned covered=edge?0u:1u;unsigned wrong=0;
        for(unsigned sample=0;sample<2;++sample) {
            const size_t index=(4*8)*2+sample;
            const auto& rgba=sample==covered?expected_color:alpha_clear;
            bool differs=image.depth[index]!=(sample==covered?.5f:.75f);
            for(unsigned channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[index*4+channel])-rgba[channel])>(sample==covered?1:0);
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<"103E centroid case="<<(edge?"right-edge":"left-edge")
            <<" wrong_samples="<<wrong<<'\n';}
    }
    for(unsigned kind=0;kind<std::size(centroid_names);++kind)for(unsigned edge=0;edge<2;++edge) {
        if(kind==3)for(unsigned cascade=0;cascade<2;++cascade) {
            auto shadow=centroid_shadow_fixture(argv[1],cascade);session.render_pass(std::span(&shadow,1));
        }
        auto packet=material_centroid_fixture(argv[1],kind,edge!=0);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
            throw Error(ErrorCode::readback,"Material centroid readback shape");
        // The covered sample is 1/3 or 2/3 across the cyan-to-yellow strip.
        const std::array<uint8_t,4> expected_color=edge?std::array<uint8_t,4>{21,128,128,128}:
            std::array<uint8_t,4>{43,128,64,128};
        const unsigned covered=edge?0u:1u;unsigned wrong=0;
        for(unsigned sample=0;sample<2;++sample) {
            const size_t index=(4*8)*2+sample;
            const auto& rgba=sample==covered?expected_color:alpha_clear;
            bool differs=image.depth[index]!=(sample==covered?.5f:.75f);
            for(unsigned channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[index*4+channel])-rgba[channel])>(sample==covered?1:0);
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<centroid_names[kind]<<" centroid case="<<(edge?"right-edge":"left-edge")
            <<" wrong_samples="<<wrong<<" covered_rgba=";
            for(unsigned channel=0;channel<4;++channel)std::cerr<<unsigned(image.sample_rgba[((4*8)*2+covered)*4+channel])<<',';
            std::cerr<<'\n';}
    }
    for(bool layered:{false,true})for(unsigned test=0;test<5;++test) {
        auto packet=gameplay_alpha_fixture(argv[1],layered,test);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"Gameplay alpha shape");
        const bool passes=test>=3;
        const auto rgba=passes?std::array<uint8_t,4>{128,64,32,uint8_t(test==3?192:64)}:alpha_clear;
        unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=(passes?.5f:.75f);
            for(unsigned channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-rgba[channel])>(passes?1:0);
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<(layered?"DD13":"B6CE")<<" alpha boundary case="<<test<<" wrong_samples="<<wrong<<'\n';}
    }
    for(unsigned test=0;test<dd13_lighting_expected.size();++test) {
        auto packet=dd13_lighting_fixture(argv[1],test);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"DD13 lighting shape");
        unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=.5f;
            for(unsigned channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-dd13_lighting_expected[test][channel])>1;
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<"DD13 lighting case="<<test<<" wrong_samples="<<wrong<<'\n';}
    }
    for(unsigned test=0;test<source_83ed_cases.size();++test) {
        for(unsigned cascade=0;cascade<2;++cascade) {
            const auto& c=source_83ed_cases[test];
            auto shadow=centroid_shadow_fixture(argv[1],cascade,cascade?c.outer_depth:c.inner_depth);
            session.render_pass(std::span(&shadow,1));
        }
        auto packet=source_83ed_fixture(argv[1],test);
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"83ED cascade shape");
        unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=.5f || image.sample_rgba[sample*4+3]!=255;
            for(unsigned channel=0;channel<3;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-source_83ed_cases[test].expected)>1;
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<"83ED cascade case="<<test<<" wrong_samples="<<wrong
            <<" first_rgba="<<unsigned(image.sample_rgba[0])<<','<<unsigned(image.sample_rgba[1])<<','
            <<unsigned(image.sample_rgba[2])<<','<<unsigned(image.sample_rgba[3])<<'\n';}
    }
    for(unsigned family=0;family<4;++family)for(float x_scale:{1.f,-1.f})for(unsigned bits=0;bits<8;++bits) {
        auto capture=family==3?material_289a_cull_capture():family==2?aa31_cull_capture():gameplay_alpha_capture(family==1,3);
        const auto baseline_capture=capture;capture.ndc_scale[0]=x_scale;
        capture.raster_control=0x218000|bits;
        const auto& recipe=title_scene_shader_recipe(capture.vertex_shader_hash,capture.pixel_shader_hash);
        auto candidate=prepare_scene_environment_capture(std::move(capture),shader(argv[1],recipe.vertex_file),
            shader(argv[1],recipe.pixel_file));
        auto packet=candidate?std::move(*candidate):adapt_scene_environment_capture(baseline_capture,
            shader(argv[1],recipe.vertex_file),shader(argv[1],recipe.pixel_file));
        if(!candidate)packet.indices={0,0,0}; // Clear-only bootstrap for a qualified no-op.
        packet.initial_color.clear();packet.initial_depth.clear();
        packet.initial_clear=DrawPacket::AttachmentClear{alpha_clear,.75f,0};
        const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"Gameplay cull shape");
        const bool passes=(bits&((bits&4u)?2u:1u))==0;
        const auto rgba=passes?std::array<uint8_t,4>{128,64,32,192}:alpha_clear;
        unsigned wrong=0;
        for(size_t sample=0;sample<128;++sample) {
            bool differs=image.depth[sample]!=(passes?.5f:.75f);
            for(unsigned channel=0;channel<4;++channel)
                differs|=std::abs(int(image.sample_rgba[sample*4+channel])-rgba[channel])>(passes?1:0);
            wrong+=differs;
        }
        if(wrong){++failed;std::cerr<<(family==3?"289A":family==2?"AA31":family==1?"DD13":"B6CE")<<" cull bits="<<bits<<" x_scale="<<x_scale<<" wrong_samples="<<wrong<<'\n';}
    }
    std::cout<<"Reflection GPU cases="<<std::size(expected)<<" alpha_cases="<<alpha_cases.size()+c3c0_alpha_cases.size()+reflected_883d_alpha_cases.size()
        <<" source_4485_cases="<<source_4485_cases.size()<<" source_31d5_cases="<<source_31d5_cases.size()
        <<" source_4f43_cases="<<source_4f43_cases.size()<<" source_7b90_height_cases="<<source_7b90_height_expected.size()
        <<" source_6f1d_cases="<<source_6f1d_cases.size()<<" source_83ed_cases="<<source_83ed_cases.size()
        <<" source_103e_cases="<<source_103e_cases.size()<<" source_103e_centroid_cases=2 material_centroid_cases=10 ndc_boundary_cases=2 gameplay_alpha_cases=10 dd13_lighting_cases="<<dd13_lighting_expected.size()<<" gameplay_cull_cases=64 failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
