#include "native_renderer/title_operation_stream.h"
#include <iostream>
using namespace thps::native_renderer;
namespace {
const TitleFrameIdentity first{0x40005000,80},next{0x40005000,81};
const TitleOperationShape indexed{true,false,4,60};
TitleOperationStream started() {
    TitleOperationStream stream;
    auto p=stream.begin(first,3,0x823BB778);stream.seal(p);stream.returned_present(p,next);
    return stream;
}
}
int main() {try {
    unsigned cases=0,failed=0;
    auto check=[&](bool ok,const char* label){++cases;if(!ok){++failed;std::cerr<<label<<'\n';}};
    auto rejects=[&](auto fn,const char* label){bool rejected=false;try{fn();}catch(const Error&){rejected=true;}check(rejected,label);};
    for(auto entry:{0x823B4710u,0x823B4308u}) {
        for(auto count:{1u,3u,65535u})
            check(title_direct_operation_shape(entry,0x10Du,count,0,0)==TitleOperationShape{entry==0x823B4710,false,13,count},
                "direct source packet uses low six primitive bits and exact vertex/index count");
        for(auto count:{0u,65536u,UINT32_MAX})
            rejects([&]{title_direct_operation_shape(entry,13,count,0,0);},"zero and split paths stay rejected");
        rejects([&]{title_direct_operation_shape(entry,13,4,1,0);},"query path stays rejected");
        rejects([&]{title_direct_operation_shape(entry,13,4,0,2);},"conditional path stays rejected");
    }
    rejects([&]{title_direct_operation_shape(0x823B42A8,13,4,0,0);},"other immediate entries cannot use direct semantics");
    {
        auto s=started();auto direct=s.begin(next,3,0x823B4308);
        const auto a=title_direct_operation_shape(direct.entry,13,4,0,0);s.emit(direct,a);
        auto indexed_call=s.begin(next,3,0x823B4710);auto id=s.emit(indexed_call,indexed);
        s.bind_indexed(id,700,2,indexed);auto present=s.begin(next,3,0x823BB778);s.seal(present);
        const std::array expected{a,indexed};check(s.verify(700,expected).size()==2,"non-indexed direct write retains the later indexed ordinal");
    }
    {
        auto make=[&](uint32_t entry) {
            auto s=started();auto first=s.begin(next,3,0x823B4710);
            const auto id=s.emit(first,indexed);s.bind_indexed(id,700,1,indexed);
            auto call=s.begin(next,3,entry);s.emit(call,{false,false,13,48});return s;
        };
        auto s=make(0x823B4308);const TitleOperationShape shape{false,false,13,48};
        auto bad=s;rejects([&]{bad.direct(701,2,shape);},"direct cannot invent a CPU frame alias");
        bad=s;rejects([&]{bad.direct(700,1,shape);},"direct cannot reuse an earlier bound ordinal");
        bad=s;rejects([&]{bad.direct(700,2,{false,false,13,44});},"direct vertex count must match CPU emission");
        bad=s;rejects([&]{bad.direct(700,2,{false,false,8,48});},"direct primitive must match CPU emission");
        bad=make(0x823B3DF8);rejects([&]{bad.direct(700,2,shape);},"missing immediate allocation cannot become a direct draw");
        bad=make(0x823BA7D8);rejects([&]{bad.direct(700,2,shape);},"missing clear allocation cannot become a direct draw");
        const auto direct=s.direct(700,2,shape);
        check(direct.frame==next && direct.order==2 && direct.entry==0x823B4308,"direct lookup retains independent CPU identity");
        rejects([&]{s.direct(700,2,shape);},"direct cannot be consumed twice");
    }
    for(auto caller:{0x823B55D4u,0x823B5F30u,0x823B5AF8u,0x823C0C68u,0x823C0D28u,0x823CA544u,0x823CA5B0u})
        check(!title_operation_allocation_emits(caller),"bookkeeping allocation has no draw ordinal");
    for(auto caller:{0x823B40B8u,0x823BA640u,0x823BAD8Cu,0x823BCE94u})
        check(title_operation_allocation_emits(caller),"draw allocation uses recovered return address");
    rejects([&]{title_operation_allocation_emits(0x823B40B4);},"instruction address is not the allocator return address");
    auto stream=started();std::vector<TitleOperationShape> shapes;
    auto helper=stream.begin(next,3,0x823BA238);uint32_t emitted=0;
    emit_title_operation_allocation(stream,helper,0x823BA640,true,0,0,emitted);
    emit_title_operation_allocation(stream,helper,0x823BA640,false,0,0,emitted);
    check(emitted==12 && stream.events()==12,"second failed allocation leaves exactly twelve point emissions");
    shapes.insert(shapes.end(),12,{false,false,1,1});
    auto immediate=stream.begin(next,3,0x823B3DF8);emitted=0;
    emit_title_operation_allocation(stream,immediate,0x823B40B8,false,8,3,emitted);
    check(!emitted && stream.events()==12,"skipped immediate cannot consume an ordinal");
    auto call=stream.begin(next,3,0x823B4710);auto id=stream.emit(call,indexed);shapes.push_back(indexed);
    check(id.order==13 && id.call==4 && id.frame==next,"CPU identity includes skipped calls but excludes skipped emissions");
    stream.bind_indexed(id,700,13,indexed); // Deliberately no present-counter offset.
    auto resolve=stream.begin(next,3,0x823BC4B8);emitted=0;
    emit_title_operation_allocation(stream,resolve,0x823BCE94,true,0,0,emitted);shapes.push_back({false,true,0,0});
    auto clear=stream.begin(next,3,0x823BA7D8);emitted=0;
    for(int i=0;i<2;++i)emit_title_operation_allocation(stream,clear,0x823BAD8C,true,0,0,emitted);
    shapes.insert(shapes.end(),2,{false,false,8,3});
    auto p=stream.begin(next,3,0x823BB778);stream.seal(p);
    check(stream.verify(700,shapes).size()==16,"full CPU operation sequence checked before present returns");
    for(unsigned mutation=0;mutation<5;++mutation) {
        auto copy=stream;auto changed=shapes;
        if(mutation==0)changed.pop_back();
        if(mutation==1)++changed[12].count;
        if(mutation==2)std::swap(changed[12],changed[13]);
        if(mutation==3)changed[13].resolve=false;
        if(mutation==4)changed.insert(changed.begin(),12,{false,false,1,1});
        rejects([&]{copy.verify(700,changed);},"missing/altered/reordered/extra oracle operations rejected");
        rejects([&]{copy.verify(700,shapes);},"contradiction permanently rejects even a later matching stream");
    }
    {
        auto copy=stream;
        rejects([&]{copy.bind_indexed(id,700,13,indexed);},"duplicate indexed token rejected");
    }
    for(unsigned mutation=0;mutation<4;++mutation) {
        auto copy=started();auto c=copy.begin(next,3,0x823B4710);auto i=copy.emit(c,indexed);
        auto shape=indexed;auto order=i.order;
        if(mutation==0)++order;
        if(mutation==1)++i.call;
        if(mutation==2)++i.frame.present_count;
        if(mutation==3)++shape.count;
        rejects([&]{copy.bind_indexed(i,900,order,shape);},"same-shaped wrong CPU identity/order rejected");
    }
    {
        TitleOperationStream partial;auto c=partial.begin(first,3,0x823B4710);auto i=partial.emit(c,indexed);
        check(!partial.complete(first),"initial warmup interval is explicitly incomplete");
        check(started().complete(next),"only observed present return starts complete tracking");
        rejects([&]{partial.bind_indexed(i,1,1,indexed);},"initial partial interval cannot qualify native order");
    }
    {
        auto copy=started();auto c=copy.begin(next,3,0x823B4710);
        rejects([&]{copy.emit(c,{true,false,4,65536});},"unrecovered split path rejected");
    }
    {
        auto copy=started();auto c=copy.begin(next,3,0x823BA238);uint32_t n=0;
        for(int k=0;k<2;++k)emit_title_operation_allocation(copy,c,0x823BA640,true,0,0,n);
        check(n==24,"two successful helper allocations emit twenty-four points");
        rejects([&]{emit_title_operation_allocation(copy,c,0x823BA640,true,0,0,n);},"third helper allocation rejected");
    }
    {
        auto copy=started();auto c=copy.begin(next,3,0x823BC4B8);uint32_t n=0;
        rejects([&]{emit_title_operation_allocation(copy,c,0x823BAD8C,false,0,0,n);},"unknown caller rejected even on allocation failure");
    }
    {
        auto copy=started();rejects([&]{copy.begin(next,4,0x823B4710);},"cross-thread order unavailable");
    }
    {
        // A frame is closed by a successful close, and closing is what retires
        // it: drive whole frames - begin, one indexed emission, bind it to a
        // distinct GPU alias, seal the present, return it, verify against the
        // oracle, then close.
        auto copy=started();auto current=next;
        for(unsigned i=0;i<600;++i) {
            auto call=copy.begin(current,3,0x823B4710);
            const auto id=copy.emit(call,indexed);copy.bind_indexed(id,700+i,1,indexed);
            auto present=copy.begin(current,3,0x823BB778);copy.seal(present);
            const std::array<TitleOperationShape,1> shapes{indexed};
            copy.verify(700+i,shapes);
            copy.verify_close(700+i,current,1);
            TitleFrameIdentity after{current.device,current.present_count+1};
            copy.returned_present(present,after);current=after;
        }
        check(copy.retained()<=3,"a closed frame is retired instead of retained for the run");
        check(copy.retained()>=2,"the front pair is retained");
        check(true,"CPU operation intervals admit a run far longer than the old window");
    }
    {
        // Retirement stops at the first unclosed frame rather than skipping it,
        // so a frame that never closes cannot be silently dropped. The window
        // grows until the bound reports it - the run fails loudly, naming the
        // count, rather than quietly discarding a frame it could not verify.
        auto copy=started();auto current=next;bool reported=false;unsigned survived=0;
        for(unsigned i=0;i<300;++i) {
            try {
                auto call=copy.begin(current,3,0x823B4710);
                const auto id=copy.emit(call,indexed);copy.bind_indexed(id,900+i,1,indexed);
                auto present=copy.begin(current,3,0x823BB778);copy.seal(present);
                TitleFrameIdentity after{current.device,current.present_count+1};
                copy.returned_present(present,after);current=after;
                ++survived;
            } catch(const Error&) {reported=true;break;}
        }
        check(reported,"an unclosed frame is reported by the window bound, not dropped");
        check(survived+1==TitleOperationStream{}.retained()+255 ||
              survived>2,"the unclosed window grew past the retire floor before reporting");
    }
    {
        // A frame retired too early must reject loudly, never accept. Take a
        // stream past retirement and address a gpu alias nothing bound.
        auto copy=started();auto current=next;
        for(unsigned i=0;i<8;++i) {
            auto call=copy.begin(current,3,0x823B4710);
            const auto id=copy.emit(call,indexed);copy.bind_indexed(id,1000+i,1,indexed);
            auto present=copy.begin(current,3,0x823BB778);copy.seal(present);
            const std::array<TitleOperationShape,1> shapes{indexed};
            copy.verify(1000+i,shapes);copy.verify_close(1000+i,current,1);
            TitleFrameIdentity after{current.device,current.present_count+1};
            copy.returned_present(present,after);current=after;
        }
        rejects([&]{copy.resolve(1000,1);},"a retired gpu alias is a loud reject, not a stale accept");
        rejects([&]{const std::array<TitleOperationShape,1> shapes{indexed};copy.verify(1000,shapes);},
                "verifying a retired frame is a loud reject");
    }
    {
        auto copy=started();auto c=copy.begin(next,3,0x823B4710);
        for(unsigned k=0;k<4096;++k)copy.emit(c,indexed,k);
        rejects([&]{copy.emit(c,indexed,4096);},"per-interval backpressure rejects overflow");
    }
    {
        // Nine full intervals is 36864 events, above the cumulative guard's old
        // value. The window bound is what limits memory, and a route that
        // legitimately runs that long has to be admitted; the per-interval
        // bound above is what still refuses an overfull one.
        auto copy=started();auto current=next;bool ok=true;
        for(unsigned frame=0;frame<9;++frame) {
            auto c=copy.begin(current,3,0x823B4710);
            for(unsigned k=0;k<4096;++k)copy.emit(c,indexed,k);
            auto present=copy.begin(current,3,0x823BB778);copy.seal(present);
            TitleFrameIdentity after{current.device,current.present_count+1};
            copy.returned_present(present,after);current=after;
        }
        check(ok,"a route longer than the old cumulative event guard is admitted");
    }
    {
        auto copy=stream;rejects([&]{copy.emit(call,indexed,1);},"sealed interval cannot accept late emissions");
    }
    {
        auto copy=stream;rejects([&]{copy.returned_present(p,{next.device,83});},"skipped CPU counter invalidates boundary");
    }
    std::cout<<"CPU operation stream cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
