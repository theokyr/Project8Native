#include "native_renderer/title_raster_state.h"
#include "native_renderer/renderer.h"
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;
struct Source {uint8_t bytes[256]{};unsigned calls=0,fail=0;};
static bool read(void* context,uint32_t address,void* out,size_t size) {
    auto& s=*static_cast<Source*>(context);
    if(++s.calls==s.fail || address<0x1000 || uint64_t(address)+size>0x1100) return false;
    std::memcpy(out,s.bytes+address-0x1000,size);return true;
}
int main() {
    TitleRasterState state;Source source;
    source.bytes[3]=7;source.bytes[7]=9;source.bytes[11]=11;
    state.emit(0x2200,0xa000000000000000,0x1000,read,&source);
    int failures=state.get(TitleRasterState::depth_control)!=7 || state.get(TitleRasterState::color_control)!=11;
    try {state.get(TitleRasterState::blend_control);++failures;} catch(const Error&) {}
    source.bytes[3]=31;source.fail=source.calls+2;
    try {state.emit(0x2200,0xe000000000000000,0x1000,read,&source);++failures;} catch(const Error&) {}
    if(state.get(TitleRasterState::depth_control)!=7) ++failures;
    source.fail=0;state.emit(0x2200,0x4000000000000000,0x1000,read,&source);
    if(state.get(TitleRasterState::blend_control)!=9 || state.get(TitleRasterState::depth_control)!=7) ++failures;
    state.window({0x4001,2,1040,584},true);
    if(state.get(TitleRasterState::window_offset)!=0 || state.get(TitleRasterState::scissor_tl)!=0x20001 ||
       state.get(TitleRasterState::scissor_br)!=0x2480410) ++failures;
    state.window({},false);
    try {state.get(TitleRasterState::scissor_tl);++failures;} catch(const Error&) {}
    state.emit(0x2200,0,0,nullptr,nullptr);
    for(auto pair:std::initializer_list<std::pair<uint32_t,uint32_t>>{
        {0x2000,0x10810410},{0x2001,0},{0x2002,0x3b5},{0x2104,15},{0x210e,0x3b808081},
        {0x210f,0x44020000},{0x2110,0x44020000},{0x2111,0xc3920000},{0x2112,0x43920000},
        {0x2113,0x3f800000},{0x2114,0},{0x2200,0x700772},{0x2201,0x7060706},
        {0x2202,0x8700000c},{0x2204,0x80000},{0x2205,0x218000},{0x2206,0x43f},{0x2302,4}}) {
        for(unsigned i=0;i<4;++i) source.bytes[i]=uint8_t(pair.second>>(24-i*8));
        state.emit(pair.first,uint64_t(1)<<63,0x1000,read,&source);
    }
    state.window({0,0,1040,584},true);
    DrawPacket packet;bind_title_raster(packet,state);
    if(packet.width!=1040 || packet.height!=584 || packet.samples!=2 || packet.scissor[2]!=1040 ||
       packet.alpha_reference!=1.f/255 || !packet.depth_test || packet.depth_write || !packet.blend ||
       packet.color_blend.source!=DrawPacket::BlendFactor(4) || packet.color_blend.destination!=DrawPacket::BlendFactor(5)) ++failures;
    // PA_SU_SC_MODE_CNTL's low three bits are the cull front/back and face registers, and the
    // scene adapters qualify the register as `& ~7u == 0x218000`. Factory's UI draws read
    // 0x00218002 - a cull bit - and this path refused them 1702 times, which is why the run
    // reported ui=0. Culling is not a raster convention difference.
    for(uint32_t cull:{0u,1u,2u,3u,4u,7u}) {
        source.bytes[0]=uint8_t((0x218000u|cull)>>24);source.bytes[1]=uint8_t((0x218000u|cull)>>16);
        source.bytes[2]=uint8_t((0x218000u|cull)>>8);source.bytes[3]=uint8_t(0x218000u|cull);
        state.emit(0x2205,uint64_t(1)<<63,0x1000,read,&source);
        try {bind_title_raster(packet,state);} catch(const Error&) {++failures;}
    }
    // And the rest of the register is still compared whole: a bit above the cull set is
    // outside the convention and must still be refused.
    for(uint32_t other:{0x8u,0x10u,0x100000u,0x400000u}) {
        const uint32_t value=0x218000u|other;
        source.bytes[0]=uint8_t(value>>24);source.bytes[1]=uint8_t(value>>16);
        source.bytes[2]=uint8_t(value>>8);source.bytes[3]=uint8_t(value);
        state.emit(0x2205,uint64_t(1)<<63,0x1000,read,&source);
        bool refused=false;try {bind_title_raster(packet,state);} catch(const Error&) {refused=true;}
        if(!refused) ++failures;
    }
    {
        const uint32_t value=0x218000u;source.bytes[0]=uint8_t(value>>24);source.bytes[1]=uint8_t(value>>16);
        source.bytes[2]=uint8_t(value>>8);source.bytes[3]=uint8_t(value);
        state.emit(0x2205,uint64_t(1)<<63,0x1000,read,&source);
        try {bind_title_raster(packet,state);} catch(const Error&) {++failures;}
    }
    state.window({},false);
    try {bind_title_raster(packet,state);++failures;} catch(const Error&) {}
    if(packet.width!=1040) ++failures;
    state.reset();try {state.get(TitleRasterState::depth_control);++failures;} catch(const Error&) {}
    std::cout<<"title raster state failures="<<failures<<'\n';return failures?1:0;
}
