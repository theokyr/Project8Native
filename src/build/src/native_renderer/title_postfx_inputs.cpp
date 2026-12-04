#include <cstdio>
#include <atomic>
#include "title_postfx_inputs.h"
#include "title_shader_source.h"
#include "title_shader_resources.h"
#include "title_texture.h"
#include <bit>

namespace thps::native_renderer {
namespace {
uint64_t source_fingerprint(std::span<const uint32_t> words) {
    uint64_t hash=1469598103934665603ull;
    for(auto word:words)for(unsigned byte=0;byte<4;++byte){hash=(hash^uint8_t(word))*1099511628211ull;word>>=8;}
    return hash;
}
}
TitlePostfxInputs copy_title_postfx_inputs(TitleFrameIdentity frame,std::array<uint8_t,72> vertices,
    const TitleShaderConstants& constants,const TitleRasterState& raster,
    ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context,bool identity_program) {
    if(frame!=copy_title_frame_identity(frame.device,virtual_read,context) || !physical_read)
        throw Error(ErrorCode::invalid_input,"CPU postfx frame/reader unavailable");
    const auto word=[&](uint64_t address) {
        std::array<uint8_t,4> b{};
        if(address>UINT32_MAX-3 || !virtual_read(context,uint32_t(address),b.data(),4))
            throw Error(ErrorCode::invalid_input,"CPU postfx metadata unavailable");
        return uint32_t(b[0])<<24|uint32_t(b[1])<<16|uint32_t(b[2])<<8|b[3];
    };
    TitlePostfxInputs out;out.operation.frame=frame;out.vertices=vertices;
    for(size_t i=0;i<out.pixel.size();++i)out.pixel[i]=constants.pixel(out.constants[i]);
    for(size_t i=0;i<out.raster.size();++i)out.raster[i]=raster.get(out.fields[i]);
    out.viewport=derive_title_viewport(raster,TitleViewportPolicy{},std::nullopt).viewport;
    const uint32_t vs=word(uint64_t(frame.device)+12420),ps=word(uint64_t(frame.device)+12416);
    if(!vs || !ps)throw Error(ErrorCode::unsupported,"CPU postfx requires both shaders");
    const auto size=[&](uint64_t object,uint32_t common,uint32_t table) {
        const auto offset=word(object+table);
        if(offset>65536 || (offset&3))throw Error(ErrorCode::invalid_input,"CPU postfx shader metadata bounds");
        const auto bytes=word(object+common+offset+4);
        if(!bytes || bytes>65536 || (bytes&3))throw Error(ErrorCode::invalid_input,"CPU postfx shader size bounds");
        return bytes/4;
    };
    out.vertex_code=copy_title_vertex_shader_variant(vs,0,size(vs,872,896),virtual_read,physical_read,context);
    out.pixel_code=copy_title_pixel_shader_source(ps,size(ps,40,64),virtual_read,physical_read,context);
    // C2E9 is the only admitted post-FX program that consumes c52. Reading it
    // for every program changes the title's constant-owner path before the
    // selected capture interval, so bind this extra vector to the exact full
    // source fingerprint instead.
    if(source_fingerprint(out.pixel_code)==0xC8D7FEE7518BCA91ull)
        out.pixel[0]=constants.pixel(52); // C2E9 consumes c52 and does not consume c0.
    const auto vertex=analyze_title_shader_resources(out.vertex_code),pixel=analyze_title_shader_resources(out.pixel_code);
    if((!identity_program && vertex.vertices!=std::vector<TitleVertexResource>{{95,6}}) || vertex.texture_mask || !pixel.vertices.empty() ||
       (pixel.texture_mask!=1 && pixel.texture_mask!=3))
        throw Error(ErrorCode::unsupported,"CPU postfx shader resource route");
    out.texture_mask=pixel.texture_mask;
    for(size_t stage=0;stage<out.fetch.size();++stage)if(out.texture_mask&(1u<<stage))
        for(size_t i=0;i<6;++i)out.fetch[stage][i]=word(uint64_t(frame.device)+1024+stage*24+i*4);
    if(frame!=copy_title_frame_identity(frame.device,virtual_read,context) ||
       vs!=word(uint64_t(frame.device)+12420) || ps!=word(uint64_t(frame.device)+12416))
        throw Error(ErrorCode::invalid_input,"CPU postfx identity changed during snapshot");
    return out;
}
void verify_title_postfx_inputs(const TitlePostfxInputs& cpu,const TitlePostfxInputs& oracle) {
    if(!cpu.operation.call || !cpu.operation.order || !cpu.operation.frame.device ||
       cpu.vertex_code.empty() || cpu.pixel_code.empty() || (cpu.texture_mask!=1 && cpu.texture_mask!=3))
        throw Error(ErrorCode::invalid_input,"CPU postfx owned input incomplete");
    if(cpu.operation!=oracle.operation)throw Error(ErrorCode::invalid_input,"CPU postfx operation differs");
    if(cpu.vertices!=oracle.vertices)throw Error(ErrorCode::invalid_input,"CPU postfx geometry differs");
    for(size_t i=0;i<cpu.pixel.size();++i)if(cpu.pixel[i]!=oracle.pixel[i])
        throw Error(ErrorCode::invalid_input,("CPU postfx constant differs index="+std::to_string(cpu.constants[i])).c_str());
    for(size_t i=0;i<cpu.raster.size();++i)if(cpu.raster[i]!=oracle.raster[i])
        throw Error(ErrorCode::invalid_input,("CPU postfx raster differs index="+std::to_string(i)).c_str());
    for(size_t i=0;i<cpu.viewport.size();++i)if(std::bit_cast<uint32_t>(cpu.viewport[i])!=std::bit_cast<uint32_t>(oracle.viewport[i]))
        throw Error(ErrorCode::invalid_input,"CPU postfx viewport differs");
    if(cpu.texture_mask!=oracle.texture_mask || cpu.fetch!=oracle.fetch)
        throw Error(ErrorCode::invalid_input,"CPU postfx texture descriptors differ");
    if(cpu.vertex_code!=oracle.vertex_code || cpu.pixel_code!=oracle.pixel_code)
        throw Error(ErrorCode::invalid_input,"CPU postfx shader source differs");
}
void TitlePostfxResolveHistory::record_postfx(const TitlePostfxInputs& in) {
    const auto& op=in.operation;
    if(!op.frame.device || !op.call || !op.order || op.entry!=0x823B3DF8 || op.segment)
        throw Error(ErrorCode::invalid_input,"CPU postfx source producer identity");
    last_postfx_=Write{op,{in.raster[7],in.raster[5],in.raster[6]}};
}
void TitlePostfxResolveHistory::record_resolve(const TitleResolveInputs& in) {
    using F=TitleResolveInputs;const auto& op=in.operation;const auto& w=in.words;
    if(!op.frame.device || !op.call || !op.order || op.entry!=0x823BC4B8 || op.segment ||
       op.call<=last_resolve_call_ || !w[F::destination] || w[F::destination]>=0x20000000 || (w[F::destination]&4095))
        throw Error(ErrorCode::invalid_input,"CPU postfx resolve source identity");
    TitlePostfxInputs::Source source{in,{}};
    if(last_postfx_ && last_postfx_->operation.frame==op.frame &&
       last_postfx_->operation.call<op.call && last_postfx_->operation.order+1==op.order &&
       last_postfx_->target==std::array<uint32_t,3>{w[F::surface],w[F::color],w[F::depth]} &&
       (w[F::control]&7)==0)source.postfx_producer=last_postfx_->operation;
    auto found=resolves_.find(w[F::destination]);
    if(found!=resolves_.end() && found->second.resolve.operation.call>=op.call)
        throw Error(ErrorCode::invalid_input,"CPU postfx resolve version order");
    if(found==resolves_.end() && resolves_.size()>=512)
        throw Error(ErrorCode::backpressure,"CPU postfx resolve history budget");
    // Conservatively invalidate overlapping mip-zero destination storage.
    // These qualified RGBA8/D24 routes use four bytes per tiled texel; padding
    // participates in aliasing even when the consumer samples a smaller view.
    const auto end=[](const TitleResolveInputs& resolve) {
        const auto pitch=resolve.words[F::pitch];const uint32_t width=pitch&0x3fffu,height=pitch>>16;
        const uint64_t limit=uint64_t(resolve.words[F::destination])+uint64_t(width)*((height+31u)&~31u)*4;
        if(!width || !height || height>16384 || limit>0x20000000 ||
           ((resolve.words[F::destination_info]>>7)&63)!=6)
            throw Error(ErrorCode::unsupported,"CPU postfx resolve storage extent/format");
        return limit;
    };
    const auto limit=end(in);
    for(auto it=resolves_.begin();it!=resolves_.end();) {
        if(it->first!=w[F::destination] && it->first<limit && w[F::destination]<end(it->second.resolve))
            it=resolves_.erase(it);
        else ++it;
    }
    resolves_.insert_or_assign(w[F::destination],std::move(source));last_resolve_call_=op.call;
}
void TitlePostfxResolveHistory::prepare(TitlePostfxInputs& in) const {
    using F=TitleResolveInputs;
    for(size_t slot=0;slot<in.sources.size();++slot) {
        in.sources[slot].reset();if(!(in.texture_mask&(1u<<slot)))continue;
        const auto layout=decode_title_texture(in.fetch[slot]);
        const auto found=resolves_.find(layout.address);if(found==resolves_.end())continue;
        const auto& source=found->second;const auto& op=source.resolve.operation;
        if(op.frame.device!=in.operation.frame.device || op.frame.present_count>in.operation.frame.present_count ||
           in.operation.frame.present_count-op.frame.present_count>1)continue;
        const auto& w=source.resolve.words;const auto& b=source.resolve.bounds;const auto& t=layout.texture;
        if(!layout.tiled || layout.offset_x || layout.offset_y || layout.block_width!=1 ||
           (t.format!=TexturePacket::Format::rgba8 && t.format!=TexturePacket::Format::r32_float) ||
           w[F::control]!=(t.format==TexturePacket::Format::r32_float?4u:0x100040u) ||
           w[F::destination_info]!=(t.format==TexturePacket::Format::r32_float?0x302u:(layout.endian|0x300u|uint32_t(layout.bgra)<<24)) ||
           w[F::pitch]!=((t.height<<16)|(layout.pitch_blocks*layout.block_width)) ||
           b[0]!=0 || b[1]!=0 || b[2]<int32_t(t.width) || b[3]<int32_t(t.height) ||
           w[F::window] || w[F::scissor_tl])
            throw Error(ErrorCode::unsupported,"CPU postfx resolve descriptor/coverage contract");
        in.sources[slot]=source;
    }
}
TitlePostfxTexture prepare_title_postfx_texture(const TitlePostfxInputs& in,uint32_t slot,
    bool diagnostic_exposure_seed,ReadUiBytes read,void* context) {
    if(slot>=2 || !(in.texture_mask&(1u<<slot)))
        throw Error(ErrorCode::invalid_input,"CPU postfx sampler slot");
    title_postfx_source_draws(in);
    auto texture=decode_title_texture(in.fetch[slot]).texture;
    if(in.sources[slot] && in.sources[slot]->resolve.operation.frame==in.operation.frame)
        return {std::move(texture),true};
    if(!diagnostic_exposure_seed || slot!=1 || texture.width!=1 || texture.height!=1 ||
       texture.format!=TexturePacket::Format::rgba8)
        throw Error(ErrorCode::invalid_input,"CPU postfx sampler has no native resolve");
    title_exposure_history(in);
    return {copy_title_texture(in.fetch[slot],read,context),false};
}
DrawPacket::PostfxGraph title_postfx_graph_inputs(const TitlePostfxInputs& in) {
    title_postfx_source_draws(in); // Validate CPU producer/consumer order first.
    using F=TitleResolveInputs;
    DrawPacket::PostfxGraph result{{in.raster[7],in.raster[5],in.raster[6]},{}};
    if(!result.target.surface)throw Error(ErrorCode::invalid_input,"CPU postfx graph output target");
    for(size_t i=0;i<2;++i)if(in.sources[i] && in.sources[i]->resolve.operation.frame==in.operation.frame) {
        const auto& resolve=in.sources[i]->resolve;const auto& w=resolve.words;
        if(!(in.texture_mask&(1u<<i)) || !w[F::surface] || !resolve.operation.order)
            throw Error(ErrorCode::invalid_input,"CPU postfx graph source target");
        const auto format=decode_title_texture(in.fetch[i]).texture.format;
        if((format!=TexturePacket::Format::rgba8 && format!=TexturePacket::Format::r32_float) ||
           w[F::control]!=(format==TexturePacket::Format::r32_float?4u:0x100040u))
            throw Error(ErrorCode::unsupported,"CPU postfx graph resolve control/format");
        result.sources[i]=DrawPacket::PostfxResolve{{w[F::surface],w[F::color],w[F::depth]},
            resolve.operation.order,w[F::control]};
    }
    return result;
}
DrawPacket::ExposureHistory title_exposure_history(const TitlePostfxInputs& in) {
    const auto& o=in.operation;
    if(!o.frame.device || !o.call || !o.order || o.entry!=0x823B3DF8 || o.segment || in.texture_mask!=3)
        throw Error(ErrorCode::invalid_input,"CPU exposure history output identity");
    const auto identity=[](const TitleOperationIdentity& op) {
        return DrawPacket::PostfxOperationIdentity{op.frame.device,op.frame.present_count,op.call,op.order};
    };
    DrawPacket::ExposureHistory result{identity(o),{},true};
    {
        // Diagnostic: where the exposure pass's two sources live in guest memory (the emulated build's resolves land there).
        static std::atomic<uint32_t> logged{0};
        if(logged.fetch_add(1,std::memory_order_relaxed)<4) {
            const auto a=decode_title_texture(in.fetch[0]),b=decode_title_texture(in.fetch[1]);
            std::fprintf(stderr,"native exposure sources: downsample %ux%u at %08X (%llu bytes, tiled %d), history %ux%u at %08X (%llu bytes, tiled %d)\n",
                         a.texture.width,a.texture.height,a.address,(unsigned long long)a.source_bytes,int(a.tiled),
                         b.texture.width,b.texture.height,b.address,(unsigned long long)b.source_bytes,int(b.tiled));
        }
    }
    if(in.sources[1] && in.sources[1]->postfx_producer) {
        const auto& s=*in.sources[1];const auto& producer=*s.postfx_producer;const auto& resolve=s.resolve.operation;
        if(producer.frame!=resolve.frame || producer.frame.device!=o.frame.device || producer.entry!=0x823B3DF8 ||
           !producer.call || !producer.order || producer.segment || producer.call>=resolve.call ||
           producer.order+1!=resolve.order || resolve.call>=o.call ||
           producer.frame.present_count>=o.frame.present_count || o.frame.present_count-producer.frame.present_count!=1)
            throw Error(ErrorCode::invalid_input,"CPU exposure history producer identity");
        result.input=identity(producer);
    }
    return result;
}
TexturePacket prepare_title_exposure_bootstrap(const TitlePostfxInputs& in) {
    title_exposure_history(in);
    auto texture=decode_title_texture(in.fetch[1]).texture;
    if(texture.width!=1 || texture.height!=1 || texture.format!=TexturePacket::Format::rgba8)
        throw Error(ErrorCode::unsupported,"Native exposure bootstrap descriptor");
    texture.rgba.assign(4,0);return texture;
}
std::array<uint64_t,2> title_postfx_source_draws(const TitlePostfxInputs& in) {
    const auto& consumer=in.operation;
    if(!consumer.call || !consumer.order || consumer.entry!=0x823B3DF8 || consumer.segment)
        throw Error(ErrorCode::invalid_input,"CPU postfx source consumer identity");
    std::array<uint64_t,2> result{};
    for(size_t slot=0;slot<result.size();++slot)if(in.sources[slot]) {
        const auto& source=*in.sources[slot];const auto& resolve=source.resolve.operation;
        if(resolve.call>=consumer.call || resolve.frame.device!=consumer.frame.device ||
           resolve.frame.present_count>consumer.frame.present_count ||
           (resolve.frame==consumer.frame && resolve.order>=consumer.order))
            throw Error(ErrorCode::invalid_input,"CPU postfx source dependency order");
        if(source.postfx_producer && resolve.frame==consumer.frame) {
            const auto& producer=*source.postfx_producer;
            if(producer.frame!=resolve.frame || producer.order+1!=resolve.order || producer.call>=resolve.call)
                throw Error(ErrorCode::invalid_input,"CPU postfx source producer/resolve identity");
            result[slot]=producer.order;
        }
    }
    return result;
}

}
