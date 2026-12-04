#pragma once
#include "title_clear_scope.h"
#include "title_operation_stream.h"
#include "title_viewport.h"
#include "title_scene_outcome.h"

namespace thps::native_renderer {
// CPU values at the clear allocator boundary, projected through the temporary
// state written by 823BA7D8/823BC3D8. No command-buffer parsing or SDK objects.
struct TitleClearInputs {
    TitleOperationIdentity operation;
    TitleClearInput input;
    enum Field {surface,color,depth,window,scissor_tl,scissor_br,color_mask,
        depth_control,blend,color_control,clip,raster,vte,vertex,mode,
        index_offset,min_index,max_index,stencil,screen_tl,screen_br,count};
    static constexpr std::array<TitleRasterState::Field,count> fields={
        TitleRasterState::surface,TitleRasterState::color_target,TitleRasterState::depth_target,
        TitleRasterState::window_offset,TitleRasterState::scissor_tl,TitleRasterState::scissor_br,
        TitleRasterState::color_mask,TitleRasterState::depth_control,TitleRasterState::blend_control,
        TitleRasterState::color_control,TitleRasterState::clip_control,TitleRasterState::raster_control,
        TitleRasterState::vte_control,TitleRasterState::vertex_control,TitleRasterState::mode_control,
        TitleRasterState::index_offset,TitleRasterState::min_index,TitleRasterState::max_index,
        TitleRasterState::stencil_reference,TitleRasterState::screen_tl,TitleRasterState::screen_br};
    // Raw scissor registers are owned above; the SDK exposes their derived
    // rectangle separately, so only these raw fields have a scalar oracle.
    static constexpr std::array<Field,17> oracle_fields={surface,color,depth,window,color_mask,
        depth_control,blend,color_control,clip,raster,vte,vertex,mode,index_offset,min_index,max_index,stencil};
    std::array<uint32_t,count> words{};
    std::array<uint32_t,27> vertex_code{};
    std::array<uint32_t,9> pixel_code{};
    // The owner loads this PS even for mode 5, which consumes no pixel shader.
    std::span<const uint32_t> active_pixel_code() const {
        return input.target<0?std::span<const uint32_t>{}:pixel_code;
    }
    TitleViewportState viewport;
};
TitleClearInputs copy_title_clear_inputs(TitleFrameIdentity,const TitleClearInput&,
    const TitleRasterState&,ReadUiBytes,void*);
void verify_title_clear_inputs(const TitleClearInputs&,std::span<const uint8_t>,
    std::span<const uint32_t>,std::span<const uint32_t>,std::span<const uint32_t>,
    std::span<const float>,std::array<uint32_t,2>,std::array<uint32_t,2>);
// Every intervening ordinal must have a joined, explicitly qualified no-op.
// Depth-only initialization preserves the native pass's unused color value.
void bind_title_clear_initialization(DrawPacket&,const TitleClearInputs&,TitleFrameIdentity,
    uint32_t surface,uint32_t color,uint32_t depth,std::span<const TitleSceneNoOp> no_ops={});
}
