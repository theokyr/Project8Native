#include "native_renderer/title_postfx_inputs.h"
#include "title_shader_capture.h"
#include <iostream>
#include <cstring>
#include <fstream>
#include "native_renderer/title_postfx_sources.h"
using namespace thps::native_renderer;
int main(int argc,char** argv) {try {
    if(argc==2) {
        std::ifstream input(argv[1]);if(!input)throw Error(ErrorCode::invalid_input,"Source sequence unavailable");
        TitlePostfxResolveHistory history;char kind;
        while(input>>kind) {
            TitleOperationIdentity op;input>>op.frame.device>>op.frame.present_count>>op.call>>op.order;
            if(kind=='R') {
                TitleResolveInputs in;op.entry=0x823BC4B8;in.operation=op;
                for(auto& value:in.bounds)input>>value;for(auto& value:in.words)input>>value;
                history.record_resolve(in);
            } else if(kind=='P') {
                TitlePostfxInputs in;op.entry=0x823B3DF8;in.operation=op;input>>in.texture_mask;
                for(auto& value:in.raster)input>>value;for(auto& fetch:in.fetch)for(auto& value:fetch)input>>value;
                history.prepare(in);const auto keys=title_postfx_source_draws(in);
                std::cout<<op.frame.present_count<<' '<<op.order<<' '<<keys[0]<<' '<<keys[1]<<'\n';
                history.record_postfx(in);
            } else throw Error(ErrorCode::invalid_input,"Source sequence event type");
            if(!input)throw Error(ErrorCode::invalid_input,"Incomplete source sequence");
        }
        return 0;
    }
    unsigned cases=0,failed=0;
    auto check=[&](bool ok,const char* label){++cases;if(!ok){++failed;std::cerr<<label<<'\n';}};
    auto rejects=[&](auto fn,const char* label){bool rejected=false;try{fn();}catch(const Error&){rejected=true;}check(rejected,label);};
    TitlePostfxInputs cpu;cpu.operation={{0x40005000,41},5,72,0x823B3DF8,0};
    cpu.texture_mask=3;cpu.vertex_code={1,2,3};cpu.pixel_code={4,5,6};
    for(size_t i=0;i<cpu.vertices.size();++i)cpu.vertices[i]=uint8_t(i);
    for(size_t i=0;i<cpu.pixel.size();++i)cpu.pixel[i]={uint32_t(i),1,2,3};
    cpu.raster={15,0x700770,0x87000004,0x3f800000,65537,0x333,0x333,0x400};
    cpu.viewport={0,0,8192,8192,0,1};cpu.fetch[0]={1,2,3,4,5,6};cpu.fetch[1]={7,8,9,10,11,12};
    verify_title_postfx_inputs(cpu,cpu);check(true,"complete matching CPU postfx inputs accepted");
    for(size_t i=0;i<cpu.vertices.size();++i) {auto gpu=cpu;gpu.vertices[i]^=1;
        rejects([&]{verify_title_postfx_inputs(cpu,gpu);},"changed geometry byte rejected");}
    for(size_t i=0;i<cpu.pixel.size();++i)for(size_t c=0;c<4;++c) {auto gpu=cpu;gpu.pixel[i][c]^=1;
        rejects([&]{verify_title_postfx_inputs(cpu,gpu);},"changed constant component rejected");}
    for(size_t i=0;i<cpu.raster.size();++i) {auto gpu=cpu;gpu.raster[i]^=1;
        rejects([&]{verify_title_postfx_inputs(cpu,gpu);},"changed raster input rejected");}
    for(size_t i=0;i<cpu.viewport.size();++i) {auto gpu=cpu;gpu.viewport[i]=std::bit_cast<float>(std::bit_cast<uint32_t>(gpu.viewport[i])^1);
        rejects([&]{verify_title_postfx_inputs(cpu,gpu);},"changed viewport bits rejected");}
    for(size_t i=0;i<2;++i)for(size_t c=0;c<6;++c) {auto gpu=cpu;gpu.fetch[i][c]^=1;
        rejects([&]{verify_title_postfx_inputs(cpu,gpu);},"changed descriptor word rejected");}
    for(unsigned change=0;change<6;++change) {
        auto gpu=cpu;
        if(change==0)++gpu.operation.call;
        if(change==1)++gpu.operation.order;
        if(change==2)++gpu.operation.frame.present_count;
        if(change==3)gpu.texture_mask=1;
        if(change==4)gpu.vertex_code.pop_back();
        if(change==5)gpu.pixel_code[0]^=1;
        rejects([&]{verify_title_postfx_inputs(cpu,gpu);},"operation/resource/shader identity mismatch rejected");
    }
    auto missing=cpu;missing.vertex_code.clear();
    rejects([&]{verify_title_postfx_inputs(missing,missing);},"missing CPU source cannot match an empty oracle");
    TitleShaderConstants constants;TitleRasterState raster;
    rejects([&]{copy_title_postfx_inputs(cpu.operation.frame,cpu.vertices,constants,raster,nullptr,nullptr,nullptr);},"missing CPU readers rejected");
    PendingTitlePostfxDraw pending;pending.frame=cpu.operation.frame;
    {
        NativePostfxScope scope(cpu.operation.frame.device,0x1000,&pending);
        check(!NativePostfxScope::claim(cpu.operation.frame.device,0xed0,0x823B40B4,18,16),"instruction address cannot claim allocator return");
        {NativePostfxScope nested(cpu.operation.frame.device,0x1000,nullptr);
         check(!NativePostfxScope::claim(cpu.operation.frame.device,0xed0,0x823B40B8,18,16),"nested unsupported draw masks parent");}
        check(NativePostfxScope::claim(cpu.operation.frame.device,0xed0,0x823B40B8,18,16)==&pending,"exact postfx allocation scope claimed");
        check(!NativePostfxScope::claim(cpu.operation.frame.device,0xed0,0x823B40B8,18,16),"allocation scope cannot be claimed twice");
    }
    {
        TitlePostfxResolveHistory history;
        TitlePostfxInputs producer;producer.operation={{0x40005000,41},3,3,0x823B3DF8,0};
        producer.texture_mask=1;producer.raster={15,0,0,0,65537,0,64,32};
        producer.fetch[0]={0x80424802,0x100086,0x6003,0x880c14,1,512};
        history.prepare(producer);check(!producer.sources[0],"missing producer remains explicit diagnostic input");
        history.record_postfx(producer);
        TitleResolveInputs resolve;resolve.operation={producer.operation.frame,4,4,0x823BC4B8,0};resolve.bounds={0,0,4,4};
        using F=TitleResolveInputs;resolve.words[F::surface]=32;resolve.words[F::depth]=64;
        resolve.words[F::control]=0x100040;resolve.words[F::destination]=0x100000;
        resolve.words[F::destination_info]=0x1000302;resolve.words[F::pitch]=0x40020;resolve.words[F::scissor_br]=0x40004;
        history.record_resolve(resolve);
        auto consumer=producer;consumer.operation.call=consumer.operation.order=5;history.prepare(consumer);
        check(title_postfx_source_draws(consumer)==std::array<uint64_t,2>{3,0},"CPU resolve selects exact postfx producer");
        unsigned reads=0;
        auto seed_reader=[](void* c,uint32_t,void* out,size_t size) {
            ++*static_cast<unsigned*>(c);std::memset(out,73,size);return true;
        };
        auto native=prepare_title_postfx_texture(consumer,0,false,seed_reader,&reads);
        check(native.native && native.texture.width==4 && native.texture.height==4 &&
            native.texture.bytes().empty() && reads==0,"native resolve owns descriptor without reading physical texels");
        auto absent=consumer;absent.sources[0].reset();
        rejects([&]{prepare_title_postfx_texture(absent,0,false,seed_reader,&reads);},"missing native resolve cannot read captured fallback");
        check(reads==0,"rejected native sampler performs no physical read");
        auto seeded=consumer;seeded.texture_mask=3;
        seeded.fetch[1]={0x00804802,0x1006,0,1672u<<1,3,0x200};
        auto seed=prepare_title_postfx_texture(seeded,1,true,seed_reader,&reads);
        check(!seed.native && seed.texture.rgba==std::vector<uint8_t>(4,73) && reads==1,"explicit first exposure seed retains four diagnostic bytes");
        rejects([&]{prepare_title_postfx_texture(seeded,1,false,seed_reader,&reads);},"seed requires explicit exposure designation");
        seeded.fetch[1][2]=1;
        rejects([&]{prepare_title_postfx_texture(seeded,1,true,seed_reader,&reads);},"non-1x1 input cannot become a diagnostic seed");
        check(reads==1,"invalid seed does not call reader");
        const auto graph=title_postfx_graph_inputs(consumer);
        check(graph.target==DrawPacket::AttachmentTarget{32,0,64} && graph.sources[0]==
            DrawPacket::PostfxResolve{{32,0,64},4,0x100040} && !graph.sources[1],"CPU graph preserves output, resolved source target and raw control");
        for(uint32_t control:{0u,4u,0x100140u,0x100240u,0xffffffffu}) {
            auto wrong_control=consumer;wrong_control.sources[0]->resolve.words[F::control]=control;
            rejects([&]{title_postfx_graph_inputs(wrong_control);},"color graph rejects unknown, mismatched or clear-bearing control");
        }
        auto depth_graph=consumer;
        depth_graph.fetch[0][1]=(depth_graph.fetch[0][1]&~63u)|22u;
        depth_graph.fetch[0][3]=(depth_graph.fetch[0][3]&~(4095u<<1))|(2888u<<1);
        depth_graph.sources[0]->resolve.words[F::control]=4;
        check(title_postfx_graph_inputs(depth_graph).sources[0]->control==4,"depth graph preserves raw no-clear control");
        for(uint32_t control:{0u,0x100040u,0x104u,0x204u}) {
            depth_graph.sources[0]->resolve.words[F::control]=control;
            rejects([&]{title_postfx_graph_inputs(depth_graph);},"depth graph rejects mismatched or clear-bearing control");
        }
        auto wrong_graph=consumer;wrong_graph.texture_mask=0;
        rejects([&]{title_postfx_graph_inputs(wrong_graph);},"resolve on unused CPU texture slot rejected");
        wrong_graph=consumer;wrong_graph.raster[7]=0;
        rejects([&]{title_postfx_graph_inputs(wrong_graph);},"missing CPU output target rejected");
        history.record_postfx(consumer);auto next=resolve;next.operation.call=next.operation.order=6;history.record_resolve(next);
        auto later=consumer;later.operation.call=later.operation.order=7;history.prepare(later);
        check(title_postfx_source_draws(later)==std::array<uint64_t,2>{5,0} && title_postfx_source_draws(consumer)[0]==3,
            "same address overwrite selects new version without changing prior snapshot");
        rejects([&]{history.record_resolve(resolve);},"old resolve cannot replace newer version");
        auto future=later;future.operation.order=6;rejects([&]{title_postfx_source_draws(future);},"future resolve cannot feed consumer");
        auto wrong=later;wrong.fetch[0][1]^=64;rejects([&]{history.prepare(wrong);},"resolve endian mismatch cannot bind native source");
        auto foreign=later;++foreign.operation.frame.device;history.prepare(foreign);
        check(!foreign.sources[0],"foreign device does not inherit resolve history");
        auto previous=later;++previous.operation.frame.present_count;history.prepare(previous);
        check(previous.sources[0] && title_postfx_source_draws(previous)[0]==0,"previous-frame source is explicitly outside same-frame graph");
        check(!title_postfx_graph_inputs(previous).sources[0],"previous CPU interval is excluded from current graph resolves");
        auto overlap=next;overlap.operation.call=overlap.operation.order=8;overlap.words[F::destination]=0xff000;
        overlap.words[F::pitch]=0x400020;overlap.bounds={0,0,32,64};history.record_resolve(overlap);
        history.prepare(later);check(!later.sources[0] && title_postfx_source_draws(consumer)[0]==3,
            "overlapping destination write invalidates future lookup while preserving an earlier immutable read");
        DrawPacket packet;packet.abi=DrawPacket::Abi::postfx_downsample_v1;packet.draw_id=7;packet.textures.resize(1);packet.postfx_source_draws=std::array<uint64_t,2>{5,0};
        check(title_postfx_source_key(packet,0,5)==5,"CPU key supplies qualified native source");
        rejects([&]{title_postfx_source_key(packet,0,3);},"native graph cannot choose a different source");
        rejects([&]{title_postfx_source_key(packet,1,5);},"absent texture slot cannot bind source");
        packet.postfx_source_draws.reset();check(title_postfx_source_key(packet,0,3)==3,"legacy source provenance remains explicit");
        auto exposure=previous;exposure.operation.call=20;exposure.operation.order=12;exposure.texture_mask=3;
        exposure.sources[1]=previous.sources[0];exposure.sources[0].reset();
        const auto owned=title_exposure_history(exposure);
        check(owned.output==DrawPacket::PostfxOperationIdentity{0x40005000,42,20,12} &&
              owned.input==DrawPacket::PostfxOperationIdentity{0x40005000,41,5,5},"CPU exposure preserves previous frame producer identity");
        for(unsigned change=0;change<8;++change) {
            auto bad=exposure;auto& op=*bad.sources[1]->postfx_producer;
            switch(change) {
            case 0:++op.frame.device;break;case 1:++op.frame.present_count;break;
            case 2:++op.order;break;case 3:op.call=0;break;case 4:op.call=20;break;
            case 5:op.segment=1;break;case 6:op.entry=0;break;case 7:bad.operation.frame.present_count++;break;
            }
            rejects([&]{title_exposure_history(bad);},"invalid exposure source cannot borrow previous output");
        }
        exposure.sources[1].reset();check(!title_exposure_history(exposure).input,"unowned history remains an explicit diagnostic seed");
    }
    std::cout<<"CPU postfx cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
