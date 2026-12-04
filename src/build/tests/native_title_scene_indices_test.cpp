#include "native_renderer/title_scene_indices.h"
#include "native_renderer/renderer.h"
#include <iostream>

using namespace thps::native_renderer;
namespace {
using Triangles=std::vector<std::array<uint32_t,3>>;
std::vector<uint8_t> encode(std::initializer_list<uint32_t> values,uint32_t element,uint32_t endian) {
    const unsigned swaps[]{0,1,3,2};
    std::vector<uint8_t> bytes(values.size()*element);size_t start=0;
    for(auto value:values) {
        for(unsigned byte=0;byte<element;++byte)bytes[(start+byte)^swaps[endian]]=uint8_t(value>>(8*byte));
        start+=element;
    }
    return bytes;
}
}
int main() {
    int failures=0;
    const auto check=[&](bool value,const char* message){if(!value){std::cerr<<message<<'\n';++failures;}};
    const auto rejects=[&](auto action,const char* message){try{action();check(false,message);}catch(const Error&){}};
    try {
        auto bytes=encode({0,1,2,3,99,4,5,6,7},2,1);
        const auto input=prepare_title_scene_indices(bytes,6,2,1,99,1u<<21,0,0,0xffffff);
        check(input->triangles==Triangles{{0,1,2},{2,1,3},{4,5,6},{6,5,7}},"restart resets winding");
        check(input->restart_count==1,"restart counted");
        const auto disabled=prepare_title_scene_indices(bytes,6,2,1,99,0,0,0,0xffffff);
        check(disabled->triangles.size()==7 && disabled->triangles[2]==std::array<uint32_t,3>{2,3,99},"disabled reset is an index");
        const auto unrepresentable=prepare_title_scene_indices(bytes,6,2,1,0x10063,1u<<21,0,0,0xffffff);
        check(unrepresentable->triangles==disabled->triangles,"16-bit reset must be representable");
        auto consumed=scene_index_triangles(input,bytes,8,42);
        check(consumed==input->triangles,"consumer uses prepared IDs without another offset");
        consumed[0][0]=7;
        check(input->triangles[0][0]==0,"consumer cannot mutate owned triangles");
        rejects([&]{scene_index_triangles(input,bytes,7);},"vertex range must be checked");
        bytes[0]^=1;
        rejects([&]{scene_index_triangles(input,bytes,8);},"source mismatch must be checked");
        check(input->source[0]==0 && input->triangles[0][0]==0,"source lifetime is independent");
        for(uint32_t endian=0;endian<4;++endian) {
            const auto encoded=encode({0x12ffffff,0x34000000,0x56000001,0xab000063,2,3,4},4,endian);
            const auto value=prepare_title_scene_indices(encoded,6,4,endian,99,1u<<21,1,0,0xffffff);
            check(value->triangles==Triangles{{0,1,2},{3,4,5}} && value->restart_count==1,"32-bit reset then 24-bit offset wrap");
        }
        const auto clamped=prepare_title_scene_indices(encode({0,1,2,3,4,5},2,0),4,2,0,2,1u<<21,0,1,4);
        check(clamped->triangles.empty(),"clamp degenerates are removed and lists do not restart");
        const auto quad=prepare_title_scene_indices(encode({0,1,2,3},2,1),13,2,1,0,0,5,0,9);
        check(quad->triangles==Triangles{{5,6,8},{8,6,7}},"quad ordering");
        const auto restart=prepare_title_scene_indices(encode({0,1,2,3,4,5,6},2,1),6,2,1,3,1u<<21,10,0,20);
        check(restart->triangles==Triangles{{10,11,12},{14,15,16}},"restart compares before offset");
        const auto short_strip=prepare_title_scene_indices(encode({0,1},2,1),6,2,1,0,0,0,0,8);
        check(short_strip->triangles.empty(),"short strip contains no triangle");
        const auto parity=prepare_title_scene_indices(encode({0,1,1,2,3},2,1),6,2,1,0,0,0,0,8);
        check(parity->triangles==Triangles{{1,2,3}},"degenerates retain strip parity");
        for(uint32_t endian:{2u,3u}) {
            try {prepare_title_scene_indices(encode({0,1,2,3},2,0),6,2,endian,0,0,0,0,8);check(false,"unqualified 16-bit swap admitted");}
            catch(const Error& error){check(error.code==ErrorCode::unsupported,"unqualified swap error kind");}
        }
        rejects([&]{prepare_title_scene_indices({},6,2,1,0,0,0,0,8);},"empty source");
        rejects([&]{prepare_title_scene_indices(std::vector<uint8_t>(3),6,2,1,0,0,0,0,8);},"partial element");
        rejects([&]{prepare_title_scene_indices(encode({0,1},2,1),4,2,1,0,0,0,0,8);},"partial list");
        rejects([&]{prepare_title_scene_indices(encode({0,1,2},2,1),6,2,1,0,0,0,9,8);},"invalid clamp");
        check(scene_index_triangles({},encode({0,1,2,0x7fff,2,1,0},2,1),3)==Triangles{{0,1,2},{2,1,0}},"legacy capture restart preserved");
    } catch(const std::exception& error){std::cerr<<error.what()<<'\n';++failures;}
    return failures?1:0;
}
