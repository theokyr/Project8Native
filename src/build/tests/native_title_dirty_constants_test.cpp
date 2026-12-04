#include "native_renderer/title_shader_constants.h"
#include "native_renderer/renderer.h"
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;
struct Source {unsigned calls=0;unsigned fail=0;};
static bool read(void* ctx,uint32_t address,void* output,size_t size) {
    auto& s=*static_cast<Source*>(ctx);++s.calls;
    if(s.calls==s.fail) return false;
    if(address<0x1000 || uint64_t(address)+size>0x2000) return false;
    auto* p=static_cast<uint8_t*>(output);
    for(size_t i=0;i<size;i+=4) {
        uint32_t value=(address-0x1000+i)/4+1;
        p[i]=value>>24;p[i+1]=value>>16;p[i+2]=value>>8;p[i+3]=value;
    }
    return true;
}
int main() {
    int failures=0;
    auto check=[&](bool ok){if(!ok) ++failures;};
    auto reject=[&](auto action){try {action();++failures;} catch(const Error&) {}};
    TitleShaderConstants state;Source source;
    // Highest two bits are one contiguous range; lowest bit is c252..255.
    state.load_dirty_bank(false,0xc000000000000001ull,0x1000,read,&source);
    check(source.calls==2 && state.vertex(0)[0]==1 && state.vertex(7)[3]==32 && state.vertex(255)[3]==1024);
    reject([&]{state.vertex(8);});reject([&]{state.pixel(0);});
    state.load_dirty_bank(true,~0ull,0x1000,read,&source);
    check(source.calls==3 && state.pixel(154)[0]==617 && state.pixel(255)[3]==1024);
    state.write(0,std::array<uint32_t,4>{99,98,97,96});
    source={0,2};
    reject([&]{state.load_dirty_bank(false,0x8000000000000001ull,0x1000,read,&source);});
    check(state.vertex(0)[0]==99); // No published prefix after the second read fails.
    state.load_dirty_bank(false,0,0,nullptr,nullptr);
    reject([&]{state.load_dirty_bank(false,1,0xfffff010,read,&source);});
    reject([&]{state.load_dirty_bank(false,1,0x1001,read,&source);});
    state.reset();reject([&]{state.vertex(255);});
    {
        // load_dirty_bank_bytes over the same bytes: equal states, including after set_word writes (whose raw image it compares).
        uint8_t bank[4096];Source all;
        read(&all,0x1000,bank,sizeof(bank));
        TitleShaderConstants staged,host;
        staged.write(4,std::array<uint32_t,4>{5,6,7,8});host.write(4,std::array<uint32_t,4>{5,6,7,8});   // equal to the bank's c1
        staged.write(1028,std::array<uint32_t,4>{1,2,3,4});host.write(1028,std::array<uint32_t,4>{1,2,3,4});   // differs from it
        all={};staged.load_dirty_bank(false,0xc000000000000001ull,0x1000,read,&all);
        host.load_dirty_bank_bytes(false,0xc000000000000001ull,bank);
        all={};staged.load_dirty_bank(true,0x8000000000000000ull,0x1000,read,&all);
        host.load_dirty_bank_bytes(true,0x8000000000000000ull,bank);
        check(!staged.first_difference(host) && host.vertex(1)[0]==5 && host.pixel(1)[0]==5);
        bank[64]^=1;   // group 1 changed: rewritten
        host.load_dirty_bank_bytes(false,0x4000000000000000ull,bank);
        check(host.vertex(4)[0]==(17u^0x01000000u) && host.vertex(5)[0]==21);
        TitleShaderConstants shared=host;   // a write to a shared chunk leaves the other copy alone
        bank[64]^=1;
        host.load_dirty_bank_bytes(false,0x4000000000000000ull,bank);
        check(host.vertex(4)[0]==17 && shared.vertex(4)[0]==(17u^0x01000000u));
    }
    {
        // apply_default_runs against apply_defaults: runs split at gaps and chunk boundaries, a repeated word, unknown and known words.
        std::vector<std::pair<uint32_t,uint32_t>> words;
        for(uint32_t w=250;w<262;++w)words.emplace_back(w,w*3);
        words.emplace_back(300,1);words.emplace_back(301,2);words.emplace_back(250,7);words.emplace_back(1100,9);
        std::vector<uint32_t> runs;
        TitleShaderConstants::pack_default_runs(words,runs);
        check(runs.size()==2+6+2+6+2+2+2+1+2+1);
        TitleShaderConstants a,b;
        a.write(252,std::array<uint32_t,4>{756,759,762,0});b.write(252,std::array<uint32_t,4>{756,759,762,0});
        for(int pass=0;pass<3;++pass) {
            a.apply_defaults(words);b.apply_default_runs(runs);
            check(!a.first_difference(b));
        }
        check(b.vertex(63)[3]==765 && b.vertex(64)[0]==768);
    }
    std::cout<<"dirty constant failures="<<failures<<'\n';return failures?1:0;
}
