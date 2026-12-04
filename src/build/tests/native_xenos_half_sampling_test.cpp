#include "native_renderer/renderer.h"
#include "native_renderer/title_scene_attributes.h"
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
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw Error(ErrorCode::invalid_input,"Half sampling shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Half sampling shader read");return s;
}
float value(uint16_t h) {
    const int e=(h>>10)&31;
    return std::copysign(e?std::ldexp(1.f+float(h&1023)/1024.f,e-15):0.f,h&0x8000?-1.f:1.f);
}
constexpr std::array<std::array<uint16_t,2>,8> encodings={{{0x7bff,0x7c00},{0xfc00,0x7c00},
    {0xffff,0x7fff},{0x7e35,0xfe35},{0x0001,0x83ff},{0x8000,0},{0x3400,0xb800},{0xffff,0x3c00}}};
struct Vertex {std::array<float,4> p;uint32_t color;std::array<float,2> uv;};
static_assert(sizeof(Vertex)==28);
std::array<double,4> sample(const TexturePacket& t,float u,float v,bool linear,bool repeat) {
    const auto address=[&](int x){return repeat?((x%4)+4)%4:std::clamp(x,0,3);};
    const float x=u*4-(linear?.5f:0),y=v*4-(linear?.5f:0);
    const int ix=int(std::floor(x)),iy=int(std::floor(y));
    const float fx=linear?x-std::floor(x):0,fy=linear?y-std::floor(y):0;
    std::array<double,4> out{};
    for(unsigned dy=0;dy<(linear?2u:1u);++dy)for(unsigned dx=0;dx<(linear?2u:1u);++dx) {
        const double w=(dx?fx:1-fx)*(dy?fy:1-fy);
        for(unsigned c=0;c<4;++c)out[c]+=t.rgba[(address(iy+dy)*4+address(ix+dx))*4+c]*w;
    }
    return out;
}
}
int main(int argc,char** argv) {try {
    const auto* enable=std::getenv("THPS_NATIVE_VULKAN_TESTS");if(!enable || std::string_view(enable)!="1")return 77;
    if(argc!=2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
    RenderSession session;unsigned cases=0,failed=0;
    for(unsigned kind=0;kind<encodings.size();++kind)for(bool gradient:{false,true})for(bool scaled:{false,true})
    for(bool repeat:{false,true})for(bool linear:{false,true})for(bool owned:{false,true})for(unsigned samples:{1u,2u}) {
        // Dyadic offsets keep the large affine gradients exactly representable,
        // isolating conversion/sampling from unspecified interpolation rounding.
        const auto words=encodings[kind];const float scale=scaled?1.f/65536:1.f;
        std::vector<uint8_t> raw(16);std::array<Vertex,4> vertices{};std::array<std::array<float,2>,4> want{};
        for(unsigned i=0;i<4;++i){const auto u=words[gradient?(i&1):0],v=words[gradient?1-(i>>1):1];
            raw[i*4]=uint8_t(u>>8);raw[i*4+1]=uint8_t(u);raw[i*4+2]=uint8_t(v>>8);raw[i*4+3]=uint8_t(v);
            want[i]={value(u)*scale+.125f,value(v)*scale-.25f};
        }
        TitleShaderResources plan;TitleVertexFetch d;d.fetch=95;d.stride_words=1;d.format=31;d.is_signed=true;plan.fetches.push_back(d);
        const auto attributes=owned?prepare_title_scene_attributes(plan,{std::span<const uint8_t>{},raw},{0,2}):nullptr;
        SceneAttributeReader reader(attributes,raw);if(owned)std::fill(raw.begin(),raw.end(),0);
        for(unsigned i=0;i<4;++i){auto& v=vertices[i];v.p={i&1?1.f:-1.f,i>>1?-1.f:1.f,.5f,1.f};v.color=0xffffffff;
            v.uv={reader.half(raw.data()+i*4)*scale+.125f,reader.half(raw.data()+i*4+2)*scale-.25f};
        }
        DrawPacket p;p.abi=DrawPacket::Abi::scene_textured_v1;p.frame_id=p.draw_id=p.resource_generation=1;
        p.width=p.height=8;p.samples=samples;p.stride=28;p.viewport={0,0,8,8,0,1};p.scissor={0,0,8,8};
        p.initial_clear=DrawPacket::AttachmentClear{{0,0,0,0},1,0};p.depth_test=p.depth_write=true;
        p.vertex_shader=shader(argv[1],"scene_textured.vert.spv");p.pixel_shader=shader(argv[1],"scene_textured.frag.spv");
        p.vertices.resize(sizeof(vertices));std::memcpy(p.vertices.data(),vertices.data(),sizeof(vertices));p.indices={0,1,2,2,1,3};
        TexturePacket t;t.width=t.height=4;t.row_bytes=16;
        t.min_filter=t.mag_filter=linear?TexturePacket::Filter::linear:TexturePacket::Filter::nearest;
        t.address_u=t.address_v=repeat?TexturePacket::Address::repeat:TexturePacket::Address::clamp;
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)for(unsigned c=0;c<4;++c)t.rgba.push_back(uint8_t(23+(x*37+y*53+c*41)%211));
        p.textures.push_back(t);const auto image=session.render_pass(std::span(&p,1));session.retire_frame();
        const auto& pixels=samples==1?image.rgba:image.sample_rgba;
        if(pixels.size()!=64*samples*4 || image.depth.size()!=64*samples)throw Error(ErrorCode::readback,"Half sampling readback shape");
        unsigned wrong=0;
        for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x){const float a=(x+.5f)/8,b=(y+.5f)/8;
            const float u=want[0][0]+a*(want[1][0]-want[0][0]);
            const float v=want[0][1]+b*(want[2][1]-want[0][1]);const auto rgba=sample(t,u,v,linear,repeat);
            for(unsigned s=0;s<samples;++s){const unsigned pixel=(y*8+x)*samples+s;bool different=image.depth[pixel]!=.5f;
                for(unsigned c=0;c<4;++c)different|=std::abs(int(pixels[pixel*4+c])-int(std::lround(rgba[c])))>1;
                wrong+=different;
            }
        }
        ++cases;if(wrong){++failed;std::cerr<<"Half sampling kind="<<kind<<" gradient="<<gradient<<" scaled="<<scaled<<" repeat="<<repeat<<" linear="<<linear<<" owned="<<owned<<" samples="<<samples<<" wrong="<<wrong<<'\n';}
    }
    std::cout<<"Xenos half sampling GPU cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
