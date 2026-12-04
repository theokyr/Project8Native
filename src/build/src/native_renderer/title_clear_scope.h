#pragma once
#include <array>
#include <bit>
#include <cstdint>

namespace thps::native_renderer {
// Values copied synchronously before the title constructs its clear vertices.
// No guest pointers or SDK objects cross this boundary.
struct TitleClearInput {
    uint32_t flags=0,stencil=0;
    int32_t target=-1;
    std::array<int32_t,4> bounds{};
    std::array<float,4> color{};
    float depth=0,bias=0;
    std::array<uint8_t,84> vertex_bytes() const {
        std::array<uint8_t,84> result{};
        for(unsigned v=0;v<3;++v) {
            const std::array<float,7> values={float(float(bounds[v?2:0])-bias),
                float(float(bounds[v==2?3:1])-bias),depth,color[0],color[1],color[2],color[3]};
            for(unsigned c=0;c<7;++c) {
                const auto bits=std::bit_cast<uint32_t>(values[c]);
                for(unsigned byte=0;byte<4;++byte) result[v*28+c*4+byte]=uint8_t(bits>>(24-byte*8));
            }
        }
        return result;
    }
};
// 823BA7D8 owns a 304-byte frame and may allocate one clear per target.
// Nested calls mask their parent, including calls outside the supported route.
class TitleClearScope {
public:
    TitleClearScope(uint32_t device,uint32_t stack,uint32_t flags,uint32_t stencil)
        :device_(device),stack_(stack>=304?stack-304:0),flags_(flags),stencil_(stencil),previous_(current_) {current_=this;}
    ~TitleClearScope() {current_=previous_;}
    TitleClearScope(const TitleClearScope&)=delete;
    TitleClearScope& operator=(const TitleClearScope&)=delete;
    // Measurement only: whether this call is the title's clear emitter, without claiming the target. Lets a clear be logged on a build whose live
    // (oracle) path is off, which is what tells an inset's clear from the frame's.
    static bool probe(uint32_t device,uint32_t stack,uint32_t caller,uint32_t words,uint32_t alignment,int32_t target) {
        auto* s=current_;
        return s && s->stack_ && s->device_==device && s->stack_==stack && caller==0x823BAD8C && words==21 && alignment==4 &&
               target>=-1 && target<=3;
    }
    static bool claim(uint32_t device,uint32_t stack,uint32_t caller,uint32_t words,
                      uint32_t alignment,int32_t target,TitleClearInput& out) {
        auto* s=current_;
        if(!s || !s->stack_ || s->device_!=device || s->stack_!=stack ||
           caller!=0x823BAD8C || words!=21 || alignment!=4 || target< -1 || target>3) return false;
        const unsigned bit=1u<<unsigned(target+1);
        if(s->targets_&bit) return false;
        s->targets_|=bit;out.flags=s->flags_;out.stencil=s->stencil_;out.target=target;return true;
    }
private:
    uint32_t device_,stack_,flags_,stencil_,targets_=0;
    TitleClearScope* previous_;
    static inline thread_local TitleClearScope* current_=nullptr;
};
}
