// DF1F771C/9BF001 is the 32-byte member of the environment vertex family.
// Its pixel writes no color (color_mask==0) and reads only o0, so the draw
// survives as a depth pass whose writes the fixed-function alpha test gates on
// o0.w. These cases pin the packed-vertex decode, the o0=(0,0,u,v) packing the
// scene_material_4356 vertex performs, and the observable depth behaviour.
#include "native_renderer/draw_packet.h"
#include "native_renderer/renderer.h"
#include "native_renderer/scene_color_capture_adapter.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>
using namespace thps::native_renderer;
namespace {
constexpr float clear_depth=.75f;
constexpr float drawn_depth=.5f;
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Depth alpha shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Depth alpha shader read");return s;
}
void word(std::vector<uint8_t>& b,uint32_t v) {for(int shift=24;shift>=0;shift-=8)b.push_back(uint8_t(v>>shift));}
void half_pair(std::vector<uint8_t>& b,float u,float v) {
    const auto pack=[](float value){// round-trip through the Xenos 16-bit encoding
        const uint32_t bits=std::bit_cast<uint32_t>(value);
        // Only +/-1 and small powers of two are used here; emit exact halves.
        const uint32_t sign=(bits>>16)&0x8000u;
        const int32_t exponent=int32_t((bits>>23)&0xffu)-127;
        const uint32_t mantissa=bits&0x7fffffu;
        if(exponent>-15 && exponent<16)return sign|uint32_t(exponent+15)<<10|(mantissa>>13);
        return sign|uint32_t(exponent==-15?0:0);
    };
    word(b,uint32_t(pack(u))<<16|pack(v));
}
SceneEnvironmentCapture capture(const std::filesystem::path& dir,float uv1_y) {
    SceneEnvironmentCapture c;
    c.frame=1;c.order=3;
    c.vertex_shader_hash=0xDF1F771CD4F2F5B3ull;c.pixel_shader_hash=0x9BF00102BA5646B6ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=0;c.depth_control=0x700736;c.color_control=0x87000c0c;c.blend_control=0x00010001;
    c.alpha_reference_bits=0;c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;c.mode_control=4;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{216u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    const float positions[4][3]={{-1,-1,drawn_depth},{1,-1,drawn_depth},{-1,1,drawn_depth},{1,1,drawn_depth}};
    for(const auto& position:positions) {
        for(float value:position)word(c.guest_vertices,std::bit_cast<uint32_t>(value));
        word(c.guest_vertices,0u);            // word 3: 10_11_11 direction
        word(c.guest_vertices,0u);            // word 4: 10_11_11 direction
        word(c.guest_vertices,0xff804020u);   // word 5: 8_8_8_8 color
        half_pair(c.guest_vertices,.5f,.25f); // word 6: 16_16 uv0
        half_pair(c.guest_vertices,0.f,uv1_y);// word 7: 16_16 uv1 (unread)
    }
    c.pixel_constants[0]=std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{1,1,1,1});
    TexturePacket t;t.width=t.height=2;t.row_bytes=8;
    for(unsigned texel=0;texel<4;++texel)for(unsigned channel=0;channel<4;++channel)
        t.rgba.push_back(uint8_t(32+texel*17+channel*5));
    c.textures.push_back(std::move(t));
    return c;
}
void verify_shape(const std::filesystem::path& dir) {
    auto packet=prepare_scene_environment_capture(capture(dir,1.f),shader(dir,"scene_material_4356.vert.spv"),
        shader(dir,"scene_material_9bf0.frag.spv"));
    if(!packet)throw Error(ErrorCode::invalid_input,"Depth alpha environment produced no packet");
    if(packet->stride!=148 || packet->vertices.size()%packet->stride || packet->vertices.size()/packet->stride!=6)
        throw Error(ErrorCode::invalid_input,("Depth alpha environment vertex layout stride="+
            std::to_string(packet->stride)+" bytes="+std::to_string(packet->vertices.size())+
            " vertices="+std::to_string(packet->stride?packet->vertices.size()/packet->stride:0)).c_str());
    if(packet->indices.size()!=6)throw Error(ErrorCode::invalid_input,"Depth alpha environment index count");
    if(packet->textures.size()!=1 || packet->textures[0].dimension!=TexturePacket::Dimension::image_2d)
        throw Error(ErrorCode::invalid_input,"Depth alpha environment texture binding");
    if(packet->color_write_mask!=0)
        throw Error(ErrorCode::invalid_input,"Depth alpha environment writes color");
    if(!packet->alpha_test || packet->alpha_compare!=DrawPacket::Compare::greater)
        throw Error(ErrorCode::invalid_input,"Depth alpha environment alpha test");
    if(packet->alpha_reference!=0)
        throw Error(ErrorCode::invalid_input,"Depth alpha environment alpha reference");
    if(!packet->depth_test || !packet->depth_write || packet->depth_compare!=DrawPacket::Compare::less_equal)
        throw Error(ErrorCode::invalid_input,"Depth alpha environment depth state");
    // o0 packs (0,0,u,v); the vertex stage reads the first UV pair from the
    // location-2 slot, which is the third float pair of the lane array.
    for(size_t vertex=0;vertex<6;++vertex) {
        const auto* lanes=reinterpret_cast<const float*>(packet->vertices.data()+vertex*packet->stride);
        if(lanes[5]!=.5f || lanes[6]!=.25f)
            throw Error(ErrorCode::invalid_input,"Depth alpha environment uv0 packing");
    }
}
unsigned depth_mismatches(const std::filesystem::path& dir,float alpha_scale,bool expect_drawn) {
    auto packet=prepare_scene_environment_capture(capture(dir,0.f),shader(dir,"scene_material_4356.vert.spv"),
        shader(dir,"scene_material_9bf0.frag.spv"));
    // The DF1F771C pixel exports oC0=(0,0,0,c0.w*sample.w); the fixed-function
    // alpha test compares that exported alpha, not the interpolated o0.
    packet->pixel_constants[0][3]=std::bit_cast<uint32_t>(alpha_scale);
    if(!packet)throw Error(ErrorCode::invalid_input,"Depth alpha environment produced no packet");
    packet->initial_color.clear();packet->initial_depth.clear();
    packet->initial_clear=DrawPacket::AttachmentClear{{31,79,151,173},clear_depth,0};
    RenderSession session;const auto image=session.render_pass(std::span(&*packet,1));session.retire_frame();
    if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
        throw Error(ErrorCode::readback,"Depth alpha environment readback shape");
    unsigned wrong=0;
    for(size_t sample=0;sample<128;++sample) {
        const float expected=expect_drawn?drawn_depth:clear_depth;
        if(std::abs(image.depth[sample]-expected)>1e-3f)++wrong;
    }
    return wrong;
}
}
int main(int argc,char** argv) {try {
    if(argc!=2 && !std::getenv("THPS_NATIVE_VULKAN_TESTS")) {
        // Structural cases need no device; the depth cases do.
    }
    const auto* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    const bool gpu=enabled && std::string_view(enabled)=="1";
    if(argc<2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
    const std::filesystem::path dir=argv[1];
    verify_shape(dir);
    if(!gpu)return 77;
    const unsigned passed=depth_mismatches(dir,1.f,true);
    const unsigned rejected=depth_mismatches(dir,0.f,false);
    if(passed || rejected) {
        std::cerr<<"Depth alpha environment depth mismatches alpha_pass="<<passed<<" alpha_reject="<<rejected<<'\n';
        return 1;
    }
    return 0;
} catch(const std::exception& e) {std::cerr<<"Depth alpha environment test: "<<e.what()<<'\n';return 1;}}
