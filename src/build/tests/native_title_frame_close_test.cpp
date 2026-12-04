#include "native_renderer/title_frame_close.h"
#include <iostream>
#include <sstream>
using namespace thps::native_renderer;
int main() {
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* label){++cases;if(!ok){++failed;std::cerr<<label<<'\n';}};
    const auto reject=[&](auto fn,const char* label){bool caught=false;try{fn();}catch(const Error&){caught=true;}check(caught,label);};
    const TitleFrameIdentity source{0x4000,1049};constexpr uint32_t caller=0x8235df08;
    DrawPacket first;first.frame_id=1050;first.draw_id=32;first.resource_generation=7;
    auto last=first;last.draw_id=1750;last.resource_generation=99;last.abi=DrawPacket::Abi::retail_ui_v1;
    FramePacketSequence expected;expected.append(first);expected.append(last);
    for(bool cpu_first:{false,true}) {
        TitleFrameCloseJoin join;join.begin(source,caller);join.packet(first);join.bind(1050,source);
        join.bind(1050,source);join.packet(last);
        const auto waiting=join.status(1050);
        check(waiting.present && waiting.packets==2 && waiting.has_key && waiting.key==source &&
            !waiting.matching_completed && waiting.frames==1 && waiting.active==1,"pending close status");
        std::optional<TitleFrameClose> close;
        if(cpu_first){check(!join.returned(source,1050),"CPU return alone cannot close");close=join.consumed(1050,1776);}
        else {check(!join.consumed(1050,1776),"GPU consumption alone cannot close");close=join.returned(source,1050);}
        check(close.has_value(),"both event orders close");
        if(close) {
            check(!join.status(1050).present,"closed frame absent from status");
            expected.verify(*close);
            check(close->frame==1050 && close->last_order==1776 && close->packet_count==2 &&
                close->title_frame==source && close->present_caller==caller && close->present_count_after==1050,"complete close identity");
            auto missing=expected;--missing.count;reject([&]{missing.verify(*close);},"lost transport packet");
            auto altered=expected;altered.hash^=1;reject([&]{altered.verify(*close);},"divergent transport sequence");
            FramePacketSequence reversed;reversed.append(last);reversed.append(first);
            reject([&]{reversed.verify(*close);},"reordered transport");
            auto changed=first;++changed.resource_generation;FramePacketSequence generation;generation.append(changed);generation.append(last);
            reject([&]{generation.verify(*close);},"relabelled generation");
            changed=first;changed.abi=DrawPacket::Abi::retail_ui_v1;FramePacketSequence abi;abi.append(changed);abi.append(last);
            reject([&]{abi.verify(*close);},"relabelled packet ABI");
            auto short_tail=*close;short_tail.last_order=1749;reject([&]{expected.verify(short_tail);},"close preceding packet tail");
        }
        reject([&]{join.packet(last);},"late packet");
        reject([&]{join.consumed(1050,1776);},"duplicate GPU consumption");
        reject([&]{join.returned(source,1050);},"duplicate CPU return");
    }
    TitleFrameCloseJoin missing;missing.packet(first);
    reject([&]{missing.consumed(1050,1776);},"no inferred CPU identity");
    TitleFrameCloseJoin packetless;
    check(!packetless.consumed(1050,1776),"packetless presentation is not a native frame candidate");
    TitleFrameCloseJoin overlap;overlap.begin(source,caller);
    reject([&]{overlap.begin(source,caller);},"overlapping device present");
    reject([&]{overlap.returned(source,1051);},"unexpected counter step");
    reject([&]{overlap.returned({source.device+4,source.present_count},1050);},"different returned device");
    TitleFrameCloseJoin incoherent;incoherent.bind(1050,source);
    reject([&]{incoherent.bind(1050,{source.device,1050});},"mixed CPU cohorts");
    TitleFrameCloseJoin history;
    for(uint32_t count=0;count<100;++count){history.begin({1,count},caller);history.returned({1,count},count+1);}
    history.packet(first);history.bind(1050,{1,99});check(history.consumed(1050,1776).has_value(),"bounded completed history retains recent present");
    TitleFrameCloseJoin bounded;
    for(uint64_t frame=1;frame<=8;++frame){auto packet=first;packet.frame_id=frame;bounded.packet(packet);}
    auto excess=first;excess.frame_id=9;reject([&]{bounded.packet(excess);},"bounded outstanding frames");
    TitleFrameCloseJoin active;
    for(uint32_t device=1;device<=8;++device)active.begin({device,0},caller);
    reject([&]{active.begin({9,0},caller);},"bounded active devices");
    TitleFrameCloseJoin invalid;
    reject([&]{invalid.begin({1,UINT32_MAX},caller);},"unqualified counter wrap");
    reject([&]{invalid.begin({},caller);},"null device");
    reject([&]{invalid.begin(source,0);},"unrecovered present caller");
    auto foreign=first;foreign.frame_id=1051;reject([&]{expected.append(foreign);},"mixed GPU frames");
    FramePacketSequence retries;retries.append(first);retries.append(first);
    check(retries.count==2 && retries.hash!=expected.hash,"transport counts retries independently of draw admission");
    const TitleFrameClose close{1050,1776,expected.count,expected.hash,source,caller,1050};
    for(auto disposition:{TitleFrameDisposition::primed,TitleFrameDisposition::presented,TitleFrameDisposition::incomplete,TitleFrameDisposition::not_requested}) {
        TitleFrameReply reply{close,disposition,(disposition==TitleFrameDisposition::presented || disposition==TitleFrameDisposition::primed)?22u:0u};
        validate_title_frame_reply(reply);
        reply.completed_submission=reply.completed_submission?0:22;
        reject([&]{validate_title_frame_reply(reply);},"reply completion must match disposition");
    }
    reject([&]{validate_title_frame_reply({close,TitleFrameDisposition(0),0});},"unknown reply disposition");
    {
        const TitleFrameReply reply{close,TitleFrameDisposition::presented,84};
        std::istringstream good("THP8END1 1050 16384 1049\n");verify_title_frame_request_end(good,reply);
        check(true,"only the completed native presentation ends its bounded frame request");
        for(const char* text:{"THP8END1 1051 16384 1049","THP8END1 1050 16385 1049","THP8END1 1050 16384 1050",
            "THP8END0 1050 16384 1049","THP8END1 1050 16384","THP8END1 1050 16384 1049 extra"}) {
            std::istringstream in(text);reject([&]{verify_title_frame_request_end(in,reply);},"stale, foreign or malformed request end rejected");
        }
        for(auto disposition:{TitleFrameDisposition::primed,TitleFrameDisposition::incomplete,TitleFrameDisposition::not_requested}) {
            std::istringstream in("THP8END1 1050 16384 1049");
            reject([&]{verify_title_frame_request_end(in,{close,disposition,disposition==TitleFrameDisposition::primed?84u:0u});},
                "a frame without presentation cannot end the requested presentation sequence");
        }
    }
    std::cout<<"title frame close cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}
