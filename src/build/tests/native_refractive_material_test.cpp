#include "native_renderer/renderer.h"
#include "native_renderer/scene_color_capture_adapter.h"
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
using V3=std::array<float,3>;
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Refractive shader size");
    ShaderArtifact value;value.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(value.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Refractive shader read");return value;
}
void word(std::vector<uint8_t>& bytes,uint32_t value) {for(int shift=24;shift>=0;shift-=8)bytes.push_back(uint8_t(value>>shift));}
V3 normalized(V3 value) {const float length=std::sqrt(value[0]*value[0]+value[1]*value[1]+value[2]*value[2]);for(auto& x:value)x/=length;return value;}
std::array<uint8_t,4> source_expected(unsigned normal_byte,bool cube,unsigned loops) {
    const float sample=float(normal_byte)/255.f*2.f-1.f;
    const float square=2.f*sample*sample,inv=1.f/std::sqrt(std::abs(square));
    const float nz=std::sqrt(std::abs(1.f-square))*inv+1.f;
    // With equal X/Y samples in both maps, the owner's channel permutations
    // collapse to this basis-independent local normal. The authored vertex
    // basis maps local (x,y,z) to world (y,x,z).
    auto normal=normalized(V3{sample*inv,sample*inv,nz});std::swap(normal[0],normal[1]);
    const float facing=normal[2],fresnel=1.f-.2f*std::pow(std::abs(facing),5.f);
    const float specular=std::pow(std::clamp(facing,0.f,1.f),4.f);
    V3 highlight{};
    if(loops>0)for(unsigned i=0;i<3;++i)highlight[i]+=(V3{.4f,.3f,.2f})[i]*specular;
    if(loops>1)for(unsigned i=0;i<3;++i)highlight[i]+=(V3{.2f,.35f,.5f})[i]*specular;
    const V3 low{.1f,.2f,.3f},high{.6f,.5f,.4f},spec_scale{.3f,.25f,.2f};
    const V3 environment=cube?V3{64.f/255.f,128.f/255.f,192.f/255.f}:V3{};
    std::array<uint8_t,4> result{};
    for(unsigned i=0;i<3;++i) {
        const float surface=low[i]+(high[i]-low[i])*std::clamp(facing,0.f,1.f)+highlight[i]*spec_scale[i];
        result[i]=uint8_t(std::lround(std::clamp(surface+(environment[i]-surface)*.5f,0.f,1.f)*255.f));
    }
    result[3]=uint8_t(std::lround(std::clamp(.8f*fresnel,0.f,1.f)*255.f));return result;
}
DrawPacket fixture(const std::filesystem::path& dir,unsigned test) {
    const unsigned normal_byte=(test&1)?153:128,loops=(test&2)?2:0;const bool cube=(test&4)!=0;
    SceneEnvironmentCapture c;c.frame=1;c.order=test+1;c.vertex_shader_hash=0x7868734BBC76C399ull;c.pixel_shader_hash=0xC68C9E4EC1B2B76Cull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.mode_control=4;c.color_control=0x87000004;c.blend_control=0x10001;
    c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    const float positions[4][3]={{-1,-1,.5f},{1,-1,.5f},{-1,1,.5f},{1,1,.5f}};
    for(const auto& position:positions) {
        for(float value:position)word(c.guest_vertices,std::bit_cast<uint32_t>(value));
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,1023);word(c.guest_vertices,0xffffffffu);
        word(c.guest_vertices,0);word(c.guest_vertices,0);
    }
    const auto constant=[&](unsigned row,std::array<float,4> value){c.pixel_constants[row]=std::bit_cast<std::array<uint32_t,4>>(value);};
    constant(0,{4,0,0,0});constant(1,{.8f,0,0,0});constant(2,{.1f,.2f,.3f,0});constant(3,{.6f,.5f,.4f,0});
    constant(4,{.3f,.25f,.2f,0});constant(5,{1,0,0,0});constant(7,{0,0,0,0});constant(10,{.5f,0,0,0});
    constant(11,{.2f,0,0,0});constant(12,{5,0,0,0});constant(13,{.75f,0,0,0});
    constant(177,{0,0,-1,0});constant(178,{.4f,.3f,.2f,0});constant(179,{0,0,-1,0});constant(180,{.2f,.35f,.5f,0});
    constant(181,{0,0,-1,0});constant(182,{.7f,.1f,.3f,0});constant(243,{0,0,5,0});
    constant(254,{1,0,0,0});constant(255,{2,0,1.5f,-1});
    for(unsigned slot=0;slot<4;++slot) {
        TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
        texture.min_filter=texture.mag_filter=TexturePacket::Filter::nearest;
        texture.address_u=texture.address_v=TexturePacket::Address::clamp;
        if(slot<2)texture.rgba={uint8_t(normal_byte),uint8_t(normal_byte),0,255};
        else if(slot==2)texture.rgba={127,63,191,255};
        else if(cube){texture.dimension=TexturePacket::Dimension::cube;for(unsigned face=0;face<6;++face)texture.rgba.insert(texture.rgba.end(),{64,128,192,255});}
        else texture.rgba={17,33,49,255};
        c.textures.push_back(std::move(texture));
    }
    c.shader_controls.emplace();(*c.shader_controls)[39]=loops;
    auto packet=adapt_scene_environment_capture(std::move(c),shader(dir,"scene_material_7868.vert.spv"),shader(dir,"scene_material_c68c.frag.spv"));
    const float zero=0;
    for(size_t start=0;start<packet.vertices.size();start+=packet.stride)
        for(unsigned offset:{84u,100u,116u})std::memcpy(packet.vertices.data()+start+offset+12,&zero,4);
    packet.initial_color.clear();packet.initial_depth.clear();packet.initial_clear=DrawPacket::AttachmentClear{};return packet;
}
}
int main(int argc,char** argv) {try {
    const auto* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
    RenderSession session;unsigned failed=0;
    for(unsigned test=0;test<8;++test) {
        auto packet=fixture(argv[1],test);const auto image=session.render_pass(std::span(&packet,1));session.retire_frame();
        if(image.sample_rgba.size()!=512 || image.depth.size()!=128)throw Error(ErrorCode::readback,"Refractive readback shape");
        const auto expected=source_expected((test&1)?153:128,(test&4)!=0,(test&2)?2:0);unsigned wrong=0;
        for(unsigned sample=0;sample<128;++sample) {bool differs=image.depth[sample]!=.5f;
            for(unsigned channel=0;channel<4;++channel)differs|=std::abs(int(image.sample_rgba[sample*4+channel])-expected[channel])>2;wrong+=differs;}
        if(wrong){++failed;std::cerr<<"Refractive case="<<test<<" wrong_samples="<<wrong<<" expected=";
            for(auto value:expected)std::cerr<<unsigned(value)<<',';std::cerr<<" actual=";for(unsigned i=0;i<4;++i)std::cerr<<unsigned(image.sample_rgba[i])<<',';
            std::cerr<<" depth="<<image.depth[0]<<'\n';}
    }
    std::cout<<"Refractive GPU cases=8 failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
