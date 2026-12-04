#include "native_renderer/capture_loader.h"
#include "native_renderer/renderer.h"
#include <bit>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
using namespace thps::native_renderer;
int main() {
    const auto path=std::filesystem::temp_directory_path()/
        ("thp8-capture-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup { std::filesystem::path p; ~Cleanup(){std::filesystem::remove(p);} } cleanup{path};
    std::vector<uint8_t> bytes;
    auto put=[&]<class T>(T value) {const auto* p=reinterpret_cast<const uint8_t*>(&value);bytes.insert(bytes.end(),p,p+sizeof(value));};
    for(char c:std::string("THP8NDD1")) put(c);
    for(uint32_t v:{1,1,1}) put(v);
    for(uint64_t v:{1,2,3}) put(v);
    for(float v:{0.f,0.f,1.f,1.f,0.f,1.f}) put(v);
    for(int32_t v:{0,0,1,1}) put(v);
    for(int i=0;i<16;++i) put(0.f); // NDC and two vec4 constants.
    for(uint32_t v:{0,0,0,0}) put(v); // Flags, comparisons, alpha reference.
    for(uint32_t v:{1,0,0,1,0,0,15}) put(v);
    for(uint32_t v:{1,4,4,8,0,0,0,0,8}) put(v); // BC1, one native block.
    for(uint32_t v:{156,60,20,20}) put(v);
    for(int vertex=0;vertex<4;++vertex) for(int word=0;word<7;++word) put(uint32_t(word==3?0x3f800000:0));
    for(int word=0;word<54;++word) put(uint32_t(0)); // Authored codec-only provenance placeholders.
    for(int shader=0;shader<2;++shader) for(uint32_t v:{0x07230203u,0x10000u,0u,1u,0u}) put(v);
    put(uint64_t(0)); put(uint32_t(0x04030201)); put(.5f);
    auto save=[&](const auto& data) {std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(data.data()),data.size());};
    save(bytes); auto p=load_draw_capture(path);
    int failures=p.draw_id!=2 || p.resource_generation!=3 || p.initial_color!=std::vector<uint8_t>({1,2,3,4}) ||
        p.initial_depth!=std::vector<float>({.5f}) || p.textures[0].format!=TexturePacket::Format::bc1_rgba;
    auto reject=[&](auto altered) {
        save(altered);
        try {load_draw_capture(path);++failures;}
        catch(const Error& error) {if(error.code!=ErrorCode::invalid_input) ++failures;}
    };
    auto bad=bytes;bad.pop_back();reject(bad);
    bad=bytes;bad.push_back(0);reject(bad);
    bad=bytes;bad[0]='X';reject(bad);
    bad=bytes;bad[148]=16;reject(bad); // Unknown flag bit.
    bad=bytes;std::memset(bad.data()+228,255,4);reject(bad); // Oversized source byte count.
    const auto dd=bytes;
    bytes.assign(dd.begin(),dd.begin()+148);bytes[6]='U';
    for(uint32_t v:{0x3e000000u,0u,0u,0u}) put(v);
    bytes.insert(bytes.end(),dd.begin()+148,dd.begin()+192);
    for(int texture=0;texture<2;++texture) bytes.insert(bytes.end(),dd.begin()+192,dd.begin()+228);
    for(uint32_t v:{180,108,20,20}) put(v);
    for(int vertex=0;vertex<4;++vertex) for(int word=0;word<9;++word) put(uint32_t(word==3?0x3f800000:0));
    for(int word=0;word<72;++word) put(uint32_t(0));
    for(int shader=0;shader<2;++shader) for(uint32_t v:{0x07230203u,0x10000u,0u,1u,0u}) put(v);
    put(uint64_t(0));put(uint64_t(0));put(uint32_t(0x04030201));put(.5f);
    save(bytes);auto dual=load_draw_capture(path);
    if(dual.stride!=36 || dual.textures.size()!=2 || dual.pixel_constants.size()!=256 ||
       dual.pixel_constants[255][0]!=0x3e000000 || dual.vertex_shader.source_hash!=0x8AD8A17EC2D63185ull ||
       dual.pixel_shader.source_hash!=0xC58F737150D97311ull || dual.initial_color!=p.initial_color) ++failures;
    bad=bytes;bad.pop_back();reject(bad);
    bad=bytes;std::memset(bad.data()+276,255,4);reject(bad); // Oversized second texture payload.
    bytes.clear();
    for(char c:std::string("THP8NDP1")) put(c);
    for(uint32_t v:{2,2,2}) put(v);
    for(uint64_t v:{9,26,1}) put(v);
    for(uint32_t v:{6,3,20,20}) put(v);
    for(int vertex=0;vertex<6;++vertex)
        for(int word=0;word<7;++word) put(word<3?float(vertex==word):0.f);
    for(uint32_t v:{0,1,2}) put(v);
    for(int shader=0;shader<2;++shader)
        for(uint32_t v:{0x07230203u,0x10000u,0u,1u,0u}) put(v);
    save(bytes);auto depth=load_draw_capture(path);
    if(depth.abi!=DrawPacket::Abi::scene_depth_v1 || depth.stride!=28 ||
       depth.color_write_mask!=0 || !depth.depth_test || !depth.depth_write ||
       depth.initial_color.size()!=32 || depth.initial_depth.size()!=8) ++failures;
    std::cout<<"capture codec failures="<<failures<<'\n';return failures?1:0;
}
