#pragma once
#include "title_frame_identity.h"
#include <algorithm>
#include <span>
#include <string>
#include <vector>

namespace thps::native_renderer {
struct TitleOperationIdentity {
    TitleFrameIdentity frame;
    uint64_t call=0,order=0;
    uint32_t entry=0,segment=0;
    bool operator==(const TitleOperationIdentity&) const = default;
};
struct TitleOperationShape {
    bool indexed=false,resolve=false;
    uint32_t primitive=0,count=0;
    bool operator==(const TitleOperationShape&) const = default;
};
// Owner 823B4710 / 823B4308 direct paths emit one indexed / non-indexed
// packet for a nonzero <=65535 count. Query, conditional and topology-split
// paths remain outside this qualification. The caller supplies r7 / r6 count.
inline TitleOperationShape title_direct_operation_shape(uint32_t entry,uint32_t primitive,
    uint32_t count,uint8_t query,uint8_t flags) {
    if((entry!=0x823B4710 && entry!=0x823B4308) || query || (flags&2) || !count || count>65535)
        throw Error(ErrorCode::unsupported,"CPU direct draw conditional/query/split emission");
    return {entry==0x823B4710,false,primitive&63,count};
}
struct TitleOperationEvent {
    TitleOperationIdentity identity;
    TitleOperationShape shape;
};
// Bounded CPU submission intervals. Callers serialize access and publish each
// source-derived emission decision before the original command can execute.
// Allocation failure emits nothing; unsupported paths poison the session.
// GPU labels are only aliases checked through an independently token-bound
// indexed input or an independently owned immediate/clear allocation. They
// never supply an operation ordinal or repair a mismatch.
// Attachment/resource ownership and producer suppression are outside this type.
class TitleOperationStream {
    // Retired frames are erased, so maximum_intervals is a live bound on frames
    // in flight rather than on run length: 256 of at most 4096 events of 48
    // bytes is 50 MB, and about 29 MB at the ~2400 events a cretepark frame
    // emits. maximum_events is that same window expressed in events, so the two
    // cannot drift apart. maximum_calls is the monotonic operation ordinal - not
    // memory, and nothing packs it below 64 bits - so it only refuses a run
    // whose operation count has gone pathological.
    static constexpr size_t maximum_intervals=256;
    static constexpr uint64_t maximum_calls=1ull<<32;
    static constexpr uint64_t maximum_events=uint64_t(maximum_intervals)*4096;
    struct Frame {
        TitleFrameIdentity identity;
        uint64_t thread=0,gpu=0,last_bound=0;
        // complete means "fully tracked", not verified: it is set when the frame
        // is pushed, and the initial partial interval is the one frame without
        // it. closed is set by a successful close and is what retires a frame.
        bool complete=false,sealed=false,closed=false;
        std::vector<TitleOperationEvent> events;
    };
    std::vector<Frame> frames_;
    uint64_t calls_=0,events_=0;
    bool failed_=false;
    [[noreturn]] void fail(const char* reason) {
        failed_=true;throw Error(ErrorCode::invalid_input,reason);
    }
    void healthy() {if(failed_)fail("CPU operation stream already rejected");}
    Frame& frame(TitleFrameIdentity key) {
        healthy();
        auto it=std::find_if(frames_.begin(),frames_.end(),[&](const auto& f){return f.identity==key;});
        if(it==frames_.end())fail("CPU operation interval unavailable");
        return *it;
    }
public:
    void reject() noexcept {failed_=true;}
    bool failed() const noexcept {return failed_;}
    bool complete(TitleFrameIdentity identity) {return frame(identity).complete;}
    uint64_t calls() const noexcept {return calls_;}
    uint64_t events() const noexcept {return events_;}
    // Live retained frames, for the tests that prove retirement happens and
    // that an unclosed frame stops it.
    size_t retained() const noexcept {return frames_.size();}
    TitleOperationIdentity begin(TitleFrameIdentity key,uint64_t thread,uint32_t entry) {
        healthy();
        if(!key.device || !thread || !entry || calls_>=maximum_calls)fail("CPU operation call bounds");
        if(frames_.empty())frames_.push_back({key,thread}); // First interval may be partial.
        auto& f=frame(key);
        if(&f!=&frames_.back() || f.sealed || f.thread!=thread)fail("CPU operation interval/thread order");
        return {key,++calls_,0,entry,0};
    }
    TitleOperationIdentity emit(const TitleOperationIdentity& call,TitleOperationShape shape,uint32_t segment=0) {
        auto& f=frame(call.frame);
        if(f.sealed || !call.call || call.call!=calls_ || call.order ||
           (!shape.resolve && (!shape.count || shape.count>65535 || shape.primitive>63)) ||
           (shape.resolve && (shape.indexed || shape.primitive || shape.count)) ||
           f.events.size()>=4096 || events_>=maximum_events) {
            // Name every quantity the refusal depends on. The bare message
            // cannot distinguish a sealed frame from a bad shape from a full
            // event table, and each has a different fix.
            std::string detail="CPU operation emission bounds/order sealed=";
            detail+=std::to_string(f.sealed?1:0);
            detail+=" call="+std::to_string(call.call)+" calls="+std::to_string(calls_);
            detail+=" order="+std::to_string(call.order);
            detail+=" resolve="+std::to_string(shape.resolve?1:0);
            detail+=" indexed="+std::to_string(shape.indexed?1:0);
            detail+=" count="+std::to_string(shape.count);
            detail+=" primitive="+std::to_string(shape.primitive);
            detail+=" events="+std::to_string(f.events.size())+" total_events="+std::to_string(events_);
            fail(detail.c_str());
        }
        if(!f.events.empty()) {
            const auto& last=f.events.back().identity;
            if(last.call>call.call || (last.call==call.call ? segment!=last.segment+1 : segment!=0))
                fail("CPU operation segment order");
        } else if(segment)fail("CPU operation first segment");
        auto id=call;id.order=f.events.size()+1;id.segment=segment;
        f.events.push_back({id,shape});++events_;return id;
    }
    void seal(const TitleOperationIdentity& present) {
        auto& f=frame(present.frame);
        if(present.entry!=0x823BB778 || present.call!=calls_ || f.sealed)fail("CPU operation present order");
        f.sealed=true;
    }
    std::span<const TitleOperationEvent> sealed_cpu_events(TitleFrameIdentity key) {
        const auto& f=frame(key);
        if(!f.sealed)fail("CPU frame assembly requires the CPU present boundary");
        return f.events;
    }
    void returned_present(const TitleOperationIdentity& present,TitleFrameIdentity after) {
        auto& f=frame(present.frame);
        if(present.entry!=0x823BB778 || present.call!=calls_ || !f.sealed || &f!=&frames_.back() ||
           after.device!=present.frame.device || present.frame.present_count==UINT32_MAX ||
           after.present_count!=present.frame.present_count+1 ||
           frames_.size()>=maximum_intervals) {
            std::string detail="CPU operation present return entry=";
            detail+=std::to_string(present.entry);
            detail+=" call="+std::to_string(present.call)+" calls="+std::to_string(calls_);
            detail+=" sealed="+std::to_string(f.sealed?1:0);
            detail+=" last="+std::to_string(&f==&frames_.back()?1:0);
            detail+=" frames="+std::to_string(frames_.size())+" maximum="+std::to_string(maximum_intervals);
            detail+=" device="+std::to_string(after.device)+" next="+std::to_string(after.present_count);
            fail(detail.c_str());
        }
        const auto thread=f.thread;
        // f is not used past this point: retirement can reallocate frames_.
        frames_.push_back({after,thread,0,0,true});
        retire();
    }
private:
    // Retire frames no longer reachable. Exactly one thing can name a frame that
    // is not the front: the frame close, and the GPU verification runs
    // immediately before it (`FinishLiveFrame()` then `PublishFrameClose()`).
    // Emission always addresses frames_.back(), and every by-GPU-alias lookup
    // addresses the frame being replayed. So a closed frame is unreachable, and
    // retirement is reference-accurate instead of a guess at the pipeline depth.
    //
    // A frame that is unexpectedly still needed after retirement gives "CPU
    // operation interval unavailable" - a loud reject, never a wrong accept. And
    // the scan stops at the first frame it cannot retire rather than skipping
    // it, so a frame that should have closed and did not cannot be silently
    // dropped: the window grows and maximum_intervals reports it.
    //
    // The initial partial interval is the one frame that is never closed, and it
    // would otherwise block retirement for the whole run. It is retirable
    // because it is `complete == false`, and every lookup that can name a frame
    // other than the front - bind, close, verify, direct, resolve - requires
    // `complete`. `begin` and `emit` address the front, which the floor keeps.
    static constexpr size_t minimum_retained=2;
    static bool retirable(const Frame& f) { return f.closed || !f.complete; }
    void retire() {
        while(frames_.size()>minimum_retained && retirable(frames_.front())) {
            events_-=frames_.front().events.size();
            frames_.erase(frames_.begin());
        }
    }
    void bind_identity(const TitleOperationIdentity& id,uint64_t gpu_frame,uint64_t gpu_order,TitleOperationShape shape) {
        auto& f=frame(id.frame);
        if(!f.complete || !gpu_frame || !id.order || id.order>f.events.size() ||
           id.order!=gpu_order || id.order<=f.last_bound ||
           f.events[id.order-1].identity!=id || f.events[id.order-1].shape!=shape ||
           (f.gpu && f.gpu!=gpu_frame))fail("CPU operation identity/order differs from oracle");
        for(const auto& other:frames_)if(&other!=&f && other.gpu==gpu_frame)
            fail("CPU operation GPU alias reused");
        f.gpu=gpu_frame;f.last_bound=id.order;
    }
public:
    void bind_indexed(const TitleOperationIdentity& id,uint64_t gpu_frame,uint64_t gpu_order,TitleOperationShape shape) {
        if(!shape.indexed)fail("CPU indexed binding requires indexed shape");
        bind_identity(id,gpu_frame,gpu_order,shape);
    }
    void bind_allocated(const TitleOperationIdentity& id,uint64_t gpu_frame,uint64_t gpu_order,TitleOperationShape shape) {
        if(shape.indexed || shape.resolve || (id.entry!=0x823B3DF8 && id.entry!=0x823BA7D8))
            fail("CPU allocated binding requires immediate/clear shape");
        bind_identity(id,gpu_frame,gpu_order,shape);
    }
    void verify_close(uint64_t gpu_frame,TitleFrameIdentity cpu,uint64_t last_order) {
        auto& f=frame(cpu);
        if(!f.complete || !f.sealed || !gpu_frame || f.gpu!=gpu_frame || last_order!=f.events.size())
            fail("CPU operation close identity/extent differs");
        f.closed=true;
    }
    TitleOperationIdentity last_emission(const TitleOperationIdentity& call) {
        auto& f=frame(call.frame);
        if(f.events.empty() || f.events.back().identity.call!=call.call)
            fail("CPU allocation has no emitted operation");
        return f.events.back().identity;
    }
    // Direct draws reuse an already-bound CPU interval and their original
    // CPU ordinal. They have no immediate allocation to consume.
    TitleOperationIdentity direct(uint64_t gpu_frame,uint64_t order,TitleOperationShape shape) {
        healthy();
        auto it=std::find_if(frames_.begin(),frames_.end(),[&](const auto& f){return f.gpu==gpu_frame;});
        if(!gpu_frame || it==frames_.end() || !it->complete || !order || order>it->events.size() || order<=it->last_bound) {
            std::string detail="CPU direct interval/order unavailable gpu="+std::to_string(gpu_frame)+
                " order="+std::to_string(order)+" primitive="+std::to_string(shape.primitive)+
                " count="+std::to_string(shape.count)+" intervals="+std::to_string(frames_.size());
            if(it!=frames_.end())detail+=" complete="+std::to_string(it->complete)+
                " events="+std::to_string(it->events.size())+" last_bound="+std::to_string(it->last_bound);
            fail(detail.c_str());
        }
        const auto& event=it->events[order-1];
        if(event.identity.entry!=0x823B4308 || shape.indexed || shape.resolve || event.shape!=shape)
            fail(("CPU direct emission differs from oracle frame="+std::to_string(gpu_frame)+
                " order="+std::to_string(order)+" entry="+std::to_string(event.identity.entry)).c_str());
        it->last_bound=order;return event.identity;
    }
    TitleOperationIdentity resolve(uint64_t gpu_frame,uint64_t order) {
        healthy();
        auto it=std::find_if(frames_.begin(),frames_.end(),[&](const auto& f){return f.gpu==gpu_frame;});
        if(!gpu_frame || it==frames_.end() || !it->complete || !order || order>it->events.size() || order<=it->last_bound)
            fail("CPU resolve interval/order unavailable");
        const auto& event=it->events[order-1];
        if(event.shape!=TitleOperationShape{false,true,0,0} || event.identity.entry!=0x823BC4B8)
            fail("CPU resolve emission differs from oracle");
        it->last_bound=order;return event.identity;
    }
    const std::vector<TitleOperationEvent>& verify(uint64_t gpu_frame,std::span<const TitleOperationShape> shapes) {
        healthy();
        auto it=std::find_if(frames_.begin(),frames_.end(),[&](const auto& f){return f.gpu==gpu_frame;});
        if(!gpu_frame || it==frames_.end() || !it->complete || !it->sealed || it->events.size()!=shapes.size())
            fail("CPU operation complete interval unavailable");
        for(size_t i=0;i<shapes.size();++i)if(it->events[i].shape!=shapes[i])
            fail("CPU operation shape sequence differs from oracle");
        return it->events;
    }
};
// The allocator also serves command-buffer rollover, bookkeeping lists and
// state storage. These source-recovered sites do not create draw/resolve
// operations. Unknown sites remain a rejection, rather than silently skipped.
inline bool title_operation_allocation_emits(uint32_t caller) {
    switch(caller) {
    case 0x823B40B8:case 0x823BA640:case 0x823BAD8C:case 0x823BCE94:return true;
    case 0x823B55D4:case 0x823B5F30:case 0x823B5AF8:
    case 0x823C0C68:case 0x823C0D28:case 0x823CA544:case 0x823CA5B0:return false;
    default:throw Error(ErrorCode::unsupported,"CPU allocator caller is unclassified");
    }
}
// Recovered owner allocation return sites. Each successful allocation precedes
// exactly this many draw/resolve emissions; zero skips that iteration. In
// particular, BA238 can stop after twelve draws instead of always emitting 24.
inline void emit_title_operation_allocation(TitleOperationStream& stream,const TitleOperationIdentity& call,
    uint32_t caller,bool success,uint32_t primitive,uint32_t count,uint32_t& emitted) {
    TitleOperationShape shape;uint32_t repeat=1;
    if(call.entry==0x823B3DF8 && caller==0x823B40B8 && !emitted)
        shape={false,false,primitive&63,count};
    else if(call.entry==0x823BA238 && caller==0x823BA640 && emitted<24) {
        shape={false,false,1,1};repeat=12;
    } else if(call.entry==0x823BA7D8 && caller==0x823BAD8C)
        shape={false,false,8,3};
    else if(call.entry==0x823BC4B8 && caller==0x823BCE94 && !emitted)
        shape={false,true,0,0};
    else {stream.reject();throw Error(ErrorCode::unsupported,"CPU allocation emission site unavailable");}
    if(success)for(uint32_t i=0;i<repeat;++i) {
        stream.emit(call,shape,emitted);++emitted;
    }
}
}
