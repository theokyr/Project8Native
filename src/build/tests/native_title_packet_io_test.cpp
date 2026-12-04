#include "native_renderer/title_packet_io.h"
#include "native_renderer/renderer.h"
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
using namespace thps::native_renderer;
int main() {
    int failures=0;
    const auto directory=std::filesystem::temp_directory_path()/("thp8-live-packet-test-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if(!std::filesystem::create_directory(directory)) return 1;
    DrawPacket p;p.abi=DrawPacket::Abi::retail_ui_v1;p.frame_id=9;p.draw_id=17;p.resource_generation=3;
    p.width=p.height=1;p.samples=2;p.stride=28;p.vertices.resize(112);p.indices={0,1,3,3,1,2};
    const uint32_t w=0x3f800000,color=0xffc12345;
    for(size_t i=0;i<112;i+=28) {std::memcpy(p.vertices.data()+i+12,&w,4);std::memcpy(p.vertices.data()+i+16,&color,4);}
    p.vertex_shader.source_hash=0xDD3D2FB34BD5D585ull;p.pixel_shader.source_hash=0x9567C79307ACC6F5ull;
    p.vertex_shader.source_words.edit().resize(39,123);p.pixel_shader.source_words.edit().resize(15,456);
    p.vertex_shader.spirv=p.pixel_shader.spirv={0x07230203,0x10000,0,1,0};
    p.viewport={0,0,1,1,0,1};p.scissor={0,0,1,1};p.vertex_constants.resize(256);
    p.vertex_constants[255]={0x3f800000,0xbf800000,0,0};p.ndc_scale={1,-1,1,0};
    p.alpha_test=true;p.alpha_compare=DrawPacket::Compare::greater;p.alpha_reference=1.f/255;
    TexturePacket t;t.width=t.height=1;t.row_bytes=4;t.rgba={0,127,255,255};p.textures.push_back(t);
    const auto file=directory/"draw.ntp";
    save_title_packet(p,file);auto copy=load_title_packet(file);
    if(copy.vertices!=p.vertices || copy.indices!=p.indices || copy.textures[0].rgba!=t.rgba ||
       copy.vertex_constants!=p.vertex_constants || copy.pixel_shader.source_words!=p.pixel_shader.source_words ||
       copy.frame_id!=9 || copy.draw_id!=17 || copy.resource_generation!=3 || copy.samples!=2 ||
       copy.alpha_reference!=p.alpha_reference || !copy.initial_color.empty()) ++failures;
    auto reject=[&](auto action) {try {action();++failures;} catch(const Error&) {}};
    const auto clear_file=directory/"clear.ntc";
    TitleFrameClear clear{9,16,2,1,1,2,{{17,31,127,255},0.75f,173}};
    save_title_clear(clear,clear_file);auto loaded=load_title_clear(clear_file);
    auto bound=p;bind_title_clear(bound,loaded);
    if(!bound.initial_clear || bound.initial_clear->color!=clear.value.color || bound.initial_clear->depth!=0.75f ||
       bound.initial_clear->stencil!=173 || !bound.initial_color.empty() || !bound.initial_depth.empty()) ++failures;
    reject([&]{bind_title_clear(bound,loaded);});
    loaded.frame_id=10;reject([&]{bind_title_clear(p,loaded);});loaded=clear;
    loaded.draw_id=17;reject([&]{bind_title_clear(p,loaded);});loaded=clear;
    loaded.width=2;reject([&]{bind_title_clear(p,loaded);});loaded=clear;
    loaded.value.depth=std::numeric_limits<float>::quiet_NaN();reject([&]{save_title_clear(loaded,clear_file);});
    std::filesystem::resize_file(clear_file,55);reject([&]{load_title_clear(clear_file);});
    save_title_clear(clear,clear_file);
    {std::ofstream out(clear_file,std::ios::binary|std::ios::app);out.put(0);}
    reject([&]{load_title_clear(clear_file);});
    p.stencil_equal=0;reject([&]{save_title_packet(p,directory/"stencil.ntp");});p.stencil_equal.reset();
    p.initial_color.resize(8);reject([&]{save_title_packet(p,directory/"invalid.ntp");});
    auto size=std::filesystem::file_size(file);std::filesystem::resize_file(file,size-1);
    reject([&]{load_title_packet(file);});
    save_title_packet(copy,file);
    {std::ofstream out(file,std::ios::binary|std::ios::app);out.put(0);}
    reject([&]{load_title_packet(file);});
    std::filesystem::remove_all(directory);
    std::cout<<"native title packet IO failures="<<failures<<'\n';return failures?1:0;
}
