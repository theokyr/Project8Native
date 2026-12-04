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
constexpr uint64_t vertex_hash=0x12302B5403455E79ull,pixel_hash=0xDEDA5BD9E1D0DE98ull;
constexpr std::array<uint8_t,4> background{31,79,151,173};
enum Shape : unsigned {left_edge,right_edge,full};
constexpr const char* shape_names[]{"left-edge","right-edge","full"};
// Standard 2x sample positions are (.75,.75) and (.25,.25). The two
// strips place the covered sample 2/3 or 1/3 across their color gradient.
// White base/opacity, unit ambient and tint (.5,.75,1,.5) give these
// independently evaluated source colors. The full control has constant
// packed RGBA (128,255,128,255), including a surviving alpha of .5.
constexpr std::array<std::array<uint8_t,4>,3> solid{{
    {85,191,85,85},{43,191,170,43},{64,191,128,128}}};
// Analytic source-alpha blends against background, using unquantized alpha
// 1/3, 1/6 and 1/2, respectively. Neither table runs the material shader.
constexpr std::array<std::array<uint8_t,4>,3> blended{{
    {49,116,129,144},{33,98,154,151},{48,135,140,150}}};
struct AlphaMode {bool enabled;float reference;std::array<bool,3> accepted;};
constexpr std::array<AlphaMode,3> modes{{
    {false,.25f,{true,true,true}},
    {true,.25f,{true,false,true}},
    {true,.4f,{false,false,true}}
}};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"DEDA centroid shader size");
    ShaderArtifact result;result.spirv.edit().resize(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(result.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"DEDA centroid shader read");return result;
}
void word(std::vector<uint8_t>& bytes,uint32_t value) {
    for(int shift=24;shift>=0;shift-=8)bytes.push_back(uint8_t(value>>shift));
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
DrawPacket fixture(const std::filesystem::path& dir,Shape shape,unsigned mode,bool blend) {
    SceneShadowLayeredCapture c;c.frame=1;c.order=3;c.vertex_shader_hash=vertex_hash;c.pixel_shader_hash=pixel_hash;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};c.scissor={0,0,8,8};
    c.color_mask=15;c.depth_control=0x700736;c.mode_control=4;
    c.color_control=modes.at(mode).enabled?0x8700000c:0x87000004;
    c.blend_control=blend?0x07060706:0x10001;
    c.alpha_reference_bits=std::bit_cast<uint32_t>(modes.at(mode).reference);
    c.clip_control=0x80000;c.vte_control=0x43f;c.raster_control=0x218000;
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{144u,148u,216u,220u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    c.vertex_constants[255]=std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{.5f,-.5f,0,0});
    for(unsigned corner=0;corner<4;++corner) {
        for(float value:{corner&1?1.f:-1.f,corner&2?1.f:-1.f,.5f})word(c.guest_vertices,std::bit_cast<uint32_t>(value));
        word(c.guest_vertices,511u<<22);word(c.guest_vertices,1023u<<11);word(c.guest_vertices,1023);
        word(c.guest_vertices,0xffffffffu);
        for(unsigned uv=0;uv<3;++uv)word(c.guest_vertices,0x38003800);
    }
    const auto constant=[&](unsigned row,std::array<float,4> value) {
        c.pixel_constants[row]=std::bit_cast<std::array<uint32_t,4>>(value);
    };
    constant(0,{.5f,.75f,1,.5f});constant(1,{1,1,0,0});constant(141,{0,0,1,2});
    constant(143,{4,2,0,0});constant(177,{0,0,-1,0});constant(207,{1,1,1,0});
    constant(254,{0,3,2,0});constant(255,{0,-.5f,5,1});
    // RGBA8 is admitted for this exact DEDA source pair, as in the existing
    // vertex-opacity fixture. White base/opacity/mask and black emissive
    // isolate vertex tint and alpha while retaining both shadow bindings.
    for(unsigned slot=0;slot<4;++slot) {
        TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
        texture.rgba=slot==2?std::vector<uint8_t>{0,0,0,255}:std::vector<uint8_t>{255,255,255,255};
        c.textures.push_back(std::move(texture));
    }
    auto p=adapt_scene_shadow_layered_capture(std::move(c),shader(dir,"scene_material_96b1.vert.spv"),
        shader(dir,"scene_material_deda.frag.spv"));
    const float left=shape==right_edge?.625f:0.f,right=shape==left_edge?.375f:shape==right_edge?1.f:8.f;
    for(size_t offset=0;offset<p.vertices.size();offset+=p.stride) {
        ShadowLayeredVertex v;std::memcpy(&v,p.vertices.data()+offset,sizeof(v));
        const bool at_right=v.position[0]>0;
        v.position[0]=((at_right?right:left)/4.f-1.f)*v.position[3];
        // Exact guest interpolator10 maps to native fragment location8.
        // Red rises, blue falls and alpha rises across the strip. Pixel-center
        // extrapolation gives weights 4/3 or -1/3, distinguishable from both
        // covered-sample centroid values even after output clamping.
        v.color=shape==full?0xff80ff80u:at_right?0xff00ffffu:0x00ffff00u;
        v.normal={0,0,1};v.world={};v.shadow[0]=v.shadow[1]={.5f,.5f,.5f};
        std::memcpy(p.vertices.data()+offset,&v,sizeof(v));
    }
    p.initial_color.clear();p.initial_depth.clear();p.initial_clear=DrawPacket::AttachmentClear{background,.75f,0};
    return p;
}
void preflight(const DrawPacket& p) {
    validate_packet(p);
    if(!is_shadow_layered_packet(p) || p.vertex_shader.source_hash!=vertex_hash || p.pixel_shader.source_hash!=pixel_hash ||
       p.samples!=2 || p.stride!=sizeof(ShadowLayeredVertex) || p.vertices.size()!=4*sizeof(ShadowLayeredVertex) ||
       p.textures.size()!=8 || p.vertex_constants.size()!=256 || p.pixel_constants.size()!=256 ||
       !p.depth_test || !p.depth_write || p.depth_compare!=DrawPacket::Compare::less_equal || !p.initial_clear)
        throw Error(ErrorCode::invalid_input,"DEDA centroid fixture shape preflight");
    // Mirror the backend admission subset used here, before opening Vulkan.
    // This fixture preflight does not prove backend admission or GPU behavior.
    if(p.alpha_test && p.alpha_compare!=DrawPacket::Compare::greater)
        throw Error(ErrorCode::unsupported,"DEDA centroid fixture alpha comparison");
    for(unsigned slot=0;slot<8;++slot) {
        const auto expected=slot<6?TexturePacket::Format::rgba8:TexturePacket::Format::d24fs8_bits;
        if(p.textures[slot].format!=expected || p.textures[slot].dimension!=TexturePacket::Dimension::image_2d)
            throw Error(ErrorCode::unsupported,"DEDA centroid fixture texture format");
    }
}
struct Case {Shape shape;unsigned mode;bool blend;DrawPacket packet;};
unsigned differences(const Image& image,const Case& test) {
    if(image.width!=8 || image.height!=8 || image.samples!=2 || image.sample_rgba.size()!=512 || image.depth.size()!=128)
        throw Error(ErrorCode::readback,"DEDA centroid readback shape");
    const bool accepted=modes.at(test.mode).accepted.at(test.shape);
    const auto& painted=test.blend?blended.at(test.shape):solid.at(test.shape);
    unsigned wrong=0;
    // Interior rows avoid the strip's top/bottom clip boundaries. Every
    // sample in these rows is checked, including all untouched columns.
    for(unsigned y=1;y<7;++y)for(unsigned x=0;x<8;++x)for(unsigned sample=0;sample<2;++sample) {
        const bool covered=test.shape==full || (x==0 && sample==(test.shape==left_edge?1u:0u));
        const bool written=covered && accepted;const auto& rgba=written?painted:background;
        const unsigned index=(y*8+x)*2+sample;
        bool differs=image.depth[index]!=(written?.5f:.75f);
        for(unsigned channel=0;channel<4;++channel)
            differs|=std::abs(int(image.sample_rgba[index*4+channel])-rgba[channel])>(written?1:0);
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
    for(unsigned mode=0;mode<modes.size();++mode)for(bool blend:{false,true})for(Shape shape:{left_edge,right_edge,full}) {
        auto p=fixture(dir,shape,mode,blend);preflight(p);
        tests.push_back({shape,mode,blend,std::move(p)});
    }
    for(unsigned cascade=0;cascade<2;++cascade)validate_packet(shadow(dir,cascade));
    auto unsupported=tests.front().packet;unsupported.alpha_test=true;unsupported.alpha_compare=DrawPacket::Compare::less;
    bool rejected=false;
    try{preflight(unsupported);}catch(const Error& error){rejected=error.code==ErrorCode::unsupported;}
    if(!rejected)throw Error(ErrorCode::invalid_input,"DEDA centroid preflight admitted unsupported alpha comparison");
    if(cpu_only) {
        std::cout<<"DEDA centroid preflight cases=18 edges=12 controls=6 shadows=2 unsupported_rejected=true real_vulkan=false\n";
        return 0;
    }
    RenderSession session;unsigned failed=0,edge_failed=0,control_failed=0;
    for(const auto& test:tests) {
        for(unsigned cascade=0;cascade<2;++cascade) {
            auto p=shadow(dir,cascade);session.render_pass(std::span(&p,1));
        }
        const auto image=session.render_pass(std::span(&test.packet,1));session.retire_frame();
        if(const auto wrong=differences(image,test)) {
            ++failed;if(test.shape==full)++control_failed;else ++edge_failed;
            const unsigned sample=test.shape==left_edge?1u:0u,index=(4*8)*2+sample;
            std::cerr<<"DEDA centroid shape="<<shape_names[test.shape]<<" mode="<<test.mode<<" blend="<<test.blend
                <<" wrong_samples="<<wrong<<" row4_rgba=";
            for(unsigned channel=0;channel<4;++channel)std::cerr<<(channel?",":"")<<unsigned(image.sample_rgba[index*4+channel]);
            std::cerr<<" depth="<<image.depth[index]<<'\n';
        }
    }
    std::cout<<"DEDA centroid GPU cases=18 edges=12 controls=6 edge_failed="<<edge_failed
        <<" control_failed="<<control_failed<<" failed="<<failed<<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return failed?1:0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
