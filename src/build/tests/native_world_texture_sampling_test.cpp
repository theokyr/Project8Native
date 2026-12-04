#include "native_renderer/renderer.h"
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
constexpr std::array<uint8_t,4> background{31,79,151,173};
// Authored neighboring texels have independent colors and alpha outcomes.
// Expected texel identities below are explicit; the oracle does not implement
// the fragment shader's coordinate adjustment or a CPU texture sampler.
constexpr std::array<std::array<uint8_t,4>,4> texels{{
    {17,31,47,0}, {61,89,113,255},
    {127,151,173,255}, {191,211,229,64}
}};
struct Case {
    const char* name;
    float texel_u,texel_v;
    unsigned expected_x,expected_y;
    bool alpha_test;
    float alpha_reference;
    bool drawn;
};
constexpr float near_boundary=1.f-1.f/1024.f;
constexpr float before_boundary=1.f-2.f/1024.f;
constexpr std::array<Case,12> cases{{
    {"u crosses",near_boundary,1.5f,1,1,false,0,true},
    {"v crosses",1.5f,near_boundary,1,1,false,0,true},
    {"both cross",near_boundary,near_boundary,1,1,false,0,true},
    {"u stays before",before_boundary,1.5f,0,1,false,0,true},
    {"v stays before",1.5f,before_boundary,1,0,false,0,true},
    {"both stay before",before_boundary,before_boundary,0,0,false,0,true},
    {"u boundary equality",1.f,1.5f,1,1,false,0,true},
    {"v boundary equality",1.5f,1.f,1,1,false,0,true},
    {"away from boundaries",.5f,.5f,0,0,false,0,true},
    {"crossing rejects alpha",near_boundary,1.5f,1,1,true,.5f,false},
    {"crossing accepts alpha",near_boundary,.5f,1,0,true,.5f,true},
    {"alpha equality rejects",1.5f,.5f,1,0,true,1.f,false}
}};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name,uint64_t source_hash) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);
    const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"World sampling shader size");
    ShaderArtifact result;result.source_hash=source_hash;result.spirv.edit().resize(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(result.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"World sampling shader read");
    return result;
}
DrawPacket packet(const ShaderArtifact& vertex_shader,const ShaderArtifact& pixel_shader,
                  unsigned width,unsigned height,const Case& test,unsigned order) {
    // Float UVs retain sub-half-precision boundary probes while exercising the
    // production world vertex/fragment path and renderer pipeline selection.
    struct Vertex {std::array<float,4> position;uint32_t color;float u,v;};
    static_assert(sizeof(Vertex)==28);
    std::array<Vertex,4> vertices{};
    for(unsigned i=0;i<vertices.size();++i)
        vertices[i]={{i&1?1.f:-1.f,i&2?1.f:-1.f,.5f,1.f},0xffffffffu,
                     test.texel_u/float(width),test.texel_v/float(height)};
    DrawPacket p;p.abi=DrawPacket::Abi::scene_textured_v1;
    p.frame_id=p.resource_generation=1;p.draw_id=order;
    p.vertex_shader=vertex_shader;p.pixel_shader=pixel_shader;
    p.stride=sizeof(Vertex);p.vertices.resize(sizeof(vertices));
    std::memcpy(p.vertices.data(),vertices.data(),sizeof(vertices));p.indices={0,1,2,2,1,3};
    p.pixel_constants.push_back(std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{1,1,1,1}));
    p.width=p.height=8;p.samples=2;p.viewport={0,0,8,8,0,1};p.scissor={0,0,8,8};
    p.initial_clear=DrawPacket::AttachmentClear{background,.75f,0};
    p.depth_test=p.depth_write=true;p.depth_compare=DrawPacket::Compare::less_equal;
    p.alpha_test=test.alpha_test;
    p.alpha_compare=test.alpha_test?DrawPacket::Compare::greater:DrawPacket::Compare::always;
    p.alpha_reference=test.alpha_reference;
    TexturePacket texture;texture.width=width;texture.height=height;texture.row_bytes=width*4;
    texture.min_filter=texture.mag_filter=TexturePacket::Filter::nearest;
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto rgba=x<2 && y<2?texels[y*2+x]:std::array<uint8_t,4>{233,7,197,255};
        texture.rgba.insert(texture.rgba.end(),rgba.begin(),rgba.end());
    }
    p.textures.push_back(std::move(texture));return p;
}
unsigned differences(const Image& image,const Case& test) {
    constexpr unsigned samples=8*8*2;
    if(image.sample_rgba.size()!=samples*4 || image.depth.size()!=samples)
        throw Error(ErrorCode::readback,"World sampling readback shape");
    const auto expected=test.drawn?texels[test.expected_y*2+test.expected_x]:background;
    unsigned wrong=0;
    for(unsigned sample=0;sample<samples;++sample) {
        bool different=image.depth[sample]!=(test.drawn?.5f:.75f);
        for(unsigned c=0;c<4;++c)
            different|=std::abs(int(image.sample_rgba[sample*4+c])-int(expected[c]))>1;
        wrong+=different;
    }
    return wrong;
}
}
int main(int argc,char** argv) {try {
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
    const auto vertex=shader(argv[1],"scene_textured.vert.spv",0xDE49B6743186CEB8ull);
    const auto pixel=shader(argv[1],"scene_world_textured.frag.spv",0x15941A9C1062510Full);
    RenderSession session;unsigned count=0,failed=0;
    // Reversing unequal dimensions detects swapping the divisor, using one
    // dimension for both axes, or omitting normalization. All UVs are constant
    // across the quad, so implicit derivatives and mip selection stay inert.
    for(const auto dimensions:{std::array<unsigned,2>{4,16},std::array<unsigned,2>{16,4}})
        for(const auto& test:cases) {
            auto p=packet(vertex,pixel,dimensions[0],dimensions[1],test,++count);
            const auto image=session.render_pass(std::span(&p,1));session.retire_frame();
            const auto wrong=differences(image,test);
            if(wrong) {
                ++failed;
                std::cerr<<"World sampling "<<test.name<<" texture="<<dimensions[0]<<'x'<<dimensions[1]
                         <<" wrong="<<wrong<<" first_rgba=";
                for(unsigned c=0;c<4;++c)std::cerr<<(c?",":"")<<unsigned(image.sample_rgba[c]);
                std::cerr<<" first_depth="<<image.depth[0]<<'\n';
            }
        }
    std::cout<<"world texture sampling GPU cases="<<count<<" samples="<<count*128
             <<" failed="<<failed<<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
