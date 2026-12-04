#include "title_shader_capture.h"
#include "native_renderer/title_clear_scope.h"
#include <iostream>
#include <thread>
using namespace thps::native_renderer;
int main() {
    int failures=0;
    PendingTitleUiDraw outer,inner;outer.geometry.vertices.resize(112);inner.geometry.vertices.resize(144);
    auto claim=[](uint32_t device=1,uint32_t words=28) {return NativeTitleDrawScope::Claim(device,0x823b40b8,words,16,4096-304);};
    if(claim()) ++failures;
    {
        NativeTitleDrawScope scope(1,4096,&outer);
        if(NativeTitleDrawScope::Claim(1,0x823b40b8,28,16,4096-320) || claim(2) || claim(1,27) || NativeTitleDrawScope::Claim(1,0,28,16,4096-304) ||
           NativeTitleDrawScope::Claim(1,0x823b40b8,28,4,4096-304)) ++failures;
        {NativeTitleDrawScope unsupported(1,4096,nullptr);if(claim()) ++failures;}
        try {
            NativeTitleDrawScope nested(2,4096,&inner);
            if(claim() || claim(2,36)!=&inner || claim(2,36)) ++failures;
            throw 1;
        } catch(int) {}
        bool other_thread_claimed=false;
        std::thread other([&]{other_thread_claimed=claim()!=nullptr;});other.join();
        if(other_thread_claimed || claim()!=&outer || claim()) ++failures;
    }
    if(claim() || !outer.allocation_seen || !inner.allocation_seen) ++failures;
    TitleClearInput clear;
    auto clear_claim=[&](int32_t target=0) {return TitleClearScope::claim(1,4096-304,0x823BAD8C,21,4,target,clear);};
    if(clear_claim()) ++failures;
    {
        TitleClearScope scope(1,4096,49,173);
        if(TitleClearScope::claim(2,4096-304,0x823BAD8C,21,4,0,clear) ||
           TitleClearScope::claim(1,4096-300,0x823BAD8C,21,4,0,clear) ||
           TitleClearScope::claim(1,4096-304,0x823B40B8,21,4,0,clear) ||
           TitleClearScope::claim(1,4096-304,0x823BAD8C,28,4,0,clear) ||
           TitleClearScope::claim(1,4096-304,0x823BAD8C,21,16,0,clear) || clear_claim(4)) ++failures;
        {TitleClearScope nested(2,4096,0,0);if(clear_claim()) ++failures;}
        bool crossed=false;std::thread thread([&]{TitleClearInput other;crossed=TitleClearScope::claim(1,4096-304,0x823BAD8C,21,4,0,other);});thread.join();
        if(crossed || !clear_claim() || clear.flags!=49 || clear.stencil!=173 || clear.target!=0 ||
           clear_claim() || !clear_claim(-1)) ++failures;
    }
    if(clear_claim()) ++failures;
    clear.bounds={0,0,1040,584};clear.color={0,0,0,1};clear.depth=1;clear.bias=0.5f;
    const auto bytes=clear.vertex_bytes();
    auto word=[&](unsigned i){return uint32_t(bytes[i])<<24|uint32_t(bytes[i+1])<<16|uint32_t(bytes[i+2])<<8|bytes[i+3];};
    if(word(0)!=0xbf000000 || word(4)!=0xbf000000 || word(28)!=std::bit_cast<uint32_t>(1039.5f) ||
       word(32)!=0xbf000000 || word(56)!=std::bit_cast<uint32_t>(1039.5f) ||
       word(60)!=std::bit_cast<uint32_t>(583.5f) || word(64)!=0x3f800000 || word(80)!=0x3f800000) ++failures;
    std::cout<<"native title draw scope failures="<<failures<<'\n';return failures?1:0;
}
