#pragma once
#include "draw_packet.h"
#include "title_scene_indices.h"
#include "title_scene_positions.h"
#include "title_scene_attributes.h"
#include "title_scene_vertex_feed.h"

namespace thps::native_renderer {
// A translated vertex program reads the guest register image directly, so this
// capture carries no hand-authored vertex layout: the feed owns every lane and
// the program owns the transform, including the clip position. The CPU
// therefore has nothing to clip against and the packet carries no clip
// position, which is what `vertex_register_image` states.
//
// The fixed-function state is translated from the guest's own registers rather
// than matched against one validated family, because a translated pair has no
// validated family to match. A state the packet cannot express is refused with
// the words that produced it rather than approximated.
struct SceneVertexImageCapture {
    std::shared_ptr<const TitleSceneIndices> native_indices;
    // Unused here: the shared scene-packet preamble fills these on every
    // capture, and the register image replaces both of them.
    std::shared_ptr<const TitleScenePositions> native_positions;
    std::shared_ptr<const TitleSceneAttributes> native_attributes;
    std::shared_ptr<const TitleVertexFeed> native_feed;
    uint64_t frame=0,order=0,vertex_shader_hash=0,pixel_shader_hash=0;
    std::vector<uint8_t> indices,vertices;
    std::array<std::array<uint32_t,4>,256> vertex_constants{},pixel_constants{};
    // The program's fetch slots in ascending order, so the last two are the
    // native shadow cascades. The translated fragment binds the k-th of them at
    // binding 2k, and it was generated from the same list.
    std::vector<TexturePacket> assets;
    std::array<float,6> viewport{};
    std::array<float,3> ndc_scale{1.f,-1.f,1.f},ndc_offset{};
    std::array<int32_t,4> scissor{};
    uint32_t primitive=0,index_element_size=0,index_offset=0,vertex_fetch=0,vertex_endian=0;
    uint32_t color_mask=0,depth_control=0,color_control=0,mode_control=0,blend_control=0,alpha_reference_bits=0;
    uint32_t samples=2;
};
DrawPacket adapt_scene_vertex_image_capture(SceneVertexImageCapture,ShaderArtifact vertex,ShaderArtifact pixel);
}
