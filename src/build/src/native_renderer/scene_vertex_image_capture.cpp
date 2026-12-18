#include "scene_vertex_image_capture.h"
#include "scene_color_capture_adapter.h"
#include "title_scene_packet.h"  // elide_default_snapshots_setting
#include "renderer.h"
#include <cmath>
#include <cstring>
#include <sstream>

namespace thps::native_renderer {
namespace {
// RB_DEPTHCONTROL bits 4-6 are zfunc, given as xenos::CompareFunction. The
// packet expresses all eight (EQUAL: the turf-war tint, #26); none is
// mapped to a near neighbour.
DrawPacket::Compare depth_compare(uint32_t depth_control) {
    switch((depth_control>>4)&7u) {
    case 1:return DrawPacket::Compare::less;
    case 3:return DrawPacket::Compare::less_equal;
    case 4:return DrawPacket::Compare::greater;
    case 7:return DrawPacket::Compare::always;
    case 0:return DrawPacket::Compare::never;
    case 2:return DrawPacket::Compare::equal;
    case 5:return DrawPacket::Compare::not_equal;
    case 6:return DrawPacket::Compare::greater_equal;
    default:throw Error(ErrorCode::unsupported,"Scene vertex image depth function");
    }
}
// RB_COLORCONTROL bits 0-2 are the alpha function, in the same numbering.
DrawPacket::Compare alpha_compare(uint32_t color_control) {
    switch(color_control&7u) {
    case 1:return DrawPacket::Compare::less;
    case 3:return DrawPacket::Compare::less_equal;
    case 4:return DrawPacket::Compare::greater;
    case 7:return DrawPacket::Compare::always;
    default:throw Error(ErrorCode::unsupported,"Scene vertex image alpha function");
    }
}
// RB_BLENDCONTROL carries no enable bit: a Xenos draw blends unless both
// source factors are one and both destinations are zero, which is the identity.
DrawPacket::BlendFactor blend_factor(uint32_t value) {
    using F=DrawPacket::BlendFactor;
    switch(value){case 0:return F::zero;case 1:return F::one;case 4:return F::source_color;
    case 5:return F::inverse_source_color;case 6:return F::source_alpha;case 7:return F::inverse_source_alpha;
    case 8:return F::destination_color;case 9:return F::inverse_destination_color;
    case 10:return F::destination_alpha;case 11:return F::inverse_destination_alpha;case 16:return F::source_alpha_saturate;}
    throw Error(ErrorCode::unsupported,"Scene vertex image blend factor");
}
DrawPacket::BlendOperation blend_operation(uint32_t value) {
    using O=DrawPacket::BlendOperation;
    switch(value){case 0:return O::add;case 1:return O::subtract;case 2:return O::minimum;
    case 3:return O::maximum;case 4:return O::reverse_subtract;}
    throw Error(ErrorCode::unsupported,"Scene vertex image blend operation");
}
std::string state_words(const SceneVertexImageCapture& c) {
    std::ostringstream out;
    out<<std::hex<<"mode=0x"<<c.mode_control<<" depth=0x"<<c.depth_control
       <<" color=0x"<<c.color_control<<" blend=0x"<<c.blend_control
       <<" mask=0x"<<c.color_mask<<" alpha_ref=0x"<<c.alpha_reference_bits<<std::dec;
    return out.str();
}
}
DrawPacket adapt_scene_vertex_image_capture(SceneVertexImageCapture c,ShaderArtifact vertex,ShaderArtifact pixel) {
    if(!c.native_feed || !c.native_indices || !c.frame || !c.order || c.primitive!=6 ||
       c.index_element_size!=2 || c.index_offset || c.vertex_fetch!=95)
        throw Error(ErrorCode::invalid_input,"Scene vertex image source shape");
    if(vertex.source_hash!=c.vertex_shader_hash || pixel.source_hash!=c.pixel_shader_hash)
        throw Error(ErrorCode::invalid_input,"Scene vertex image shader identity");
    // The image is the feed's own bytes; a mismatch means the two halves of the
    // capture were not prepared from the same draw.
    if(!c.native_feed->stride || c.native_feed->stride%16 || !c.native_feed->registers ||
       c.vertices.size()!=size_t(c.native_feed->stride)*c.native_feed->vertices)
        throw Error(ErrorCode::invalid_input,"Scene vertex image differs from the CPU feed");
    // The list is the program's fetch slots in ascending order, so the native
    // shadow cascades are its tail: they are codec markers the backend swaps
    // for same-frame GPU cascades and never uploads as a shadow map. A program
    // that samples nothing, or only assets, has no tail and that is fine; what
    // is not fine is a cascade sitting in front of a real asset.
    bool cascades=false;
    uint32_t cascade_count=0;
    for(const auto& asset:c.assets) {
        const bool cascade=asset.format==TexturePacket::Format::d24fs8_bits && asset.rgba.size()==4;
        if(cascade) {
            cascades=true;
            if(++cascade_count>2)
                throw Error(ErrorCode::unsupported,"Scene vertex image shadow cascade count");
            continue;
        }
        if(cascades)
            throw Error(ErrorCode::unsupported,"Scene vertex image asset after a shadow cascade");
    }
    // The packet has no stencil field beyond an equality test against a cleared
    // plane, so a draw that enables stencil is refused rather than rendered
    // without it.
    if(c.depth_control&1u)
        throw Error(ErrorCode::unsupported,("Scene vertex image enables stencil: "+state_words(c)).c_str());
    if(c.samples!=1 && c.samples!=2)
        throw Error(ErrorCode::unsupported,"Scene vertex image sample count");
    if(c.viewport[0]!=0 || c.viewport[1]!=0 || c.viewport[2]<=0 || c.viewport[3]<=0 ||
       c.viewport[2]>4096 || c.viewport[3]>4096 || std::floor(c.viewport[2])!=c.viewport[2] ||
       std::floor(c.viewport[3])!=c.viewport[3])
        throw Error(ErrorCode::invalid_input,"Scene vertex image viewport");

    DrawPacket packet;
    packet.abi=DrawPacket::Abi::scene_material_v1;
    packet.vertex_register_image=true;
    packet.frame_id=c.frame;
    packet.draw_id=c.order;
    packet.resource_generation=1;
    const auto triangles=scene_index_triangles(c.native_indices,c.indices,c.native_feed->vertices);
    for(const auto& triangle:triangles)
        packet.indices.insert(packet.indices.end(),triangle.begin(),triangle.end());
    packet.vertex_shader=std::move(vertex);
    packet.pixel_shader=std::move(pixel);
    packet.vertex_shader.source_hash=c.vertex_shader_hash;
    packet.pixel_shader.source_hash=c.pixel_shader_hash;
    packet.stride=c.native_feed->stride;
    packet.vertices=c.vertices;
    packet.vertex_constants.assign(c.vertex_constants.begin(),c.vertex_constants.end());
    packet.pixel_constants.assign(c.pixel_constants.begin(),c.pixel_constants.end());
    packet.textures=std::move(c.assets);
    packet.width=uint32_t(c.viewport[2]);
    packet.height=uint32_t(c.viewport[3]);
    packet.samples=c.samples;
    packet.viewport=c.viewport;
    packet.scissor=c.scissor;
    // The default attachments (colour zero, depth one): carried as an explicit clear on the product path, not as two snapshots of
    // 4.8 MB each that conversion allocated, filled, scanned and freed for every draw (about 2 ms a draw for the translated families,
    // which are most of a level). Compaction reads the clear back as the same default, so the packet after compaction is unchanged.
    if(elide_default_snapshots_setting()) {
        packet.initial_clear=DrawPacket::AttachmentClear{};
    } else {
        packet.initial_color.resize(size_t(packet.width)*packet.height*packet.samples*4);
        packet.initial_depth.resize(size_t(packet.width)*packet.height*packet.samples,1.f);
    }
    // The image is the guest's own registers, so the mask and the test come
    // straight from the guest's words rather than from a family's validated
    // constants.
    packet.color_write_mask=c.color_mask&15u;
    packet.depth_test=(c.depth_control&2u)!=0;
    packet.depth_write=(c.depth_control&4u)!=0;
    packet.depth_compare=depth_compare(c.depth_control);
    packet.alpha_test=(c.color_control&8u)!=0;
    packet.alpha_compare=alpha_compare(c.color_control);
    packet.alpha_reference=std::bit_cast<float>(c.alpha_reference_bits);
    packet.color_blend={blend_factor(c.blend_control&31u),blend_factor((c.blend_control>>8)&31u),
                        blend_operation((c.blend_control>>5)&7u)};
    packet.alpha_blend={blend_factor((c.blend_control>>16)&31u),blend_factor((c.blend_control>>24)&31u),
                        blend_operation((c.blend_control>>21)&7u)};
    packet.blend=c.blend_control!=0x10001u;
    apply_scene_material_ndc_tail(packet,c.ndc_scale,c.ndc_offset);
    try {
        validate_packet(packet);
    } catch(const Error& error) {
        throw Error(error.code,(std::string(error.what())+": "+state_words(c)).c_str());
    }
    return packet;
}
}
