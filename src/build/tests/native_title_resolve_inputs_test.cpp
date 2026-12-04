#include "native_renderer/title_resolve_inputs.h"
#include <iostream>
#include <map>
using namespace thps::native_renderer;
namespace {
struct Memory {
    std::map<uint32_t,uint32_t> words;
    static bool read(void* context,uint32_t address,void* out,size_t size) {
        auto& m=*static_cast<Memory*>(context);auto it=m.words.find(address);
        if(size!=4 || it==m.words.end())return false;
        auto* b=static_cast<uint8_t*>(out);for(unsigned k=0;k<4;++k)b[k]=uint8_t(it->second>>(24-k*8));return true;
    }
};
}
int main() {try {
    unsigned cases=0,failed=0;
    auto check=[&](bool ok,const char* label){++cases;if(!ok){++failed;std::cerr<<label<<'\n';}};
    auto rejects=[&](auto fn,const char* label){bool rejected=false;try{fn();}catch(const Error&){rejected=true;}check(rejected,label);};
    constexpr uint32_t device=0x40001000;
    Memory memory;
    memory.words={{device+10240,0x10410},{device+10248,0x10000},{device+10244,0x10333},
        {device+10648,4},{device+10652,0x5a11000},{device+10660,0x4302},{device+10656,0x4000400},
        {device+10680,5},{device+10684,0xa1b2c3d4},{device+10688,0xfffa},{device+10668,0xabcdef98}};
    TitleRasterState raster;raster.window({0,0,1024,1024},true);
    raster.set(TitleRasterState::raster_control,0x12345);raster.set(TitleRasterState::vte_control,0x43f);
    auto copy=[&](uint32_t kind=1,uint32_t source=4){return copy_title_resolve_inputs(device,kind,source,{0,0,1024,1024},raster,Memory::read,&memory);};
    auto owned=copy();
    const std::array<uint32_t,16> expected={0x10410,0x10000,0x10333,4,0x5a11000,0x4302,0x4000400,
        5,0xa1b2c3d4,0xfffa,0xabcdef98,0,0,0x4000400,0x10000,0x300};
    check(owned.words==expected,"CPU device words and temporary resolve overrides");
    verify_title_resolve_inputs(owned,TitleResolveInputs::registers,expected);
    for(size_t i=0;i<16;++i) {
        auto changed=expected;changed[i]^=1;
        rejects([&]{verify_title_resolve_inputs(owned,TitleResolveInputs::registers,changed);},"any changed oracle input is rejected");
    }
    auto regs=TitleResolveInputs::registers;std::swap(regs[0],regs[1]);
    rejects([&]{verify_title_resolve_inputs(owned,regs,expected);},"reordered oracle fields rejected");
    rejects([&]{verify_title_resolve_inputs(owned,regs,std::span(expected).first(15));},"missing oracle field rejected");
    for(auto [address,value]:memory.words) {
        auto missing=memory;missing.words.erase(address);
        rejects([&]{copy_title_resolve_inputs(device,1,4,{0,0,1024,1024},raster,Memory::read,&missing);},"missing CPU field cannot become zero");
    }
    memory.words[device+10648]=0;
    check(copy(3,0).words[TitleResolveInputs::color]==0x333,"temporary color-format adjustment");
    check(copy(1,0).words[TitleResolveInputs::color]==0x10333,"other destination keeps original color format");
    rejects([&]{copy(1,4);},"source selection mismatch rejected");
    memory.words[device+10648]=1;
    rejects([&]{copy(1,1);},"unqualified MRT source rejected");
    memory.words[device+10252]=0x11223344;
    auto color1=copy_title_resolve_inputs(device,0,1,{0,0,264,152},raster,Memory::read,&memory,true);
    check(color1.color1_info==0x11223344 && color1.words[TitleResolveInputs::control]==1,
        "qualified source1 owns its CPU color1 register");
    verify_title_resolve_color1_info(color1,0x11223344);
    rejects([&]{verify_title_resolve_color1_info(color1,0x11223345);},
        "changed source1 oracle rejected");
    rejects([&]{verify_title_resolve_color1_info(color1,std::nullopt);},
        "missing source1 oracle rejected");
    auto missing_color1=memory;missing_color1.words.erase(device+10252);
    rejects([&]{copy_title_resolve_inputs(device,0,1,{0,0,264,152},raster,Memory::read,&missing_color1,true);},
        "missing CPU color1 register rejected");
    rejects([&]{copy_title_resolve_inputs(device,0,2,{0,0,264,152},raster,Memory::read,&memory,true);},
        "source2 remains unqualified");
    memory.words[device+10648]=0;
    rejects([&]{copy_title_resolve_inputs(device,1,0,{0,0,0,1024},raster,Memory::read,&memory);},"empty resolve rectangle rejected");
    raster.window({0,0,1024,1024},false);rejects([&]{copy(1,0);},"unknown scissor cannot be copied from GPU");
    auto before=owned.words;memory.words.clear();check(owned.words==before,"CPU resolve owns its snapshot after memory changes");
    TitleOperationStream stream;TitleFrameIdentity first{device,40},frame{device,41};
    auto present=stream.begin(first,1,0x823BB778);stream.seal(present);stream.returned_present(present,frame);
    auto call=stream.begin(frame,1,0x823B4710);auto indexed=stream.emit(call,{true,false,6,40});
    stream.bind_indexed(indexed,700,1,{true,false,6,40});
    call=stream.begin(frame,1,0x823BC4B8);auto resolve=stream.emit(call,{false,true,0,0});
    check(stream.last_emission(call)==resolve && stream.resolve(700,2)==resolve,"resolve keeps CPU identity through frame alias");
    rejects([&]{stream.resolve(700,2);},"duplicate resolve order rejected");
    std::cout<<"CPU resolve cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
