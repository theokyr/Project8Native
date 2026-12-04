#include "native_renderer/title_ui_shaders.h"
#include "native_renderer/renderer.h"
#include <cstring>
#include <iostream>
#include <fstream>
#include <chrono>
using namespace thps::native_renderer;
struct Memory {std::vector<uint8_t> virtual_bytes=std::vector<uint8_t>(4096),physical_bytes=std::vector<uint8_t>(16384);};
static void put(std::vector<uint8_t>& bytes,size_t offset,uint32_t value) {
    for(unsigned i=0;i<4;++i) bytes.at(offset+i)=uint8_t(value>>(24-i*8));
}
static bool copy(std::vector<uint8_t>& bytes,uint32_t address,void* out,size_t size) {
    if(uint64_t(address)+size>bytes.size()) return false;
    std::memcpy(out,bytes.data()+address,size);return true;
}
static bool virt(void* context,uint32_t address,void* out,size_t size) {return copy(static_cast<Memory*>(context)->virtual_bytes,address,out,size);}
static bool phys(void* context,uint32_t address,void* out,size_t size) {return copy(static_cast<Memory*>(context)->physical_bytes,address,out,size);}
int main() {
    Memory m;int failures=0;
    put(m.virtual_bytes,128+28,0xe0000000);put(m.virtual_bytes,128+880,64+156);
    put(m.virtual_bytes,128+896,64);
    put(m.virtual_bytes,128+64+872,64);put(m.virtual_bytes,128+64+876,156);
    put(m.virtual_bytes,2048+24,0xe0002000);put(m.virtual_bytes,2048+64,128);
    put(m.virtual_bytes,2048+128+40,64);put(m.virtual_bytes,2048+128+44,60);
    for(unsigned i=0;i<39;++i) put(m.physical_bytes,0x1040+i*4,0x12345600+i);
    for(unsigned i=0;i<15;++i) put(m.physical_bytes,0x3040+i*4,0x789abc00+i);
    auto vs=copy_title_ui_shader(128,false,39,virt,phys,&m);
    auto ps=copy_title_ui_shader(2048,true,15,virt,phys,&m);
    if(vs.size()!=39 || vs.front()!=0x12345600 || vs.back()!=0x12345626 || ps.size()!=15 || ps.back()!=0x789abc0e) ++failures;
    auto reject=[&](auto action) {try {action();++failures;} catch(const Error&) {}};
    reject([&]{copy_title_ui_shader(128,false,45,virt,phys,&m);});
    // The alias offset depends on the source region; A000 has no extra page.
    put(m.virtual_bytes,128+28,0xa0001000);
    if(copy_title_ui_shader(128,false,39,virt,phys,&m)!=vs) ++failures;
    put(m.virtual_bytes,128+28,0xe0000000);
    const auto artifacts=std::filesystem::temp_directory_path()/("thp8-ui-shader-test-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if(!std::filesystem::create_directory(artifacts)) return 1;
    auto save=[&](const char* name,const std::vector<uint32_t>& words) {
        std::ofstream file(artifacts/name,std::ios::binary);
        for(uint32_t word:words) for(unsigned i=0;i<4;++i) file.put(char(word>>(8*i)));
        if(!file) throw std::runtime_error("test artifact write");
    };
    save("ui_dd.vert.source",vs);save("ui_dd.frag.source",ps);
    const std::vector<uint32_t> fake_spirv={0x07230203,0x10000,0,1,0};
    save("ui_dd.vert.spv",fake_spirv);save("ui_dd.frag.spv",fake_spirv);
    DrawPacket packet;packet.stride=28;
    bind_title_ui_shaders(packet,128,2048,virt,phys,&m,artifacts);
    if(packet.vertex_shader.source_words!=vs || packet.pixel_shader.source_words!=ps ||
       packet.vertex_shader.spirv!=fake_spirv || packet.abi!=DrawPacket::Abi::retail_ui_v1) ++failures;
    auto mismatch=ps;mismatch.back()^=1;save("ui_dd.frag.source",mismatch);
    reject([&]{bind_title_ui_shaders(packet,128,2048,virt,phys,&m,artifacts);});
    if(packet.pixel_shader.source_words!=ps) ++failures; // Rejection is transactional.
    save("ui_dd.frag.source",ps);save("ui_dd.frag.spv",{0,0,0,0,0});
    reject([&]{bind_title_ui_shaders(packet,128,2048,virt,phys,&m,artifacts);});
    if(packet.pixel_shader.spirv!=fake_spirv) ++failures;
    std::filesystem::remove_all(artifacts);
    put(m.virtual_bytes,2048+128+40,65);
    reject([&]{copy_title_ui_shader(2048,true,15,virt,phys,&m);});
    put(m.virtual_bytes,2048+64,UINT32_MAX);
    reject([&]{copy_title_ui_shader(2048,true,15,virt,phys,&m);});
    put(m.virtual_bytes,128+28,0xffffffc0);
    reject([&]{copy_title_ui_shader(128,false,39,virt,phys,&m);});
    std::cout<<"title UI shader source failures="<<failures<<'\n';return failures?1:0;
}
