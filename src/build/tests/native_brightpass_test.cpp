#include "native_renderer/postfx_capture_adapter.h"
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
constexpr uint32_t width=1040,height=584;
constexpr uint64_t vertex_hash=0x11215C54F02E6FF6ull;
constexpr uint64_t pixel_hash=0x1044AFD5C9BF3823ull;
constexpr std::array<uint8_t,4> background{31,79,151,173};
constexpr std::array<int32_t,4> probe{9,11,17,19};

struct Case {
    const char* name;
    std::array<uint8_t,3> source;
    float depth,w,uv_y;
    std::array<uint8_t,4> expected;
    // Source-qualified captured constants, preserved as exact FP32 words.
    std::array<uint32_t,3> threshold{1058444951u,1058444951u,1058444951u};
    std::array<uint32_t,4> projection{2147483648u,0,3240099425u,1092616190u};
};

// Literal RGBA8 outcomes, independently calculated from the audited finite
// input contract. There is no second brightpass implementation in this test.
// The first eight cases retain the captured threshold/projection. The last
// three use exactly representable half/quarter scales to separate branching
// from saturation and ensure that original RGB, not thresholded RGB, is scaled.
constexpr std::array<Case,11> cases{{
    {"blue_only",{128,128,230},.99f,100.5f,.125f,{13,13,23,255}},
    {"same_blue_other_y",{128,128,230},.99f,100.5f,.875f,{13,13,23,255}},
    {"near_depth",{192,192,192},.5f,100.5f,.125f,{0,0,0,255}},
    {"far_depth",{192,192,192},.999f,100.5f,.125f,{184,184,184,255}},
    {"below_threshold",{100,100,100},.999f,100.5f,.125f,{0,0,0,255}},
    {"zero_w_passthrough",{192,192,192},.999f,0,.125f,{192,192,192,255}},
    {"negative_w_passthrough",{192,192,192},.999f,-1,.125f,{192,192,192,255}},
    {"signal_greater_than_w",{192,192,192},.5f,.1f,.125f,{255,255,255,255}},
    {"signal_equal_to_w",{255,255,255},.5f,.5f,.125f,{128,128,128,255},
        {0x3f800000u,0x3f800000u,0x3f000000u},{0,0,0,0x40800000u}},
    {"signal_greater_than_w_unsaturated",{255,255,255},.5f,.5f,.125f,{128,128,128,255},
        {0x3f800000u,0x3f800000u,0},{0,0,0,0x40800000u}},
    {"rgb_quarter_scale",{128,64,192},.5f,2,.125f,{32,16,48,255},
        {0,0,0},{0,0,0,0x40000000u}},
}};

ShaderArtifact shader(const std::filesystem::path& dir,const char* name,uint64_t source_hash) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size>1048576 || size%4)
        throw Error(ErrorCode::invalid_input,"Brightpass test shader size");
    ShaderArtifact result;result.source_hash=source_hash;result.spirv.edit().resize(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(result.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Brightpass test shader read");
    return result;
}

void put_float(uint8_t* bytes,float value) {
    const auto bits=std::bit_cast<uint32_t>(value);
    for(unsigned i=0;i<4;++i)bytes[i]=uint8_t(bits>>(24-8*i));
}

TexturePacket texture(const Case& test,bool depth) {
    TexturePacket t;t.width=width;t.height=height;t.row_bytes=width*4;
    t.format=depth?TexturePacket::Format::r32_float:TexturePacket::Format::rgba8;
    t.min_filter=t.mag_filter=TexturePacket::Filter::nearest;
    t.address_u=t.address_v=TexturePacket::Address::clamp;
    t.rgba.resize(size_t(t.row_bytes)*t.height);
    // R32 payloads use native float storage, unlike the guest vertex/constants
    // words. Alpha is deliberately non-one: the shader must export its own 1.
    const auto texel=depth?std::bit_cast<std::array<uint8_t,4>>(test.depth):
        std::array<uint8_t,4>{test.source[0],test.source[1],test.source[2],17};
    for(size_t offset=0;offset<t.rgba.size();offset+=4)
        std::memcpy(t.rgba.data()+offset,texel.data(),4);
    return t;
}

DrawPacket fixture(const Case& test,uint64_t frame,const ShaderArtifact& vertex,const ShaderArtifact& pixel) {
    PostfxCapture capture;capture.frame=frame;capture.order=158;capture.cpu_geometry=true;
    capture.vertex_shader_hash=vertex_hash;capture.pixel_shader_hash=pixel_hash;
    capture.raster.color_mask=15;capture.raster.blend_control=0x00010001u;
    capture.textures.push_back(texture(test,false));capture.textures.push_back(texture(test,true));
    capture.pixel_constants[53]=std::array<uint32_t,4>{test.threshold[0],test.threshold[1],
        test.threshold[2],std::bit_cast<uint32_t>(test.w)};
    capture.pixel_constants[54]=test.projection;
    const float vertices[3][6]={{-.5f,-.5f,1,1,0,0},{float(width)-.5f,-.5f,1,1,1,0},
        {-.5f,float(height)-.5f,1,1,0,1}};
    for(unsigned i=0;i<3;++i)for(unsigned j=0;j<6;++j)
        put_float(capture.guest_vertices.data()+i*24+j*4,vertices[i][j]);
    auto packet=adapt_postfx_capture(std::move(capture),vertex,pixel);
    // Keep the adapter's production geometry/layout, texture admission and
    // constants. Uniform fragment UVs isolate depth from screen position and
    // make the .125/.875 pair discriminate accidental UV.y depth substitution.
    const std::array<float,2> uv{.375f,test.uv_y};
    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride)
        std::memcpy(packet.vertices.data()+offset+16,uv.data(),sizeof(uv));
    packet.scissor=probe;
    packet.initial_clear=DrawPacket::AttachmentClear{background,.75f,0};
    return packet;
}

void preflight(const DrawPacket& packet,const Case& test) {
    validate_packet(packet);
    if(packet.abi!=DrawPacket::Abi::postfx_downsample_v1 || packet.width!=width ||
       packet.height!=height || packet.samples!=1 || packet.stride!=24 || packet.vertices.size()!=96 ||
       packet.textures.size()!=2 || packet.pixel_constants.size()!=2 || !packet.vertex_constants.empty() ||
       packet.vertex_shader.source_hash!=vertex_hash || packet.pixel_shader.source_hash!=pixel_hash ||
       packet.native_texture_mask || packet.blend || packet.depth_test || packet.depth_write ||
       packet.alpha_test || packet.color_write_mask!=15 || packet.scissor!=probe ||
       !packet.initial_clear || packet.initial_clear->color!=background ||
       !packet.initial_color.empty() || !packet.initial_depth.empty())
        throw Error(ErrorCode::invalid_input,"Brightpass fixture packet preflight");
    const std::array<uint32_t,4> threshold{test.threshold[0],test.threshold[1],test.threshold[2],
        std::bit_cast<uint32_t>(test.w)};
    if(packet.pixel_constants[0]!=threshold || packet.pixel_constants[1]!=test.projection)
        throw Error(ErrorCode::invalid_input,"Brightpass fixture constants preflight");
    for(unsigned slot=0;slot<2;++slot) {
        const auto& t=packet.textures[slot];
        const auto expected=slot?TexturePacket::Format::r32_float:TexturePacket::Format::rgba8;
        if(t.format!=expected || t.dimension!=TexturePacket::Dimension::image_2d ||
           t.width!=width || t.height!=height || t.row_bytes!=width*4 ||
           t.bytes().size()!=size_t(width)*height*4 || !t.mips.empty() ||
           t.min_filter!=TexturePacket::Filter::nearest || t.mag_filter!=TexturePacket::Filter::nearest)
            throw Error(ErrorCode::unsupported,"Brightpass fixture texture preflight");
    }
    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
        std::array<float,2> uv{};std::memcpy(uv.data(),packet.vertices.data()+offset+16,sizeof(uv));
        if(uv!=std::array<float,2>{.375f,test.uv_y})
            throw Error(ErrorCode::invalid_input,"Brightpass fixture uniform UV preflight");
    }
}

unsigned differences(const Image& image,const Case& test,unsigned& maximum,unsigned& outside) {
    if(image.width!=width || image.height!=height || image.samples!=1 ||
       image.rgba.size()!=size_t(width)*height*4)
        throw Error(ErrorCode::readback,"Brightpass fixture readback shape");
    unsigned wrong=0;maximum=outside=0;
    for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x) {
        const bool selected=x>=uint32_t(probe[0]) && x<uint32_t(probe[2]) &&
            y>=uint32_t(probe[1]) && y<uint32_t(probe[3]);
        const auto& expected=selected?test.expected:background;
        bool different=false;
        for(unsigned channel=0;channel<4;++channel) {
            const auto delta=unsigned(std::abs(int(image.rgba[(size_t(y)*width+x)*4+channel])-int(expected[channel])));
            if(selected)maximum=std::max(maximum,delta);
            // RGB float-to-UNORM rounding may differ by one unit. Exported
            // alpha and untouched attachment contents must remain exact.
            different|=delta>(selected && channel<3?1u:0u);
        }
        if(selected)wrong+=different;else outside+=different;
    }
    return wrong;
}
}

int main(int argc,char** argv) {try {
    const bool cpu_only=argc==3 && std::string_view(argv[1])=="--preflight";
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!cpu_only && (!enabled || std::string_view(enabled)!="1"))return 77;
    if(argc!=(cpu_only?3:2))
        throw Error(ErrorCode::invalid_input,"Expected [--preflight] shader directory");
    const std::filesystem::path dir=argv[cpu_only?2:1];
    const auto vertex=shader(dir,"postfx_downsample.vert.spv",vertex_hash);
    const auto pixel=shader(dir,"postfx_brightpass.frag.spv",pixel_hash);
    // Validate every actual adapter packet before any Vulkan ownership. Only
    // one pair of full-size owned textures is retained at a time.
    for(size_t i=0;i<cases.size();++i)preflight(fixture(cases[i],i+1,vertex,pixel),cases[i]);
    if(cpu_only) {
        std::cout<<"brightpass preflight cases="<<cases.size()
            <<" texture_shape=1040x584 rgba8_plus_r32f=true real_vulkan=false\n";
        return 0;
    }
    RenderSession session;unsigned failed=0;
    for(size_t i=0;i<cases.size();++i) {
        const auto& test=cases[i];auto packet=fixture(test,i+1,vertex,pixel);
        const auto before=session.completed_submissions();
        const auto image=session.render_postfx_stage(packet,false,true);
        const bool submitted=session.completed_submissions()==before+1;
        unsigned maximum=0,outside=0;const auto wrong=differences(image,test,maximum,outside);
        const bool passed=submitted && !wrong && !outside;failed+=!passed;
        const size_t first=(size_t(probe[1])*width+probe[0])*4;
        std::cout<<"brightpass case="<<test.name<<" expected=";
        for(unsigned channel=0;channel<4;++channel)
            std::cout<<(channel?",":"")<<unsigned(test.expected[channel]);
        std::cout<<" actual=";
        for(unsigned channel=0;channel<4;++channel)
            std::cout<<(channel?",":"")<<unsigned(image.rgba[first+channel]);
        std::cout<<" max_error="<<maximum<<" wrong_probe_pixels="<<wrong
            <<" changed_outside="<<outside<<" passed="<<passed<<'\n';
        session.retire_frame();
    }
    // RGBA8_UNORM clamps negative exports during attachment conversion. It
    // cannot prove absence of an extra shader max(value,0); that claim remains
    // source-qualified, independently of these branch/depth/RGB pixel checks.
    std::cout<<"brightpass GPU cases="<<cases.size()<<" failures="<<failed
        <<" submissions="<<session.completed_submissions()
        <<" negative_export_distinguishable=false real_vulkan=true\n";
    return failed?1:0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
