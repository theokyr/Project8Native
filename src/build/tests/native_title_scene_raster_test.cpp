#include "native_renderer/title_scene_raster.h"
#include "native_renderer/renderer.h"
#include <bit>
#include <cstring>
#include <iostream>
#include <tuple>
using namespace thps::native_renderer;
namespace {
constexpr uint32_t device=0x1000;
struct Memory {
    std::array<uint8_t,0x5000> bytes{};
    bool fail=false,raise=false;
    void word(uint32_t offset,uint32_t value) {
        for(unsigned i=0;i<4;++i)bytes[device+offset+i]=uint8_t(value>>(24-8*i));
    }
    void wide(uint32_t offset,uint64_t value){word(offset,uint32_t(value>>32));word(offset+4,uint32_t(value));}
    static bool read(void* c,uint32_t at,void* out,size_t size) {
        auto& m=*static_cast<Memory*>(c);if(m.raise)throw 1;
        if(m.fail || uint64_t(at)+size>m.bytes.size())return false;
        std::memcpy(out,m.bytes.data()+at,size);return true;
    }
};
}
int main() {
    unsigned cases=0,failures=0;
    const auto check=[&](bool ok,const char* label){++cases;if(!ok){++failures;std::cerr<<label<<'\n';}};
    const auto reject=[&](auto fn,const char* label){bool caught=false;try{fn();}catch(const Error&){caught=true;}check(caught,label);};
    using R=TitleRasterState;Memory m;R previous;
    previous.set(R::color_mask,15);previous.set(R::mode_control,4);previous.set(R::index_offset,999);
    previous.window({4,8,1040,584},true);
    m.word(10332,3);m.word(10452,5);
    const auto prepare=[&](uint32_t base=0){return prepare_title_scene_raster(device,base,previous,Memory::read,&m);};
    auto before=m.bytes;auto state=prepare();
    check(m.bytes==before,"projection does not write guest memory");
    check(state.get(R::color_mask)==15 && state.get(R::mode_control)==4,"non-dirty CPU cache cannot replace emitted values");
    check(state.get(R::scissor_tl)==0x80004,"direct window state survives");
    check(state.get(R::index_offset)==0 && previous.get(R::index_offset)==999,"draw base overrides flush and leaves previous immutable");
    check(prepare(0xffffffffu).get(R::index_offset)==0xffffffffu,"base vertex retains owner word bits");
    reject([&]{state.get(R::blend2);},"unknown unconsumed fields stay unknown");
    m=Memory();m.word(12416,1);m.word(10452,0x105);m.wide(16,uint64_t(1)<<52);
    check(prepare().get(R::mode_control)==0x104,"PS update selects mode4 preserving upper bits");
    m.word(12416,0);m.word(10452,0x104);m.wide(16,uint64_t(1)<<51);
    check(prepare().get(R::mode_control)==0x105,"null PS update selects mode5");
    m.word(12416,1);m.word(10452,5);
    check(prepare().get(R::mode_control)==4,"VS-only update does not change non-null PS mode");
    m.word(10452,0x105);m.wide(16,0);
    check(prepare().get(R::mode_control)==4,"no shader update retains emitted mode");
    m.wide(16,8);check(prepare().get(R::mode_control)==0x105,"explicit dirty mode emits cached word");
    m=Memory();m.wide(16,(uint64_t(1)<<52)|8);m.word(12416,1);m.word(10452,5);
    check(prepare().get(R::mode_control)==4,"projected mode supersedes stale dirty cache");
    m.word(10808,0x40000000);reject([&]{prepare();},"bin-selected shader route is not fabricated");
    m.wide(16,0);check(prepare().get(R::mode_control)==4,"no shader work need not reinterpret bin state");
    m=Memory();
    for(auto [field,destination,offset,dirty_offset,rotation]:{
        std::tuple{R::depth_control,0x2200u,10420u,16u,52u},
        {R::blend1,0x2209u,10456u,16u,52u},
        {R::blend2,0x220au,10460u,16u,52u},
        {R::blend3,0x220bu,10464u,16u,52u},
        {R::stencil_reference,0x210du,10368u,24u,41u},
        {R::min_index,0x2101u,10320u,24u,41u},
        {R::max_index,0x2100u,10316u,24u,41u},
        {R::color1,0x2003u,10252u,24u,25u},
        {R::color2,0x2004u,10256u,24u,25u},
        {R::color3,0x2005u,10260u,24u,25u},
        {R::screen_tl,0x200eu,10296u,24u,25u},
        {R::screen_br,0x200fu,10300u,24u,25u},
        {R::vertex_control,0x2302u,10560u,32u,26u}}) {
        m=Memory();m.word(offset,0x12345678);
        const auto bit=destination&0xff;
        m.wide(dirty_offset,std::rotr(uint64_t(1)<<(63-bit),int(rotation)));
        check(prepare().get(field)==0x12345678,"dirty register mapping");
    }
    m=Memory();m.fail=true;reject([&]{prepare();},"failed read");
    m=Memory();m.raise=true;reject([&]{prepare();},"throwing reader normalized");
    reject([&]{prepare_title_scene_raster(0xfffffff0,0,previous,Memory::read,&m);},"device bounds");
    reject([&]{previous.set(R::count,0);},"field setter bounds");
    std::cout<<"scene raster cases="<<cases<<" failures="<<failures<<'\n';return failures?1:0;
}
