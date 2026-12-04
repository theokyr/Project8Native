#pragma once
#include "renderer.h"
#include <vector>
namespace thps::native_renderer {
struct TitlePostfxNode {
    std::array<uint64_t,2> sources{};
    uint64_t target_load=0;
    std::vector<PostfxTargetCopy> target_overlays;
};
// Map a written rectangle through RGBA8 EDRAM tiles. Both targets use one layout (1X 80x16,
// 2X 80x8, 4X 40x8 tiles); a tile shared across two layouts refuses, and disjoint ranges never
// alias. Only written pixels are copied; target allocation padding is never a source of contents.
std::vector<PostfxTargetCopy> map_postfx_color_alias(uint64_t producer,
    DrawPacket::AttachmentTarget source,uint32_t source_width,uint32_t source_height,
    std::array<uint32_t,4> written,DrawPacket::AttachmentTarget destination,
    uint32_t destination_width,uint32_t destination_height);
// Compile immutable CPU resolve versions and mutable target loads. Resolved
// alias copies require separately proven sample-invariant producer writes.
// phase_proven: the caller proved the live phase-order invariant (scene draws
// precede the postfx chain, UI follows it, validated by
// validate_live_title_phase_order), so an ordinal inside the chain that no
// packet draws is not a guest draw — the offline default keeps the strict
// every-ordinal-accounted walk.
std::vector<TitlePostfxNode> compile_title_postfx_graph(std::span<const DrawPacket>,const DrawPacket& scene_last,
    bool phase_proven=false);
}
