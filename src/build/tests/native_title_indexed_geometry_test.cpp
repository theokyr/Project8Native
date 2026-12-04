#include "native_renderer/title_indexed_geometry.h"
#include "native_renderer/renderer.h"
#include <array>
#include <cstring>
#include <iostream>
#include <map>
using namespace thps::native_renderer;
struct Memory {
    std::map<uint32_t,std::vector<uint8_t>> ranges;
    unsigned reads=0,fail_at=0;
    bool throws=false;
};
static bool read(void* context,uint32_t address,void* out,size_t size) {
    auto& memory=*static_cast<Memory*>(context);++memory.reads;
    for(const auto& [base,bytes]:memory.ranges) {
        if(address<base || uint64_t(address)+size>uint64_t(base)+bytes.size()) continue;
        std::memcpy(out,bytes.data()+address-base,size);
        if(memory.reads==memory.fail_at) {if(memory.throws) throw 1;return false;}
        return true;
    }
    return false;
}
static std::vector<uint8_t> encoded(std::span<const uint32_t> words,uint32_t element,uint32_t endian) {
    const unsigned swap[]={0,1,3,2};std::vector<uint8_t> bytes((words.size()*element+3)&~size_t(3));
    for(size_t i=0;i<words.size();++i) for(unsigned b=0;b<element;++b)
        bytes[(i*element+b)^swap[endian]]=uint8_t(words[i]>>(8*b));
    return bytes;
}
int main() {
    int failures=0;
    auto reject=[&](auto action){try {action();++failures;} catch(const Error&) {}};
    const std::array<uint32_t,6> raw={99,3,0,1,2,99};
    const std::array<uint32_t,8> vertices={1,2,3,4,5,6,7,8};
    for(unsigned element:{2u,4u}) for(unsigned endian=0;endian<4;++endian) {
        Memory memory;memory.ranges[0x1000]=encoded(raw,element,endian);
        memory.ranges[0x2000]=encoded(vertices,4,endian);
        const std::array<TitleVertexRange,1> streams={{{0x2000,32,8,endian}}};
        TitleIndexRange input{0x1000,uint32_t(memory.ranges[0x1000].size()),1,4,element,endian,13};
        const auto geometry=copy_title_indexed_geometry(input,streams,read,&memory);
        if(geometry.indices!=std::vector<uint32_t>({3,0,2,2,0,1}) || geometry.streams.size()!=1 ||
           geometry.streams[0].stride!=8 || geometry.streams[0].bytes!=encoded(vertices,4,0)) ++failures;
        memory.ranges.clear();
        if(geometry.streams[0].bytes!=encoded(vertices,4,0)) ++failures;
    }
    Memory memory;memory.ranges[0x1000]=encoded(std::array<uint32_t,9>{0,1,2,3,65535,3,2,1,0},2,1);
    memory.ranges[0x2000]=encoded(vertices,4,2);memory.ranges[0x3000]=encoded(vertices,4,3);
    std::array<TitleVertexRange,2> streams={{{0x2000,32,8,2},{0x3000,32,8,3}}};
    TitleIndexRange input{0x1000,uint32_t(memory.ranges[0x1000].size()),0,9,2,1,6,65535};
    auto geometry=copy_title_indexed_geometry(input,streams,read,&memory);
    if(geometry.indices!=std::vector<uint32_t>({0,1,2,2,1,3,3,2,1,1,2,0}) ||
       geometry.streams[0].bytes!=geometry.streams[1].bytes) ++failures;
    input.restart_index.reset();reject([&]{copy_title_indexed_geometry(input,streams,read,&memory);});
    input.index_count=3;input.primitive=4;
    geometry=copy_title_indexed_geometry(input,streams,read,&memory);
    if(geometry.indices!=std::vector<uint32_t>({0,1,2}) || geometry.streams[0].bytes.size()!=24) ++failures;
    for(unsigned fail_at:{1u,2u,3u}) for(bool throws:{false,true}) {
        memory.reads=0;memory.fail_at=fail_at;memory.throws=throws;
        reject([&]{copy_title_indexed_geometry(input,streams,read,&memory);});
    }
    memory.fail_at=0;memory.reads=0;
    auto bad=streams;bad[1].byte_size=8;
    reject([&]{copy_title_indexed_geometry(input,bad,read,&memory);});
    if(memory.reads!=1) ++failures; // No vertex reads before every stream passes admission.
    auto invalid=input;invalid.first_index=UINT32_MAX;
    reject([&]{copy_title_indexed_geometry(invalid,streams,read,&memory);});
    invalid=input;invalid.index_count=65537;reject([&]{copy_title_indexed_geometry(invalid,streams,read,&memory);});
    invalid=input;invalid.primitive=13;reject([&]{copy_title_indexed_geometry(invalid,streams,read,&memory);});
    invalid=input;invalid.element_bytes=1;reject([&]{copy_title_indexed_geometry(invalid,streams,read,&memory);});
    invalid=input;invalid.endian=4;reject([&]{copy_title_indexed_geometry(invalid,streams,read,&memory);});
    invalid=input;invalid.address=0x1ffffffc;reject([&]{copy_title_indexed_geometry(invalid,streams,read,&memory);});
    invalid=input;invalid.restart_index=0;reject([&]{copy_title_indexed_geometry(invalid,streams,read,&memory);});
    invalid=input;invalid.primitive=6;invalid.index_count=2;reject([&]{copy_title_indexed_geometry(invalid,streams,read,&memory);});
    std::cout<<"native indexed geometry failures="<<failures<<'\n';return failures?1:0;
}
