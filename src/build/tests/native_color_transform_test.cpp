#include "native_renderer/postfx_capture_adapter.h"
#include "native_renderer/renderer.h"

#include <algorithm>
#include <array>
#include <bit>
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
constexpr uint64_t pixel_hash=0x946979CF1B08E7E3ull;
constexpr std::array<uint8_t,4> background{31,79,151,173};
constexpr std::array<int32_t,4> probe{9,11,17,19};

struct Case {
    const char* name;
    std::array<std::uint32_t,4> row0,row1,row2;
    std::array<uint8_t,3> source;
    std::array<uint8_t,4> expected;
    // Only dyadic products and clamped exports claim exact bytes; every other
    // case tolerates the one UNORM level that fma association may move.
    bool exact;
};

// Independently calculated outcomes from the recovered colour-correction
// contract (decomp 0x8233F880): each row contributes dot(row.xyz,rgb) plus its
// fourth-lane translation offset. The first four cases carry the captured
// frame2357 order1644 constants: the previously hardcoded matrix plus the
// offsets in lane 3. The remaining matrices exercise identity, translation
// lanes, clamping, the decomp's saturation weights (s=0 and s=2), and a hue
// turn of one quarter about the grey axis. The old hardcoded shader passes
// only the captured-row cases; every other case fails against it.
constexpr std::array<Case,15> cases{{
    {"captured_200_100_50",{1064632472u,1046613410u,1022580441u,3181463468u},
        {1037842832u,1065566248u,1021972919u,3181060815u},
        {1031367583u,1045202494u,1062532555u,3180456836u},{200,100,50},{195,106,56,255},false},
    {"captured_17_206_255",{1064632472u,1046613410u,1022580441u,3181463468u},
        {1037842832u,1065566248u,1021972919u,3181060815u},
        {1031367583u,1045202494u,1062532555u,3180456836u},{17,206,255},{49,201,236,255},false},
    {"captured_black",{1064632472u,1046613410u,1022580441u,3181463468u},
        {1037842832u,1065566248u,1021972919u,3181060815u},
        {1031367583u,1045202494u,1062532555u,3180456836u},{0,0,0},{0,0,0,255},true},
    {"captured_white",{1064632472u,1046613410u,1022580441u,3181463468u},
        {1037842832u,1065566248u,1021972919u,3181060815u},
        {1031367583u,1045202494u,1062532555u,3180456836u},{255,255,255},{255,255,255,255},true},
    {"identity",{0x3f800000u,0,0,0},{0,0x3f800000u,0,0},{0,0,0x3f800000u,0},{10,128,255},{10,128,255,255},true},
    {"identity_black",{0x3f800000u,0,0,0},{0,0x3f800000u,0,0},{0,0,0x3f800000u,0},{0,0,0},{0,0,0,255},true},
    {"offset_lanes",{0x3f800000u,0,0,998277249u},{0,0x3f800000u,0,1006665857u},{0,0,0x3f800000u,1010876609u},
        {10,128,255},{11,130,255,255},false},
    {"offset_saturates",{0x3f800000u,0,0,0x3f800000u},{0,0x3f800000u,0,0},{0,0,0x3f800000u,0},
        {10,128,255},{255,128,255,255},true},
    {"negative_clamps",{0x3f800000u,0,0,0xbf000000u},{0,0x3f800000u,0,0},{0,0,0x3f800000u,0},
        {10,128,255},{0,128,255,255},true},
    {"half_grey",{0x3f000000u,0x3f000000u,0x3f000000u,0},{0x3f000000u,0x3f000000u,0x3f000000u,0},
        {0x3f000000u,0x3f000000u,0x3f000000u,0},{10,128,255},{197,197,197,255},false},
    {"saturation_zero",{1050542290u,1050542290u,1050542290u,0},{1058800035u,1058800035u,1058800035u,0},
        {1034416030u,1034416030u,1034416030u,0},{200,100,50},{108,213,29,255},false},
    {"saturation_zero_other",{1050542290u,1050542290u,1050542290u,0},{1058800035u,1058800035u,1058800035u,0},
        {1034416030u,1034416030u,1034416030u,0},{17,206,255},{148,255,39,255},false},
    {"saturation_two",{1071153100u,3198025938u,3198025938u,0},{3206283683u,1068629806u,3206283683u,0},
        {3181899678u,3181899678u,1073053958u,0},{200,100,50},{255,0,71,255},false},
    {"hue_quarter_turn",{1051372203u,3195658131u,1063854736u,0},{1063854736u,1051372203u,3195658131u,0},
        {3195658131u,1063854736u,1051372203u,0},{200,100,50},{88,203,59,255},false},
    {"hue_quarter_turn_other",{1051372203u,3195658131u,1063854736u,0},{1063854736u,1051372203u,3195658131u,0},
        {3195658131u,1063854736u,1051372203u,0},{17,206,255},{188,22,255,255},false},
}};

ShaderArtifact shader_from(const std::filesystem::path& path,uint64_t source_hash) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size>1048576 || size%4)
        throw Error(ErrorCode::invalid_input,"Colour transform test shader size");
    ShaderArtifact result;result.source_hash=source_hash;result.spirv.edit().resize(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(result.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Colour transform test shader read");
    return result;
}
ShaderArtifact shader(const std::filesystem::path& dir,const char* name,uint64_t source_hash) {
    return shader_from(dir/name,source_hash);
}

void put_float(uint8_t* bytes,float value) {
    const auto bits=std::bit_cast<uint32_t>(value);
    for(unsigned i=0;i<4;++i)bytes[i]=uint8_t(bits>>(24-8*i));
}

TexturePacket texture(const Case& test) {
    TexturePacket t;t.width=width;t.height=height;t.row_bytes=width*4;
    t.format=TexturePacket::Format::rgba8;
    t.min_filter=t.mag_filter=TexturePacket::Filter::nearest;
    t.address_u=t.address_v=TexturePacket::Address::clamp;
    t.rgba.resize(size_t(t.row_bytes)*t.height);
    // Alpha is deliberately not one: the program exports its own 1.0.
    const std::array<uint8_t,4> texel{test.source[0],test.source[1],test.source[2],17};
    for(size_t offset=0;offset<t.rgba.size();offset+=4)
        std::memcpy(t.rgba.data()+offset,texel.data(),4);
    return t;
}

DrawPacket fixture(const Case& test,uint64_t frame,const ShaderArtifact& vertex,const ShaderArtifact& pixel) {
    PostfxCapture capture;capture.frame=frame;capture.order=186;capture.cpu_geometry=true;
    capture.vertex_shader_hash=vertex_hash;capture.pixel_shader_hash=pixel_hash;
    capture.raster.color_mask=15;capture.raster.blend_control=0x00010001u;
    capture.textures.push_back(texture(test));
    capture.pixel_constants[128]=test.row0;
    capture.pixel_constants[129]=test.row1;
    capture.pixel_constants[130]=test.row2;
    const float vertices[3][6]={{-.5f,-.5f,1,1,0,0},{float(width)-.5f,-.5f,1,1,1,0},
        {-.5f,float(height)-.5f,1,1,0,1}};
    for(unsigned i=0;i<3;++i)for(unsigned j=0;j<6;++j)
        put_float(capture.guest_vertices.data()+i*24+j*4,vertices[i][j]);
    auto packet=adapt_postfx_capture(std::move(capture),vertex,pixel);
    // Uniform fragment UVs keep the probe independent of screen position.
    const std::array<float,2> uv{.375f,.5f};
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
       packet.textures.size()!=1 || packet.pixel_constants.size()!=3 || !packet.vertex_constants.empty() ||
       packet.vertex_shader.source_hash!=vertex_hash || packet.pixel_shader.source_hash!=pixel_hash ||
       packet.native_texture_mask || packet.blend || packet.depth_test || packet.depth_write ||
       packet.alpha_test || packet.color_write_mask!=15 || packet.scissor!=probe ||
       !packet.initial_clear || packet.initial_clear->color!=background ||
       !packet.initial_color.empty() || !packet.initial_depth.empty())
        throw Error(ErrorCode::invalid_input,"Colour transform fixture packet preflight");
    if(packet.pixel_constants[0]!=test.row0 || packet.pixel_constants[1]!=test.row1 ||
       packet.pixel_constants[2]!=test.row2)
        throw Error(ErrorCode::invalid_input,"Colour transform fixture constants preflight");
    const auto& t=packet.textures[0];
    if(t.format!=TexturePacket::Format::rgba8 || t.dimension!=TexturePacket::Dimension::image_2d ||
       t.width!=width || t.height!=height || t.row_bytes!=width*4 ||
       t.bytes().size()!=size_t(width)*height*4 || !t.mips.empty() ||
       t.min_filter!=TexturePacket::Filter::nearest || t.mag_filter!=TexturePacket::Filter::nearest)
        throw Error(ErrorCode::unsupported,"Colour transform fixture texture preflight");
    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
        std::array<float,2> uv{};std::memcpy(uv.data(),packet.vertices.data()+offset+16,sizeof(uv));
        if(uv!=std::array<float,2>{.375f,.5f})
            throw Error(ErrorCode::invalid_input,"Colour transform fixture uniform UV preflight");
    }
}

unsigned differences(const Image& image,const Case& test,unsigned& maximum,unsigned& outside) {
    if(image.width!=width || image.height!=height || image.samples!=1 ||
       image.rgba.size()!=size_t(width)*height*4)
        throw Error(ErrorCode::readback,"Colour transform fixture readback shape");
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
            different|=delta>(selected && channel<3?(test.exact?0u:1u):0u);
        }
        if(selected)wrong+=different;else outside+=different;
    }
    return wrong;
}
}

int main(int argc,char** argv) {try {
    const bool cpu_only=argc>=3 && std::string_view(argv[1])=="--preflight";
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!cpu_only && (!enabled || std::string_view(enabled)!="1"))return 77;
    if(cpu_only?argc!=3:(argc!=2 && argc!=3))
        throw Error(ErrorCode::invalid_input,"Expected [--preflight] shader directory [old pixel spv]");
    const std::filesystem::path dir=argv[cpu_only?2:1];
    const bool old_arm=!cpu_only && argc==3;
    const auto vertex=shader(dir,"postfx_downsample.vert.spv",vertex_hash);
    auto pixel=shader(dir,"postfx_color_transform.frag.spv",pixel_hash);
    if(old_arm) {
        // The pre-change hardcoded-shader artifact. The captured-row cases
        // agree with the recovered contract by construction; every other
        // case must fail, which is the discrimination proof for this unit.
        pixel=shader_from(argv[2],pixel_hash);
    }
    for(size_t i=0;i<cases.size();++i)preflight(fixture(cases[i],i+1,vertex,pixel),cases[i]);
    if(cpu_only) {
        std::cout<<"colour transform preflight cases="<<cases.size()
            <<" texture_shape=1040x584 rgba8=true captured_rows=true real_vulkan=false\n";
        return 0;
    }
    RenderSession session;unsigned failed=0;
    for(size_t i=0;i<cases.size();++i) {
        const auto& test=cases[i];auto packet=fixture(test,i+1,vertex,pixel);
        const auto before=session.completed_submissions();
        const auto image=session.render_postfx_stage(packet,false,true);
        const bool submitted=session.completed_submissions()==before+1;
        unsigned maximum=0,outside=0;const auto wrong=differences(image,test,maximum,outside);
        const bool passed=submitted && !wrong && !outside;
        // In the old-shader arm the captured-row cases are expected to keep
        // passing (they agree by construction), identity_black passes because
        // both programs clamp black+offsets to zero, and every other case is
        // the discrimination proof for this unit.
        const bool captured_row=test.row0[0]==1064632472u && test.row0[1]==1046613410u;
        const bool old_shader_agrees=captured_row || std::string_view(test.name)=="identity_black";
        const bool recorded=old_arm?(old_shader_agrees?passed:!passed):passed;
        failed+=!recorded;
        const size_t first=(size_t(probe[1])*width+probe[0])*4;
        std::cout<<"colour transform arm="<<(old_arm?"old-hardcode":"production")
            <<" case="<<test.name<<" expected=";
        for(unsigned channel=0;channel<4;++channel)
            std::cout<<(channel?",":"")<<unsigned(test.expected[channel]);
        std::cout<<" actual=";
        for(unsigned channel=0;channel<4;++channel)
            std::cout<<(channel?",":"")<<unsigned(image.rgba[first+channel]);
        std::cout<<" max_error="<<maximum<<" wrong_probe_pixels="<<wrong
            <<" changed_outside="<<outside<<" passed="<<passed<<" recorded="<<recorded<<'\n';
        session.retire_frame();
    }
    std::cout<<"colour transform cases="<<cases.size()<<" arm="<<(old_arm?"old-hardcode":"production")
        <<" failed="<<failed<<'\n';
    return failed?1:0;
} catch(const std::exception& error) {
    std::cerr<<"colour transform test error: "<<error.what()<<'\n';return 1;
} }