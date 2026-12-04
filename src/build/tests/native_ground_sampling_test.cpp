#include "native_renderer/ground_material_capture.h"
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
constexpr std::array<uint8_t,4> background{31,79,151,173};
constexpr uint64_t vertex_hashes[]{0x59CF48B746C1BD62ull,0x59529EEA22EB82BEull};
constexpr uint64_t pixel_hashes[]{0x9BCFA0BAF6D51D3Aull,0x7F96BB3455D28F5Full};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Ground sampling shader size");
    ShaderArtifact result;result.spirv.edit().resize(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(result.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Ground sampling shader read");return result;
}
void word(std::vector<uint8_t>& bytes,uint32_t value) {
    for(int shift=24;shift>=0;shift-=8)bytes.push_back(uint8_t(value>>shift));
}
TexturePacket compressed(unsigned width,unsigned height,bool normal,bool white,bool pattern=false,bool vertical=false) {
    TexturePacket t;t.width=width;t.height=height;
    t.format=normal?TexturePacket::Format::bc5_unorm:TexturePacket::Format::bc1_rgba;
    t.min_filter=t.mag_filter=TexturePacket::Filter::nearest;
    const unsigned block_bytes=normal?16:8;t.row_bytes=((width+3)/4)*block_bytes;
    for(unsigned by=0;by<(height+3)/4;++by)for(unsigned bx=0;bx<(width+3)/4;++bx) {
        // BC1's white/black endpoints have literal palette entries 170/85.
        // BC5 uses those values directly as endpoints. The expected image
        // never runs a CPU decoder or copies this encoding calculation.
        uint64_t indices=0;
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x) {
            const bool bright=pattern?(vertical?by*4+y:bx*4+x)!=0:white;
            const unsigned index=normal || !pattern?unsigned(!bright):(bright?2u:3u);
            indices|=uint64_t(index)<<((y*4+x)*(normal?3:2));
        }
        if(normal) {
            t.rgba.push_back(pattern?170:255);t.rgba.push_back(pattern?85:0);
            for(unsigned i=0;i<6;++i)t.rgba.push_back(uint8_t(indices>>(i*8)));
            t.rgba.insert(t.rgba.end(),8,0); // Green endpoint and indices are zero.
        } else {
            t.rgba.insert(t.rgba.end(),{255,255,0,0}); // RGB565 white > black: opaque BC1.
            for(unsigned i=0;i<4;++i)t.rgba.push_back(uint8_t(indices>>(i*8)));
        }
    }
    return t;
}
DrawPacket shadow(const std::filesystem::path& dir,unsigned cascade) {
    const unsigned size=cascade?2:4;
    DrawPacket p;p.abi=DrawPacket::Abi::scene_depth_v1;p.frame_id=1;p.draw_id=cascade+1;p.resource_generation=1;
    p.width=p.height=size;p.samples=1;p.stride=28;p.viewport={0,0,float(size),float(size),0,1};
    p.scissor={0,0,int(size),int(size)};p.initial_clear=DrawPacket::AttachmentClear{};
    p.depth_test=p.depth_write=true;p.color_write_mask=0;
    p.vertex_shader=shader(dir,"scene_depth.vert.spv");p.pixel_shader=shader(dir,"scene_depth.frag.spv");
    std::array<std::array<float,7>,4> vertices{};
    for(unsigned i=0;i<4;++i)vertices[i]={i&1?1.f:-1.f,i&2?1.f:-1.f,1.f,0,0,0,0};
    p.vertices.resize(sizeof(vertices));std::memcpy(p.vertices.data(),vertices.data(),sizeof(vertices));
    p.indices={0,1,2,2,1,3};return p;
}
DrawPacket fixture(const std::filesystem::path& dir,unsigned family,unsigned selected,bool vertical,bool crossing) {
    const auto* spec=ground_material_spec(vertex_hashes[family],pixel_hashes[family]);
    if(!spec || selected>=spec->asset_textures)throw Error(ErrorCode::invalid_input,"Ground sampling family/slot");
    GroundMaterialCapture c;c.frame=1;c.order=3;c.vertex_shader_hash=spec->vertex_shader;c.pixel_shader_hash=spec->pixel_shader;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.vertex_endian=2;
    c.viewport={0,0,8,8,0,1};c.scissor={0,0,8,8};c.mode_control=4;c.depth_control=0x700736;
    c.color_mask=15;c.color_control=0x87000004;c.blend_control=0x10001;
    c.indices={0,0,0,1,0,2,0,3};
    for(unsigned base:{144u,148u,216u,220u,224u})for(unsigned i=0;i<4;++i)c.vertex_constants[base+i][i]=0x3f800000;
    c.vertex_constants[255]=std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{.5f,-.5f,0,0});
    for(unsigned i=0;i<4;++i) {
        for(float x:{i&1?1.f:-1.f,i&2?1.f:-1.f,.5f})word(c.vertices,std::bit_cast<uint32_t>(x));
        word(c.vertices,511u<<22);word(c.vertices,1023u); // Normal +Z, tangent +X, binormal +Y.
        if(spec->second_normal)word(c.vertices,1023u);
        word(c.vertices,0xffffffffu);
        for(unsigned uv=0;uv<spec->uv_pairs;++uv)word(c.vertices,0x34003400);
    }
    const auto constant=[&](unsigned row,std::array<float,4> value){c.pixel_constants[row]=std::bit_cast<std::array<uint32_t,4>>(value);};
    constant(0,{1,0,0,0});constant(1,{1,1,1,1});constant(2,{1,1,1,0});
    constant(141,{0,0,100,200});constant(143,{4,2,0,0});constant(177,{0,0,-1,0});
    constant(207,{1,1,1,0});constant(243,{0,0,10,0});
    // Simple owned constants map normal red directly to world normal Y.
    // They also keep both normal and specular paths finite in every case.
    if(family==0){constant(254,{0,-.5f,0,1});constant(255,{3,1,0,0});}
    else {
        constant(4,{1,1,1,0});constant(5,{1,1,1,0});
        constant(7,{1,1,1,0});constant(8,{1,1,1,0});
        constant(254,{0,0,-.5f,1});constant(255,{1,3,0,0});
    }
    for(unsigned slot=0;slot<spec->asset_textures;++slot) {
        const bool normal=spec->normal_asset_mask&(1u<<slot);
        c.assets.push_back(compressed(1,1,normal,!normal));
        // Bound, so the fetch constant is nonzero: a zero fetch is how the adapter is told the
        // guest bound nothing, and it substitutes a zero texture of the *declared* dimension -
        // a cube where the fragment wants one, which this fixture then fails its own
        // image_2d assertion on.
        c.fetch_words[slot][0]=0x20000u+slot;
    }
    c.assets[family?9:3]=compressed(1,1,false,false);
    // Activate one asset's source contribution at a time. The expected result
    // is literally its selected texel, not a second implementation of lighting.
    const bool normal=selected==1 || (family && selected==4);
    const bool detail=selected==2 || (family && selected==5);
    const bool lightmap=selected==(family?9u:3u);
    const bool mask=selected==(family?10u:4u);
    if(family && selected>=3 && selected<=6)constant(4,{1,1,1,1});
    if(family && (selected==7 || selected==8))constant(7,{1,1,1,1});
    if(normal){constant(207,{0,0,0,0});constant(209,{1,1,1,0});}
    if(detail) {
        constant(178,{1,1,1,0});
        if(family && selected==5)constant(4,{0,0,0,1});
        else constant(1,{0,0,0,1});
        constant(family && selected==5?6:3,{1,1,1,0});
    }
    if(lightmap || mask)constant(207,{0,0,0,0});
    if(mask)constant(178,{1,1,1,0});
    if(family && (selected==6 || selected==8))constant(1,{0,0,0,1});
    const unsigned width=vertical?16:4,height=vertical?4:16;
    c.assets[selected]=compressed(width,height,normal,false,true,vertical);
    auto p=adapt_ground_material_capture(std::move(c),shader(dir,"ground.vert.spv"),shader(dir,spec->fragment));
    // Guest half UVs cannot express this subtexel probe. Retain the adapter's
    // production packet/layout/basis, then set uniform float pixel inputs.
    // Constant UVs isolate sampling from derivatives, mip choice and coverage.
    const float boundary=crossing?1.f-1.f/1024.f:1.f-2.f/1024.f;
    const std::array<float,2> uv{(vertical?1.5f:boundary)/width,(vertical?boundary:1.5f)/height};
    for(size_t offset=0;offset<p.vertices.size();offset+=p.stride) {
        GroundVertex v;std::memcpy(&v,p.vertices.data()+offset,sizeof(v));
        for(auto& pair:v.uv)pair=uv;
        for(auto& basis:v.basis_position)basis[3]=0;
        v.shadow[0]=v.shadow[1]={.5f,.5f,.5f};
        std::memcpy(p.vertices.data()+offset,&v,sizeof(v));
    }
    p.initial_color.clear();p.initial_depth.clear();p.initial_clear=DrawPacket::AttachmentClear{background,.75f,0};return p;
}
unsigned differences(const Image& image,bool crossing) {
    if(image.sample_rgba.size()!=8*8*2*4 || image.depth.size()!=8*8*2)
        throw Error(ErrorCode::readback,"Ground sampling readback shape");
    const std::array<int,4> expected=crossing?std::array<int,4>{170,170,170,255}:std::array<int,4>{85,85,85,255};
    unsigned wrong=0;
    for(unsigned sample=0;sample<128;++sample) {
        bool different=image.depth[sample]!=.5f;
        for(unsigned channel=0;channel<4;++channel)
            different|=std::abs(int(image.sample_rgba[sample*4+channel])-expected[channel])>1;
        wrong+=different;
    }
    return wrong;
}
void preflight(const DrawPacket& p) {
    validate_packet(p);
    const auto* spec=ground_material_spec(p);
    if(!spec || p.samples!=2 || p.stride!=sizeof(GroundVertex) ||
       p.textures.size()!=spec->asset_textures+2 || p.vertex_constants.size()!=256 ||
       p.pixel_constants.size()!=256 || p.alpha_test || p.blend)
        throw Error(ErrorCode::invalid_input,"Ground sampling fixture shape preflight");
    // Backend admit_draw is private. Check the exact format/dimension subset
    // used here on the CPU before constructing a Vulkan session. This is a
    // fixture preflight, not a substitute for backend admission or GPU proof.
    for(unsigned slot=0;slot<p.textures.size();++slot) {
        const auto expected=slot>=spec->asset_textures?TexturePacket::Format::d24fs8_bits:
            spec->normal_asset_mask&(1u<<slot)?TexturePacket::Format::bc5_unorm:TexturePacket::Format::bc1_rgba;
        if(p.textures[slot].format!=expected || p.textures[slot].dimension!=TexturePacket::Dimension::image_2d)
            throw Error(ErrorCode::unsupported,"Ground sampling fixture format preflight");
    }
}
}
int main(int argc,char** argv) {try {
    const bool cpu_only=argc==3 && std::string_view(argv[1])=="--preflight";
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!cpu_only && (!enabled || std::string_view(enabled)!="1"))return 77;
    if((cpu_only?3:2)!=argc)throw Error(ErrorCode::invalid_input,"Expected [--preflight] shader directory");
    const std::filesystem::path dir=argv[cpu_only?2:1];
    struct Case {unsigned family,slot;bool vertical,crossing;DrawPacket packet;};
    std::vector<Case> tests;
    const auto prepare=[&](unsigned family,unsigned slot,bool vertical,bool crossing) {
        auto p=fixture(dir,family,slot,vertical,crossing);preflight(p);
        tests.push_back({family,slot,vertical,crossing,std::move(p)});
    };
    for(unsigned family=0;family<2;++family)for(unsigned slot=0;slot<(family?11u:5u);++slot)
        for(bool vertical:{false,true})prepare(family,slot,vertical,true);
    // Neighboring non-crossing coordinates catch an excessive or axis-blind
    // adjustment. Reversing unequal dimensions checks each normalization.
    for(unsigned family=0;family<2;++family)for(bool vertical:{false,true})prepare(family,0,vertical,false);
    for(unsigned cascade=0;cascade<2;++cascade)validate_packet(shadow(dir,cascade));
    auto wrong_format=tests.front().packet;TexturePacket rgba;
    rgba.width=rgba.height=1;rgba.row_bytes=4;rgba.rgba={255,255,255,255};
    wrong_format.textures[0]=std::move(rgba);bool rejected=false;
    try{preflight(wrong_format);}catch(const Error& error){rejected=error.code==ErrorCode::unsupported;}
    if(!rejected)throw Error(ErrorCode::invalid_input,"Ground sampling preflight accepted RGBA8 regression");
    if(cpu_only) {
        std::cout<<"ground sampling preflight cases="<<tests.size()<<" shadows=2 rgba8_rejected=true real_vulkan=false\n";
        return 0;
    }
    RenderSession session;unsigned cases=0,controls=0,failed=0;
    for(const auto& test:tests) {
        for(unsigned cascade=0;cascade<2;++cascade) {
            auto p=shadow(dir,cascade);session.render_pass(std::span(&p,1));
        }
        const auto image=session.render_pass(std::span(&test.packet,1));session.retire_frame();
        if(const auto wrong=differences(image,test.crossing)) {
            ++failed;std::cerr<<"Ground sampling family="<<test.family<<" slot="<<test.slot<<" vertical="<<test.vertical
                <<" crossing="<<test.crossing<<" wrong="<<wrong<<" first_rgba=";
            for(unsigned channel=0;channel<4;++channel)std::cerr<<(channel?",":"")<<unsigned(image.sample_rgba[channel]);
            std::cerr<<" depth="<<image.depth[0]<<'\n';
        }
        test.crossing?++cases:++controls;
    }
    std::cout<<"ground sampling GPU cases="<<cases<<" controls="<<controls<<" failed="<<failed
        <<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
