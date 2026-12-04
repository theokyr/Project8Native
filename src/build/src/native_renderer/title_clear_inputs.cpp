#include "title_clear_inputs.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace thps::native_renderer {
TitleClearInputs copy_title_clear_inputs(TitleFrameIdentity frame,const TitleClearInput& input,
    const TitleRasterState& state,ReadUiBytes read,void* context) {
    if(!read || frame!=copy_title_frame_identity(frame.device,read,context) ||
       !input.flags || (input.flags&~63u) || input.target< -1 || input.target>3 ||
       (input.target>=0 && !(input.flags&(1u<<input.target))) ||
       (input.target<0 && (input.flags&15)))
        throw Error(ErrorCode::unsupported,"CPU clear frame/flags/target");
    const auto word=[&](uint64_t address) {
        std::array<uint8_t,4> b{};
        if(address>UINT32_MAX-3 || !read(context,uint32_t(address),b.data(),4))
            throw Error(ErrorCode::invalid_input,"CPU clear source word unavailable");
        return uint32_t(b[0])<<24|uint32_t(b[1])<<16|uint32_t(b[2])<<8|b[3];
    };
    uint8_t query=0,flags=0;
    if(!read(context,frame.device+11915,&query,1) || !read(context,frame.device+10808,&flags,1) || query || (flags&2))
        throw Error(ErrorCode::unsupported,"CPU clear conditional/query route");
    TitleClearInputs out;out.operation.frame=frame;out.input=input;
    auto projected=state;
    using R=TitleRasterState;
    // Temporary direct writes in 823BC3D8 and 823BAC18..823BAC88.
    projected.set(R::index_offset,0);projected.set(R::min_index,0);projected.set(R::max_index,65535);
    projected.set(R::clip_control,0x10000);projected.set(R::raster_control,0x10000);projected.set(R::vte_control,0x300);
    projected.set(R::depth_control,((input.flags&16)?0x76u:0)|((input.flags&32)?0x8701u:0));
    if(input.flags&32)projected.set(R::stencil_reference,0xff0000|(input.stencil&255));
    projected.set(R::mode_control,input.target<0?5:4);
    if(input.target>=0) {
        const auto target=word(uint64_t(frame.device)+12168+uint32_t(input.target)*4);
        if(!target)throw Error(ErrorCode::invalid_input,"CPU clear color target unavailable");
        projected.set(R::color_target,word(uint64_t(target)+28));
        projected.set(R::color_mask,65535);projected.set(R::color_control,0);projected.set(R::blend_control,0x10001);
    }
    for(size_t i=0;i<out.words.size();++i)out.words[i]=projected.get(out.fields[i]);
    // Built-in immutable source, copied by the owner from 8201E6E0 (+40 VS).
    // Addresses and sizes are source facts; source words remain owner material.
    for(size_t i=0;i<out.vertex_code.size();++i)out.vertex_code[i]=word(0x8201e708ull+i*4);
    for(size_t i=0;i<out.pixel_code.size();++i)out.pixel_code[i]=word(0x8201e6e0ull+i*4);
    out.viewport=derive_title_viewport(projected,TitleViewportPolicy{},std::nullopt);
    if(frame!=copy_title_frame_identity(frame.device,read,context))
        throw Error(ErrorCode::invalid_input,"CPU clear frame changed during snapshot");
    return out;
}
void verify_title_clear_inputs(const TitleClearInputs& cpu,std::span<const uint8_t> vertices,
    std::span<const uint32_t> words,std::span<const uint32_t> vs,std::span<const uint32_t> ps,
    std::span<const float> viewport,std::array<uint32_t,2> scissor_offset,std::array<uint32_t,2> scissor_extent) {
    if(!cpu.operation.call || !cpu.operation.order || cpu.operation.entry!=0x823BA7D8 || !cpu.operation.frame.device)
        throw Error(ErrorCode::invalid_input,"CPU clear operation unavailable");
    const auto expected=cpu.input.vertex_bytes();
    if(!std::equal(expected.begin(),expected.end(),vertices.begin(),vertices.end()))
        throw Error(ErrorCode::invalid_input,"CPU clear geometry differs");
    if(words.size()!=cpu.oracle_fields.size())throw Error(ErrorCode::invalid_input,"CPU clear raster oracle size");
    for(size_t i=0;i<words.size();++i)if(words[i]!=cpu.words[cpu.oracle_fields[i]])
        throw Error(ErrorCode::invalid_input,("CPU clear raster differs field="+std::to_string(cpu.oracle_fields[i])+
            " cpu="+std::to_string(cpu.words[cpu.oracle_fields[i]])+" gpu="+std::to_string(words[i])).c_str());
    if(!std::equal(cpu.vertex_code.begin(),cpu.vertex_code.end(),vs.begin(),vs.end()) ||
       !std::equal(cpu.active_pixel_code().begin(),cpu.active_pixel_code().end(),ps.begin(),ps.end()))
        throw Error(ErrorCode::invalid_input,"CPU clear shader source differs");
    if(viewport.size()!=6 || scissor_offset!=cpu.viewport.scissor_offset || scissor_extent!=cpu.viewport.scissor_extent)
        throw Error(ErrorCode::invalid_input,"CPU clear viewport/scissor shape differs");
    for(size_t i=0;i<6;++i)if(std::bit_cast<uint32_t>(viewport[i])!=std::bit_cast<uint32_t>(cpu.viewport.viewport[i]))
        throw Error(ErrorCode::invalid_input,"CPU clear viewport differs");
}
void bind_title_clear_initialization(DrawPacket& packet,const TitleClearInputs& clear,TitleFrameIdentity frame,
    uint32_t surface,uint32_t color,uint32_t depth,std::span<const TitleSceneNoOp> no_ops) {
    const auto& in=clear.input;const auto& w=clear.words;
    const DrawPacket::AttachmentTarget target{surface,color,depth};
    if(packet.attachment_target && packet.attachment_target!=target)
        throw Error(ErrorCode::invalid_input,"CPU clear differs from packet target identity");

    uint64_t last=clear.operation.order,last_call=clear.operation.call;
    for(const auto& skipped:no_ops) {
        const auto& op=skipped.operation;
        if(last==UINT64_MAX || op.order!=last+1 || op.frame!=frame || op.call<=last_call ||
           op.entry!=0x823B4710 || !qualified_title_scene_no_op(skipped.reason))
            throw Error(ErrorCode::invalid_input,"CPU clear intervening operation is not a qualified no-op");
        last=op.order;last_call=op.call;
    }
    if(frame!=clear.operation.frame || !clear.operation.call || !clear.operation.order ||
       last==UINT64_MAX || packet.draw_id!=last+1 || surface!=w[TitleClearInputs::surface] || depth!=w[TitleClearInputs::depth] ||
       (in.target>=0 && color!=w[TitleClearInputs::color]) || !packet.initial_clear ||
       !packet.initial_color.empty() || !packet.initial_depth.empty())
        throw Error(ErrorCode::invalid_input,"CPU clear initialization identity/target");
    // Qualify complete overwrite at exact endpoints before replacing initial
    // attachments. Partial rectangles and arbitrary quantization remain draws.
    if(in.bounds!=std::array<int32_t,4>{0,0,int32_t(packet.width),int32_t(packet.height)} ||
       in.bias!=.5f || (w[TitleClearInputs::vertex]&1) || w[TitleClearInputs::window] ||
       clear.viewport.scissor_offset!=std::array<uint32_t,2>{0,0} ||
       clear.viewport.scissor_extent!=std::array<uint32_t,2>{packet.width,packet.height} ||
       packet.samples!=(1u<<((surface>>16)&3)) || (in.flags&48)!=48 || (in.depth!=0 && in.depth!=1))
        throw Error(ErrorCode::unsupported,"CPU clear initialization is not a full endpoint overwrite");
    if(in.target<0) {
        // Alpha-tested shadow draws need a pixel shader, but their zero
        // color-write mask leaves the color attachment untouched. Presence of
        // a pixel stage does not make a depth-only clear own color contents.
        if(packet.color_write_mask)
            throw Error(ErrorCode::unsupported,"CPU depth clear initialization has a color consumer");
    } else {
        if(color&0xffff0000u)throw Error(ErrorCode::unsupported,"CPU clear initialization color format");
        for(auto value:in.color)if(value!=0 && value!=1)
            throw Error(ErrorCode::unsupported,"CPU clear initialization color quantization");
        for(size_t c=0;c<4;++c)packet.initial_clear->color[c]=uint8_t(in.color[c]*255);
    }
    // Scene adapters emit normalized Z into a [0,1] native viewport. Keep
    // the logical endpoint here; oracle float24 packing is checked separately.
    if(packet.viewport[4]!=0 || packet.viewport[5]!=1)
        throw Error(ErrorCode::unsupported,"CPU clear native depth convention");
    packet.initial_clear->depth=in.depth;
    packet.initial_clear->stencil=uint8_t(in.stencil);
    packet.attachment_target=target;packet.initial_clear_order=clear.operation.order;
}
}
