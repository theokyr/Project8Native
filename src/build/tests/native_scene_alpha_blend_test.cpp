#include "native_renderer/renderer.h"
#include "native_renderer/scene_shadow_layered_capture.h"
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
constexpr std::array<uint8_t,4> background{31,79,151,173};
constexpr uint64_t pixels[]{0xDDB0F0623C18C5D3ull,0x58263FD92B58CFD7ull,0x89330BA267C186F0ull,0x5FD2AB7C058BE27Full,0x526C73593E1D3EE6ull,0x6F69939770F9256Eull};
const float positions[4][3]={{-1,-1,.5f},{1,-1,.5f},{-1,1,.5f},{1,1,.5f}};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Raster test shader size");
    ShaderArtifact result;result.spirv.edit().resize(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(result.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Raster test shader read");return result;
}
auto bits(std::array<float,4> v) {return std::bit_cast<std::array<uint32_t,4>>(v);}
void word(std::vector<uint8_t>& bytes,uint32_t value) {
    for(int shift=24;shift>=0;shift-=8)bytes.push_back(uint8_t(value>>shift));
}
SceneShadowLayeredCapture material_capture(unsigned family,uint8_t alpha,bool enabled,float reference,bool blend) {
    SceneShadowLayeredCapture c;c.frame=1;c.order=3;
    c.vertex_shader_hash=family==2?0x835D5FD9597702F5ull:family==4?0x62687D71C1822AA9ull:family==5?0xF81044A00FE830A7ull:0x96B14AFDAFF78D48ull;c.pixel_shader_hash=pixels[family];
    const auto layout=shadow_layered_layout(c.vertex_shader_hash,c.pixel_shader_hash);
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;
    c.raster_control=0x218000;c.color_mask=15;c.depth_control=0x700736;c.mode_control=4;c.color_control=enabled?0x8700000c:0x87000004;
    c.blend_control=blend?0x07060706:0x10001;c.alpha_reference_bits=std::bit_cast<uint32_t>(reference);
    c.viewport={0,0,8,8,0,1};c.scissor={0,0,8,8};c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{144u,148u,216u,220u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    c.vertex_constants[255]=bits({.5f,-.5f,0,0});
    for(const auto& p:positions) {
        for(float v:p)word(c.guest_vertices,std::bit_cast<uint32_t>(v));
        word(c.guest_vertices,0);if(family==5)word(c.guest_vertices,0);word(c.guest_vertices,0x4080c0e0);
        for(unsigned uv=0;uv<layout.uv_pairs;++uv)word(c.guest_vertices,0x34003400);
    }
    // Zero normals and additive maps isolate raster behavior. Vertex alpha is
    // deliberately not one: none of these shaders use it as output alpha.
    c.pixel_constants[0]=c.pixel_constants[1]=bits({1,1,1,1});
    c.pixel_constants[2]=bits({1,0,1,0});c.pixel_constants[207]=bits({1,1,1,0});
    c.pixel_constants[141]=bits({0,0,.5f,3});c.pixel_constants[143]=bits({4,2,0,0});
    c.pixel_constants[254]=family==1?bits({-.5f,2,.3f,0}):bits({.2f,3,2,0});
    c.pixel_constants[255]=family==1?bits({1,5,3,-.5f}):bits({-.5f,5,1,0});
    if(family==5) {c.pixel_constants[254]=bits({0,0,.5f,2});c.pixel_constants[255]=bits({3,1,3,-1});}
    for(unsigned slot=0;slot<layout.assets;++slot) {
        TexturePacket t;t.width=t.height=1;t.row_bytes=4;
        if(family==5)t.rgba=slot==0?std::vector<uint8_t>{128,128,0,255}:slot==1?std::vector<uint8_t>{160,120,80,alpha}:slot==3?std::vector<uint8_t>(4,255):std::vector<uint8_t>(4);
        else {t.rgba=slot==0?std::vector<uint8_t>{160,120,80,alpha}:std::vector<uint8_t>(4);if(layout.assets>1 && slot==layout.assets-1)t.rgba.assign(4,255);}
        c.textures.push_back(std::move(t));
    }
    return c;
}
DrawPacket material(const std::filesystem::path& dir,unsigned family,uint8_t alpha,bool enabled,float reference,bool blend) {
    return adapt_scene_shadow_layered_capture(material_capture(family,alpha,enabled,reference,blend),shader(dir,family==5?"scene_material_f810.vert.spv":"scene_material_96b1.vert.spv"),
        shader(dir,family==0?"scene_material_ddb0.frag.spv":family==1?"scene_material_5826.frag.spv":family==2?"scene_material_8933.frag.spv":family==3?"scene_material_5fd2.frag.spv":family==4?"scene_material_526c.frag.spv":"scene_material_6f69.frag.spv"));
}
DrawPacket color(const std::filesystem::path& dir,bool enabled,float reference) {
    SceneColorCapture c;c.frame=1;c.order=3;c.vertex_shader_hash=0x0F30F0B79B26A1D5ull;c.pixel_shader_hash=0x2083547B9A88B49Cull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.color_mask=15;c.depth_control=0x700736;c.mode_control=4;
    c.color_control=enabled?0x8700000c:0x87000004;c.blend_control=0x07060706;
    c.alpha_reference_bits=std::bit_cast<uint32_t>(reference);c.viewport={0,0,8,8,0,1};c.guest_indices={0,0,0,1,0,2,0,3};
    c.pixel_constant255=bits({.25f,17,19,23});c.vertex_constants[0]={};
    for(unsigned i=0;i<4;++i)c.vertex_constants[224+i][i]=0x3f800000;
    for(const auto& p:positions) {for(float v:p)word(c.guest_vertices,std::bit_cast<uint32_t>(v));c.guest_vertices.insert(c.guest_vertices.end(),16,0);}
    return adapt_scene_color_capture(std::move(c),shader(dir,"scene_color.vert.spv"),shader(dir,"scene_color.frag.spv"));
}
DrawPacket shadow(const std::filesystem::path& dir,unsigned size,unsigned order) {
    DrawPacket p;p.abi=DrawPacket::Abi::scene_depth_v1;p.frame_id=1;p.draw_id=order;p.resource_generation=1;
    p.width=p.height=size;p.samples=2;p.stride=28;p.viewport={0,0,float(size),float(size),0,1};p.scissor={0,0,int(size),int(size)};
    p.initial_clear=DrawPacket::AttachmentClear{};p.depth_test=p.depth_write=true;p.color_write_mask=0;
    p.vertex_shader=shader(dir,"scene_depth.vert.spv");p.pixel_shader=shader(dir,"scene_depth.frag.spv");
    std::array<float,7> vertices[4]{};
    for(unsigned i=0;i<4;++i){std::copy_n(positions[i],3,vertices[i].begin());vertices[i][2]=1;}
    p.vertices.resize(sizeof(vertices));std::memcpy(p.vertices.data(),vertices,sizeof(vertices));p.indices={0,1,2,2,1,3};return p;
}
Image render(RenderSession& session,const std::filesystem::path& dir,DrawPacket p,bool textured,float initial_depth) {
    if(textured)for(unsigned cascade=0;cascade<2;++cascade){auto d=shadow(dir,cascade?2:4,cascade+1);session.render_pass(std::span(&d,1));}
    p.initial_color.clear();p.initial_depth.clear();p.initial_clear=DrawPacket::AttachmentClear{background,initial_depth,0};
    auto result=session.render_pass(std::span(&p,1));session.retire_frame();return result;
}
unsigned differences(const Image& image,std::array<float,4> source,bool enabled,float reference,bool blend,float initial_depth) {
    if(image.sample_rgba.size()!=8*8*2*4 || image.depth.size()!=8*8*2)throw Error(ErrorCode::readback,"Raster test sample shape");
    const bool drawn=(!enabled || source[3]>reference) && .5f<=initial_depth;
    std::array<int,4> expected{};
    for(unsigned c=0;c<4;++c) {
        const double dst=background[c]/255.0;
        const double value=drawn?(blend?source[c]*source[3]+dst*(1-source[3]):source[c]):dst;
        expected[c]=std::lround(std::clamp(value,0.0,1.0)*255);
    }
    unsigned wrong=0;
    for(unsigned sample=0;sample<128;++sample) {
        bool differs=image.depth[sample]!=(drawn?.5f:initial_depth);
        for(unsigned c=0;c<4;++c)differs|=std::abs(int(image.sample_rgba[sample*4+c])-expected[c])>1;
        wrong+=differs;
    }
    return wrong;
}
}
int main(int argc,char** argv) {try {
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
    const std::filesystem::path dir=argv[1];RenderSession session;unsigned cases=0,failed=0,controls=0,cull_cases=0;
    const auto source=[](uint8_t alpha){return std::array<float,4>{160.f*128/(255*255),120.f*192/(255*255),80.f*224/(255*255),alpha/255.f};};
    for(unsigned family=0;family<6;++family)for(uint8_t alpha:{0,64,128,255})for(float ref:{0.f,.25f,128/255.f,1.f})
        for(bool test:{false,true})for(bool blend:{false,true})for(float depth:{.25f,.75f}) {
            auto p=material(dir,family,alpha,test,ref,blend);auto image=render(session,dir,std::move(p),true,depth);
            const auto wrong=differences(image,source(alpha),test,ref,blend,depth);++cases;
            if(wrong){++failed;std::cerr<<"material="<<family<<" alpha="<<unsigned(alpha)<<" ref="<<ref<<" test="<<test<<" blend="<<blend<<" depth="<<depth<<" wrong="<<wrong<<'\n';}
        }
    for(float ref:{0.f,.25f,128/255.f,1.f})for(bool test:{false,true})for(float depth:{.25f,.75f}) {
        auto p=color(dir,test,ref);auto image=render(session,dir,std::move(p),false,depth);++cases;
        if(differences(image,{.25f,0,1,1},test,ref,false,depth)){++failed;std::cerr<<"color ref="<<ref<<" test="<<test<<" depth="<<depth<<'\n';}
    }
    for(float x_scale:{-1.f,1.f})for(uint32_t faces=0;faces<8;++faces) {
        auto capture=material_capture(1,255,false,0.f,false);
        capture.raster_control=0x218000|faces;capture.ndc_scale[0]=x_scale;
        auto packet=prepare_scene_shadow_layered_capture(std::move(capture),
            shader(dir,"scene_material_96b1.vert.spv"),shader(dir,"scene_material_5826.frag.spv"));
        const bool front=!(faces&4),drawn=!(front?(faces&1):(faces&2));
        bool wrong=bool(packet)!=drawn;
        if(packet)wrong|=differences(render(session,dir,std::move(*packet),true,.75f),source(255),false,0.f,false,.75f)!=0;
        if(wrong){++failed;std::cerr<<"5826 cull bits="<<faces<<" x_scale="<<x_scale<<'\n';}
        ++cull_cases;
    }
    // The fixture must detect dropping alpha, blend, the alpha-channel factor,
    // or depth writes. These are deliberate wrong packets, never admitted state.
    for(unsigned control=0;control<4;++control) {
        const uint8_t alpha=control==0?64:128;const float ref=control==0?.5f:.25f;
        auto p=material(dir,2,alpha,true,ref,true);
        if(control==0)p.alpha_test=false;
        if(control==1)p.blend=false;
        if(control==2)p.alpha_blend.source=DrawPacket::BlendFactor::one;
        if(control==3)p.depth_write=false;
        if(!differences(render(session,dir,std::move(p),true,.75f),source(alpha),true,ref,true,.75f))++failed;
        ++controls;
    }
    auto invalid=color(dir,true,.25f);invalid.alpha_compare=DrawPacket::Compare::less;
    const auto before=session.completed_submissions();bool rejected=false;
    try{session.render_pass(std::span(&invalid,1));}catch(const Error& e){rejected=e.code==ErrorCode::unsupported;}
    if(!rejected || before!=session.completed_submissions())++failed;
    std::cout<<"scene alpha/blend GPU cases="<<cases<<" samples="<<cases*128<<" controls="<<controls
             <<" cull_cases="<<cull_cases<<" invalid_compare_rejected="<<rejected<<" failed="<<failed<<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
