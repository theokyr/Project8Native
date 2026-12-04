#include "native_renderer/title_frame_identity.h"
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;
namespace {
struct Source {
    uint32_t expected=0;
    std::array<uint8_t,4> bytes{0x12,0x34,0x56,0x78};
    unsigned calls=0;bool fail=false,throws=false;
    static bool read(void* context,uint32_t address,void* out,size_t size) {
        auto& s=*static_cast<Source*>(context);++s.calls;
        if(s.throws)throw 42;
        if(s.fail || address!=s.expected || size!=4)return false;
        std::memcpy(out,s.bytes.data(),4);return true;
    }
};
}
int main() {
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* name){++cases;if(!ok){++failed;std::cerr<<name<<'\n';}};
    const auto reject=[&](auto operation,const char* name){bool caught=false;try{operation();}catch(const Error& e){caught=e.code==ErrorCode::invalid_input;}check(caught,name);};
    Source source;source.expected=0x1000+20000;
    auto identity=copy_title_frame_identity(0x1000,Source::read,&source);
    check(identity==TitleFrameIdentity{0x1000,0x12345678} && source.calls==1,"exact device offset, size and big endian");
    source.bytes.fill(0);
    check(identity.present_count==0x12345678,"owned value survives guest reuse");
    check(copy_title_frame_identity(0x1000,Source::read,&source).present_count==0,"zero counter is valid");
    const auto calls=source.calls;
    reject([&]{copy_title_frame_identity(0,Source::read,&source);},"null device");
    reject([&]{copy_title_frame_identity(UINT32_MAX-20002,Source::read,&source);},"overflow before read");
    reject([&]{copy_title_frame_identity(1,nullptr,&source);},"null reader");
    check(source.calls==calls,"invalid inputs do not access guest memory");
    source.expected=UINT32_MAX-3;
    check(copy_title_frame_identity(UINT32_MAX-20003,Source::read,&source).device==UINT32_MAX-20003,"last valid word");
    source.fail=true;reject([&]{copy_title_frame_identity(1,Source::read,&source);},"failed read");
    source.fail=false;source.throws=true;reject([&]{copy_title_frame_identity(1,Source::read,&source);},"throwing reader");
    TitleFrameJoin join;
    check(join.admit({0x1000,0},900),"CPU zero is independent of GPU ordinal");
    check(join.admit({0x1000,0},900),"multiple draws share a cohort");
    check(join.admit({0x1000,8},902),"no fixed offset or equal gap assumption");
    check(join.admit({0x1000,9},990),"sparse GPU cohorts");
    for(unsigned scenario=0;scenario<7;++scenario) {
        TitleFrameJoin invalid;check(invalid.admit({0x1000,10},20),"baseline admission");
        const std::array<TitleFrameIdentity,7> bad={{{0x1000,10},{0x1000,11},{0x1000,9},{0x1000,11},{0x2000,11},{0,11},{0x1000,11}}};
        const std::array<uint64_t,7> frame={21,20,21,19,21,21,0};
        check(!invalid.admit(bad[scenario],frame[scenario]),"split, merge, reverse, reset or unknown rejected");
        check(!invalid.admit({0x1000,11},21),"contradiction cannot silently recover");
    }
    TitleFrameJoin wrap;
    check(wrap.admit({1,UINT32_MAX},1) && !wrap.admit({1,0},2),"unqualified wrap is rejected");
    TitleFrameJoin missing;
    check(!missing.admit({},1) && !missing.admit({1,0},1),"missing first identity poisons session");
    std::cout<<"title frame identity cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}
