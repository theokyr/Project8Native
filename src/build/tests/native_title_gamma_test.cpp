#include "native_renderer/title_gamma.h"
#include "native_renderer/renderer.h"
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;
namespace {
struct Source {
    std::array<uint8_t,1536> bytes{};
    unsigned calls=0;bool fail=false,throws=false;
    static bool read(void* context,uint32_t,void* out,size_t size) {
        auto& s=*static_cast<Source*>(context);++s.calls;
        if(s.throws)throw 42;
        if(s.fail || size!=s.bytes.size())return false;
        std::memcpy(out,s.bytes.data(),size);return true;
    }
    void word(size_t channel,size_t index,uint16_t value) {
        bytes[channel*512+index*2]=value>>8;bytes[channel*512+index*2+1]=value;
    }
};
}
int main() {
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* label){++cases;if(!ok){++failed;std::cerr<<label<<'\n';}};
    const auto reject=[&](auto operation,const char* label){bool caught=false;try{operation();}catch(const Error& e){caught=e.code==ErrorCode::invalid_input;}check(caught,label);};
    Source s;
    for(size_t i=0;i<256;++i) {
        s.word(0,i,uint16_t((i*4)<<6)|63);
        s.word(1,i,uint16_t((1023-i*3)<<6)|17);
        s.word(2,i,uint16_t(i<<6)|1);
    }
    const auto original=s.bytes;
    const auto ramp=copy_title_gamma(0x1000,Source::read,&s);
    check(s.bytes==original && s.calls==1,"one complete read and no writes");
    bool exact=true;for(size_t i=0;i<256;++i)exact&=ramp[i]==(((i*4)<<20)|((1023-i*3)<<10)|i);
    check(exact,"distinct channels, big endian and low-bit truncation");
    check((ramp.front()>>30)==0 && (ramp.back()>>30)==0,"reserved high bits stay clear");
    s.bytes.fill(0);const auto zero=copy_title_gamma(1,Source::read,&s);
    check(zero==std::array<uint32_t,256>{},"zero is a valid owned ramp");
    s.bytes.fill(255);const auto maximum=copy_title_gamma(UINT32_MAX-1535,Source::read,&s);
    bool white=true;for(auto v:maximum)white&=v==0x3fffffff;check(white,"maximum values and last valid address");
    check(ramp[255]==((1020u<<20)|(258u<<10)|255u),"owned ramp survives source reuse");
    const auto calls=s.calls;
    reject([&]{copy_title_gamma(UINT32_MAX-1534,Source::read,&s);},"overflow rejected before read");
    reject([&]{copy_title_gamma(0,Source::read,&s);},"null source rejected");
    reject([&]{copy_title_gamma(1,nullptr,&s);},"null reader rejected");
    check(s.calls==calls,"bad bounds do not call reader");
    s.fail=true;reject([&]{copy_title_gamma(1,Source::read,&s);},"failed read rejected");
    s.fail=false;s.throws=true;reject([&]{copy_title_gamma(1,Source::read,&s);},"reader exception becomes typed error");
    TitleGammaState state;
    check(!state.snapshot(),"initial gamma is unknown");
    auto token=state.begin();check(!state.snapshot(),"unfinished upload is unavailable");
    state.complete(token,ramp);check(state.snapshot()==ramp,"complete snapshot published");
    const auto retained=state.snapshot();token=state.begin();
    check(!state.snapshot() && retained==ramp,"new upload invalidates current state but not owned copies");
    state.complete(token,{});check(!state.snapshot(),"failed or PWL upload has no usable table");
    token=state.begin();state.complete(token,zero);check(state.snapshot()==zero,"valid zero ramp remains distinct from unknown");
    auto first=state.begin(),second=state.begin();state.complete(second,maximum);
    check(!state.snapshot(),"overlapping update cannot publish while older upload is active");
    state.complete(first,ramp);check(!state.snapshot(),"overlap invalidates both completions");
    first=state.begin();second=state.begin();state.complete(first,ramp);state.complete(second,maximum);
    check(!state.snapshot(),"overlap also rejects completion in begin order");
    token=state.begin();state.complete(token,maximum);check(state.snapshot()==maximum,"fresh serial upload restores known state");
    reject([&]{state.complete(token,ramp);},"duplicate completion rejected");
    check(!state.snapshot(),"invalid completion cannot retain a usable ramp");
    TitleGammaState bounded;std::array<uint64_t,8> active{};
    for(auto& t:active)t=bounded.begin();
    bool limited=false;try{bounded.begin();}catch(const Error& e){limited=e.code==ErrorCode::backpressure;}
    for(auto t:active)bounded.complete(t,ramp);
    check(limited && !bounded.snapshot(),"overflow is bounded and invalidates outstanding updates");
    std::cout<<"title gamma cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}
