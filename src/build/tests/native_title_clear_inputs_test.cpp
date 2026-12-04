#include "native_renderer/title_clear_inputs.h"
#include "native_renderer/title_scene_clear.h"
#include <iostream>
#include <map>
#include "../src/scene_clip_switch.h"
// The emulator's float24 packing is behind native_depth_pack_float24 since 34755beb (off in the player: passes write guest-scale depth).
// These cases check that packing, so this binary answers the switch on (the library's default is weak).
namespace thps::scene_clip {
bool DepthPackFloat24() noexcept { return true; }
}  // namespace thps::scene_clip
using namespace thps::native_renderer;
namespace {
struct Memory {
    std::map<uint32_t,uint8_t> bytes;
    void word(uint32_t a,uint32_t w){for(unsigned i=0;i<4;++i)bytes[a+i]=uint8_t(w>>(24-i*8));}
    static bool read(void* p,uint32_t a,void* out,size_t n){auto& m=*static_cast<Memory*>(p);
        for(size_t i=0;i<n;++i){auto it=m.bytes.find(a+uint32_t(i));if(it==m.bytes.end())return false;static_cast<uint8_t*>(out)[i]=it->second;}return true;}
};
}
int main(){try {
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* label){++cases;if(!ok){++failed;std::cerr<<label<<'\n';}};
    const auto rejects=[&](auto f,const char* label){bool rejected=false;try{f();}catch(const Error&){rejected=true;}check(rejected,label);};
    constexpr uint32_t device=0x40001000;TitleFrameIdentity frame{device,41};
    Memory m;m.word(device+20000,41);m.word(device+12168,0x40009000);m.word(0x4000901c,0);
    m.bytes[device+11915]=0;m.bytes[device+10808]=0;
    for(unsigned i=0;i<27;++i)m.word(0x8201e708+i*4,100+i);
    for(unsigned i=0;i<9;++i)m.word(0x8201e6e0+i*4,200+i);
    TitleRasterState state;using R=TitleRasterState;
    for(unsigned i=0;i<R::count;++i)state.set(R::Field(i),0);
    state.set(R::surface,64);state.set(R::screen_br,0x200040);state.window({0,0,64,32},true);
    TitleClearInput input;input.flags=63;input.target=0;input.bounds={0,0,64,32};input.depth=1;input.bias=.5f;
    input.color={0,1,0,1};input.stencil=173;
    auto copy=[&]{auto c=copy_title_clear_inputs(frame,input,state,Memory::read,&m);c.operation={frame,2,5,0x823BA7D8,0};return c;};
    auto cpu=copy();
    {
        TitleSceneClearHistory history;history.cleared(cpu);
        const auto scene=[&](uint32_t order){return TitleOperationIdentity{frame,order-3,order,0x823B4710,0};};
        auto first=history.begin(scene(6));
        check(first && first->clear.operation==cpu.operation && first->no_ops.empty(),"CPU clear is available before the first scene outcome");
        history.outcome(scene(6),TitleSceneNoOpReason::fully_clipped_color);
        auto second=history.begin(scene(7));
        history.outcome(scene(7),TitleSceneNoOpReason::fully_clipped_environment);
        auto third=history.begin(scene(8));
        check(second && second->no_ops.size()==1 && third && third->no_ops.size()==2 &&
            third->no_ops[0].operation==scene(6) && third->no_ops[1].operation==scene(7),"CPU no-op outcomes retain consecutive clear dependencies");
        rejects([&]{history.outcome(scene(7),TitleSceneNoOpReason::none);},"consumed CPU outcome cannot be revised after the next operation");
        check(!history.begin(scene(9)),"writing or unqualified scene breaks clear dependency");
        check(first->no_ops.empty() && second->no_ops.size()==1 && third->no_ops.size()==2,
            "later CPU history changes cannot mutate prepared dependency snapshots");
        for(bool final_no_op:{false,true}) {
            TitleSceneClearHistory revised;revised.cleared(cpu);revised.begin(scene(6));
            revised.outcome(scene(6),final_no_op?TitleSceneNoOpReason::none:TitleSceneNoOpReason::fully_clipped_color);
            revised.outcome(scene(6),final_no_op?TitleSceneNoOpReason::fully_clipped_color:TitleSceneNoOpReason::none);
            check(bool(revised.begin(scene(7)))==final_no_op,"same-call shader finalization owns the final scene outcome");
        }
        for(bool clipped:{false,true}) {
            TitleSceneClearHistory gap;gap.cleared(cpu);
            if(clipped){gap.begin(scene(6));gap.outcome(scene(6),TitleSceneNoOpReason::fully_clipped_color);}
            check(!gap.begin(scene(clipped?8:7)),"unknown intervening operation cannot preserve a CPU clear");
        }
        auto segmented=cpu;segmented.operation.order++ ;segmented.operation.segment=1;
        TitleSceneClearHistory segments;segments.cleared(cpu);segments.cleared(segmented);
        const auto last_segment=segments.begin(scene(7));
        check(last_segment && last_segment->clear.operation==segmented.operation,"successive clear segments in one CPU call select the latest overwrite");
        TitleSceneClearHistory separate;separate.cleared(cpu);
        auto other=scene(6);other.frame.device++;
        check(!separate.begin(other) && separate.begin(scene(6)).has_value(),"CPU devices have independent clear histories");
        auto next=scene(7);next.frame.present_count++;next.order=1;
        check(!separate.begin(next),"new CPU frame cannot reuse an earlier clear");
        rejects([&]{separate.begin(scene(8));},"CPU frame regression rejected");
        for(unsigned kind=0;kind<9;++kind) {
            TitleSceneClearHistory invalid;invalid.cleared(cpu);auto bad=scene(6);
            switch(kind) {
            case 0:bad.frame.device=0;break;case 1:bad.call=0;break;
            case 2:bad.order=0;break;case 3:bad.order=4097;break;
            case 4:bad.entry=0x823B4308;break;case 5:bad.segment=1;break;
            case 6:bad.order=cpu.operation.order;break;case 7:bad.call=cpu.operation.call-1;break;
            case 8:bad.call=cpu.operation.call;break;
            }
            rejects([&]{invalid.begin(bad);},"malformed, repeated or reordered CPU scene identity rejected");
        }
        rejects([&]{segments.cleared(segmented);},"repeated CPU clear cannot overwrite history");
        rejects([&]{segments.outcome(scene(7),TitleSceneNoOpReason(255));},"unknown no-op reason rejected");
        TitleSceneClearHistory bounded;
        for(uint32_t i=0;i<8;++i){auto c=cpu;c.operation.frame.device+=i;bounded.cleared(c);}
        auto ninth=cpu;ninth.operation.frame.device+=8;
        rejects([&]{bounded.cleared(ninth);},"CPU clear history has a bounded device budget");
    }
    check(cpu.words[TitleClearInputs::depth_control]==0x8777 && cpu.words[TitleClearInputs::stencil]==0xff00ad &&
        cpu.words[TitleClearInputs::mode]==4 && cpu.words[TitleClearInputs::color_mask]==65535,"CPU clear temporary writes and stencil");
    check(cpu.vertex_code.front()==100 && cpu.vertex_code.back()==126 && cpu.pixel_code.back()==208,"CPU copies complete built-in shader ranges");
    std::array<uint32_t,17> oracle{};for(size_t i=0;i<oracle.size();++i)oracle[i]=cpu.words[cpu.oracle_fields[i]];
    auto verify=[&](auto vertices,auto words,auto vs,auto ps,auto viewport,auto offset,auto extent){
        verify_title_clear_inputs(cpu,vertices,words,vs,ps,viewport,offset,extent);};
    auto good=[&]{verify(cpu.input.vertex_bytes(),oracle,cpu.vertex_code,cpu.pixel_code,cpu.viewport.viewport,cpu.viewport.scissor_offset,cpu.viewport.scissor_extent);};
    good();check(true,"complete CPU clear matches independent oracle");
    for(size_t i=0;i<84;++i){auto v=cpu.input.vertex_bytes();v[i]^=1;rejects([&]{verify(v,oracle,cpu.vertex_code,cpu.pixel_code,cpu.viewport.viewport,cpu.viewport.scissor_offset,cpu.viewport.scissor_extent);},"changed clear vertex byte rejected");}
    for(size_t i=0;i<oracle.size();++i){auto w=oracle;w[i]^=1;rejects([&]{verify(cpu.input.vertex_bytes(),w,cpu.vertex_code,cpu.pixel_code,cpu.viewport.viewport,cpu.viewport.scissor_offset,cpu.viewport.scissor_extent);},"changed clear raster word rejected");}
    for(size_t i=0;i<36;++i){auto vs=cpu.vertex_code;auto ps=cpu.pixel_code;if(i<27)vs[i]^=1;else ps[i-27]^=1;
        rejects([&]{verify(cpu.input.vertex_bytes(),oracle,vs,ps,cpu.viewport.viewport,cpu.viewport.scissor_offset,cpu.viewport.scissor_extent);},"changed clear source word rejected");}
    for(size_t i=0;i<6;++i){auto v=cpu.viewport.viewport;v[i]=std::bit_cast<float>(std::bit_cast<uint32_t>(v[i])^1);
        rejects([&]{verify(cpu.input.vertex_bytes(),oracle,cpu.vertex_code,cpu.pixel_code,v,cpu.viewport.scissor_offset,cpu.viewport.scissor_extent);},"changed clear viewport rejected");}
    auto offset=cpu.viewport.scissor_offset;++offset[0];
    rejects([&]{verify(cpu.input.vertex_bytes(),oracle,cpu.vertex_code,cpu.pixel_code,cpu.viewport.viewport,offset,cpu.viewport.scissor_extent);},"changed derived scissor rejected");
    auto absent=m;absent.bytes.erase(0x8201e708);
    rejects([&]{copy_title_clear_inputs(frame,input,state,Memory::read,&absent);},"missing CPU source cannot match GPU fallback");
    m.bytes[device+11915]=1;rejects(copy,"active CPU query rejected");m.bytes[device+11915]=0;
    DrawPacket packet;packet.frame_id=700;packet.draw_id=6;packet.width=64;packet.height=32;packet.samples=1;packet.viewport={0,0,64,32,0,1};packet.initial_clear=DrawPacket::AttachmentClear{};
    auto bind=[&](DrawPacket& p,const TitleClearInputs& c=TitleClearInputs{}){const auto& clear=c.operation.call?c:cpu;
        bind_title_clear_initialization(p,clear,frame,clear.words[TitleClearInputs::surface],clear.words[TitleClearInputs::color],clear.words[TitleClearInputs::depth]);};
    bind(packet);check(packet.initial_clear_order==5 && packet.attachment_target==DrawPacket::AttachmentTarget{64,0,0} && packet.initial_clear->color==std::array<uint8_t,4>{0,255,0,255} && packet.initial_clear->depth==1 && packet.initial_clear->stencil==173,"native color/depth/stencil initialization uses CPU values");
    auto bad=packet;++bad.draw_id;rejects([&]{bind(bad);},"intervening draw prevents clear initialization");
    {
        std::vector<TitleSceneNoOp> no_ops={{{frame,3,6,0x823B4710,0},TitleSceneNoOpReason::fully_clipped_color},
            {{frame,4,7,0x823B4710,0},TitleSceneNoOpReason::fully_clipped_environment}};
        auto later=packet;later.draw_id=8;
        const auto across=[&](const auto& ops){bind_title_clear_initialization(later,cpu,frame,
            cpu.words[TitleClearInputs::surface],cpu.words[TitleClearInputs::color],cpu.words[TitleClearInputs::depth],ops);};
        across(no_ops);check(later.initial_clear->color==packet.initial_clear->color && later.initial_clear->stencil==173,
            "consecutive proven no-ops preserve clear contents and original clear identity");
        for(unsigned kind=0;kind<8;++kind) {
            auto wrong=no_ops;
            switch(kind) {
            case 0:wrong.erase(wrong.begin());break;
            case 1:wrong.pop_back();break;
            case 2:std::swap(wrong[0],wrong[1]);break;
            case 3:wrong[1]=wrong[0];break;
            case 4:wrong[0].reason=TitleSceneNoOpReason::none;break;
            case 5:++wrong[0].operation.frame.present_count;break;
            case 6:wrong[0].operation.entry=0x823B4308;break;
            case 7:wrong[0].operation.call=cpu.operation.call;break;
            }
            rejects([&]{across(wrong);},"unknown, missing, duplicate, reordered or foreign no-op cannot hide a write");
        }
        ++later.draw_id;rejects([&]{across(no_ops);},"verified prefix cannot bridge an unaccounted trailing operation");
    }
    bad=packet;bad.width=63;rejects([&]{bind(bad);},"partial rectangle cannot initialize target");
    auto partial=cpu;partial.input.bounds[0]=1;rejects([&]{bind(packet,partial);},"partial clear rejected");
    auto fractional=cpu;fractional.input.color[0]=.5f;rejects([&]{bind(packet,fractional);},"unqualified color quantization rejected");
    packet.attachment_target.reset();packet.initial_clear_order=0;
    input.target=-1;input.flags=48;state.set(R::depth_target,0x10000);cpu=copy();packet.color_write_mask=0;
    for(size_t i=0;i<oracle.size();++i)oracle[i]=cpu.words[cpu.oracle_fields[i]];
    verify(cpu.input.vertex_bytes(),oracle,cpu.vertex_code,cpu.active_pixel_code(),cpu.viewport.viewport,cpu.viewport.scissor_offset,cpu.viewport.scissor_extent);
    check(cpu.active_pixel_code().empty() && cpu.pixel_code.back()==208,"depth clear retains loaded PS but consumes none");
    rejects(good,"depth clear cannot claim an active pixel shader");
    packet.pixel_shader.source_hash=0;packet.pixel_shader.source_words.clear();packet.initial_clear->color={17,18,19,20};
    bind(packet);check(cpu.words[TitleClearInputs::mode]==5 && cpu.viewport.viewport[5]==.5f && packet.initial_clear->depth==1.f && packet.initial_clear->color==std::array<uint8_t,4>{17,18,19,20},"float24 oracle packing remains distinct from normalized native clear and unused color");
    packet.abi=DrawPacket::Abi::scene_depth_textured_v2;
    packet.pixel_shader.source_hash=0x93AA152E704C802Aull;packet.pixel_shader.source_words={1,2,3};
    packet.alpha_test=true;packet.alpha_reference=.25f;
    bind(packet);check(packet.initial_clear->depth==1 && packet.initial_clear->color==std::array<uint8_t,4>{17,18,19,20} &&
        packet.alpha_test && packet.alpha_reference==.25f && packet.pixel_shader.source_words==std::vector<uint32_t>{1,2,3},
        "depth initialization preserves an alpha-tested pixel stage and unused color");
    for(uint32_t mask:{1u,2u,4u,8u,15u}) {
        bad=packet;bad.color_write_mask=mask;
        rejects([&]{bind(bad);},"depth-only clear cannot initialize a color-writing consumer");
    }
    std::cout<<"CPU clear cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
