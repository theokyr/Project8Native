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
constexpr uint64_t pixel_hash=0x1A446F06C114E88Cull;
constexpr std::array<uint8_t,4> background{31,79,151,173};
constexpr std::array<int32_t,4> probe{9,11,17,19};
// The captured DoF-chain state (frame2257): alpha test GREATER, reference
// zero, depth writes on. The adapter drops both deviations; the packet is
// byte-equal because alpha==0 blends to the destination and the depth writes
// land in a surface the next frame's scene redraws.
constexpr std::uint32_t dof_color_control=0x8700000cu,dof_depth_control=0x708574u,dof_blend=0x07060706u;

struct Case {
    const char* name;
    float depth,strength,z,w;
    std::array<uint8_t,3> blur;
    std::array<uint8_t,4> expected;
    bool exact;
};

// blend: source-alpha / inverse-source-alpha over the cleared destination
// (clear alpha 173/255). All values are exact FP32 chains from the contract:
// projected = depth*c53.z+c53.w, reciprocal, amount = sat((recip-c54.w)*
// (1/c54.z)), alpha = c54.y*amount, result.a = alpha*alpha + dst.a*(1-alpha).
// The first two cases carry the captured c53/c54 words; the strong-blur cases
// use exactly representable half/unit scales. The pre-change binary has no
// recipe for this program and cannot prepare any case.
constexpr std::array<std::uint32_t,4> captured_depth_row{2147483648u,0u,3240099425u,1092616190u};
constexpr std::array<Case,7> cases{{
    {"captured_noop",.5f,1,80300,100,{200,100,50},{31,79,151,173},true},
    {"captured_shallow",.99f,1,80300,100,{200,100,50},{31,79,151,173},true},
    {"half_scale",.5f,1,2,0,{200,100,50},{48,81,141,158},false},
    {"zero_depth_half",0,1,2,0,{200,100,50},{39,80,146,165},false},
    {"full_blur",1,1,1,0,{200,100,50},{200,100,50,255},true},
    {"double_strength",.5f,2,2,0,{200,100,50},{65,83,131,149},false},
    {"strength_zero",.5f,0,2,0,{200,100,50},{31,79,151,173},true},
}};

ShaderArtifact shader(const std::filesystem::path& dir,const char* name,uint64_t source_hash) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size>1048576 || size%4)
        throw Error(ErrorCode::invalid_input,"DoF composite test shader size");
    ShaderArtifact result;result.source_hash=source_hash;result.spirv.edit().resize(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(result.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"DoF composite test shader read");
    return result;
}

void put_float(uint8_t* bytes,float value) {
    const auto bits=std::bit_cast<uint32_t>(value);
    for(unsigned i=0;i<4;++i)bytes[i]=uint8_t(bits>>(24-8*i));
}

TexturePacket texture(const Case& test,bool depth) {
    TexturePacket t;t.width=depth?1040u:260u;t.height=depth?584u:146u;t.row_bytes=t.width*4;
    t.format=depth?TexturePacket::Format::r32_float:TexturePacket::Format::rgba8;
    t.min_filter=t.mag_filter=TexturePacket::Filter::nearest;
    t.address_u=t.address_v=TexturePacket::Address::clamp;
    t.rgba.resize(size_t(t.row_bytes)*t.height);
    // R32 payloads use native float storage. The blur texture's alpha is
    // deliberately non-one: the program exports its own amount alpha.
    const auto texel=depth?std::bit_cast<std::array<uint8_t,4>>(test.depth):
        std::array<uint8_t,4>{test.blur[0],test.blur[1],test.blur[2],17};
    for(size_t offset=0;offset<t.rgba.size();offset+=4)
        std::memcpy(t.rgba.data()+offset,texel.data(),4);
    return t;
}

DrawPacket fixture(const Case& test,uint64_t frame,const ShaderArtifact& vertex,const ShaderArtifact& pixel) {
    PostfxCapture capture;capture.frame=frame;capture.order=1694;capture.cpu_geometry=true;
    capture.vertex_shader_hash=vertex_hash;capture.pixel_shader_hash=pixel_hash;
    capture.raster.color_mask=15;capture.raster.blend_control=dof_blend;
    capture.raster.color_control=dof_color_control;capture.raster.depth_control=dof_depth_control;
    capture.textures.push_back(texture(test,true));capture.textures.push_back(texture(test,false));
    capture.pixel_constants[53]=captured_depth_row;
    capture.pixel_constants[54]={std::bit_cast<uint32_t>(-1.2468983186408877e-05f),
        std::bit_cast<uint32_t>(test.strength),std::bit_cast<uint32_t>(test.z),
        std::bit_cast<uint32_t>(test.w)};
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
       packet.textures.size()!=2 || packet.pixel_constants.size()!=2 || !packet.vertex_constants.empty() ||
       packet.vertex_shader.source_hash!=vertex_hash || packet.pixel_shader.source_hash!=pixel_hash ||
       packet.native_texture_mask || !packet.blend || packet.depth_test || packet.depth_write ||
       packet.alpha_test || packet.color_write_mask!=15 || packet.scissor!=probe ||
       !packet.initial_clear || packet.initial_clear->color!=background ||
       !packet.initial_color.empty() || !packet.initial_depth.empty())
        throw Error(ErrorCode::invalid_input,"DoF composite fixture packet preflight");
    if(packet.pixel_constants[1][1]!=std::bit_cast<uint32_t>(test.strength) ||
       packet.pixel_constants[1][2]!=std::bit_cast<uint32_t>(test.z) ||
       packet.pixel_constants[1][3]!=std::bit_cast<uint32_t>(test.w) ||
       packet.pixel_constants[0]!=captured_depth_row)
        throw Error(ErrorCode::invalid_input,"DoF composite fixture constants preflight");
    if(packet.color_blend.source!=DrawPacket::BlendFactor::source_alpha ||
       packet.color_blend.destination!=DrawPacket::BlendFactor::inverse_source_alpha ||
       packet.alpha_blend.source!=DrawPacket::BlendFactor::source_alpha ||
       packet.alpha_blend.destination!=DrawPacket::BlendFactor::inverse_source_alpha)
        throw Error(ErrorCode::invalid_input,"DoF composite fixture blend preflight");
    for(unsigned slot=0;slot<2;++slot) {
        const auto& t=packet.textures[slot];
        const auto expected=slot?TexturePacket::Format::rgba8:TexturePacket::Format::r32_float;
        const auto expected_width=slot?260u:1040u,expected_height=slot?146u:584u;
        if(t.format!=expected || t.dimension!=TexturePacket::Dimension::image_2d ||
           t.width!=expected_width || t.height!=expected_height || t.row_bytes!=expected_width*4 ||
           t.bytes().size()!=size_t(expected_width)*expected_height*4 || !t.mips.empty() ||
           t.min_filter!=TexturePacket::Filter::nearest || t.mag_filter!=TexturePacket::Filter::nearest)
            throw Error(ErrorCode::unsupported,"DoF composite fixture texture preflight");
    }
}

unsigned differences(const Image& image,const Case& test,unsigned& maximum,unsigned& outside) {
    if(image.width!=width || image.height!=height || image.samples!=1 ||
       image.rgba.size()!=size_t(width)*height*4)
        throw Error(ErrorCode::readback,"DoF composite fixture readback shape");
    unsigned wrong=0;maximum=outside=0;
    for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x) {
        const bool selected=x>=uint32_t(probe[0]) && x<uint32_t(probe[2]) &&
            y>=uint32_t(probe[1]) && y<uint32_t(probe[3]);
        const auto& expected=selected?test.expected:background;
        bool different=false;
        for(unsigned channel=0;channel<4;++channel) {
            const auto delta=unsigned(std::abs(int(image.rgba[(size_t(y)*width+x)*4+channel])-int(expected[channel])));
            if(selected)maximum=std::max(maximum,delta);
            // RGB float-to-UNORM rounding may differ by one unit; the alpha
            // export and untouched attachment contents must remain exact.
            different|=delta>(selected && channel<3?(test.exact?0u:1u):0u);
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
    const auto pixel=shader(dir,"postfx_dof_composite.frag.spv",pixel_hash);
    for(size_t i=0;i<cases.size();++i)preflight(fixture(cases[i],i+1,vertex,pixel),cases[i]);
    if(cpu_only) {
        std::cout<<"dof composite preflight cases="<<cases.size()
            <<" texture_shape=1040x584_r32f_plus_260x146_rgba8=true captured_params=true real_vulkan=false\n";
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
        std::cout<<"dof composite case="<<test.name<<" expected=";
        for(unsigned channel=0;channel<4;++channel)
            std::cout<<(channel?",":"")<<unsigned(test.expected[channel]);
        std::cout<<" actual=";
        for(unsigned channel=0;channel<4;++channel)
            std::cout<<(channel?",":"")<<unsigned(image.rgba[first+channel]);
        std::cout<<" max_error="<<maximum<<" wrong_probe_pixels="<<wrong
            <<" changed_outside="<<outside<<" passed="<<passed<<'\n';
        session.retire_frame();
    }
    std::cout<<"dof composite GPU cases="<<cases.size()<<" failures="<<failed
        <<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return failed?1:0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
