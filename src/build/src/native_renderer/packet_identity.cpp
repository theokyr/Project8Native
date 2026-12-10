#include "draw_packet.h"
#include <algorithm>
#include <bit>
#include <cstring>
#include <string>
#include <tuple>

namespace thps::native_renderer {
namespace {
template<class A,class B> bool same_bits(const A& a,const B& b) noexcept {
    return a.size()==b.size() && (a.empty() ||
        std::memcmp(a.data(),b.data(),a.size()*sizeof(a[0]))==0);
}
bool same_shader(const ShaderArtifact& a,const ShaderArtifact& b) noexcept {
    return a.source_hash==b.source_hash && a.source_words==b.source_words && a.spirv==b.spirv &&
        std::equal(a.specialization.begin(),a.specialization.end(),b.specialization.begin(),b.specialization.end(),
            [](const auto& x,const auto& y){return x.id==y.id && x.value==y.value;});
}
bool same_texture(const TexturePacket& a,const TexturePacket& b) noexcept {
    const auto state=[](const TexturePacket& t){return std::tie(t.width,t.height,t.row_bytes,t.format,t.dimension,
        t.min_filter,t.mag_filter,t.mip_filter,t.max_anisotropy,t.address_u,t.address_v,t.mips,t.alpha_one);};
    return state(a)==state(b) && same_bits(a.bytes(),b.bytes());
}
bool same_blend(const DrawPacket::BlendChannel& a,const DrawPacket::BlendChannel& b) noexcept {
    return a.source==b.source && a.destination==b.destination && a.operation==b.operation;
}
// The fetch words, either side owned or a shared block (native_shared_fetch_block).
bool same_fetch(const DrawPacket& a,const DrawPacket& b) noexcept {
    return a.fetch_size()==b.fetch_size() && std::equal(a.fetch_data(),a.fetch_data()+a.fetch_size(),b.fetch_data());
}
// The indices, either side a copy or a view (native_indices_by_reference): the same sequence compares equal.
bool same_indices(const DrawPacket& a,const DrawPacket& b) noexcept {
    return a.indices_size()==b.indices_size() && std::equal(a.indices_data(),a.indices_data()+a.indices_size(),b.indices_data());
}
// The vertex bytes, either side built or deferred (native_deferred_guest_memory): the same bytes compare equal.
bool same_vertices(const DrawPacket& a,const DrawPacket& b) noexcept {
    if(!a.deferred_vertices && !b.deferred_vertices)return a.vertices==b.vertices;
    if(vertex_bytes(a)!=vertex_bytes(b))return false;
    try {return vertex_bytes_copy(a)==vertex_bytes_copy(b);} catch(...) {return false;}
}
}
bool same_draw_packet_inputs(const DrawPacket& a,const DrawPacket& b) noexcept {
    const auto state=[](const DrawPacket& p){return std::tie(p.abi,p.vertex_register_image,p.frame_id,p.draw_id,p.resource_generation,
        p.stride,p.width,p.height,p.samples,p.scissor,p.depth_test,p.depth_write,p.alpha_test,p.blend,
        p.stencil_equal,p.color_write_mask,p.depth_compare,p.alpha_compare,p.gamma_ramp_256,p.depth_resolve_order,
        p.attachment_target,p.initial_clear_order,p.postfx_source_draws,p.exposure_history,p.postfx_graph,p.native_texture_mask,
        p.guest_base);};
    if(state(a)!=state(b))return false;
    return std::bit_cast<uint32_t>(a.alpha_reference)==std::bit_cast<uint32_t>(b.alpha_reference) &&
        std::bit_cast<uint32_t>(a.depth_bias_constant_factor)==std::bit_cast<uint32_t>(b.depth_bias_constant_factor) &&
        std::bit_cast<uint32_t>(a.depth_bias_slope_factor)==std::bit_cast<uint32_t>(b.depth_bias_slope_factor) &&
        same_bits(a.viewport,b.viewport) && same_bits(a.ndc_scale,b.ndc_scale) && same_bits(a.ndc_offset,b.ndc_offset) &&
        same_blend(a.color_blend,b.color_blend) && same_blend(a.alpha_blend,b.alpha_blend) &&
        a.texture_bindings==b.texture_bindings && same_fetch(a,b) &&
        a.system_constants==b.system_constants &&
        same_vertices(a,b) && same_indices(a,b) && a.vertex_constants==b.vertex_constants &&
        a.pixel_constants==b.pixel_constants && a.shader_controls==b.shader_controls &&
        same_shader(a.vertex_shader,b.vertex_shader) && same_shader(a.pixel_shader,b.pixel_shader) &&
        std::equal(a.textures.begin(),a.textures.end(),b.textures.begin(),b.textures.end(),same_texture);
}
const char* draw_packet_input_difference(const DrawPacket& a,const DrawPacket& b) noexcept {
    const auto state=[](const DrawPacket& p){return std::tie(p.abi,p.vertex_register_image,p.frame_id,p.draw_id,p.resource_generation,
        p.stride,p.width,p.height,p.samples,p.scissor,p.depth_test,p.depth_write,p.alpha_test,p.blend,
        p.stencil_equal,p.color_write_mask,p.depth_compare,p.alpha_compare,p.gamma_ramp_256,p.depth_resolve_order,
        p.attachment_target,p.initial_clear_order,p.postfx_source_draws,p.exposure_history,p.postfx_graph,p.native_texture_mask,
        p.guest_base);};
    if(state(a)!=state(b))return "state";
    if(std::bit_cast<uint32_t>(a.alpha_reference)!=std::bit_cast<uint32_t>(b.alpha_reference))return "alpha-reference";
    if(std::bit_cast<uint32_t>(a.depth_bias_constant_factor)!=std::bit_cast<uint32_t>(b.depth_bias_constant_factor) ||
       std::bit_cast<uint32_t>(a.depth_bias_slope_factor)!=std::bit_cast<uint32_t>(b.depth_bias_slope_factor))return "depth-bias";
    if(!same_bits(a.viewport,b.viewport))return "viewport";
    if(!same_bits(a.ndc_scale,b.ndc_scale))return "ndc-scale";
    if(!same_bits(a.ndc_offset,b.ndc_offset))return "ndc-offset";
    if(!same_blend(a.color_blend,b.color_blend))return "color-blend";
    if(!same_blend(a.alpha_blend,b.alpha_blend))return "alpha-blend";
    if(a.texture_bindings!=b.texture_bindings)return "texture-bindings";
    if(!same_fetch(a,b))return "fetch-constants";
    if(a.system_constants!=b.system_constants)return "system-constants";
    if(!same_vertices(a,b))return "vertices";
    if(!same_indices(a,b))return "indices";
    if(a.vertex_constants!=b.vertex_constants)return "vertex-constants";
    if(a.pixel_constants!=b.pixel_constants)return "pixel-constants";
    if(a.shader_controls!=b.shader_controls)return "shader-controls";
    if(!same_shader(a.vertex_shader,b.vertex_shader))return "vertex-shader";
    if(!same_shader(a.pixel_shader,b.pixel_shader))return "pixel-shader";
    if(a.textures.size()!=b.textures.size())return "texture-count";
    for(size_t i=0;i<a.textures.size();++i)if(!same_texture(a.textures[i],b.textures[i])) {
        // Which one, and which field, and both byte lengths. The summary printed beside this
        // names counts and hashes and the two sides match on every one of them, so "texture"
        // alone cannot say whether the bytes differ or the format does - and those lead to
        // different fixes.
        static thread_local std::string detail;
        const auto& x=a.textures[i];const auto& y=b.textures[i];
        // Every slot on both sides, because "texture[3]" and "texture[0]" have
        // both been reported for the same disagreement and the index alone
        // does not say whether the two sides hold different bytes or the same
        // bytes in different slots. A descriptor and a byte count per slot
        // answers that in one line; the field name above says which of the
        // eleven compared properties moved first.
        const auto describe=[](const std::vector<TexturePacket>& v){
            std::string out;
            for(size_t k=0;k<v.size();++k) {
                if(k)out+=",";
                out+=std::to_string(k)+":"+std::to_string(v[k].width)+"x"+std::to_string(v[k].height)+
                    "/"+std::to_string(v[k].row_bytes)+"/f"+std::to_string(uint32_t(v[k].format))+
                    "/d"+std::to_string(uint32_t(v[k].dimension))+"/b"+std::to_string(v[k].bytes().size());
            }
            return out;};
        const char* field=x.width!=y.width?"width":x.height!=y.height?"height":
            x.row_bytes!=y.row_bytes?"row_bytes":x.format!=y.format?"format":
            x.dimension!=y.dimension?"dimension":x.min_filter!=y.min_filter?"min_filter":
            x.mag_filter!=y.mag_filter?"mag_filter":x.mip_filter!=y.mip_filter?"mip_filter":
            x.max_anisotropy!=y.max_anisotropy?"max_anisotropy":
            x.address_u!=y.address_u?"address_u":x.address_v!=y.address_v?"address_v":
            x.mips!=y.mips?"mips":"bytes";
        detail=std::string("texture[")+std::to_string(i)+"]:"+field+
            " a={"+std::to_string(x.bytes().size())+"} b={"+std::to_string(y.bytes().size())+"}";
        detail+=std::string(" prepared=[")+describe(a.textures)+"] oracle=["+describe(b.textures)+"]";
        return detail.c_str();
    }
    return "none";
}
bool same_draw_packet(const DrawPacket& a,const DrawPacket& b) noexcept {
    if(a.initial_clear.has_value()!=b.initial_clear.has_value())return false;
    if(a.initial_clear) {
        const auto& x=*a.initial_clear;const auto& y=*b.initial_clear;
        if(x.color!=y.color || x.stencil!=y.stencil ||
           std::bit_cast<uint32_t>(x.depth)!=std::bit_cast<uint32_t>(y.depth))return false;
    }
    return a.initial_color==b.initial_color && same_bits(a.initial_depth,b.initial_depth) && same_draw_packet_inputs(a,b);
}
size_t draw_packet_owned_bytes(const DrawPacket& p) {
    size_t bytes=sizeof(p)+p.vertices.capacity()+p.indices.capacity()*4+
        (p.vertex_constants.capacity()+p.pixel_constants.capacity())*16+p.textures.capacity()*sizeof(TexturePacket)+
        p.initial_color.capacity()+p.initial_depth.capacity()*4;
    for(const auto* shader:{&p.vertex_shader,&p.pixel_shader})bytes+=
        (shader->spirv.capacity()+shader->source_words.capacity())*4+shader->specialization.capacity()*sizeof(ShaderArtifact::Specialization);
    for(const auto& t:p.textures)bytes+=t.rgba.capacity()+t.mips.capacity()*sizeof(TexturePacket::MipLevel);
    return bytes;
}
}
