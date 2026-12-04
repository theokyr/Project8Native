#include "native_renderer/renderer.h"
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <iostream>
using namespace thps::native_renderer;
namespace {
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size%4)throw std::runtime_error("Cube fixture shader size");
    ShaderArtifact s;s.spirv.edit().resize(size/4);in.seekg(0);in.read(reinterpret_cast<char*>(s.spirv.edit().data()),size);
    if(!in)throw std::runtime_error("Cube fixture shader read");return s;
}
DrawPacket packet(const std::filesystem::path& dir,const TexturePacket& texture,std::array<int,3> direction,unsigned samples) {
    DrawPacket p;p.abi=DrawPacket::Abi::scene_textured_v1;p.frame_id=1;p.draw_id=1;p.resource_generation=1;
    p.width=p.height=8;p.samples=samples;p.stride=28;p.viewport={0,0,8,8,0,1};p.scissor={0,0,8,8};
    p.initial_clear=DrawPacket::AttachmentClear{{1,2,3,4},1,0};p.textures={texture};
    p.vertex_shader=shader(dir,"cube_fixture.vert.spv");p.pixel_shader=shader(dir,"cube_fixture.frag.spv");
    const uint32_t packed=uint8_t(direction[0])|uint32_t(uint8_t(direction[1]))<<8|uint32_t(uint8_t(direction[2]))<<16;
    for(const auto& position:std::array<std::array<float,4>,4>{{{-1,-1,.5f,1},{1,-1,.5f,1},{-1,1,.5f,1},{1,1,.5f,1}}}) {
        const auto offset=p.vertices.size();p.vertices.resize(offset+28);
        std::memcpy(p.vertices.data()+offset,position.data(),16);std::memcpy(p.vertices.data()+offset+16,&packed,4);
    }
    p.indices={0,1,2,2,1,3};return p;
}
std::array<unsigned,4> pixel(unsigned face,unsigned texel) {return {20+face*24+texel*8,40+texel*24,200-face*16-texel*8,160+face*8+texel*4};}
TexturePacket rgba(bool solid=false,bool linear=false) {
    TexturePacket t;t.dimension=TexturePacket::Dimension::cube;t.width=t.height=2;t.row_bytes=8;
    if(linear)t.min_filter=t.mag_filter=TexturePacket::Filter::linear;
    for(unsigned face=0;face<6;++face)for(unsigned texel=0;texel<4;++texel)
        for(auto x:pixel(face,solid?0:texel))t.rgba.push_back(uint8_t(x));
    t.shared_rgba=std::make_shared<const std::vector<uint8_t>>(std::move(t.rgba));return t;
}
}
int main(int argc,char** argv) {try {
    if(!std::getenv("THPS_NATIVE_VULKAN_TESTS"))return 77;
    if(argc!=2)throw std::runtime_error("Expected shader directory");
    const std::filesystem::path dir=argv[1];auto session=std::make_unique<RenderSession>();unsigned checks=0;
    const auto verify=[&](const TexturePacket& t,std::array<int,3> direction,std::array<unsigned,4> expected,unsigned samples) {
        auto first=packet(dir,t,direction,samples),second=first;
        // One immutable cube bound twice. Its explicit cube view must survive
        // the second descriptor binding and both GPU draws.
        first.scissor[2]=4;second.scissor[0]=4;second.initial_clear.reset();second.draw_id=2;
        const std::array draws{first,second};const auto image=session->render_pass(draws);session->retire_frame();
        const auto& pixels=samples==1?image.rgba:image.sample_rgba;
        if(pixels.size()!=64*samples*4)throw std::runtime_error("Cube readback size");
        for(unsigned i=0;i<64*samples;++i)for(unsigned c=0;c<4;++c)
            if(std::abs(int(pixels[i*4+c])-int(expected[c]))>1)
                throw std::runtime_error("Cube GPU case "+std::to_string(checks)+" channel "+std::to_string(c)+
                    " expected "+std::to_string(expected[c])+" got "+std::to_string(pixels[i*4+c]));
        ++checks;
    };
    // Face orientation: upper-left, upper-right, lower-left, lower-right.
    // Directions are fixed separately from the authored face data.
    constexpr int directions[6][4][3]={
        {{127,64,64},{127,64,-64},{127,-64,64},{127,-64,-64}},
        {{-127,64,-64},{-127,64,64},{-127,-64,-64},{-127,-64,64}},
        {{-64,127,-64},{64,127,-64},{-64,127,64},{64,127,64}},
        {{-64,-127,64},{64,-127,64},{-64,-127,-64},{64,-127,-64}},
        {{-64,64,127},{64,64,127},{-64,-64,127},{64,-64,127}},
        {{64,64,-127},{-64,64,-127},{64,-64,-127},{-64,-64,-127}}};
    constexpr std::array<int,3> axes[6]={{127,0,0},{-127,0,0},{0,127,0},{0,-127,0},{0,0,127},{0,0,-127}};
    const auto nearest=rgba(),linear=rgba(false,true),solid=rgba(true,true);
    for(unsigned samples:{1u,2u}) {
        for(unsigned face=0;face<6;++face) {
            for(unsigned texel=0;texel<4;++texel) {
                const auto& d=directions[face][texel];verify(nearest,{d[0],d[1],d[2]},pixel(face,texel),samples);
            }
            std::array<unsigned,4> average{};
            for(unsigned texel=0;texel<4;++texel)for(unsigned c=0;c<4;++c)average[c]+=pixel(face,texel)[c];
            for(auto& x:average)x/=4;verify(linear,axes[face],average,samples);
        }
        // All twelve cube edges: linear filtering must blend adjacent faces.
        for(unsigned a=0;a<6;++a)for(unsigned b=a+1;b<6;++b)if(a/2!=b/2) {
            std::array<int,3> d{};std::array<unsigned,4> average{};
            for(unsigned c=0;c<3;++c)d[c]=axes[a][c]+axes[b][c];
            for(unsigned c=0;c<4;++c)average[c]=(pixel(a,0)[c]+pixel(b,0)[c])/2;
            verify(solid,d,average,samples);
        }
        for(auto format:{TexturePacket::Format::bc1_rgba,TexturePacket::Format::bc3_rgba,TexturePacket::Format::bc5_unorm}) {
            TexturePacket t;t.dimension=TexturePacket::Dimension::cube;t.format=format;t.width=t.height=4;
            t.row_bytes=format==TexturePacket::Format::bc1_rgba?8:16;t.rgba.resize(6*t.row_bytes);
            std::array<std::array<unsigned,4>,6> expected{};
            for(unsigned face=0;face<6;++face) {
                auto* block=t.rgba.data()+face*t.row_bytes;
                if(format==TexturePacket::Format::bc5_unorm) {
                    block[0]=uint8_t(30+face*20);block[8]=uint8_t(180-face*20);expected[face]={block[0],block[8],0,255};
                } else {
                    if(format==TexturePacket::Format::bc3_rgba) {block[0]=uint8_t(120+face*16);block+=8;}
                    const unsigned r=face*4+3,g=face*8+7,b=27-face*4;
                    const uint16_t color=uint16_t(r<<11|g<<5|b);std::memcpy(block,&color,2);
                    expected[face]={(r<<3)|(r>>2),(g<<2)|(g>>4),(b<<3)|(b>>2),format==TexturePacket::Format::bc3_rgba?120+face*16:255};
                }
            }
            t.shared_rgba=std::make_shared<const std::vector<uint8_t>>(std::move(t.rgba));
            for(unsigned face=0;face<6;++face)verify(t,axes[face],expected[face],samples);
        }
    }
    session.reset();
    // Reject descriptor/shader disagreement before a Vulkan pipeline can use it.
    for(unsigned mismatch=0;mismatch<3;++mismatch) {
        auto p=packet(dir,nearest,axes[0],1);
        if(mismatch==0) {
            auto& t=p.textures[0];t.dimension=TexturePacket::Dimension::image_2d;
            t.rgba.assign(t.bytes().begin(),t.bytes().begin()+16);t.shared_rgba.reset();
        } else p.pixel_shader=shader(dir,mismatch==1?"scene_textured.frag.spv":"bringup.frag.spv");
        RenderSession bad;bool rejected=false;try{bad.render_pass(std::span(&p,1));}catch(const Error&){rejected=true;}
        if(!rejected)throw std::runtime_error("Cube interface mismatch admitted");++checks;
    }
    std::cout<<"Cube GPU checks="<<checks<<" failed=0\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
