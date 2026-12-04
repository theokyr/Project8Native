#include "native_renderer/renderer.h"
#include "native_renderer/scene_color_capture_adapter.h"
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
constexpr std::array<uint8_t,4> clear{13,29,47,173};
void word(std::vector<uint8_t>& bytes,uint32_t value) {
    bytes.insert(bytes.end(),{uint8_t(value>>24),uint8_t(value>>16),uint8_t(value>>8),uint8_t(value)});
}
ShaderArtifact shader(const std::filesystem::path& root,const char* name) {
    std::ifstream in(root/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size>1048576 || size%4)throw Error(ErrorCode::invalid_input,"NDC test shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"NDC test shader read");return s;
}
template<class C> void quad(C& c,std::vector<uint8_t>& positions) {
    c.frame=1;c.order=1;c.primitive=6;c.index_element_size=2;c.position_fetch=95;
    c.viewport={0,0,8,8,0,1};c.guest_indices={0,0,0,1,0,2,0,3};c.depth_control=0x700736;
    for(unsigned i=0;i<4;++i)c.vertex_constants[224+i][i]=0x3f800000;
    // Oversized source geometry covers every viewport sample after either
    // offset. Clipping first incorrectly removes one border's coverage.
    for(const auto& p:std::array<std::array<float,3>,4>{{{-2,-2,.5f},{2,-2,.5f},{-2,2,.5f},{2,2,.5f}}}) {
        for(float x:p)word(positions,std::bit_cast<uint32_t>(x));
        for(unsigned i=0;i<3;++i)word(positions,511u<<22);
    }
}
DrawPacket depth(const std::filesystem::path& root,bool textured,int direction) {
    SceneDepthCapture c;quad(c,c.guest_positions);c.samples=1;c.textured=textured;
    // Qualified native shadow passes use one-sample depth attachments. A
    // full-pixel displacement exposes premature clipping in either direction.
    const float offset=direction/4.f;c.ndc_offset={offset,offset};
    if(textured) {
        c.attribute_fetch=94;c.attribute_stride=16;c.color_control=0x8700000c;
        c.alpha_reference_bits=std::bit_cast<uint32_t>(.5f);
        c.texture.width=c.texture.height=1;c.texture.row_bytes=4;c.texture.rgba={255,255,255,255};
        c.guest_attributes.resize(64);
    }
    return adapt_scene_depth_capture(std::move(c),shader(root,textured?"scene_depth_alpha.vert.spv":"scene_depth.vert.spv"),
        shader(root,textured?"scene_depth_alpha.frag.spv":"scene_depth.frag.spv"));
}
DrawPacket material(const std::filesystem::path& root,int direction) {
    SceneMaterialCapture c;quad(c,c.guest_positions);
    c.vertex_shader_hash=0x7AA3E7438F0570A9ull;c.pixel_shader_hash=0xDB8B041AD72C44A9ull;
    c.attribute_fetch=94;c.attribute_stride=16;c.color_mask=15;c.blend_control=0x10001;c.mode_control=4;
    c.ndc_offset={direction/8.f,direction/8.f,0};
    for(unsigned base:{144u,148u,216u,220u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    for(unsigned i=0;i<4;++i) {
        word(c.guest_attributes,0xffffffff);for(unsigned uv=0;uv<3;++uv)word(c.guest_attributes,0);
        TexturePacket t;t.format=TexturePacket::Format::bc1_rgba;t.width=t.height=4;t.row_bytes=8;
        t.rgba={255,255,255,255,0,0,0,0};c.textures.push_back(t);
    }
    // Unit white material, ambient only, and source alpha .5 give an exact
    // independently known opaque RGB result, without shadow dependencies.
    c.pixel_constants[0]={0x3f800000,0x3f800000,0x3f800000,0};
    c.pixel_constants[1]={0x3f800000,0x3f800000,0x3f800000,0x3f000000};
    c.pixel_constants[142]={0,0x3f800000,0,0};
    return adapt_scene_material_capture(std::move(c),shader(root,"scene_material_7aa_simple.vert.spv"),
        shader(root,"scene_material_db8b.frag.spv"));
}
}
int main(int argc,char** argv) {try {
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=2)throw Error(ErrorCode::invalid_input,"Expected production shader directory");
    unsigned total=0,failed=0;
    const auto check=[&](DrawPacket p,const char* name,int direction) {
        p.initial_color.clear();p.initial_depth.clear();p.initial_clear=DrawPacket::AttachmentClear{clear,.75f,0};
        RenderSession session;
        const auto image=p.color_write_mask?session.render_pass(std::span(&p,1)):
            session.render_shadow_pass_with_depth_readback(std::span(&p,1));
        const size_t count=64*p.samples;
        const auto& rgba=p.samples==1?image.rgba:image.sample_rgba;
        if(image.depth.size()!=count || (p.color_write_mask?rgba.size()!=count*4:!rgba.empty()))
            throw Error(ErrorCode::readback,std::string("NDC test readback shape: ")+name+
                " depth="+std::to_string(image.depth.size())+" rgba="+std::to_string(rgba.size()));
        unsigned wrong=0;
        for(size_t sample=0;sample<count;++sample) {
            bool different=image.depth[sample]!=.5f;
            if(p.color_write_mask)for(unsigned channel=0;channel<4;++channel)
                different|=std::abs(int(rgba[sample*4+channel])-(channel==3?128:255))>1;
            wrong+=different;
        }
        ++total;failed+=wrong!=0;
        std::cout<<"NDC clip case="<<name<<" samples="<<p.samples<<" direction="<<direction<<" wrong_samples="<<wrong<<'\n';
    };
    for(bool textured:{false,true})for(int direction:{-1,1})
        check(depth(argv[1],textured,direction),textured?"depth-alpha":"depth",direction);
    for(int direction:{-1,1})check(material(argv[1],direction),"split-material",direction);
    std::cout<<"NDC clip GPU cases="<<total<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
