#include "native_renderer/title_shader_source.h"
#include "native_renderer/renderer.h"
#include <iostream>
#include <map>
using namespace thps::native_renderer;
namespace {
struct Memory {
    std::map<uint32_t,uint8_t> virtual_bytes,physical_bytes;
    unsigned physical_reads=0;
};
void put(std::map<uint32_t,uint8_t>& bytes,uint32_t address,uint32_t value) {
    for(unsigned i=0;i<4;++i) bytes[address+i]=uint8_t(value>>(24-i*8));
}
bool read(const std::map<uint32_t,uint8_t>& bytes,uint32_t address,void* output,size_t size) {
    for(size_t i=0;i<size;++i) {
        auto found=bytes.find(address+uint32_t(i));
        if(found==bytes.end()) return false;
        static_cast<uint8_t*>(output)[i]=found->second;
    }
    return true;
}
bool virt(void* context,uint32_t address,void* out,size_t size) {
    return read(static_cast<Memory*>(context)->virtual_bytes,address,out,size);
}
bool phys(void* context,uint32_t address,void* out,size_t size) {
    auto& m=*static_cast<Memory*>(context);++m.physical_reads;
    return read(m.physical_bytes,address,out,size);
}
Memory fixture() {
    Memory m;
    put(m.virtual_bytes,128+28,0xe0000000);
    // The common header's extent is not the selected program's size. A zero
    // source offset reproduces the case missed by the old fixed +64 reader.
    put(m.virtual_bytes,128+880,92);
    put(m.virtual_bytes,128+896,244);put(m.virtual_bytes,128+904,300);
    put(m.virtual_bytes,128+244+872,0);put(m.virtual_bytes,128+244+876,12);
    put(m.virtual_bytes,128+300+872,64);put(m.virtual_bytes,128+300+876,24);
    for(unsigned i=0;i<3;++i) put(m.physical_bytes,0x1000+i*4,0x12340000+i);
    for(unsigned i=0;i<6;++i) put(m.physical_bytes,0x1040+i*4,0x87650000+i);
    put(m.virtual_bytes,2048+24,0xa0001000);put(m.virtual_bytes,2048+64,128);
    put(m.virtual_bytes,2048+128+40,64);put(m.virtual_bytes,2048+128+44,24);
    return m;
}
}
int main() {
    int failures=0;
    auto check=[&](bool value) {if(!value) ++failures;};
    auto vertex=[](Memory& m,uint32_t variant,uint32_t count) {
        return copy_title_vertex_shader_variant(128,variant,count,virt,phys,&m);
    };
    auto m=fixture();auto first=vertex(m,0,3),second=vertex(m,1,6);
    check(title_vertex_shader_variant_words(128,0,virt,&m)==3 &&
          title_vertex_shader_variant_words(128,1,virt,&m)==6);
    check(first==std::vector<uint32_t>({0x12340000,0x12340001,0x12340002}));
    check(second.size()==6 && second.front()==0x87650000 && second.back()==0x87650005);
    check(copy_title_pixel_shader_source(2048,6,virt,phys,&m)==second);
    put(m.physical_bytes,0x1000,0);check(first.front()==0x12340000); // Owned snapshot.
    put(m.virtual_bytes,128+28,0xa0001000);check(vertex(m,1,6)==second);
    auto reject=[&](auto change,auto action,bool before_physical=true) {
        auto bad=fixture();change(bad);
        try {action(bad);++failures;} catch(const Error&) {}
        if(before_physical) check(bad.physical_reads==0);
    };
    auto unchanged=[](Memory&){};
    {
        auto patched=fixture();
        for(unsigned i=0;i<3;++i)put(patched.virtual_bytes,0x8000+i*4,0x11223300+i);
        const auto output=copy_title_vertex_shader_output(128,0,3,0x8000,virt,&patched);
        check(output==std::vector<uint32_t>({0x11223300,0x11223301,0x11223302}) && patched.physical_reads==0);
        patched.virtual_bytes.clear();check(output[1]==0x11223301);
    }
    {
        TitleFinalizedVertexShaderLibrary cache;
        const std::vector<uint32_t> baseline={1,2,6},first_patch={1,2,9},second_patch={1,2,12};
        cache.update(128,0,baseline,first_patch);
        check(cache.unique_finalized(128,0,baseline)==first_patch &&
              !cache.unique_finalized(128,0,second_patch) &&
              !cache.unique_finalized(128,1,baseline));
        cache.update(128,0,first_patch,second_patch);
        check(cache.size()==1 && cache.select(128,0,baseline)==baseline &&
              cache.select(128,0,first_patch)==first_patch && cache.select(128,0,second_patch)==second_patch &&
              !cache.select(128,1,baseline) && !cache.unique_finalized(128,0,baseline));
        auto reused=std::vector<uint32_t>{4,5,6};
        cache.update(128,0,reused,reused);
        check(cache.size()==1 && cache.select(128,0,reused)==reused && !cache.select(128,0,baseline) &&
              !cache.unique_finalized(128,0,reused));
        bool rejected=false;try {cache.update(128,0,baseline,std::span<const uint32_t>(first_patch).first(2));}
        catch(const Error&){rejected=true;}check(rejected);
    }
    for(uint32_t destination:{0u,0x8001u,0xfffffffcu})
        reject(unchanged,[&](Memory& bad){copy_title_vertex_shader_output(128,0,3,destination,virt,&bad);});
    reject(unchanged,[&](Memory& bad){copy_title_vertex_shader_output(128,1,3,0x8000,virt,&bad);});
    reject(unchanged,[&](Memory& bad){copy_title_vertex_shader_output(128,2,3,0x8000,virt,&bad);});
    reject(unchanged,[&](Memory& bad){copy_title_vertex_shader_output(128,0,16385,0x8000,virt,&bad);});
    reject([](Memory& bad){put(bad.virtual_bytes,128+896,65540);},[&](Memory& bad){copy_title_vertex_shader_output(128,0,3,0x8000,virt,&bad);});
    reject(unchanged,[&](Memory& bad){copy_title_vertex_shader_output(128,0,3,0x8000,virt,&bad);});
    for(uint32_t size:{0u,4u,16385u})
        reject(unchanged,[&](Memory& bad){vertex(bad,0,size);});
    reject(unchanged,[&](Memory& bad){vertex(bad,2,3);});
    for(uint32_t relative:{245u,65540u})
        reject([&](Memory& bad){put(bad.virtual_bytes,128+896,relative);},[&](Memory& bad){vertex(bad,0,3);});
    reject([](Memory& bad){put(bad.virtual_bytes,128+244+872,1);},[&](Memory& bad){vertex(bad,0,3);});
    reject([](Memory& bad){put(bad.virtual_bytes,128+28,0xfffffff0);},[&](Memory& bad){vertex(bad,1,6);});
    reject([](Memory& bad){put(bad.virtual_bytes,128+28,0xbfffffb0);},[&](Memory& bad){vertex(bad,1,6);});
    reject([](Memory& bad){bad.physical_bytes.erase(0x100b);},[&](Memory& bad){vertex(bad,0,3);},false);
    reject(unchanged,[&](Memory& bad){copy_title_vertex_shader_variant(128,0,3,nullptr,phys,&bad);});
    reject(unchanged,[&](Memory& bad){copy_title_vertex_shader_variant(128,0,3,virt,nullptr,&bad);});
    reject(unchanged,[&](Memory& bad){copy_title_pixel_shader_source(0,6,virt,phys,&bad);});
    reject([](Memory& bad){put(bad.virtual_bytes,2048+64,UINT32_MAX);},
        [&](Memory& bad){copy_title_pixel_shader_source(2048,6,virt,phys,&bad);});
    // A valid high object field must not wrap its metadata traversal to low RAM.
    reject([](Memory& bad){
        put(bad.virtual_bytes,0xfffffff0,0xa0001000);
        put(bad.virtual_bytes,0x354,244);
        put(bad.virtual_bytes,0x430,0);put(bad.virtual_bytes,0x434,12);
    },
        [&](Memory& bad){copy_title_vertex_shader_variant(0xffffffd4,0,3,virt,phys,&bad);});
    std::cout<<"title shader source failures="<<failures<<'\n';return failures?1:0;
}
