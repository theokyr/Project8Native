#include "native_renderer/title_shader_constants.h"
#include "native_renderer/renderer.h"
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;
int main() {
    int failures=0;TitleShaderConstants state;
    auto reject=[&](auto action,ErrorCode expected) {
        try {action();++failures;}catch(const Error& e){if(e.code!=expected)++failures;}
    };
    reject([&]{state.vertex(255);},ErrorCode::unsupported);
    const std::array<uint32_t,4> dynamic{1,2,3,4};state.write(154*4,dynamic);
    const std::array<uint8_t,12> records{0,255,0,4,0,0,0,32, 0,0,0,0};
    struct Reader {uint32_t address=0;size_t size=0;bool fail=false;};Reader reader;
    auto read=[](void* c,uint32_t address,void* out,size_t size) {
        auto& r=*static_cast<Reader*>(c);r.address=address;r.size=size;
        const uint8_t bytes[]={0x3f,0x80,0,0,0xbf,0x80,0,0,0,0,0,0,0,0,0,0};
        if(size!=16) return false;
        std::memcpy(out,bytes,16);return !r.fail;
    };
    state.load_defaults(records,0xe0000000,read,&reader);
    const std::array<uint32_t,4> defaults{0x3f800000,0xbf800000,0,0};
    if(reader.address!=0x1020 || reader.size!=16 || state.vertex(255)!=defaults || state.vertex(154)!=dynamic)++failures;
    state.write(255*4,dynamic);if(state.vertex(255)!=dynamic)++failures;
    state.load_defaults(records,0x80000000,read,&reader);
    if(reader.address!=32 || state.vertex(255)!=defaults)++failures;
    state.write(256*4,dynamic);if(state.pixel(0)!=dynamic)++failures;
    reject([&]{state.pixel(1);},ErrorCode::unsupported);
    state.write(255*4,dynamic);
    std::vector<uint8_t> bad(records.begin(),records.begin()+8);bad.push_back(0);
    reject([&]{state.load_defaults(bad,0,read,&reader);},ErrorCode::invalid_input);
    if(state.vertex(255)!=dynamic)++failures; // Earlier candidate write rolled back.
    reader.fail=true;
    reject([&]{state.load_defaults(records,0,read,&reader);},ErrorCode::invalid_input);
    if(state.vertex(255)!=dynamic)++failures;
    reject([&]{state.load_defaults(records,0xfffffff0,read,&reader);},ErrorCode::invalid_input);
    reject([&]{state.write(2047,dynamic);},ErrorCode::invalid_input);
    DrawPacket packet;bind_ui_constants(packet,state);
    if(packet.vertex_constants[154]!=dynamic || packet.vertex_constants[255]!=dynamic)++failures;
    const auto saved=packet.vertex_constants;
    state.reset();
    reject([&]{bind_ui_constants(packet,state);},ErrorCode::unsupported);
    if(packet.vertex_constants!=saved)++failures;
    state.reset();reject([&]{state.vertex(154);},ErrorCode::unsupported);
    const std::array<uint32_t,1> partial{7};state.write(0,partial);
    reject([&]{state.vertex(0);},ErrorCode::unsupported);
    struct ControlReader {
        std::array<uint32_t,64> words{};
        uint32_t calls=0,fail_at=UINT32_MAX;
        bool throws=false;
        static bool read(void* context,uint32_t address,void* output,size_t size) {
            auto& r=*static_cast<ControlReader*>(context);++r.calls;
            if(r.throws)throw 1;
            if(address<0x1000 || (address&3) || size!=4 || (address-0x1000)/4>=64)return false;
            const auto index=(address-0x1000)/4;
            if(index==r.fail_at)return false;
            auto* bytes=static_cast<uint8_t*>(output);
            for(unsigned i=0;i<4;++i)bytes[i]=uint8_t(r.words[index]>>(24-i*8));
            return true;
        }
    } controls;
    for(uint32_t i=0;i<64;++i)controls.words[i]=0xf1230000u+i*0x101u;
    unsigned control_cases=0;
    // Every source bit at every overlapping bank origin. Sparse updates must
    // neither pack away clean source positions nor fabricate unrelated words.
    for(uint32_t first=0x48c1;first<0x4928;++first)for(uint32_t bit=0;bit<64;++bit) {
        TitleShaderConstants c;controls.calls=0;
        c.emit_control(first,uint64_t(1)<<(63-bit),0x1000,ControlReader::read,&controls);
        const auto target=first+bit;const bool owned=target>=0x4900 && target<0x4928;
        if(controls.calls!=uint32_t(owned))++failures;
        for(uint32_t i=0;i<40;++i) {
            if(owned && i==target-0x4900) {if(c.control(i)!=controls.words[bit])++failures;}
            else reject([&]{c.control(i);},ErrorCode::unsupported);
        }
        ++control_cases;
    }
    TitleShaderConstants c;c.emit_control(0x4900,0xffffffffff000000ull,0x1000,ControlReader::read,&controls);
    c.verify_control(std::span(controls.words).first(40));
    const auto snapshot=c;controls.words[39]^=0xffffffffu;
    reject([&]{c.verify_control(std::span(controls.words).first(40));},ErrorCode::invalid_input);
    if(c.control(39)==controls.words[39])++failures;
    c.emit_control(0x4927,uint64_t(1)<<63,0x109c,ControlReader::read,&controls);
    if(c.first_difference(snapshot)!=2087)++failures;
    c.verify_control(std::span(controls.words).first(40));
    TitleShaderConstants unknown;
    reject([&]{unknown.verify_control(std::span(controls.words).first(40));},ErrorCode::unsupported);
    reject([&]{c.control(40);},ErrorCode::invalid_input);
    reject([&]{c.verify_control(controls.words);},ErrorCode::invalid_input);
    controls.words[0]^=0xffffffffu;controls.fail_at=39;
    const auto before=c;
    reject([&]{c.emit_control(0x4900,0xffffffffff000000ull,0x1000,ControlReader::read,&controls);},ErrorCode::invalid_input);
    if(c.first_difference(before))++failures;
    controls.fail_at=UINT32_MAX;controls.throws=true;
    reject([&]{c.emit_control(0x4900,uint64_t(1)<<63,0x1000,ControlReader::read,&controls);},ErrorCode::invalid_input);
    if(c.first_difference(before))++failures;
    reject([&]{c.emit_control(0x4900,uint64_t(1)<<63,UINT32_MAX,ControlReader::read,&controls);},ErrorCode::invalid_input);
    c.emit_control(UINT32_MAX,UINT64_MAX,0,nullptr,nullptr); // No wrapping into the bank.
    c.reset();reject([&]{c.control(39);},ErrorCode::unsupported);
    if(c.first_difference(unknown))++failures;
    std::cout<<"shader control sparse cases="<<control_cases<<'\n';
    std::cout<<"title shader constant failures="<<failures<<'\n';return failures?1:0;
}
