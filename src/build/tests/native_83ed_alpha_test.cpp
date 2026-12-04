#include "native_renderer/renderer.h"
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
constexpr uint64_t vertex_hash=0x0A56446023493031ull,pixel_hash=0x83EDDE918C18FD73ull;
constexpr std::array<uint8_t,4> background{31,79,151,173};
struct AlphaCase {float alpha,reference;bool greater_accepts;};
const std::array<AlphaCase,11> alpha_cases{{
    {0,0,false},{.25f,0,true},{1,0,true},
    {.25f,.5f,false},{.5f,.5f,false},{.75f,.5f,true},
    {.75f,1,false},{1,1,false},
    {.5f,std::nextafter(.5f,0.f),true},
    {.5f,std::nextafter(.5f,1.f),false},
    {1.f/1024,0,true}
}};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"83ED alpha shader size");
    ShaderArtifact result;result.spirv.edit().resize(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(result.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"83ED alpha shader read");return result;
}
DrawPacket shadow(const std::filesystem::path& dir,unsigned cascade) {
    const unsigned size=cascade?2:4;
    DrawPacket p;p.abi=DrawPacket::Abi::scene_depth_v1;p.frame_id=1;p.draw_id=cascade+1;p.resource_generation=1;
    p.width=p.height=size;p.samples=1;p.stride=28;p.viewport={0,0,float(size),float(size),0,1};
    p.scissor={0,0,int(size),int(size)};p.initial_clear=DrawPacket::AttachmentClear{};
    p.depth_test=p.depth_write=true;p.color_write_mask=0;
    p.vertex_shader=shader(dir,"scene_depth.vert.spv");p.pixel_shader=shader(dir,"scene_depth.frag.spv");
    std::array<std::array<float,7>,4> vertices{};
    for(unsigned i=0;i<4;++i)vertices[i]={i&1?1.f:-1.f,i&2?1.f:-1.f,1,0,0,0,0};
    p.vertices.resize(sizeof(vertices));std::memcpy(p.vertices.data(),vertices.data(),sizeof(vertices));
    p.indices={0,1,2,2,1,3};return p;
}
DrawPacket fixture(const std::filesystem::path& dir,const AlphaCase& test,
    bool enabled,bool blend,bool depth_write,bool occluded=false) {
    DrawPacket p;p.abi=DrawPacket::Abi::scene_material_v1;p.frame_id=1;p.draw_id=3;p.resource_generation=1;
    p.width=p.height=8;p.samples=2;p.stride=148;p.viewport={0,0,8,8,0,1};p.scissor={0,0,8,8};
    p.initial_clear=DrawPacket::AttachmentClear{background,occluded?.25f:.75f,0};
    p.depth_test=true;p.depth_write=depth_write;p.depth_compare=DrawPacket::Compare::less_equal;
    p.alpha_test=enabled;p.alpha_compare=DrawPacket::Compare::greater;p.alpha_reference=test.reference;
    p.blend=blend;p.color_blend=p.alpha_blend={DrawPacket::BlendFactor::source_alpha,
        DrawPacket::BlendFactor::inverse_source_alpha,DrawPacket::BlendOperation::add};
    p.vertex_shader=shader(dir,"scene_material_a564.vert.spv");p.vertex_shader.source_hash=vertex_hash;
    p.pixel_shader=shader(dir,"scene_material_83ed.frag.spv");p.pixel_shader.source_hash=pixel_hash;
    for(const auto& xy:std::array<std::array<float,2>,4>{{{-1,-1},{1,-1},{-1,1},{1,1}}}) {
        std::array<float,37> v{};v[0]=xy[0];v[1]=xy[1];v[2]=.5f;v[3]=1;
        v[4]=std::bit_cast<float>(0xffffffffu);
        std::fill(v.begin()+5,v.begin()+21,.5f);
        v[21]=v[26]=v[31]=1;v[36]=.4f;
        const auto offset=p.vertices.size();p.vertices.resize(offset+sizeof(v));
        std::memcpy(p.vertices.data()+offset,v.data(),sizeof(v));
    }
    p.indices={0,1,2,2,1,3};p.vertex_constants.resize(256);p.pixel_constants.resize(256);
    const auto constant=[&](unsigned row,std::array<float,4> value) {
        p.pixel_constants[row]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    // White diffuse and fully visible half-strength sunlight give RGB .5.
    // The source output alpha is material c1.w times diffuse alpha (one),
    // independent of this lighting. Varying the material factor also detects
    // an incorrect comparison of the texture's alpha before multiplication.
    constant(1,{1,1,1,test.alpha});constant(3,{1,0,0,0});constant(142,{0,1,0,0});
    constant(143,{4,2,.25f,.5f});constant(177,{0,0,-1,0});constant(178,{.5f,.5f,.5f,0});
    constant(243,{0,0,1,0});constant(254,{-.5f,6,2,2.5f});constant(255,{3,1,0,-1});
    for(unsigned slot=0;slot<8;++slot) {
        TexturePacket texture;texture.width=texture.height=4;texture.row_bytes=8;
        texture.min_filter=texture.mag_filter=TexturePacket::Filter::nearest;
        if(slot==0) {
            texture.format=TexturePacket::Format::bc5_unorm;texture.row_bytes=16;
            texture.rgba.assign(16,0);texture.rgba[0]=texture.rgba[1]=texture.rgba[8]=texture.rgba[9]=128;
        } else if(slot<6) {
            texture.format=TexturePacket::Format::bc1_rgba;
            // Literal opaque-white endpoint zero, selected by every texel.
            texture.rgba={255,255,255,255,0,0,0,0};
        } else {
            texture.width=texture.height=1;texture.row_bytes=4;
            texture.format=TexturePacket::Format::d24fs8_bits;texture.rgba.resize(4);
        }
        p.textures.push_back(std::move(texture));
    }
    return p;
}
void preflight(const DrawPacket& p) {
    validate_packet(p);
    if(p.abi!=DrawPacket::Abi::scene_material_v1 || p.vertex_shader.source_hash!=vertex_hash ||
       p.pixel_shader.source_hash!=pixel_hash || p.samples!=2 || p.stride!=148 || p.textures.size()!=8 ||
       p.vertex_constants.size()!=256 || p.pixel_constants.size()!=256 || !p.depth_test ||
       p.depth_compare!=DrawPacket::Compare::less_equal || !p.initial_clear)
        throw Error(ErrorCode::invalid_input,"83ED alpha fixture shape preflight");
    // Mirror only the backend admission boundary before opening Vulkan.
    // This preflight is not a substitute for production GPU admission.
    if(p.alpha_test && p.alpha_compare!=DrawPacket::Compare::greater)
        throw Error(ErrorCode::unsupported,"83ED alpha fixture requires admitted GREATER comparison");
    for(unsigned slot=0;slot<p.textures.size();++slot) {
        const auto format=slot>=6?TexturePacket::Format::d24fs8_bits:
            slot==0?TexturePacket::Format::bc5_unorm:TexturePacket::Format::bc1_rgba;
        if(p.textures[slot].format!=format || p.textures[slot].dimension!=TexturePacket::Dimension::image_2d)
            throw Error(ErrorCode::unsupported,"83ED alpha fixture format preflight");
    }
}
struct Case {unsigned source;bool enabled,blend,depth_write,occluded;DrawPacket packet;};
unsigned differences(const Image& image,const Case& test) {
    if(image.width!=8 || image.height!=8 || image.samples!=2 ||
       image.sample_rgba.size()!=512 || image.depth.size()!=128)
        throw Error(ErrorCode::readback,"83ED alpha readback shape");
    const auto& source=alpha_cases.at(test.source);
    const bool drawn=(!test.enabled || source.greater_accepts) && !test.occluded;
    const float initial_depth=test.occluded?.25f:.75f;
    const float expected_depth=drawn && test.depth_write?.5f:initial_depth;
    std::array<int,4> expected{};
    for(unsigned channel=0;channel<4;++channel) {
        const double incoming=channel==3?source.alpha:.5,old=background[channel]/255.0;
        const double result=drawn?(test.blend?incoming*source.alpha+old*(1-source.alpha):incoming):old;
        expected[channel]=std::lround(result*255);
    }
    unsigned wrong=0;
    for(unsigned sample=0;sample<128;++sample) {
        bool differs=image.depth[sample]!=expected_depth;
        for(unsigned channel=0;channel<4;++channel)
            differs|=std::abs(int(image.sample_rgba[sample*4+channel])-expected[channel])>1;
        wrong+=differs;
    }
    return wrong;
}
}
int main(int argc,char** argv) {try {
    const bool cpu_only=argc==3 && std::string_view(argv[1])=="--preflight";
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!cpu_only && (!enabled || std::string_view(enabled)!="1"))return 77;
    if((cpu_only?3:2)!=argc)throw Error(ErrorCode::invalid_input,"Expected [--preflight] shader directory");
    const std::filesystem::path dir=argv[cpu_only?2:1];std::vector<Case> tests;
    const auto prepare=[&](unsigned source,bool alpha,bool blend,bool write,bool occluded=false) {
        auto p=fixture(dir,alpha_cases.at(source),alpha,blend,write,occluded);preflight(p);
        tests.push_back({source,alpha,blend,write,occluded,std::move(p)});
    };
    // Literal accept/reject rows cover equality, endpoint references and
    // adjacent float references. The tiny accepted alpha rounds to zero in
    // RGBA8, so depth proves that the test precedes output quantization.
    for(unsigned source=0;source<alpha_cases.size();++source)for(bool alpha:{false,true})
        for(bool blend:{false,true})for(bool write:{false,true})prepare(source,alpha,blend,write);
    for(bool blend:{false,true})for(bool write:{false,true})prepare(5,true,blend,write,true);
    for(unsigned cascade=0;cascade<2;++cascade)validate_packet(shadow(dir,cascade));
    unsigned unsupported_rejected=0;
    for(auto compare:{DrawPacket::Compare::always,DrawPacket::Compare::less,DrawPacket::Compare::less_equal}) {
        auto wrong=tests.front().packet;wrong.alpha_test=false;wrong.alpha_compare=compare;preflight(wrong);
        wrong.alpha_test=true;bool rejected=false;
        try{preflight(wrong);}catch(const Error& e){rejected=e.code==ErrorCode::unsupported;}
        if(!rejected)throw Error(ErrorCode::invalid_input,"83ED alpha preflight admitted unsupported comparison");
        ++unsupported_rejected;
    }
    auto wrong_format=tests.front().packet;TexturePacket rgba;
    rgba.width=rgba.height=1;rgba.row_bytes=4;rgba.rgba={255,255,255,255};
    wrong_format.textures[0]=std::move(rgba);bool format_rejected=false;
    try{preflight(wrong_format);}catch(const Error& e){format_rejected=e.code==ErrorCode::unsupported;}
    if(!format_rejected)throw Error(ErrorCode::invalid_input,"83ED alpha preflight admitted RGBA8 normal map");
    if(cpu_only) {
        std::cout<<"83ED alpha preflight cases="<<tests.size()<<" shadows=2 unsupported_rejected="<<unsupported_rejected
            <<" rgba8_rejected=true real_vulkan=false\n";return 0;
    }
    RenderSession session;unsigned failed=0,zero_alpha_depth_rejects=0;
    for(const auto& test:tests) {
        for(unsigned cascade=0;cascade<2;++cascade) {
            auto p=shadow(dir,cascade);session.render_pass(std::span(&p,1));
        }
        const auto image=session.render_pass(std::span(&test.packet,1));session.retire_frame();
        if(const auto wrong=differences(image,test)) {
            ++failed;std::cerr<<"83ED alpha source="<<test.source<<" enabled="<<test.enabled<<" blend="<<test.blend
                <<" depth_write="<<test.depth_write<<" occluded="<<test.occluded<<" wrong_samples="<<wrong<<" rgba=";
            for(unsigned channel=0;channel<4;++channel)std::cerr<<(channel?",":"")<<unsigned(image.sample_rgba[channel]);
            std::cerr<<" depth="<<image.depth.front()<<'\n';
        }
        if(test.source==0 && test.enabled && test.depth_write)++zero_alpha_depth_rejects;
    }
    std::cout<<"83ED alpha GPU cases="<<tests.size()<<" zero_alpha_depth_rejects="<<zero_alpha_depth_rejects
        <<" failed="<<failed<<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
