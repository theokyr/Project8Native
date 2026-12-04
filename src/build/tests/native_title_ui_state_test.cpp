#include "native_renderer/title_ui_state.h"
#include "native_renderer/renderer.h"
#include <cstring>
#include <iostream>
#include <tuple>
using namespace thps::native_renderer;
namespace {
constexpr uint32_t device=0x10000,vs=0x20000,ps=0x22000,source=0x30000;
struct Memory {
    std::vector<uint8_t> bytes=std::vector<uint8_t>(0x40000);
    bool fail_physical=false;
    void word(uint32_t address,uint32_t value){for(unsigned i=0;i<4;++i)bytes.at(address+i)=uint8_t(value>>(24-i*8));}
    void wide(uint32_t address,uint64_t value){word(address,value>>32);word(address+4,value);}
    static bool read(void* context,uint32_t address,void* out,size_t size) {
        auto& m=*static_cast<Memory*>(context);if(uint64_t(address)+size>m.bytes.size())return false;
        std::memcpy(out,m.bytes.data()+address,size);return true;
    }
    static bool physical(void* context,uint32_t address,void* out,size_t size) {
        return !static_cast<Memory*>(context)->fail_physical && read(context,address,out,size);
    }
};
}
int main() {
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* message){++cases;if(!ok){++failed;std::cerr<<message<<'\n';}};
    const auto reject=[&](auto operation,const char* message){bool caught=false;try{operation();}catch(const Error&){caught=true;}check(caught,message);};
    Memory m;m.word(device+12420,vs);m.word(device+12416,ps);m.bytes[device+11552]=7;m.word(device+10452,4);
    m.wide(device+16,0xfff);m.wide(device+24,0x7fffffffffull);m.wide(device+32,0x3fffffffffull);
    m.word(vs+896,128);m.word(ps+64,128);
    m.word(vs+872+128+20,0x1234);m.word(ps+40+128+20,0x1234);
    m.word(vs+28,source);m.word(ps+24,source);
    // Authored defaults deliberately overlap CPU-dirty c154 and pixel c255.
    for(auto [metadata,index,offset]:{std::tuple{vs+872,154u,0x100u},std::tuple{ps+40,511u,0x200u}}) {
        m.word(metadata+20,256);m.word(metadata+256+24,8);
        m.word(metadata+256+32,(index<<16)|4);m.word(metadata+256+36,offset);
        for(unsigned i=0;i<4;++i)m.word(source+offset+i*4,offset+i);
    }
    TitleShaderConstants constants;
    std::vector<uint32_t> initial(2048,17);constants.write(0,initial);
    TitleRasterState raster;raster.window({0,0,1040,584},true);
    for(auto [offset,value]:std::initializer_list<std::pair<uint32_t,uint32_t>>{
        {10240,0x10810410},{10244,0},{10248,0x3b5},{10332,15},{10372,0x3b808081},
        {10376,0x44020000},{10380,0x44020000},{10384,0xc3920000},{10388,0x43920000},
        {10392,0x3f800000},{10396,0},{10420,0x700772},{10424,0x7060706},
        {10428,0x8700000c},{10436,0x80000},{10440,0x218000},{10444,0x43f},{10560,4}})m.word(device+offset,value);
    const auto prepare=[&](uint32_t stride=28){return prepare_title_ui_state(device,stride,constants,raster,Memory::read,Memory::physical,&m);};
    m.word(device+10140,0x010003);
    const auto original=m.bytes;auto state=prepare();
    check(m.bytes==original,"preparation writes no guest state");
    check(state.vertex_shader==vs && state.pixel_shader==ps,"selected shader objects");
    check(state.constants.vertex(154)[0]==17 && state.constants.pixel(255)[0]==17,"unchanged constants retain native state");
    check(state.constants.control(39)==0x010003,"UI projects the complete dirty control bank");
    auto control_memory=m;control_memory.word(device+10140,0x010007);control_memory.wide(device+24,0);
    const auto retained_control=prepare_title_ui_state(device,28,state.constants,state.raster,
        Memory::read,Memory::physical,&control_memory);
    check(retained_control.constants.control(39)==0x010003,"clean UI bank retains emitted loop state");
    control_memory.wide(device+24,2);
    const auto updated_control=prepare_title_ui_state(device,28,state.constants,state.raster,
        Memory::read,Memory::physical,&control_memory);
    check(updated_control.constants.control(39)==0x010007 && state.constants.control(39)==0x010003,
          "dirty UI loop update preserves the prior snapshot");
    DrawPacket packet;bind_title_raster(packet,state.raster);bind_ui_constants(packet,state.constants);
    check(packet.width==1040 && packet.height==584 && packet.samples==2 && packet.scissor[3]==584,
          "direct CPU raster and native window state bind");
    raster=state.raster;
    m.wide(device+32,0);m.word(device+10560,0);
    check(prepare().raster.get(TitleRasterState::vertex_control)==4,"non-dirty CPU bytes cannot replace direct native state");
    m.wide(device+32,uint64_t(1)<<35);
    check(prepare().raster.get(TitleRasterState::vertex_control)==0,"pending vertex control replaces the native field");
    m.word(device+10560,4);
    m.wide(device,uint64_t(1)<<25);m.wide(device+8,1);
    for(unsigned i=0;i<4;++i){m.word(device+1792+154*16+i*4,200+i);m.word(device+5888+255*16+i*4,300+i);}
    state=prepare();check(state.constants.vertex(154)[0]==200 && state.constants.pixel(255)[0]==300,"pending dirty constants apply before submit");
    check(state.constants.vertex(153)[0]==0 && state.constants.vertex(155)[3]==0 && state.constants.vertex(152)[0]==0,
          "whole dirty group is owned, including zeros");
    check(state.constants.vertex(151)[0]==17,"outside dirty group remains unchanged");
    m.wide(device+16,uint64_t(1)<<51);state=prepare();
    check(state.constants.vertex(154)[0]==0x100 && state.constants.pixel(255)[0]==300,"VS defaults override earlier CPU dirty write");
    m.wide(device+16,uint64_t(1)<<52);state=prepare();
    check(state.constants.vertex(154)[0]==200 && state.constants.pixel(255)[0]==0x200,"PS-only bind preserves VS dirty values in stable mode");
    m.word(device+10452,0);state=prepare();
    check(state.constants.vertex(154)[0]==0x100 && state.constants.pixel(255)[0]==0x200,"PS mode transition requests VS defaults");
    m.word(device+10452,4);m.wide(device+16,0);state=prepare(36);
    check(state.constants.vertex(154)[0]==0x100,"stride transition requests VS defaults");
    m.wide(device+16,(uint64_t(1)<<51)|(uint64_t(1)<<52));
    m.word(vs+872+256+32,(511u<<16)|4);state=prepare();
    check(state.constants.pixel(255)[0]==0x100,"VS defaults follow PS defaults on overlapping destinations");
    m.word(vs+872+256+32,(154u<<16)|4);
    m.bytes[device+10810]=128;reject([&]{prepare();},"unsupported shader execution route");m.bytes[device+10810]=0;
    m.word(ps+40+128+20,0x1235);reject([&]{prepare();},"incompatible shader linkage");m.word(ps+40+128+20,0x1234);
    m.fail_physical=true;reject([&]{prepare();},"missing default resource");m.fail_physical=false;
    check(constants.vertex(154)[0]==17 && constants.pixel(255)[0]==17,"failed projection preserves previous native constants");
    m.word(vs+872+20,UINT32_MAX);reject([&]{prepare();},"default address overflow");
    reject([&]{prepare_title_ui_state(UINT32_MAX-100,28,constants,raster,Memory::read,Memory::physical,&m);},"device address overflow");
    reject([&]{prepare(32);},"unsupported UI geometry stride");
    std::cout<<"title pre-submit state cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}
