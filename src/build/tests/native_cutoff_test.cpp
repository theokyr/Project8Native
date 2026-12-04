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
constexpr uint32_t source_width=260,source_height=146;
constexpr uint64_t vertex_hash=0x11215C54F02E6FF6ull;
constexpr uint64_t pixel_hash=0x1B890C65197D3C74ull;
constexpr uint32_t identity_blend=0x00010001u,captured_blend=0x01060106u;
constexpr std::array<uint8_t,4> background{17,33,65,49};
constexpr std::array<int32_t,4> probe{9,11,17,19};

struct Case {
    const char* name;
    std::array<uint8_t,4> source;
    std::array<float,4> modulation;
    uint8_t exposure_alpha;
    float cutoff;
    std::array<uint8_t,4> expected_export,expected_blend;
};

// Independently calculated literal results for the actual RGBA8 input bytes.
// The modulated case uses E=85/255: its blue export is 13*(2/3) byte units,
// and alpha is exactly 32/255. Blending consumes that unquantized export,
// then rounds once; it does not consume expected_export's rounded blue 9.
// All unblended alpha results are exact byte values (the only nonidentity
// alpha modulation halves the even source byte64). No CPU cutoff oracle runs.
constexpr std::array<Case,8> cases{{
    {"positive_remaining_modulated",{204,102,52,64},{.5f,1,.25f,.5f},85,1,
        {68,68,9,32},{26,42,66,53}},
    {"exposure_zero",{102,51,26,255},{1,1,1,1},0,1,
        {102,51,26,255},{119,84,91,255}},
    {"exposure_equal_cutoff",{102,51,26,128},{1,1,1,1},255,1,
        {0,0,0,128},{17,33,65,113}},
    {"exposure_above_cutoff",{102,51,26,128},{1,1,1,1},192,.25f,
        {0,0,0,128},{17,33,65,113}},
    {"mask_upper_clamp",{102,51,26,128},{1,1,1,1},0,2,
        {102,51,26,128},{68,59,78,113}},
    {"transparent_rgb_not_alpha",{204,102,51,0},{1,1,1,1},0,1,
        {204,102,51,0},{17,33,65,49}},
    {"low_alpha_not_max_rgb",{204,102,51,64},{1,1,1,1},0,1,
        {204,102,51,64},{68,59,78,65}},
    {"mask_lower_clamp",{64,32,16,192},{1,1,1,1},0,-.5f,
        {0,0,0,192},{17,33,65,194}},
}};

ShaderArtifact shader(const std::filesystem::path& dir,const char* name,uint64_t source_hash) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size>1048576 || size%4)
        throw Error(ErrorCode::invalid_input,"Cutoff test shader size");
    ShaderArtifact result;result.source_hash=source_hash;result.spirv.edit().resize(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(result.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Cutoff test shader read");
    return result;
}

void put_float(uint8_t* bytes,float value) {
    const auto bits=std::bit_cast<uint32_t>(value);
    for(unsigned i=0;i<4;++i)bytes[i]=uint8_t(bits>>(24-8*i));
}

TexturePacket texture(const Case& test,bool exposure) {
    TexturePacket t;t.width=exposure?1:source_width;t.height=exposure?1:source_height;
    t.row_bytes=t.width*4;t.format=TexturePacket::Format::rgba8;
    t.min_filter=t.mag_filter=TexturePacket::Filter::nearest;
    t.address_u=t.address_v=TexturePacket::Address::clamp;
    t.rgba.resize(size_t(t.row_bytes)*t.height);
    // Unrelated exposure RGB values make the fixture sensitive to accidentally
    // sampling a color channel instead of the required exposure alpha.
    const auto texel=exposure?std::array<uint8_t,4>{7,113,239,test.exposure_alpha}:test.source;
    for(size_t offset=0;offset<t.rgba.size();offset+=4)
        std::memcpy(t.rgba.data()+offset,texel.data(),4);
    return t;
}

DrawPacket fixture(const Case& test,bool blended,uint64_t frame,
                   const ShaderArtifact& vertex,const ShaderArtifact& pixel) {
    PostfxCapture capture;capture.frame=frame;capture.order=184;capture.cpu_geometry=true;
    capture.vertex_shader_hash=vertex_hash;capture.pixel_shader_hash=pixel_hash;
    capture.raster.color_mask=15;capture.raster.blend_control=blended?captured_blend:identity_blend;
    capture.textures.push_back(texture(test,false));capture.textures.push_back(texture(test,true));
    capture.pixel_constants[128]=std::bit_cast<std::array<uint32_t,4>>(test.modulation);
    capture.pixel_constants[255]=std::array<uint32_t,4>{std::bit_cast<uint32_t>(test.cutoff),0,0,0};
    const float vertices[3][6]={{-.5f,-.5f,1,1,0,0},{float(width)-.5f,-.5f,1,1,1,0},
        {-.5f,float(height)-.5f,1,1,0,1}};
    for(unsigned i=0;i<3;++i)for(unsigned j=0;j<6;++j)
        put_float(capture.guest_vertices.data()+i*24+j*4,vertices[i][j]);
    auto packet=adapt_postfx_capture(std::move(capture),vertex,pixel);
    // The adapter supplies production geometry, UVs, texture bindings,
    // constants and raster decoding. Restrict work to an interior probe while
    // preserving the admitted source/target extents and a nonzero destination.
    packet.scissor=probe;
    packet.initial_clear=DrawPacket::AttachmentClear{background,.75f,0};
    return packet;
}

void preflight(const DrawPacket& packet,const Case& test,bool blended) {
    validate_packet(packet);
    if(packet.abi!=DrawPacket::Abi::postfx_downsample_v1 || packet.width!=width ||
       packet.height!=height || packet.samples!=1 || packet.stride!=24 || packet.vertices.size()!=96 ||
       packet.textures.size()!=2 || packet.pixel_constants.size()!=2 || !packet.vertex_constants.empty() ||
       packet.vertex_shader.source_hash!=vertex_hash || packet.pixel_shader.source_hash!=pixel_hash ||
       packet.native_texture_mask || packet.blend!=blended || packet.depth_test || packet.depth_write ||
       packet.alpha_test || packet.color_write_mask!=15 || packet.scissor!=probe ||
       !packet.initial_clear || packet.initial_clear->color!=background ||
       !packet.initial_color.empty() || !packet.initial_depth.empty())
        throw Error(ErrorCode::invalid_input,"Cutoff fixture packet preflight");
    const auto modulation=std::bit_cast<std::array<uint32_t,4>>(test.modulation);
    const std::array<uint32_t,4> cutoff{std::bit_cast<uint32_t>(test.cutoff),0,0,0};
    if(packet.pixel_constants[0]!=modulation || packet.pixel_constants[1]!=cutoff)
        throw Error(ErrorCode::invalid_input,"Cutoff fixture constants preflight");
    for(const auto& channel:{packet.color_blend,packet.alpha_blend}) {
        const auto source=blended?DrawPacket::BlendFactor::source_alpha:DrawPacket::BlendFactor::one;
        const auto destination=blended?DrawPacket::BlendFactor::one:DrawPacket::BlendFactor::zero;
        if(channel.source!=source || channel.destination!=destination ||
           channel.operation!=DrawPacket::BlendOperation::add)
            throw Error(ErrorCode::invalid_input,"Cutoff fixture blend decoding preflight");
    }
    for(unsigned slot=0;slot<2;++slot) {
        const auto& t=packet.textures[slot];const uint32_t w=slot?1:source_width,h=slot?1:source_height;
        if(t.format!=TexturePacket::Format::rgba8 || t.dimension!=TexturePacket::Dimension::image_2d ||
           t.width!=w || t.height!=h || t.row_bytes!=w*4 || t.bytes().size()!=size_t(w)*h*4 ||
           !t.mips.empty() || t.min_filter!=TexturePacket::Filter::nearest ||
           t.mag_filter!=TexturePacket::Filter::nearest)
            throw Error(ErrorCode::unsupported,"Cutoff fixture texture preflight");
    }
}

unsigned differences(const Image& image,const Case& test,bool blended,
                     unsigned& maximum_rgb,unsigned& maximum_alpha,unsigned& outside) {
    if(image.width!=width || image.height!=height || image.samples!=1 ||
       image.rgba.size()!=size_t(width)*height*4)
        throw Error(ErrorCode::readback,"Cutoff fixture readback shape");
    unsigned wrong=0;maximum_rgb=maximum_alpha=outside=0;
    for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x) {
        const bool selected=x>=uint32_t(probe[0]) && x<uint32_t(probe[2]) &&
            y>=uint32_t(probe[1]) && y<uint32_t(probe[3]);
        const auto& expected=selected?(blended?test.expected_blend:test.expected_export):background;
        bool different=false;
        for(unsigned channel=0;channel<4;++channel) {
            const auto delta=unsigned(std::abs(int(image.rgba[(size_t(y)*width+x)*4+channel])-int(expected[channel])));
            if(selected) {
                auto& maximum=channel<3?maximum_rgb:maximum_alpha;maximum=std::max(maximum,delta);
            }
            // RGB conversion and blended alpha's D.a+F.a*F.a may round by one
            // UNORM unit. The unblended literal alpha bytes and every untouched
            // destination channel must remain exact.
            different|=delta>(selected && (channel<3 || blended)?1u:0u);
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
    const auto pixel=shader(dir,"postfx_cutoff.frag.spv",pixel_hash);
    // Every CPU check exercises an actual production adapter packet and
    // supplied shader pair before constructing any Vulkan session.
    for(size_t i=0;i<cases.size();++i)for(bool blended:{false,true})
        preflight(fixture(cases[i],blended,i*2+unsigned(blended)+1,vertex,pixel),cases[i],blended);
    if(cpu_only) {
        std::cout<<"cutoff preflight numeric_cases="<<cases.size()<<" packets="<<cases.size()*2
            <<" source=260x146 exposure=1x1 target=1040x584 real_vulkan=false\n";
        return 0;
    }
    RenderSession session;unsigned failed=0;
    for(size_t i=0;i<cases.size();++i)for(bool blended:{false,true}) {
        const auto& test=cases[i];auto packet=fixture(test,blended,i*2+unsigned(blended)+1,vertex,pixel);
        const auto before=session.completed_submissions();
        const auto image=session.render_postfx_stage(packet,false,true);
        const bool submitted=session.completed_submissions()==before+1;
        unsigned maximum_rgb=0,maximum_alpha=0,outside=0;
        const auto wrong=differences(image,test,blended,maximum_rgb,maximum_alpha,outside);
        const bool passed=submitted && !wrong && !outside;failed+=!passed;
        const size_t first=(size_t(probe[1])*width+probe[0])*4;
        const auto& expected=blended?test.expected_blend:test.expected_export;
        std::cout<<"cutoff case="<<test.name<<" blended="<<blended<<" expected=";
        for(unsigned channel=0;channel<4;++channel)std::cout<<(channel?",":"")<<unsigned(expected[channel]);
        std::cout<<" actual=";
        for(unsigned channel=0;channel<4;++channel)
            std::cout<<(channel?",":"")<<unsigned(image.rgba[first+channel]);
        std::cout<<" max_rgb_error="<<maximum_rgb<<" max_alpha_error="<<maximum_alpha
            <<" wrong_probe_pixels="<<wrong<<" changed_outside="<<outside<<" passed="<<passed<<'\n';
        session.retire_frame();
    }
    std::cout<<"cutoff GPU numeric_cases="<<cases.size()<<" cases="<<cases.size()*2
        <<" failures="<<failed<<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return failed?1:0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
