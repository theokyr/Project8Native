#include "native_renderer/title_scene_positions.h"
#include "native_renderer/renderer.h"
#include <bit>
#include <iostream>
using namespace thps::native_renderer;
int main() {try {
    unsigned cases=0,failed=0;
    const auto check=[&](bool valid,const char* label){++cases;if(!valid){++failed;std::cerr<<label<<'\n';}};
    const auto rejects=[&](auto function,const char* label){bool caught=false;try{function();}catch(const Error&){caught=true;}check(caught,label);};
    // Authored instruction: vf95, r0.x addressing, float32 xyz, keep W,
    // five-word stride. No original shader source is embedded in this fixture.
    const std::vector<uint32_t> program{0x00011001,0x2000,0,
        (31u<<20)|(2u<<25)|(5u<<12),0xe88u|(3u<<12)|(57u<<16),5};
    auto resources=analyze_title_shader_resources(program);
    const std::array<std::array<uint8_t,20>,4> sources{{
        {0,0,0x80,0x3f,0,0,0,0xc0,0x45,0x23,0xc1,0x7f},
        {0,0,0x3f,0x80,0,0,0xc0,0,0x23,0x45,0x7f,0xc1},
        {0x3f,0x80,0,0,0xc0,0,0,0,0x7f,0xc1,0x23,0x45},
        {0x80,0x3f,0,0,0,0xc0,0,0,0xc1,0x7f,0x45,0x23}
    }};
    uint64_t fingerprint=0;
    for(uint32_t endian=0;endian<4;++endian) {
        auto bytes=sources[endian];auto owned=prepare_title_scene_positions(resources,bytes,endian);
        check(owned->stride==20 && owned->values.size()==1 && owned->declaration.destination_register==5,"declaration determines layout");
        bytes.fill(0);
        const auto p=scene_position(owned,nullptr,20,0);
        check(p[0]==1.f && p[1]==-2.f && std::bit_cast<uint32_t>(p[2])==0x7fc12345 && p[3]==1.f,"owned decode survives source loss and preserves NaN payload");
        if(endian)check(fingerprint==owned->fingerprint,"equivalent endian encodings have identical position fingerprints");
        fingerprint=owned->fingerprint;
        rejects([&]{scene_position(owned,nullptr,24,0);},"adapter stride mismatch");
        rejects([&]{scene_position(owned,nullptr,20,1);},"adapter vertex bounds");
    }
    auto reordered=resources;reordered.fetches[0].swizzle={7,0,2,1};
    const auto canonical=prepare_title_scene_positions(reordered,sources[2],2);
    check(canonical->fingerprint==fingerprint && canonical->declaration.swizzle==std::array<uint32_t,4>{7,0,2,1},
        "qualified reordered GPR writes preserve canonical position payload and source declaration");
    const auto legacy=scene_position({},sources[2].data(),20,0);
    check(legacy[0]==1.f && legacy[1]==-2.f,"legacy captures keep their big-endian convention");
    const auto reject_resource=[&](auto mutate,const char* label){auto next=resources;mutate(next);rejects([&]{prepare_title_scene_positions(next,sources[2],2);},label);};
    reject_resource([](auto& r){r.fetches.clear();},"missing declaration");
    reject_resource([](auto& r){r.fetches.push_back(r.fetches.front());},"ambiguous declaration");
    reject_resource([](auto& r){r.fetches[0].stride_words=2;},"short stride");
    reject_resource([](auto& r){r.fetches[0].stride_words=0;},"unfinalized stride");
    reject_resource([](auto& r){r.fetches[0].source_relative=true;},"relative addressing");
    reject_resource([](auto& r){r.fetches[0].source_register=1;},"computed index");
    reject_resource([](auto& r){r.fetches[0].predicated=true;},"predicated position fetch");
    reject_resource([](auto& r){r.fetches[0].swizzle[0]=2;},"unqualified swizzle");
    reject_resource([](auto& r){r.fetches[0].exponent=1;},"unqualified exponent");
    reject_resource([](auto& r){r.fetches[0].format=38;},"different position format");
    rejects([&]{prepare_title_scene_positions(resources,{},2);},"empty stream");
    rejects([&]{prepare_title_scene_positions(resources,std::span(sources[2]).first(19),2);},"partial vertex");
    rejects([&]{prepare_title_scene_positions(resources,sources[2],4);},"invalid endian");
    std::cout<<"scene position cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
