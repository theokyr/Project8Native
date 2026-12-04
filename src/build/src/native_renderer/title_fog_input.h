#pragma once
#include "title_scene_inputs.h"

namespace thps::native_renderer {
// Link the CPU copy-state snapshot to its CPU fog consumer before the original
// indexed body runs. This describes the dependency, not GPU completion or full
// scene coverage. The texture is descriptor-only; guest depth is never uploaded.
inline TitleTextureLayout prepare_title_fog_input(const TitleSceneInputs& in) {
    if(!in.operation || !in.preceding_resolve)
        throw Error(ErrorCode::invalid_input,"CPU fog resolve dependency unavailable");
    const auto& draw=*in.operation;const auto& resolve=*in.preceding_resolve;
    const auto& producer=resolve.operation;
    if(!in.frame.device || draw.frame!=in.frame || producer.frame!=in.frame ||
       draw.entry!=0x823B4710 || producer.entry!=0x823BC4B8 ||
       !producer.call || producer.call>=draw.call || !producer.order ||
       producer.order>=4096 || producer.order+1!=draw.order || producer.segment || draw.segment)
        throw Error(ErrorCode::invalid_input,"CPU fog resolve interval/order mismatch");
    std::array<uint32_t,6> fetch{};std::copy_n(in.fetch_words.begin(),6,fetch.begin());
    auto layout=decode_title_texture(fetch);const auto& texture=layout.texture;
    using R=TitleRasterState;using F=TitleResolveInputs;
    const auto& viewport=in.viewport.viewport;const auto& words=resolve.words;
    if(texture.format!=TexturePacket::Format::r32_float || !layout.tiled || layout.endian!=2 ||
       texture.min_filter!=TexturePacket::Filter::linear || texture.mag_filter!=TexturePacket::Filter::linear ||
       texture.address_u!=TexturePacket::Address::clamp || texture.address_v!=TexturePacket::Address::clamp ||
       texture.width!=viewport[2] || texture.height!=viewport[3] || viewport[0]!=0 || viewport[1]!=0 ||
       (in.raster.get(R::depth_target)&~2047u) || ((in.raster.get(R::surface)>>16)&3)!=1)
        throw Error(ErrorCode::unsupported,"CPU fog depth/sampler/viewport contract");
    if(words[F::surface]!=in.raster.get(R::surface) || words[F::depth]!=in.raster.get(R::depth_target) ||
       words[F::control]!=4 || words[F::destination]!=layout.address || words[F::destination_info]!=770 ||
       words[F::pitch]!=((texture.height<<16)|(layout.pitch_blocks*layout.block_width)) ||
       words[F::window]!=0 || words[F::scissor_tl]!=0 || words[F::scissor_br]!=((texture.height<<16)|texture.width) ||
       resolve.bounds!=std::array<int32_t,4>{0,0,int32_t(texture.width),int32_t(texture.height)})
        throw Error(ErrorCode::unsupported,"CPU fog resolve source/rectangle/sample contract");
    return layout;
}
}
