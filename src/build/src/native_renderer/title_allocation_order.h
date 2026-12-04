#pragma once
#include "title_operation_stream.h"
#include <deque>
#include <map>
#include <optional>

namespace thps::native_renderer {
struct TitleAllocatedOperation {
    TitleOperationIdentity operation;
    TitleOperationShape shape;
    uint32_t base=0,bytes=0;
};
// Successful immediate/clear allocations identify one CPU emission before
// command construction. Reused physical addresses retain FIFO generations.
// This owns allocation identity, not the later vertex writes or GPU resources.
class TitleAllocationOrder {
    std::map<uint32_t,std::deque<TitleAllocatedOperation>> pending_;
    size_t count_=0;
    uint64_t last_order_=0,last_call_=0;
    bool failed_=false;
    [[noreturn]] void fail(const char* reason) {
        failed_=true;throw Error(ErrorCode::invalid_input,reason);
    }
public:
    void clear() {pending_.clear();count_=0;}
    size_t size() const noexcept {return count_;}
    void publish(TitleOperationIdentity id,TitleOperationShape shape,uint32_t allocation,uint32_t words) {
        if(failed_)fail("CPU allocation queue already rejected");
        if(!id.frame.device || !id.call || !id.order || !allocation || !words || words>262144 ||
           shape.indexed || shape.resolve || !shape.count || shape.count>65535 || shape.primitive>63 ||
           (id.entry!=0x823B3DF8 && id.entry!=0x823BA7D8) ||
           (id.entry==0x823BA7D8 && (shape!=TitleOperationShape{false,false,8,3} || words!=21)) ||
           id.call<last_call_ || (id.call==last_call_ && id.order<=last_order_) || count_>=512)
            fail("CPU allocation publication bounds/order");
        const uint32_t base=(allocation&0x1ffffffe)+(((allocation>>20)+512)&0x1000);
        if(!base || uint64_t(base)+uint64_t(words)*4>0x20000000)
            fail("CPU allocation physical bounds");
        pending_[base].push_back({id,shape,base,words*4});++count_;
        last_call_=id.call;last_order_=id.order;
    }
    std::optional<TitleAllocatedOperation> consume(uint32_t base,uint32_t bytes,TitleOperationShape shape) {
        if(failed_)fail("CPU allocation queue already rejected");
        auto it=pending_.find(base);if(it==pending_.end())return {};
        const auto owned=it->second.front();
        if(owned.bytes!=bytes || owned.shape!=shape)fail("CPU allocation shape differs from consumed draw");
        it->second.pop_front();--count_;if(it->second.empty())pending_.erase(it);
        return owned;
    }
};
}
