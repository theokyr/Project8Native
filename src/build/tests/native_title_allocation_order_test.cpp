#include "native_renderer/title_allocation_order.h"
#include <iostream>
using namespace thps::native_renderer;
int main() {try {
    unsigned cases=0,failed=0;
    auto check=[&](bool ok,const char* label){++cases;if(!ok){++failed;std::cerr<<label<<'\n';}};
    auto rejects=[&](auto fn,const char* label){bool rejected=false;try{fn();}catch(const Error&){rejected=true;}check(rejected,label);};
    const TitleFrameIdentity frame{0x40005000,81};
    const TitleOperationIdentity first{frame,2,25,0x823BA7D8,0};
    const TitleOperationShape rectangle{false,false,8,3},ui{false,false,13,4};
    // Known virtual/physical allocator pair. Same-address reuse must preserve
    // CPU call identity even when every shape/size field is identical.
    TitleAllocationOrder queue;
    queue.publish(first,rectangle,0xa8001000,21);
    auto second=first;second.call=3;second.order=62;
    queue.publish(second,rectangle,0xa8001000,21);
    auto a=queue.consume(0x08001000,84,rectangle),b=queue.consume(0x08001000,84,rectangle);
    check(a && b && a->operation==first && b->operation==second,"reused physical allocations retain ordered identities");
    check(!queue.size() && !queue.consume(0x08001000,84,rectangle),"consumed generation cannot be repeated");
    for(unsigned change=0;change<10;++change) {
        TitleAllocationOrder q;auto id=first;auto shape=rectangle;uint32_t address=0xa8001000,words=21;
        if(change==0)id.call=0;
        if(change==1)id.order=0;
        if(change==2)id.frame.device=0;
        if(change==3)id.entry=0x823BA238;
        if(change==4)shape.indexed=true;
        if(change==5)shape.resolve=true;
        if(change==6)address=0;
        if(change==7)words=0;
        if(change==8)words=262145;
        if(change==9)words=20;
        rejects([&]{q.publish(id,shape,address,words);},"invalid CPU allocation rejected");
        rejects([&]{q.publish(first,rectangle,0xa8001000,21);},"failed allocation queue remains rejected");
    }
    for(unsigned change=0;change<4;++change) {
        TitleAllocationOrder q;q.publish(first,rectangle,0xa8001000,21);
        auto shape=rectangle;uint32_t bytes=84;
        if(change==0)bytes=80;
        if(change==1)shape.count=4;
        if(change==2)shape.primitive=13;
        if(change==3)shape.indexed=true;
        rejects([&]{q.consume(0x08001000,bytes,shape);},"consumed draw shape mismatch rejected");
        rejects([&]{q.consume(0x08001000,84,rectangle);},"later matching shape cannot repair contradiction");
    }
    {
        TitleAllocationOrder q;q.publish(first,rectangle,0xa8001000,21);
        rejects([&]{q.publish(first,rectangle,0xa8001000,21);},"duplicate publication rejected");
    }
    {
        TitleAllocationOrder q;
        for(uint64_t i=0;i<512;++i){auto id=first;id.call+=i;id.order+=i;q.publish(id,rectangle,0xa8001000,21);}
        auto id=first;id.call+=512;id.order+=512;
        rejects([&]{q.publish(id,rectangle,0xa8001000,21);},"bounded allocation queue rejects overflow");
    }
    TitleOperationStream stream;
    const TitleFrameIdentity partial{frame.device,80};
    auto present=stream.begin(partial,3,0x823BB778);stream.seal(present);stream.returned_present(present,frame);
    auto clear=stream.begin(frame,3,0x823BA7D8);auto id=stream.emit(clear,rectangle);
    stream.bind_allocated(id,700,1,rectangle); // CPU allocation establishes the alias before any indexed token.
    auto draw=stream.begin(frame,3,0x823B4710);auto indexed=stream.emit(draw,{true,false,6,24});
    stream.bind_indexed(indexed,700,2,{true,false,6,24});
    draw=stream.begin(frame,3,0x823B3DF8);auto ui_id=stream.emit(draw,ui);
    stream.bind_allocated(ui_id,700,3,ui);
    present=stream.begin(frame,3,0x823BB778);stream.seal(present);
    stream.verify_close(700,frame,3);check(true,"allocation/indexed aliases agree at CPU frame close");
    for(unsigned change=0;change<3;++change) {
        auto copy=stream;auto key=frame;uint64_t gpu=700,last=3;
        if(change==0)++key.present_count;
        if(change==1)++gpu;
        if(change==2)++last;
        rejects([&]{copy.verify_close(gpu,key,last);},"wrong close interval/alias/extent rejected");
    }
    {
        auto copy=stream;rejects([&]{copy.bind_allocated(ui_id,700,3,ui);},"duplicate allocation binding rejected");
    }
    std::cout<<"CPU allocation cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
