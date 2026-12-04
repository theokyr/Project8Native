#include "native_renderer/renderer.h"
#include <array>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string_view>
using namespace thps::native_renderer;

static std::vector<uint32_t> shader(const char* path) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    const auto size=in.tellg();
    if(!in || size<20 || size>1048576 || size%4)throw Error(ErrorCode::invalid_input,"Depth clip test shader size");
    std::vector<uint32_t> words(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(words.data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Depth clip test shader read");
    return words;
}

int main(int argc,char** argv) {try {
    // GPU qualification runs explicitly on the target device; ordinary build
    // hosts can run CTest without initializing a Vulkan device.
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=3)throw Error(ErrorCode::invalid_input,"Expected bringup vertex and fragment SPIR-V paths");
    const auto vertex=shader(argv[1]),pixel=shader(argv[2]);
    const std::array<uint8_t,4> background{13,29,47,255},foreground{255,0,0,255};
    struct Vertex {float x,y,z,r,g,b,a;};static_assert(sizeof(Vertex)==28);
    struct Case {const char* name;float left_z,right_z;int first_column,last_column;float offset_x=0,offset_y=0;};
    // Clipping is independent of depth testing. The crossing plane retains
    // exactly the center four columns, including with two samples per pixel.
    const Case cases[]={{"before_near",-.5f,-.5f,0,0},{"beyond_far",1.5f,1.5f,0,0},
                        {"inside",.5f,.5f,0,8},{"crossing_both",-.5f,1.5f,2,6},
                        {"outside_left",.5f,.5f,0,0,-3,0},{"outside_right",.5f,.5f,0,0,3,0},
                        {"outside_bottom",.5f,.5f,0,0,0,-3},{"outside_top",.5f,.5f,0,0,0,3}};
    unsigned failed=0,total=0;
    for(uint32_t samples:{1u,2u})for(const auto& test:cases) {
        DrawPacket p;p.frame_id=1;p.draw_id=1;p.resource_generation=1;
        p.abi=samples==2?DrawPacket::Abi::scene_color_v1:DrawPacket::Abi::authored_color_v1;
        p.width=p.height=8;p.samples=samples;p.stride=sizeof(Vertex);
        p.viewport={0,0,8,8,0,1};p.scissor={0,0,8,8};
        p.initial_clear=DrawPacket::AttachmentClear{background,1.f,0};
        p.vertex_shader.spirv=vertex;p.pixel_shader.spirv=pixel;
        Vertex vertices[]={{-1,-1,test.left_z,1,0,0,1},{1,-1,test.right_z,1,0,0,1},
                                 {-1,1,test.left_z,1,0,0,1},{1,1,test.right_z,1,0,0,1}};
        for(auto& v:vertices){v.x+=test.offset_x;v.y+=test.offset_y;}
        p.depth_test=p.depth_write=true;
        p.vertices.resize(sizeof(vertices));std::memcpy(p.vertices.data(),vertices,sizeof(vertices));
        p.indices={0,1,2,2,1,3};
        const auto image=render_packet(p);
        if(image.width!=8 || image.height!=8 || image.rgba.size()!=8*8*4 || image.depth.size()!=8*8*samples)
            throw Error(ErrorCode::readback,"Depth clip test image shape");
        unsigned wrong=0;
        for(int y=0;y<8;++y)for(int x=0;x<8;++x) {
            const auto& expected=x>=test.first_column && x<test.last_column?foreground:background;
            if(std::memcmp(image.rgba.data()+(y*8+x)*4,expected.data(),4))++wrong;
        }
        if(test.last_column==0 && !std::all_of(image.depth.begin(),image.depth.end(),[](float z){return z==1.f;}))++wrong;
        ++total;if(wrong)++failed;
        std::cout<<"depth clip: samples="<<samples<<" case="<<test.name<<" wrong_pixels="<<wrong<<'\n';
    }
    std::cout<<"depth clip GPU cases="<<total<<" failed="<<failed<<'\n';
    return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
