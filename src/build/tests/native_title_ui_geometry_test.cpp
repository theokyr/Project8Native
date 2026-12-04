#include "native_renderer/title_ui_geometry.h"
#include "native_renderer/renderer.h"
#include <bit>
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;
struct Source {
    std::vector<uint8_t> bytes;
    uint32_t address=0x827ddb80;
    int calls=0;
    bool fail=false;
};
static bool read(void* context,uint32_t address,void* out,size_t size) {
    auto& s=*static_cast<Source*>(context);++s.calls;
    if(address!=s.address || size!=s.bytes.size()) return false;
    std::memcpy(out,s.bytes.data(),size);return !s.fail;
}
static Source source(uint32_t count,uint32_t stride) {
    Source s;
    for(uint32_t i=0;i<count;++i) for(uint32_t component=0;component<stride/4;++component) {
        // Color may have a NaN bit pattern, and must remain an integer payload.
        auto word=component==4?0xffc01234u:std::bit_cast<uint32_t>(float(i*10+component));
        for(int shift:{24,16,8,0}) s.bytes.push_back(uint8_t(word>>shift));
    }
    return s;
}
int main() {
    int failures=0;
    for(uint32_t count:{4u,28u,260u,1024u}) {
        auto s=source(count,28);
        auto g=copy_title_ui_geometry({0x8234fd14,13,count,s.address,28},read,&s);
        if(s.calls!=1 || g.vertices.size()!=count*28 || g.indices.size()!=count/4*6) ++failures;
        for(uint32_t i=0;i<count;++i) {
            uint32_t color=0;std::memcpy(&color,g.vertices.data()+i*28+16,4);
            if(color!=0xffc01234) ++failures;
        }
        constexpr uint32_t corners[]={0,1,3,3,1,2};
        for(uint32_t quad=0;quad<count/4;++quad)
            for(uint32_t corner=0;corner<6;++corner)
                if(g.indices[quad*6+corner]!=quad*4+corners[corner]) ++failures;
        auto saved=g.vertices;s.bytes.assign(s.bytes.size(),0);
        if(g.vertices!=saved) ++failures; // No retained scratch aliases.
        auto little=decode_ui_quads(saved,28,UiByteOrder::little_endian);
        if(little.vertices!=saved || little.indices!=g.indices) ++failures;
        DrawPacket p;bind_ui_geometry(p,std::move(g));
        if(p.stride!=28 || p.vertices!=saved || p.indices!=little.indices) ++failures;
    }
    auto s=source(4,36);s.address=0x82803ac8;
    auto g=copy_title_ui_geometry({0x82372fe4,13,4,s.address,36},read,&s);
    float uv1=0;std::memcpy(&uv1,g.vertices.data()+32,4);
    if(g.stride!=36 || uv1!=8.f) ++failures;
    auto reject=[&](auto action,ErrorCode code) {
        try {action();++failures;} catch(const Error& e) {if(e.code!=code) ++failures;}
    };
    reject([&]{copy_title_ui_geometry({0,13,4,s.address,36},read,&s);},ErrorCode::unsupported);
    reject([&]{copy_title_ui_geometry({0x8234fd14,13,1028,0x827ddb80,28},read,&s);},ErrorCode::invalid_input);
    reject([&]{decode_ui_quads(std::span(s.bytes).first(143),36);},ErrorCode::invalid_input);
    const auto throwing=[](void*,uint32_t,void*,size_t)->bool {throw 1;};
    reject([&]{copy_title_ui_geometry({0x82372fe4,13,4,s.address,36},throwing,&s);},ErrorCode::invalid_input);
    s.fail=true;
    reject([&]{copy_title_ui_geometry({0x82372fe4,13,4,s.address,36},read,&s);},ErrorCode::invalid_input);
    s.bytes[0]=0x7f;s.bytes[1]=0x80;s.bytes[2]=s.bytes[3]=0;
    reject([&]{decode_ui_quads(s.bytes,36);},ErrorCode::invalid_input);
    std::cout<<"title UI geometry failures="<<failures<<'\n';return failures?1:0;
}
