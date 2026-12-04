#include "native_renderer/title_indexed_constants.h"
#include "native_renderer/renderer.h"
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;
namespace {
constexpr uint32_t device=0x10000,vs=0x20000,ps=0x22000,source=0x30000;
struct Memory {
    std::vector<uint8_t> bytes=std::vector<uint8_t>(0x40000);
    bool fail_physical=false,throw_virtual=false;
    void word(uint32_t address,uint32_t value) {for(unsigned i=0;i<4;++i)bytes.at(address+i)=uint8_t(value>>(24-i*8));}
    void wide(uint32_t address,uint64_t value) {word(address,value>>32);word(address+4,value);}
    static bool read(void* context,uint32_t address,void* out,size_t size) {
        auto& m=*static_cast<Memory*>(context);
        if(m.throw_virtual)throw 1;
        if(uint64_t(address)+size>m.bytes.size())return false;
        std::memcpy(out,m.bytes.data()+address,size);return true;
    }
    static bool physical(void* context,uint32_t address,void* out,size_t size) {
        return !static_cast<Memory*>(context)->fail_physical && read(context,address,out,size);
    }
    Memory() {
        word(device+12420,vs);word(device+12416,ps);word(device+10452,4);
        word(vs+896,128);word(vs+904,192);word(ps+64,128);
        word(vs+28,source);word(ps+24,source);
        // Two defaults overlap: PS writes c154 first, VS then replaces it.
        for(auto [metadata,offset]:{std::pair{vs+872,0x100u},std::pair{ps+40,0x200u}}) {
            word(metadata+20,256);word(metadata+256+24,8);
            word(metadata+256+32,(154u<<16)|4);word(metadata+256+36,offset);
            for(unsigned i=0;i<4;++i)word(source+offset+i*4,offset+i);
        }
        wide(device,uint64_t(1)<<25);
        for(unsigned i=0;i<4;++i)word(device+1792+154*16+i*4,200+i);
    }
};
}
int main() {
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* message){++cases;if(!ok){++failed;std::cerr<<message<<'\n';}};
    const auto reject=[&](auto operation,const char* message) {
        bool caught=false;try{operation();}catch(const Error&){caught=true;}check(caught,message);
    };
    TitleShaderConstants previous;
    previous.write(151*4,std::array<uint32_t,4>{17,18,19,20});
    const auto prepare=[&](Memory& m) {
        return prepare_title_indexed_constants(device,previous,Memory::read,Memory::physical,&m);
    };
    Memory m;const auto original=m.bytes;
    auto result=prepare(m);
    check(result.constants.vertex(154)[0]==200 && result.constants.vertex(151)[0]==17,"dirty bank precedes unchanged native values");
    check(!result.vertex_variant && !result.vertex_defaults && !result.pixel_defaults,"no shader update does not infer a binding");
    check(m.bytes==original,"projection does not mutate guest state");
    m.word(device+1792+154*16,900);
    check(result.constants.vertex(154)[0]==200,"owned snapshot survives CPU bank overwrite");
    reject([&]{result.constants.pixel(0);},"unknown constants are not fabricated");
    reject([&]{previous.vertex(154);},"previous state remains unchanged");
    // Independent expected outcomes for ordinary, incompatible and mode-transition routes.
    struct Case {bool pixel;unsigned mode,dirty,link,flags,variant;bool vd,pd;uint32_t expected;};
    for(const auto& c:{
        Case{true,4,1,0,0,0,true,false,0x100},
        Case{true,4,2,0,0,0,false,true,0x200},
        Case{true,4,3,0,0,0,true,true,0x100},
        Case{true,5,2,0,0,0,true,true,0x100},
        Case{true,4,2,1,0,0,true,true,0x100},
        Case{true,4,2,0,128,0,true,true,0x100},
        Case{false,5,2,0,0,0,false,false,200},
        Case{false,4,2,0,0,0,true,false,0x100},
        Case{false,5,1,0,0,0,true,false,0x100},
        Case{false,5,2,1,0,0,true,false,0x100},
        Case{false,5,2,0,128,0,true,false,0x100},
        Case{false,5,2,0,0,1,false,false,200},
        Case{false,5,2,1,0,1,true,false,0x100}}) {
        Memory input;input.word(device+12416,c.pixel?ps:0);input.word(device+10452,c.mode);
        input.wide(device+16,uint64_t(c.dirty)<<51);input.bytes[device+10810]=c.flags;
        input.word(vs+872,c.variant?0x20:0);
        input.word(vs+872+(c.variant?192:128)+20,c.link);
        auto next=prepare(input);
        check(next.constants.vertex(154)[0]==c.expected,"constant order or mode transition");
        check(next.vertex_defaults==c.vd && next.pixel_defaults==c.pd,"default selection");
        check(next.vertex_variant==c.variant && next.pixel_shader==(c.pixel?ps:0),"explicit null-stage variant");
    }
    // A changed declaration/stride is not the UI allocator's stride transition.
    m=Memory();m.bytes[device+11552]=255;m.wide(device+16,uint64_t(1)<<49);
    check(prepare(m).constants.vertex(154)[0]==200,"indexed path has no UI stride dirty injection");
    m.word(device+12416,0);m.word(device+10452,4);
    check(prepare(m).constants.vertex(154)[0]==0x100,"null mode transition on declaration-only update");
    m=Memory();m.wide(device+8,uint64_t(1)<<63);m.word(device+5888,1234);
    check(prepare(m).constants.pixel(0)[0]==1234,"pixel CPU dirty bank is owned without a shader update");
    m.wide(device+16,uint64_t(1)<<51);m.fail_physical=true;
    reject([&]{prepare(m);},"failed physical copy rejects projection");m.fail_physical=false;
    m.word(vs+872+256+24,65537);reject([&]{prepare(m);},"default budget is bounded");
    m=Memory();m.wide(device+16,uint64_t(1)<<51);m.word(vs+896,65540);
    reject([&]{prepare(m);},"variant metadata budget is bounded");
    m.word(vs+896,127);reject([&]{prepare(m);},"unaligned metadata is rejected");
    m.word(vs+896,128);m.word(vs+872+20,UINT32_MAX);
    reject([&]{prepare(m);},"default relative overflow cannot wrap to readable low memory");
    m.word(device+12420,UINT32_MAX-512);m.word(383,128);
    reject([&]{prepare(m);},"high shader object cannot wrap into low memory");
    m.word(device+12420,0);reject([&]{prepare(m);},"shader update requires vertex object");
    // Control state is emitted without either ALU bank or shader binding
    // changing. All 40 words, including the last loop, must survive mutation.
    m=Memory();m.wide(device,0);m.wide(device+24,2);
    for(uint32_t i=0;i<40;++i)m.word(device+9984+i*4,0x12340000u+i);
    auto control=prepare(m);const auto cpu_before=m.bytes;
    for(uint32_t i=0;i<40;++i)check(control.constants.control(i)==0x12340000u+i,"complete dirty control bank");
    check(m.bytes==cpu_before,"control snapshot does not mutate source");
    m.word(device+10140,0x010007);m.wide(device+24,0);
    auto retained=prepare_title_indexed_constants(device,control.constants,Memory::read,Memory::physical,&m);
    check(retained.constants.control(39)==0x12340027u,"clean bank preserves last emitted value");
    reject([&]{prepare(m).constants.control(39);},"clean unknown bank is not read speculatively");
    m.wide(device+24,2);
    check(prepare(m).constants.control(39)==0x010007,"dirty bank replaces retained loop state");
    check(control.constants.control(39)==0x12340027u,"prior control snapshot is immutable");
    m=Memory();m.throw_virtual=true;reject([&]{prepare(m);},"throwing reader is contained");
    reject([&]{prepare_title_indexed_constants(UINT32_MAX-100,previous,Memory::read,Memory::physical,&m);},"device overflow");
    reject([&]{prepare_title_indexed_constants(device,previous,nullptr,Memory::physical,&m);},"reader required");
    TitleShaderConstants a,b;
    a.write(5,std::array<uint32_t,1>{0});
    check(a.first_difference(b)==5,"known zero differs from unknown");
    b.write(5,std::array<uint32_t,1>{1});check(a.first_difference(b)==5,"known value mismatch");
    b.write(5,std::array<uint32_t,1>{0});check(!a.first_difference(b),"equal known words match");
    b.write(5,std::array<uint32_t,1>{9});
    a.reset();b.reset();check(!a.first_difference(b),"unknown stale bytes are ignored");
    std::cout<<"indexed constant cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}
