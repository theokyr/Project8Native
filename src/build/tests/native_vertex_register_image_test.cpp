// The vertex register-image packet.
//
// A translated vertex program reads the guest register image directly, so this
// form carries no hand-authored layout and no CPU clip position. The case that
// matters is that the image, the vertex constants and the program's own
// position export are wired: a single triangle whose transform is derived from
// the program's own ALU must land where that derivation says it lands, and an
// interpolator it exports must reach the fragment.
#include "native_renderer/scene_vertex_image_capture.h"
#include "native_renderer/title_scene_indices.h"
#include "native_renderer/renderer.h"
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
constexpr uint64_t vertex_hash=0x73C8BD389EA6726Dull;
constexpr uint64_t pixel_hash=0x53B2D961BB44A996ull;
ShaderArtifact shader(const std::filesystem::path& dir,const char* name,uint64_t hash) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);
    const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Vertex image shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Vertex image shader read");
    s.source_hash=hash;
    return s;
}
void word(std::vector<uint8_t>& bytes,size_t offset,uint32_t value) {
    for(int shift=0;shift<32;shift+=8)bytes[offset+shift/8]=uint8_t(value>>shift);
}
// 10_11_11: 11-bit x, 11-bit y, 10-bit z, each signed and normalized.
uint32_t pack_10_11_11(int x,int y,int z) {
    return uint32_t(x&0x7ff)|uint32_t(y&0x7ff)<<11|uint32_t(z&0x3ff)<<22;
}
float normalized(int value,int bits) { return float(value)/float((1u<<(bits-1))-1); }
// The cretepark ground declaration set: a full 32_32_32 position fetch followed
// by five minis sharing its addressing, exactly as the guest declares them.
TitleShaderResources ground_resource() {
    auto declaration=[](uint32_t destination,uint32_t offset,uint32_t format,
                        std::array<uint32_t,4> swizzle,bool mini) {
        TitleVertexFetch d;d.fetch=95;d.stride_words=8;d.offset_words=int32_t(offset);
        d.format=format;d.destination_register=destination;d.swizzle=swizzle;d.mini=mini;
        d.is_signed=format!=6;d.is_normalized=!(format==31||format==37||format==57);
        return d;
    };
    TitleShaderResources r;
    r.fetches.push_back(declaration(8,0,57,{0,1,2,7},false));
    r.fetches.push_back(declaration(0,3,16,{0,1,2,7},true));
    r.fetches.push_back(declaration(10,4,16,{0,1,2,7},true));
    r.fetches.push_back(declaration(2,5,6,{2,1,0,3},true));
    r.fetches.push_back(declaration(1,6,31,{1,0,0,0},true));
    r.fetches.push_back(declaration(3,7,31,{1,0,0,0},true));
    return r;
}
// Two 32-byte rows. Register 8 is the guest position the program transforms and
// register 0 is the direction the probe's interpolator is drawn from.
//
// The transform is read off the program's own ALU:
//   r4  = r8.y * c225.wzyx
//   r4  = r8.x * c224.xzwy + r4.wyxz
//   r4  = r8.z * c226.yzxw + r4.wyxz
//   pos = r4.zxyw + c227
// c224=(1,0,0,0), c225=(0,0,1,0), c226=0 and c227=(0,0,0.5,1) therefore give
// pos = (r8.x, r8.y, 0.5, 1) for every vertex.
std::vector<uint8_t> ground_stream(int direction_x) {
    std::vector<uint8_t> bytes(4*32,0);
    const float positions[4][3]={{-1.f,-1.f,0.f},{1.f,-1.f,0.f},{-1.f,1.f,0.f},{1.f,1.f,0.f}};
    for(size_t vertex=0;vertex<4;++vertex) {
        const size_t base=vertex*32;
        for(size_t component=0;component<3;++component)
            word(bytes,base+component*4,std::bit_cast<uint32_t>(positions[vertex][component]));
        word(bytes,base+12,pack_10_11_11(direction_x,0,0));
        word(bytes,base+16,pack_10_11_11(0,0,0));
        word(bytes,base+20,0xff808080u);
        word(bytes,base+24,0x3c00u);
        word(bytes,base+28,0x3c00u);
    }
    return bytes;
}
SceneVertexImageCapture capture(const std::filesystem::path& dir,int direction_x) {
    SceneVertexImageCapture c;
    c.frame=1;c.order=3;
    c.vertex_shader_hash=vertex_hash;c.pixel_shader_hash=pixel_hash;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;
    c.viewport={0,0,8,8,0,1};
    // 0x700736: stencil off, depth test and write on, zfunc less_equal.
    // 0x87000c04: alpha test off. 0x00010001 is the identity blend pair.
    c.depth_control=0x700736;c.color_control=0x87000c04;c.blend_control=0x00010001;
    c.color_mask=15;c.mode_control=4;c.alpha_reference_bits=0;
    for(uint16_t index:{0,1,2,3}) {c.indices.push_back(uint8_t(index));c.indices.push_back(0);}
    c.native_indices=prepare_title_scene_indices(c.indices,6,2,0,0,0,0,0,3);
    c.vertex_constants[224][0]=std::bit_cast<uint32_t>(1.f);
    c.vertex_constants[225][2]=std::bit_cast<uint32_t>(1.f);
    c.vertex_constants[227][2]=std::bit_cast<uint32_t>(drawn_depth);
    c.vertex_constants[227][3]=std::bit_cast<uint32_t>(1.f);
    // o0 is r5.xyzz maxed, and r5 accumulates r0 through c216 and c218. With
    // both set to one, o0.x is the direction fetch's y plus its z.
    c.vertex_constants[216][0]=c.vertex_constants[216][1]=c.vertex_constants[216][2]=
        std::bit_cast<uint32_t>(1.f);
    c.vertex_constants[218][0]=c.vertex_constants[218][1]=c.vertex_constants[218][2]=
        std::bit_cast<uint32_t>(1.f);
    const auto stream=ground_stream(direction_x);
    c.native_feed=prepare_title_vertex_feed(ground_resource(),
        {std::span<const uint8_t>{},stream},{0,0});
    c.vertices.assign(reinterpret_cast<const uint8_t*>(c.native_feed->values.data()),
        reinterpret_cast<const uint8_t*>(c.native_feed->values.data())+
        c.native_feed->values.size()*sizeof(float));
    for(size_t k=0;k<2;++k) {
        TexturePacket shadow;shadow.width=shadow.height=1;shadow.row_bytes=4;
        shadow.format=TexturePacket::Format::d24fs8_bits;shadow.rgba.resize(4);
        c.assets.push_back(std::move(shadow));
    }
    return c;
}
void verify_shape(const std::filesystem::path& dir) {
    auto packet=adapt_scene_vertex_image_capture(capture(dir,0),
        shader(dir,"retail_vertex_73c8.vert.spv",vertex_hash),shader(dir,"scene_vertex_image_probe.frag.spv",pixel_hash));
    if(!packet.vertex_register_image || packet.abi!=DrawPacket::Abi::scene_material_v1)
        throw Error(ErrorCode::invalid_input,"Vertex register image form");
    if(packet.stride!=176 || packet.vertices.size()!=packet.stride*4)
        throw Error(ErrorCode::invalid_input,("Vertex register image stride="+
            std::to_string(packet.stride)+" bytes="+std::to_string(packet.vertices.size())).c_str());
    if(packet.indices.size()!=6)
        throw Error(ErrorCode::invalid_input,"Vertex register image index count");
    if(packet.textures.size()!=2)
        throw Error(ErrorCode::invalid_input,"Vertex register image texture count");
    if(!packet.depth_test || !packet.depth_write || packet.depth_compare!=DrawPacket::Compare::less_equal)
        throw Error(ErrorCode::invalid_input,"Vertex register image depth state");
    if(packet.alpha_test || packet.blend || packet.color_write_mask!=15)
        throw Error(ErrorCode::invalid_input,"Vertex register image colour state");
    if(packet.vertex_constants.size()!=256 || packet.pixel_constants.size()!=256)
        throw Error(ErrorCode::invalid_input,"Vertex register image constant banks");
    // Refusals: a state the packet cannot express is named, not approximated.
    auto rejects=[&](auto change,const char* label) {
        auto c=capture(dir,0);change(c);
        try {
            adapt_scene_vertex_image_capture(std::move(c),
                shader(dir,"retail_vertex_73c8.vert.spv",vertex_hash),shader(dir,"scene_vertex_image_probe.frag.spv",pixel_hash));
        } catch(const Error&) {return;}
        throw Error(ErrorCode::invalid_input,std::string("Vertex register image accepted ")+label);
    };
    rejects([](auto& c){c.depth_control|=1u;},"stencil");
    rejects([](auto& c){c.depth_control=(c.depth_control&~(7u<<4))|(2u<<4);},"an equal depth test");
    rejects([](auto& c){c.vertices.pop_back();},"a truncated image");
    rejects([](auto& c){c.pixel_shader_hash=0;},"a mismatched pixel identity");
    rejects([](auto& c){c.assets[1].format=TexturePacket::Format::bc1_rgba;},"a cascade codec that is not depth");
    rejects([](auto& c){c.assets.insert(c.assets.begin(),c.assets.back());},"an asset after a cascade");
    rejects([](auto& c){c.viewport[2]=0;},"an empty viewport");
    rejects([](auto& c){c.primitive=5;},"a non-triangle primitive");
}
unsigned render(const std::filesystem::path& dir,int direction_x,bool expect_red,unsigned& depth_wrong) {
    auto packet=adapt_scene_vertex_image_capture(capture(dir,direction_x),
        shader(dir,"retail_vertex_73c8.vert.spv",vertex_hash),shader(dir,"scene_vertex_image_probe.frag.spv",pixel_hash));
    packet.initial_color.clear();packet.initial_depth.clear();
    packet.initial_clear=DrawPacket::AttachmentClear{{31,79,151,173},clear_depth,0};
    RenderSession session;
    const auto image=session.render_pass(std::span(&packet,1));
    session.retire_frame();
    if(image.sample_rgba.size()!=512 || image.depth.size()!=128)
        throw Error(ErrorCode::readback,"Vertex register image readback shape");
    unsigned colour_wrong=0;
    depth_wrong=0;
    for(size_t sample=0;sample<128;++sample) {
        const bool covered=std::abs(image.depth[sample]-drawn_depth)<1e-3f;
        if(!covered && std::abs(image.depth[sample]-clear_depth)>1e-3f)++depth_wrong;
        if(!covered)continue;
        const uint8_t* rgba=image.sample_rgba.data()+sample*4;
        const bool red=rgba[0]>128;
        if(red!=expect_red)++colour_wrong;
    }
    return colour_wrong;
}
}
int main(int argc,char** argv) {
    try {
        if(argc<2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
        const std::filesystem::path dir=argv[1];
        verify_shape(dir);
        const auto* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
        if(!enabled || std::string_view(enabled)!="1")return 77;
        unsigned depth_wrong=0;
        const unsigned above=render(dir,900,true,depth_wrong);
        const unsigned depth_above=depth_wrong;
        const unsigned below=render(dir,300,false,depth_wrong);
        const unsigned depth_below=depth_wrong;
        if(above || below || depth_above || depth_below) {
            std::cerr<<"Vertex register image mismatches colour_above="<<above
                     <<" colour_below="<<below<<" depth_above="<<depth_above
                     <<" depth_below="<<depth_below<<'\n';
            return 1;
        }
        return 0;
    } catch(const std::exception& e) {
        std::cerr<<"Vertex register image test: "<<e.what()<<'\n';
        return 1;
    }
}
