#include "native_renderer/title_scene_inputs.h"
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;
namespace {
constexpr uint32_t device=0x10000,vs=0x20000,ps=0x24000,ib=0x26000;
struct Memory {
    std::vector<uint8_t> bytes=std::vector<uint8_t>(0x40000);
    bool fail=false,raise=false,change_frame=false;
    void word(uint32_t at,uint32_t value) {for(unsigned i=0;i<4;++i)bytes.at(at+i)=uint8_t(value>>(24-i*8));}
    static bool read(void* opaque,uint32_t at,void* out,size_t n) {
        auto& m=*static_cast<Memory*>(opaque);
        if(m.raise)throw 1;
        if(uint64_t(at)+n>m.bytes.size())return false;
        std::memcpy(out,m.bytes.data()+at,n);return true;
    }
    static bool physical(void* opaque,uint32_t at,void* out,size_t n) {
        auto& m=*static_cast<Memory*>(opaque);
        if(m.change_frame)m.word(device+20000,8);
        return !m.fail && read(opaque,at==0x10001000?0x1000:at,out,n);
    }
    Memory() {
        word(device+20000,7);word(device+12420,vs);word(device+12416,ps);word(device+12164,ib);
        word(vs+896,128);word(vs+904,192);word(vs+28,0x30000);
        word(vs+872+128,16);word(vs+872+128+4,12);
        word(vs+872+192,32);word(vs+872+192+4,12);
        word(ps+64,128);word(ps+24,0x31000);word(ps+40+128,16);word(ps+40+128+4,12);
        for(uint32_t i=0;i<3;++i) {word(0x30010+i*4,0x12340000+i);word(0x30020+i*4,0x56780000+i);word(0x31010+i*4,0x98760000+i);}
        word(ib,0x20200002);word(ib+24,0xa0034000);word(ib+28,8);
        word(0x34000,0x00010002);word(0x34004,0x00030004);
        for(unsigned i=0;i<2;++i) {
            word(device+1024+(94+i)*8,0x32003+i*0x1000);
            word(device+1024+(94+i)*8+4,((32+i*32)/4)<<2|2);
            for(unsigned j=0;j<32+i*32;++j)bytes[0x32000+i*0x1000+j]=uint8_t(j+i);
        }
    }
};
}
int main() {
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* message){++cases;if(!ok){++failed;std::cerr<<message<<'\n';}};
    const auto reject=[&](auto fn,const char* msg){bool caught=false;try{fn();}catch(const Error&){caught=true;}check(caught,msg);};
    TitleShaderConstants previous;TitleRasterState previous_raster;Memory m;
    using R=TitleRasterState;
    for(unsigned i=0;i<R::count;++i)previous_raster.set(R::Field(i),0);
    previous_raster.set(R::vte_control,0x3f);previous_raster.set(R::clip_control,0x80000);
    previous_raster.set(R::surface,1040);previous_raster.set(R::mode_control,4);
    previous_raster.set(R::xscale,0x44020000);previous_raster.set(R::xoffset,0x44020000);
    previous_raster.set(R::yscale,0xc3920000);previous_raster.set(R::yoffset,0x43920000);
    previous_raster.set(R::zscale,0x3f800000);previous_raster.set(R::screen_br,0x20002000);
    previous_raster.window({0,0,1040,584},true);
    const auto copy=[&](uint32_t first=1,uint32_t count=3,uint32_t base=0,uint32_t primitive=6) {
        return copy_title_scene_inputs(device,primitive,base,first,count,previous,previous_raster,Memory::read,Memory::physical,&m);
    };
    const auto original=m.bytes;auto owned=copy();
    check(m.bytes==original && owned.frame==TitleFrameIdentity{device,7},"snapshot owns CPU interval without writes");
    check(owned.indices.address==0x34002 && owned.indices.bytes==std::vector<uint8_t>({0,2,0,3,0,4}),"selected raw index range is exact");
    check(owned.index_element==2 && owned.index_endian==1,"index format metadata");
    check(owned.vertices[0].bytes.size()==32 && owned.vertices[1].bytes.size()==64 && owned.vertices[1].bytes[4]==5,"both bounded retail streams copied");
    check(owned.vertex_code[0]==0x12340000 && owned.pixel_code[2]==0x98760002,"complete selected shader words owned");
    m.bytes.assign(m.bytes.size(),0);
    check(owned.vertex_code[0]==0x12340000 && owned.vertices[1].bytes[4]==5 && owned.indices.bytes.back()==4,"source overwrite cannot change owned payloads");
    reject([&]{owned.shader_state.constants.vertex(0);},"unknown constants remain unknown");
    m=Memory();m.word(device+12416,0);m.word(vs+872,0x20);auto null=copy();
    check(null.pixel_code.empty() && null.vertex_variant==1 && null.vertex_code[0]==0x56780000,"null pixel source is absent and vertex variant explicit");
    m=Memory();m.word(ib+24,0xeffffffe);auto carry=copy();
    check(carry.indices.address==0x10001000,"first-index carry precedes bank translation");
    m=Memory();m.word(ib,0xa0200002);m.word(ib+28,16);auto wide=copy();
    check(wide.index_element==4 && wide.indices.address==0x34004 && wide.indices.bytes.size()==12,"32-bit selected indices");
    m=Memory();m.word(device+1024+94*8,0);check(copy().vertices[0].bytes.empty(),"unbound optional stream is not fabricated");
    m.word(device+1024+95*8,0);reject([&]{copy();},"required stream absent");
    m=Memory();m.word(ib+24,0xfffffffc);reject([&]{copy(3);},"index source overflow");
    m.word(ib+24,0xdffffffc);reject([&]{copy(0);},"physical range crosses memory end");
    m=Memory();reject([&]{copy(2);},"index allocation subrange overflow");
    reject([&]{copy(0,65536);},"multi-draw split is outside scope");
    reject([&]{copy(0,0);},"empty draw");reject([&]{copy(0,3,1);},"base vertex outside scope");
    reject([&]{copy(0,3,0,8);},"unsupported indexed primitive");
    m.bytes[device+11915]=1;reject([&]{copy();},"query selector outside scope");
    m=Memory();m.bytes[device+10808]=2;reject([&]{copy();},"conditional packet route outside scope");
    m=Memory();m.word(vs+896,65540);reject([&]{copy();},"metadata offset bounded");
    m.word(vs+896,128);m.word(vs+872+128+4,13);reject([&]{copy();},"shader byte count aligned");
    m=Memory();m.word(device+1024+94*8+4,0xfffffffc);reject([&]{copy();},"vertex budget bounded");
    m=Memory();m.fail=true;reject([&]{copy();},"physical copy failure");
    m=Memory();m.raise=true;reject([&]{copy();},"reader exception contained");
    m=Memory();m.change_frame=true;reject([&]{copy();},"CPU interval cannot change during copy");
    std::cout<<"scene input cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}
