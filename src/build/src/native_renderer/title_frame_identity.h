#pragma once
#include "title_ui_geometry.h"
#include "renderer.h"

namespace thps::native_renderer {
// Owner device +20000 advances in 823C4228, near the end of 823BB778,
// including presents that skip VdSwap. It identifies a CPU submission interval,
// not GPU completion. V1083 joins 32 emitted swap addresses to GPU consumption;
// counter+1 == GPU frame in that trace is not an identity rule.
struct TitleFrameIdentity {
    uint32_t device=0, present_count=0;
    bool operator==(const TitleFrameIdentity&) const = default;
};
inline TitleFrameIdentity copy_title_frame_identity(uint32_t device,ReadUiBytes read,void* context) {
    if(!device || device>UINT32_MAX-20003 || !read)
        throw Error(ErrorCode::invalid_input,"Title frame device bounds");
    std::array<uint8_t,4> bytes{};
    bool copied=false;
    try {copied=read(context,device+20000,bytes.data(),bytes.size());} catch(...) {}
    if(!copied)throw Error(ErrorCode::invalid_input,"Title frame counter unavailable");
    return {device,uint32_t(bytes[0])<<24 | uint32_t(bytes[1])<<16 | uint32_t(bytes[2])<<8 | bytes[3]};
}
// One serialized GPU consumer, one observed device lifetime. Keep the CPU key
// with the allocation; never resample guest state on the GPU thread. Sparse
// UI intervals and no-swap presents may create unequal gaps in the two clocks.
// Device changes, counter reuse/reset/wrap and ambiguous joins require a new
// qualified lifetime, so a contradiction permanently rejects this session.
// This checks UI cohort consistency only; it does not close a title frame or
// authorize presentation, completion, or producer suppression.
class TitleFrameJoin {
public:
    bool admit(TitleFrameIdentity source,uint64_t gpu_frame) noexcept {
        if(failed_)return false;
        if(!source.device || !gpu_frame || (frame_ &&
           (source.device!=source_.device || gpu_frame<frame_ ||
            (gpu_frame==frame_ ? source!=source_ : source.present_count<=source_.present_count)))) {
            failed_=true;return false;
        }
        source_=source;frame_=gpu_frame;return true;
    }
private:
    TitleFrameIdentity source_{};
    uint64_t frame_=0;
    bool failed_=false;
};
}
