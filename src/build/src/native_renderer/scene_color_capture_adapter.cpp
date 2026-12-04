#include "scene_color_capture_adapter.h"

#include "../scene_clip_switch.h"
#include "title_scene_packet.h"  // elide_default_snapshots_setting
#include "shader_descriptors.h"

#include "renderer.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <chrono>
#include <optional>
#include <sstream>
#include <bit>
#include <cmath>
#include <limits>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace thps::native_renderer {
void apply_scene_material_ndc_tail(DrawPacket& packet,
    const std::array<float,3>& scale,const std::array<float,3>& offset) {
    if((packet.abi!=DrawPacket::Abi::scene_material_v1&&packet.abi!=DrawPacket::Abi::scene_textured_v1) ||
       packet.stride<sizeof(float)*4 ||
       packet.vertices.size()%packet.stride)
        throw Error(ErrorCode::invalid_input,"Scene material NDC vertex layout");
    for(float value:scale)if(!std::isfinite(value))throw Error(ErrorCode::invalid_input,"Scene material NDC scale");
    for(float value:offset)if(!std::isfinite(value))throw Error(ErrorCode::invalid_input,"Scene material NDC offset");
    for(size_t begin=0;begin<packet.vertices.size();begin+=packet.stride) {
        std::array<float,4> position{};
        std::memcpy(position.data(),packet.vertices.data()+begin,sizeof(position));
        const auto raw=position;
        position[0]=raw[0]*scale[0]+raw[3]*offset[0];
        position[1]=-(raw[1]*scale[1]+raw[3]*offset[1]);
        position[2]=raw[2]*scale[2]+raw[3]*offset[2];
        std::memcpy(packet.vertices.data()+begin,position.data(),sizeof(position));
    }
}
namespace {
// A non-finite vertex aborts the capture, so the guard names the values that
// failed rather than only that something did.
std::string lane_text(float value) {
    std::ostringstream out;
    if(std::isnan(value))out<<"nan";
    else if(std::isinf(value))out<<(value<0?"-inf":"inf");
    else out<<value;
    return out.str();
}
template<class V> std::string vertex_lanes(const V& value) {
    std::string text;
    for(size_t i=0;i<value.size() && i<6;++i) {
        if(i)text+=",";
        text+=lane_text(float(value[i]));
    }
    return text+" ("+std::to_string(value.size())+" lanes)";
}
using Vertex = std::array<float, 8>;
using OutputVertex = std::array<float, 7>;
using HomogeneousColorVertex = std::array<float, 8>;
using SkyVertex = std::array<float, 12>;

bool scene_depth_control(std::uint32_t value) {
    // The observed words (0x700736, 0x708736, 0x708536, 0x700236, ...) differ only in the stencil fields, which the hardware ignores while
    // stencil is disabled (bit 0 clear): the state is z enabled, writing, less-equal (0x36 once those fields are set aside).
    return scene_depth_state(value)==0x36;
}
// The raster words a refused capture carried: a "shape/state" refusal that does not say which word was out of range cost a session each time.
template<class Capture> std::string capture_state_words(const Capture& c) {
    std::ostringstream out;
    out<<std::hex<<" [depth=0x"<<c.depth_control<<" color=0x"<<c.color_control<<" mask=0x"<<c.color_mask<<"]";
    return out.str();
}

float constant_float(const std::array<std::uint32_t, 4>& value, std::size_t word) {
    return std::bit_cast<float>(value[word]);
}
// The transform's four rows (constants 224-227) as floats, read once per draw. The vertex loops looked each of the sixteen values up in a std::map
// for every vertex (about 320 ns a vertex: the depth casters' conversion was 259 us a draw, 3.8 ms of a present).
struct TransformRows {
    float m[4][4];
    explicit TransformRows(const std::map<std::uint32_t, std::array<std::uint32_t, 4>>& constants) {
        for(std::size_t row = 0; row < 4; ++row)
            for(std::size_t column = 0; column < 4; ++column) m[row][column] = constant_float(constants.at(224 + std::uint32_t(row)), column);
    }
};
float signed_fraction(float value) {
    return std::copysign(std::abs(value)-std::floor(std::abs(value)),value);
}
template<class Constants> std::array<std::array<float,4>,2> d29f_outputs(
    const std::array<float,4>& position,
    const Constants& constants) {
    const auto c=[&](std::uint32_t index,std::size_t word){return constant_float(constants.at(index),word);};
    const std::array<float,3> xyz{position[0],position[1],position[2]};
    const float length_squared=xyz[0]*xyz[0]+xyz[1]*xyz[1]+xyz[2]*xyz[2];
    const float inverse_radius=1.f/std::sqrt(std::max(std::abs(length_squared),1e-30f));
    const std::array<float,3> direction{-xyz[0]*inverse_radius,-xyz[1]*inverse_radius,-xyz[2]*inverse_radius};
    const float incidence=direction[2]*c(177,2)+direction[0]*c(177,0)+direction[1]*c(177,1);
    // D29F consumes these lanes from its captured defaults/constant bank.
    // Their usual values (1 and 1.5) are not part of shader admission.
    const float base=c(254,0)+c(2,0)*c(2,0)-2.f*c(2,0)*incidence;
    const float phase=(c(254,0)-c(2,0))*(c(254,0)-c(2,0))*
        std::exp2(-c(254,2)*std::log2(std::max(std::abs(base),1e-30f)));
    std::array<float,4> o0{},o1{};
    for(std::size_t i=0;i<4;++i) {
        const float total=c(0,i)+c(1,i);
        o1[i]=std::exp2(-total*c(254,3));
        const float scatter=(c(3,0)*c(254,1)*c(0,i)*(incidence*incidence+c(254,0))+
            c(4,0)*c(255,0)*c(1,i)*phase)/total;
        o0[i]=scatter*c(178,i)*(c(254,0)-o1[i]);
    }
    return {o0,o1};
}
std::uint32_t pack_unorm4x8(const std::array<float,4>& value) {
    std::uint32_t packed=0;
    for(std::size_t i=0;i<4;++i) {
        const auto byte=std::uint32_t(std::lround(std::clamp(value[i],0.f,1.f)*255.f));
        packed|=byte<<(i*8);
    }
    return packed;
}
std::vector<Vertex> clip(std::vector<Vertex> input, auto distance) {
    std::vector<Vertex> output;
    if(input.empty()) return output;
    for(std::size_t index = 0; index < input.size(); ++index) {
        const auto& first = input[index];
        const auto& second = input[(index + 1) % input.size()];
        const float first_distance = distance(first), second_distance = distance(second);
        if(!std::isfinite(first_distance) || !std::isfinite(second_distance))
            throw Error(ErrorCode::invalid_input,"Scene color nonfinite clip distance");
        const bool first_inside = first_distance >= 0, second_inside = second_distance >= 0;
        if(first_inside) output.push_back(first);
        if(first_inside != second_inside) {
            if(!std::isfinite(first_distance-second_distance))
                throw Error(ErrorCode::invalid_input,"Scene color clip distance overflow");
            const float amount = first_distance / (first_distance - second_distance);
            Vertex intersection{};
            for(std::size_t word = 0; word < intersection.size(); ++word)
                intersection[word] = first[word] + amount * (second[word] - first[word]);
            if(!std::all_of(intersection.begin(),intersection.end(),[](float x){return std::isfinite(x);}))
                throw Error(ErrorCode::invalid_input,"Scene color nonfinite clip intersection");
            output.push_back(intersection);
        }
    }
    return output;
}
template<class V> std::vector<V> clip_vertex(std::vector<V> input, auto distance) {
    std::vector<V> output;if(input.empty()) return output;
    for(std::size_t index=0;index<input.size();++index) {
        const auto& first=input[index];const auto& second=input[(index+1)%input.size()];
        const float a=distance(first),b=distance(second);const bool ai=a>=0,bi=b>=0;
        if(ai) output.push_back(first);
        if(ai!=bi) {const float amount=a/(a-b);V value{};
            for(std::size_t word=0;word<value.size();++word) value[word]=first[word]+amount*(second[word]-first[word]);
            output.push_back(value);}
    }
    return output;
}
template<class V> std::vector<V> clip_scene_ndc(std::vector<V> input,
    const std::array<float,3>& scale,const std::array<float,3>& offset,
    const char* context="Scene adapter");
DrawPacket::Compare compare(std::uint32_t value) {
    switch(value) {case 7:return DrawPacket::Compare::always;case 1:return DrawPacket::Compare::less;
        case 3:return DrawPacket::Compare::less_equal;case 4:return DrawPacket::Compare::greater;default:break;}
    throw Error(ErrorCode::invalid_input,"Scene sky compare function");
}
DrawPacket::BlendFactor factor(std::uint32_t value) {
    switch(value) {case 0:return DrawPacket::BlendFactor::zero;case 1:return DrawPacket::BlendFactor::one;
        case 4:return DrawPacket::BlendFactor::source_color;case 5:return DrawPacket::BlendFactor::inverse_source_color;
        case 6:return DrawPacket::BlendFactor::source_alpha;case 7:return DrawPacket::BlendFactor::inverse_source_alpha;
        case 8:return DrawPacket::BlendFactor::destination_color;case 9:return DrawPacket::BlendFactor::inverse_destination_color;
        case 10:return DrawPacket::BlendFactor::destination_alpha;case 11:return DrawPacket::BlendFactor::inverse_destination_alpha;
        case 16:return DrawPacket::BlendFactor::source_alpha_saturate;default:break;}
    throw Error(ErrorCode::invalid_input,"Scene sky blend factor");
}
DrawPacket::BlendOperation operation(std::uint32_t value) {
    switch(value) {case 0:return DrawPacket::BlendOperation::add;case 1:return DrawPacket::BlendOperation::subtract;
        case 4:return DrawPacket::BlendOperation::reverse_subtract;case 2:return DrawPacket::BlendOperation::minimum;
        case 3:return DrawPacket::BlendOperation::maximum;default:break;}
    throw Error(ErrorCode::invalid_input,"Scene sky blend operation");
}
}

std::optional<DrawPacket> prepare_scene_color_capture(SceneColorCapture capture, ShaderArtifact vertex_shader,
                                     ShaderArtifact pixel_shader) {
    const auto attributes=scene_attributes(capture);
    const bool constant_pixel=capture.vertex_shader_hash==0x0F30F0B79B26A1D5ull && capture.pixel_shader_hash==0x2083547B9A88B49Cull;
    const bool d29f_color=capture.vertex_shader_hash==0xD29F793A3627368Full && capture.pixel_shader_hash==0x12F19B8755C3166Eull;
    const uint32_t stride=constant_pixel?28:20;
    if((constant_pixel || d29f_color)!=capture.pixel_constant255.has_value())
        throw Error(ErrorCode::invalid_input,"Scene constant-color pixel c255 ownership");
    if(d29f_color && (capture.clip_control!=0x80000 || capture.vte_control!=0x43f ||
       (capture.raster_control&~7u)!=0x218000))
        throw Error(ErrorCode::unsupported,"Scene D29F color clipping convention");
    if(!capture.frame || !capture.order || capture.primitive != 6 ||
       capture.index_element_size != 2 || capture.vertex_fetch != 95 ||
       capture.guest_indices.empty() || capture.guest_indices.size() % 2 ||
       capture.guest_vertices.empty() || capture.guest_vertices.size() % stride ||
       capture.color_mask != 15 || !scene_depth_control(capture.depth_control) ||
       (capture.color_control != 0x87000004 && !(constant_pixel && capture.color_control==0x8700000c)) || capture.mode_control != 4 ||
       (capture.blend_control != 0x00010001 && !(constant_pixel && capture.blend_control==0x07060706)) || vertex_shader.spirv.empty() ||
       pixel_shader.spirv.empty())
        throw Error(ErrorCode::invalid_input, "Scene color capture shape/state"+capture_state_words(capture));
    const float alpha_reference=(capture.color_control&8)?std::bit_cast<float>(capture.alpha_reference_bits):0.f;
    if(!std::isfinite(alpha_reference) || alpha_reference<0 || alpha_reference>1)
        throw Error(ErrorCode::invalid_input,"Scene color alpha reference");
    for(const auto index : {0u, 224u, 225u, 226u, 227u})
        if(!capture.vertex_constants.contains(index))
            throw Error(ErrorCode::invalid_input, "Scene color transform/color constants");
    if(d29f_color) for(const auto index:{1u,2u,3u,4u,177u,178u,254u,255u})
        if(!capture.vertex_constants.contains(index))
            throw Error(ErrorCode::invalid_input,"Scene D29F color constants");
    if(!std::isfinite(capture.viewport[2]) || !std::isfinite(capture.viewport[3]) ||
       capture.viewport[2]<1 || capture.viewport[3]<1 || capture.viewport[2]>4096 || capture.viewport[3]>4096)
        throw Error(ErrorCode::invalid_input, "Scene color viewport");
    const auto width = std::uint32_t(capture.viewport[2]);
    const auto height = std::uint32_t(capture.viewport[3]);

    std::vector<Vertex> source;
    source.reserve(capture.guest_vertices.size() / stride);
    // 0F30/2083 exports (PS c255.x, 0, 1, 1); its VS c0 write is unused.
    // Its 07060706 source-alpha/inverse-source-alpha add is a direct write
    // in all four channels because this source always exports alpha one.
    const auto color = constant_pixel?std::array<uint32_t,4>{(*capture.pixel_constant255)[0],0,0x3f800000,0x3f800000}:capture.vertex_constants.at(0);
    const TransformRows transform_rows(capture.vertex_constants);
    for(std::size_t offset = 0; offset < capture.guest_vertices.size(); offset += stride) {
        const auto position=scene_position(capture.native_positions,capture.guest_vertices.data()+offset,stride,offset/stride);
        Vertex vertex{};
        for(std::size_t column = 0; column < 4; ++column)
            for(std::size_t row = 0; row < 4; ++row)
                vertex[column] += position[row] * transform_rows.m[row][column];
        if(d29f_color) {
            const auto [o0,o1]=d29f_outputs(position,capture.vertex_constants);
            const float scale=constant_float(*capture.pixel_constant255,0);
            for(std::size_t word=0;word<4;++word)vertex[4+word]=o0[word]+o1[word]*scale;
        } else for(std::size_t word = 0; word < 4; ++word) vertex[4 + word] = constant_float(color, word);
        if(!std::all_of(vertex.begin(),vertex.end(),[](float x){return std::isfinite(x);}))
            throw Error(ErrorCode::invalid_input,"Scene color nonfinite transformed vertex");
        source.push_back(vertex);
    }
    const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
    if(triangles.empty())throw Error(ErrorCode::unsupported,"Scene color empty source topology");

    std::vector<OutputVertex> vertices;
    std::vector<HomogeneousColorVertex> homogeneous_vertices;
    std::vector<std::uint32_t> indices;
    if(d29f_color) {
        // D29F evaluates scattering at the original vertices. Preserve those
        // values and the homogeneous position so Vulkan performs retail-order
        // clipping and perspective interpolation. The translated program also
        // applies the Xenos half-pixel offset after the position export.
        for(auto& vertex:source) {
            vertex[0]+=vertex[3]/float(width);
            vertex[1]-=vertex[3]/float(height);
        }
        for(const auto& triangle:triangles) for(const auto source_index:triangle) {
            const auto& source_vertex=source[source_index];
            indices.push_back(std::uint32_t(homogeneous_vertices.size()));
            homogeneous_vertices.push_back(source_vertex);
        }
    } else
    for(const auto& triangle : triangles) {
        std::vector<Vertex> polygon{source[triangle[0]], source[triangle[1]], source[triangle[2]]};
        polygon = clip(std::move(polygon), [](const Vertex& v) { return v[0] + v[3]; });
        polygon = clip(std::move(polygon), [](const Vertex& v) { return v[3] - v[0]; });
        polygon = clip(std::move(polygon), [](const Vertex& v) { return v[1] + v[3]; });
        polygon = clip(std::move(polygon), [](const Vertex& v) { return v[3] - v[1]; });
        polygon = clip(std::move(polygon), [](const Vertex& v) { return v[2]; });
        polygon = clip(std::move(polygon), [](const Vertex& v) { return v[3] - v[2]; });
        for(std::size_t index = 1; index + 1 < polygon.size(); ++index) {
            for(const auto& clipped : {polygon[0], polygon[index], polygon[index + 1]}) {
                OutputVertex output{clipped[0] / clipped[3], clipped[1] / clipped[3], clipped[2] / clipped[3],
                                    clipped[4], clipped[5], clipped[6], clipped[7]};
                indices.push_back(std::uint32_t(vertices.size()));
                vertices.push_back(output);
            }
        }
    }
    if(indices.empty()) {
        const bool plain_color=capture.vertex_shader_hash==0xD29F793A3627368Full && capture.pixel_shader_hash==0x12F19B8755C3166Eull;
        // PA_SU_SC_MODE_CNTL bits 0..2 select face culling and winding.
        // They cannot restore geometry removed by homogeneous clipping.
        if((!constant_pixel && !plain_color) || capture.clip_control!=0x80000 ||
           capture.vte_control!=0x43f || (capture.raster_control&~7u)!=0x218000)
            throw Error(ErrorCode::unsupported,"Scene color unqualified clipping convention");
        return {};
    }
    DrawPacket packet;packet.abi=DrawPacket::Abi::scene_color_v1;packet.frame_id=capture.frame;
    packet.draw_id=capture.order;packet.resource_generation=1;packet.vertex_shader=std::move(vertex_shader);
    packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;
    packet.pixel_shader.source_hash=capture.pixel_shader_hash;
    packet.stride=d29f_color?sizeof(HomogeneousColorVertex):sizeof(OutputVertex);
    packet.vertices.resize(d29f_color?homogeneous_vertices.size()*sizeof(HomogeneousColorVertex):vertices.size()*sizeof(OutputVertex));
    std::memcpy(packet.vertices.data(),d29f_color?static_cast<const void*>(homogeneous_vertices.data()):static_cast<const void*>(vertices.data()),packet.vertices.size());
    packet.indices=std::move(indices);packet.width=width;packet.height=height;packet.samples=2;
    packet.viewport={0,0,float(width),float(height),0,1};packet.scissor={0,0,int(width),int(height)};
    if(elide_default_snapshots_setting()) packet.initial_clear=DrawPacket::AttachmentClear{};
    else {packet.initial_color.resize(std::size_t(width)*height*packet.samples*4);packet.initial_depth.resize(std::size_t(width)*height*packet.samples,1.f);}
    packet.depth_test=true;packet.depth_write=true;packet.depth_compare=DrawPacket::Compare::less_equal;
    packet.alpha_test=capture.color_control&8;packet.alpha_compare=DrawPacket::Compare::greater;
    packet.alpha_reference=alpha_reference;
    validate_packet(packet);return packet;
}

DrawPacket adapt_scene_color_capture(SceneColorCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    auto packet=prepare_scene_color_capture(std::move(capture),std::move(vertex_shader),std::move(pixel_shader));
    if(!packet)throw Error(ErrorCode::invalid_input,"Scene color fully clipped");
    return std::move(*packet);
}

DrawPacket adapt_scene_sky_capture(SceneSkyCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    const auto attributes=scene_attributes(capture);
    if(!capture.frame || !capture.order || capture.primitive!=6 || capture.index_element_size!=2 ||
       capture.vertex_fetch!=95 || capture.guest_indices.empty() || capture.guest_indices.size()%2 ||
       capture.guest_vertices.empty() || capture.guest_vertices.size()%20 || (!capture.native_depth && capture.texture.bytes().empty()) ||
       capture.texture.format>TexturePacket::Format::r32_float || vertex_shader.spirv.empty() || pixel_shader.spirv.empty())
        throw Error(ErrorCode::invalid_input,"Scene sky capture shape/state");
    for(const auto index:{0u,1u,2u,3u,4u,177u,178u,224u,225u,226u,227u,254u,255u}) if(!capture.vertex_constants.contains(index))
        throw Error(ErrorCode::invalid_input,"Scene sky transform constants");
    for(const auto index:{0u,152u,153u,255u}) if(!capture.pixel_constants.contains(index))
        throw Error(ErrorCode::invalid_input,"Scene sky pixel constants");
    const std::array<std::pair<std::uint32_t,std::array<std::uint32_t,4>>,4> fog_pixel_contract{{
        {0,{capture.pixel_constants.at(0)[0],1065353216u,1065353216u,2188640256u}},
        {152,{2147483648u,0u,3240099426u,1092616192u}},
        {153,{1036831949u,1137180672u,981209025u,987787320u}},
        {255,{0u,1056964608u,0u,0u}}
    }};
    for(const auto& [index,bits]:fog_pixel_contract) if(!capture.native_depth && capture.pixel_constants.at(index)!=bits)
        throw Error(ErrorCode::unsupported,"Scene fog pixel constant contract");
    const float fog_distance=std::bit_cast<float>(capture.pixel_constants.at(0)[0]);
    if(!std::isfinite(fog_distance) || fog_distance<=0.f || (!capture.native_depth && fog_distance>1.f))
        throw Error(ErrorCode::unsupported,"Scene fog distance constant");
    const auto width=std::uint32_t(capture.viewport[2]),height=std::uint32_t(capture.viewport[3]);
    if(!width || !height || width>4096 || height>4096) throw Error(ErrorCode::invalid_input,"Scene sky viewport");
    std::vector<SkyVertex> source;
    const TransformRows transform_rows(capture.vertex_constants);
    for(std::size_t offset=0;offset<capture.guest_vertices.size();offset+=20) {
        const auto position=scene_position(capture.native_positions,capture.guest_vertices.data()+offset,20,offset/20);
        SkyVertex vertex{};
        for(std::size_t column=0;column<4;++column) for(std::size_t row=0;row<4;++row)
            vertex[column]+=position[row]*transform_rows.m[row][column];
        if(capture.native_depth) {
            // The translated D29F program applies the Xenos NDC half-pixel
            // offset after its position export. scene_fog.vert performs the
            // Y inversion, so pre-bias Y in the opposite direction here.
            vertex[0]+=vertex[3]/float(width);
            vertex[1]-=vertex[3]/float(height);
        }
        const auto [o0,o1]=d29f_outputs(position,capture.vertex_constants);
        for(std::size_t i=0;i<4;++i){vertex[4+i]=o0[i];vertex[8+i]=o1[i];}
        source.push_back(vertex);
    }
    const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
    struct Output {float x,y,z,w;std::uint32_t color;float u,v;};static_assert(sizeof(Output)==28);
    struct FogOutput {float x,y,z,w;std::array<float,4> o0,o1;};static_assert(sizeof(FogOutput)==48);
    const bool depth_driven=capture.native_depth || capture.texture.format==TexturePacket::Format::r32_float;
    std::vector<Output> vertices;std::vector<FogOutput> fog_vertices;std::vector<std::uint32_t> indices;
    // Preserve the original fog triangles so Vulkan clips the established
    // per-vertex D29F outputs. Re-evaluating those nonlinear outputs at
    // CPU-generated clip vertices is not equivalent to retail interpolation.
    if(capture.native_depth) {
        for(const auto& triangle:triangles) for(const auto source_index:triangle) {
            const auto& v=source[source_index];indices.push_back(std::uint32_t(fog_vertices.size()));
            fog_vertices.push_back({v[0],v[1],v[2],v[3],{v[4],v[5],v[6],v[7]},{v[8],v[9],v[10],v[11]}});
        }
    } else
    for(const auto& triangle:triangles){std::vector<SkyVertex> polygon{source[triangle[0]],source[triangle[1]],source[triangle[2]]};
        polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[0]+v[3];});polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[3]-v[0];});
        polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[1]+v[3];});polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[3]-v[1];});
        polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[2];});polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[3]-v[2];});
        for(std::size_t i=1;i+1<polygon.size();++i)for(const auto& v:{polygon[0],polygon[i],polygon[i+1]}){
            indices.push_back(std::uint32_t(depth_driven?fog_vertices.size():vertices.size()));
            if(depth_driven) fog_vertices.push_back({capture.native_depth?v[0]:v[0]/v[3],capture.native_depth?v[1]:v[1]/v[3],capture.native_depth?v[2]:v[2]/v[3],capture.native_depth?v[3]:1.f,
                {v[4],v[5],v[6],v[7]},{v[8],v[9],v[10],v[11]}});
            else {const std::array<float,4> color{v[4]+3.f*v[8],v[5]+3.f*v[9],v[6]+3.f*v[10],v[7]+3.f*v[11]};
                vertices.push_back({v[0]/v[3],v[1]/v[3],v[2]/v[3],1.f,pack_unorm4x8(color),0.f,0.f});}}}
    if(indices.empty())throw Error(ErrorCode::invalid_input,"Scene sky fully clipped");
    DrawPacket packet;packet.abi=capture.native_depth?DrawPacket::Abi::scene_fog_v1:DrawPacket::Abi::scene_textured_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;
    packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;
    packet.pixel_shader.source_hash=capture.pixel_shader_hash;packet.stride=depth_driven?48u:28u;
    packet.vertices.resize(depth_driven?fog_vertices.size()*sizeof(FogOutput):vertices.size()*sizeof(Output));
    std::memcpy(packet.vertices.data(),depth_driven?static_cast<const void*>(fog_vertices.data()):static_cast<const void*>(vertices.data()),packet.vertices.size());
    packet.indices=std::move(indices);if(capture.native_depth) {
        packet.depth_resolve_order=capture.depth_resolve_order;
        for(const auto index:{0u,152u,153u,255u})packet.pixel_constants.push_back(capture.pixel_constants.at(index));
    } else packet.textures.push_back(std::move(capture.texture));packet.width=width;packet.height=height;packet.samples=2;
    packet.viewport={0,0,float(width),float(height),0,1};packet.scissor={0,0,int(width),int(height)};
    if(elide_default_snapshots_setting()) packet.initial_clear=DrawPacket::AttachmentClear{};
    else {packet.initial_color.resize(std::size_t(width)*height*2*4);packet.initial_depth.resize(std::size_t(width)*height*2,1.f);}
    packet.depth_test=capture.depth_control&2;packet.depth_write=capture.depth_control&4;
    packet.alpha_test=capture.color_control&8;packet.blend=true;packet.depth_compare=compare((capture.depth_control>>4)&7);
    packet.alpha_compare=compare(capture.color_control&7);packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);
    packet.color_blend={factor(capture.blend_control&31),factor((capture.blend_control>>8)&31),operation((capture.blend_control>>5)&7)};
    packet.alpha_blend={factor((capture.blend_control>>16)&31),factor((capture.blend_control>>24)&31),operation((capture.blend_control>>21)&7)};
    packet.color_write_mask=capture.color_mask;validate_packet(packet);return packet;
}

std::optional<DrawPacket> adapt_scene_textured_capture(SceneTexturedCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    const auto attributes=scene_attributes(capture);
    if(!capture.frame||!capture.order||capture.primitive!=6||capture.index_element_size!=2||capture.vertex_fetch!=95||
       capture.guest_indices.empty()||capture.guest_indices.size()%2||capture.guest_vertices.empty()||capture.guest_vertices.size()%24||
       capture.texture.bytes().empty()||capture.texture.format>TexturePacket::Format::bc3_rgba||capture.color_mask!=15||
       scene_depth_state(capture.depth_control)!=0x36||capture.color_control!=0x8700000c||capture.mode_control!=4||capture.blend_control!=0x07060706||
       vertex_shader.spirv.empty()||pixel_shader.spirv.empty())throw Error(ErrorCode::invalid_input,"Scene textured capture shape/state");
    for(const auto index:{0u,224u,225u,226u,227u})if(!capture.vertex_constants.contains(index))
        throw Error(ErrorCode::invalid_input,"Scene textured constants");
    const auto width=std::uint32_t(capture.viewport[2]),height=std::uint32_t(capture.viewport[3]);
    if(!width||!height||width>4096||height>4096)throw Error(ErrorCode::invalid_input,"Scene textured viewport");
    std::vector<SkyVertex> source;const auto& color=capture.vertex_constants.at(0);
    const TransformRows transform_rows(capture.vertex_constants);
    for(std::size_t offset=0;offset<capture.guest_vertices.size();offset+=24){const auto* bytes=capture.guest_vertices.data()+offset;
        if(attributes.color(bytes+16)[3]!=1.f)throw Error(ErrorCode::invalid_input,"Scene textured alpha test is not inert");
        const auto position=scene_position(capture.native_positions,bytes,24,offset/24);SkyVertex vertex{};
        for(std::size_t column=0;column<4;++column)for(std::size_t row=0;row<4;++row)
            vertex[column]+=position[row]*transform_rows.m[row][column];
        const auto rgba=attributes.color(bytes+16);
        for(std::size_t channel=0;channel<4;++channel){
            vertex[4+channel]=(rgba[channel])*constant_float(color,channel);}
        vertex[8]=attributes.half(bytes+20);vertex[9]=attributes.half(bytes+22);source.push_back(vertex);}
    const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
    struct Output{float x,y,z,w;std::uint32_t color;float u,v;};static_assert(sizeof(Output)==28);
    std::vector<Output> vertices;std::vector<std::uint32_t> indices;
    for(const auto& triangle:triangles){std::vector<SkyVertex> polygon{source[triangle[0]],source[triangle[1]],source[triangle[2]]};
        polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[0]+v[3];});polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[3]-v[0];});
        polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[1]+v[3];});polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[3]-v[1];});
        polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[2];});polygon=clip_vertex(std::move(polygon),[](const auto& v){return v[3]-v[2];});
        for(std::size_t i=1;i+1<polygon.size();++i)for(const auto& v:{polygon[0],polygon[i],polygon[i+1]}){std::uint32_t packed=0;
            for(std::size_t channel=0;channel<4;++channel)packed|=std::uint32_t(std::clamp(std::nearbyint(v[4+channel]*255.f),0.f,255.f))<<(channel*8);
            indices.push_back(std::uint32_t(vertices.size()));vertices.push_back({v[0]/v[3],v[1]/v[3],v[2]/v[3],1.f,packed,v[8],v[9]});}}
    if(indices.empty())return std::nullopt;
    DrawPacket packet;packet.abi=DrawPacket::Abi::scene_textured_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;
    packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;
    packet.pixel_shader.source_hash=capture.pixel_shader_hash;packet.stride=28;packet.vertices.resize(vertices.size()*28);std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());
    packet.indices=std::move(indices);packet.textures.push_back(std::move(capture.texture));packet.width=width;packet.height=height;packet.samples=2;
    packet.viewport={0,0,float(width),float(height),0,1};packet.scissor={0,0,int(width),int(height)};
    if(elide_default_snapshots_setting()) packet.initial_clear=DrawPacket::AttachmentClear{};
    else {packet.initial_color.resize(std::size_t(width)*height*2*4);packet.initial_depth.resize(std::size_t(width)*height*2,1.f);}
    packet.depth_test=true;packet.depth_write=true;packet.depth_compare=DrawPacket::Compare::less_equal;
    packet.blend=true;packet.color_blend={DrawPacket::BlendFactor::source_alpha,DrawPacket::BlendFactor::inverse_source_alpha,DrawPacket::BlendOperation::add};
    packet.alpha_blend=packet.color_blend;validate_packet(packet);return packet;
}

std::optional<DrawPacket> adapt_scene_world_textured_capture(SceneTexturedCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    const auto attributes=scene_attributes(capture);
    // V1708 and V1718 world draws use 0x708732 and 0x700732 respectively:
    // depth testing stays enabled while bit 2 disables depth writes. Their
    // remaining difference is disabled stencil state, which the effective word
    // sets aside. Keep the no-write state world-textured-only.
    const bool supported_depth=scene_depth_control(capture.depth_control) ||
        scene_depth_state(capture.depth_control)==0x32u;
    if(!capture.frame || !capture.order || capture.vertex_shader_hash!=0xDE49B6743186CEB8ull ||
       capture.pixel_shader_hash!=0x15941A9C1062510Full || capture.primitive!=6 || capture.index_element_size!=2 ||
       capture.vertex_fetch!=95 || capture.guest_indices.empty() || capture.guest_indices.size()%2 ||
       capture.guest_vertices.empty() || capture.guest_vertices.size()%24 || !capture.pixel_color || !capture.scissor ||
       capture.texture.bytes().empty() || capture.texture.format>TexturePacket::Format::bc3_rgba ||
       capture.color_mask>15 || !supported_depth ||
       capture.mode_control!=4 ||
       (capture.color_control&0x00fffff0u) ||
       ((capture.color_control&8) && (capture.color_control&7)!=4))
        throw Error(ErrorCode::invalid_input,"World textured capture shape/state"+capture_state_words(capture));
    for(const auto index:{224u,225u,226u,227u})if(!capture.vertex_constants.contains(index))
        throw Error(ErrorCode::invalid_input,"World textured transform constants");
    for(auto bits:*capture.pixel_color)if(!std::isfinite(std::bit_cast<float>(bits)))
        throw Error(ErrorCode::invalid_input,"World textured pixel constant");
    for(auto value:capture.viewport)if(!std::isfinite(value))throw Error(ErrorCode::invalid_input,"World textured viewport");
    if(capture.viewport[2]<1 || capture.viewport[2]>4096 || capture.viewport[3]<1 || capture.viewport[3]>4096)
        throw Error(ErrorCode::invalid_input,"World textured viewport");
    const auto width=uint32_t(capture.viewport[2]),height=uint32_t(capture.viewport[3]);
    if(!width || !height || width>4096 || height>4096 || capture.viewport[0]!=0 || capture.viewport[1]!=0 ||
       capture.viewport[2]!=float(width) || capture.viewport[3]!=float(height))
        throw Error(ErrorCode::invalid_input,"World textured viewport");
    struct Output {std::array<float,4> position;uint32_t color;float u,v;};static_assert(sizeof(Output)==28);
    std::vector<Output> vertices;
    const TransformRows transform_rows(capture.vertex_constants);
    for(size_t offset=0;offset<capture.guest_vertices.size();offset+=24) {
        const auto* bytes=capture.guest_vertices.data()+offset;
        const auto position=scene_position(capture.native_positions,bytes,24,offset/24);Output out{};
        for(size_t column=0;column<4;++column)for(size_t row=0;row<4;++row)
            out.position[column]+=position[row]*transform_rows.m[row][column];
        out.color=attributes.rgba8(bytes+16);
        out.u=attributes.half(bytes+20);out.v=attributes.half(bytes+22);vertices.push_back(out);
    }
    // Preserve original vertices and homogeneous positions. GPU clipping and
    // perspective interpolation must happen before fragment modulation.
    std::vector<uint32_t> indices;for(const auto& triangle:scene_index_triangles(capture.native_indices,capture.guest_indices,vertices.size()))
        indices.insert(indices.end(),triangle.begin(),triangle.end());if(indices.empty())return std::nullopt;
    DrawPacket packet;packet.abi=DrawPacket::Abi::scene_textured_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;
    packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);
    packet.vertex_shader.source_hash=capture.vertex_shader_hash;packet.pixel_shader.source_hash=capture.pixel_shader_hash;
    packet.stride=28;packet.vertices.resize(vertices.size()*28);std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());
    packet.indices=std::move(indices);packet.textures.push_back(std::move(capture.texture));packet.pixel_constants.push_back(*capture.pixel_color);
    packet.width=width;packet.height=height;packet.samples=2;packet.viewport=capture.viewport;packet.scissor=*capture.scissor;
    if(elide_default_snapshots_setting()) packet.initial_clear=DrawPacket::AttachmentClear{};
    else {packet.initial_color.resize(size_t(width)*height*8);packet.initial_depth.assign(size_t(width)*height*2,1.f);}
    packet.depth_test=(capture.depth_control&2)!=0;packet.depth_write=(capture.depth_control&4)!=0;
    packet.depth_compare=DrawPacket::Compare::less_equal;
    packet.alpha_test=capture.color_control&8;packet.alpha_compare=packet.alpha_test?DrawPacket::Compare::greater:DrawPacket::Compare::always;
    packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);packet.color_write_mask=capture.color_mask;
    packet.blend=true;packet.color_blend={factor(capture.blend_control&31),factor((capture.blend_control>>8)&31),operation((capture.blend_control>>5)&7)};
    packet.alpha_blend={factor((capture.blend_control>>16)&31),factor((capture.blend_control>>24)&31),operation((capture.blend_control>>21)&7)};
    apply_scene_material_ndc_tail(packet,capture.ndc_scale,capture.ndc_offset);
    validate_packet(packet);return packet;
}

DrawPacket adapt_scene_depth_capture(SceneDepthCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    const auto attributes=scene_attributes(capture);
    if((capture.samples!=1&&capture.samples!=2)||!capture.frame||!capture.order||capture.primitive!=6||capture.index_element_size!=2||capture.position_fetch!=95||
       capture.guest_indices.empty()||capture.guest_indices.size()%2||capture.position_stride<12||
       capture.position_stride>1020||capture.guest_positions.empty()||capture.guest_positions.size()%capture.position_stride||
       capture.color_mask!=0||!scene_depth_control(capture.depth_control)||!std::isfinite(capture.ndc_offset[0])||
       !std::isfinite(capture.ndc_offset[1])||vertex_shader.spirv.empty()||pixel_shader.spirv.empty())
        throw Error(ErrorCode::invalid_input,"Scene depth capture shape/state"+capture_state_words(capture));
    if(capture.textured&&(capture.attribute_fetch!=94||(capture.attribute_stride!=16&&capture.attribute_stride!=24)||
       capture.guest_attributes.empty()||capture.guest_attributes.size()%capture.attribute_stride||
       capture.guest_attributes.size()/capture.attribute_stride!=capture.guest_positions.size()/24||capture.texture.bytes().empty()||
       capture.texture.format>TexturePacket::Format::bc3_rgba||capture.color_control!=0x8700000c))
        throw Error(ErrorCode::invalid_input,"Scene textured depth capture shape/state");
    for(const auto index:{224u,225u,226u,227u})if(!capture.vertex_constants.contains(index))
        throw Error(ErrorCode::invalid_input,"Scene depth transform constants");
    const auto width=std::uint32_t(capture.viewport[2]),height=std::uint32_t(capture.viewport[3]);
    if(!width||!height||width>4096||height>4096)throw Error(ErrorCode::invalid_input,"Scene depth viewport");
    std::vector<SkyVertex> source;
    source.reserve(capture.guest_positions.size()/capture.position_stride);
    const TransformRows transform_rows(capture.vertex_constants);
    for(std::size_t offset=0,vertex=0;offset<capture.guest_positions.size();offset+=capture.position_stride,++vertex){const auto* bytes=capture.guest_positions.data()+offset;
        const auto position=scene_position(capture.native_positions,bytes,capture.position_stride,vertex);SkyVertex value{};
        for(std::size_t column=0;column<4;++column)for(std::size_t row=0;row<4;++row)
            value[column]+=position[row]*transform_rows.m[row][column];
        if(capture.textured){const auto attribute=vertex*capture.attribute_stride+8;
            if(attribute+4>capture.guest_attributes.size())throw Error(ErrorCode::invalid_input,"Scene depth UV range");
            value[4]=attributes.half(capture.guest_attributes.data()+attribute+2);value[5]=attributes.half(capture.guest_attributes.data()+attribute);}
        source.push_back(value);}
    // A vertex whose transformed position is not finite is a triangle this draw cannot use,
    // not a draw that cannot be prepared. The clip path below already drops a triangle it
    // cannot place, and the vertex is the guest's own data - so one of these is dropped, the
    // same disposition the index clamp gives an index past the captured stream. The rejection
    // message is kept and still carries the raw guest bytes and the transform that produced it,
    // because it is what answers the layout question from data instead of re-deriving it; it
    // fires when *no* triangle survives, since a whole draw of unusable vertices is what a
    // wrong stride looks like and one unusable vertex is not.
    std::vector<bool> usable(source.size(),true);
    std::size_t unusable_count=0;
    for(std::size_t vertex=0;vertex<source.size();++vertex) {
        if(std::all_of(source[vertex].begin(),source[vertex].end(),[](float x){return std::isfinite(x);}))continue;
        usable[vertex]=false;++unusable_count;
    }
    const auto unusable_message=[&](std::size_t vertex) {
        const auto* bytes=capture.guest_positions.data()+vertex*capture.position_stride;
        static const char* const hex="0123456789abcdef";
        const auto hex_bytes=[&](const uint8_t* data,size_t count) {
            std::string text;
            for(size_t i=0;i<count;++i)text+=std::string()+hex[data[i]>>4]+hex[data[i]&15];
            return text;
        };
        const std::string raw=hex_bytes(bytes,std::min<size_t>(capture.position_stride,64));
        const std::string prefix=hex_bytes(capture.guest_positions.data(),
            std::min<size_t>(capture.guest_positions.size(),128));
        std::string transform;
        for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)
            transform+=(r||c?",":"")+lane_text(constant_float(capture.vertex_constants.at(224+r),c));
        return std::string("Scene depth nonfinite vertex index=")+std::to_string(vertex)+
            " of="+std::to_string(source.size())+" stride="+std::to_string(capture.position_stride)+
            " cpu_bound="+std::string(capture.native_positions?"yes":"no")+
            " cpu_stride="+std::to_string(capture.native_positions?capture.native_positions->stride:0)+
            " cpu_vertices="+std::to_string(capture.native_positions?capture.native_positions->values.size():0)+
            (capture.native_positions?(" dcl_stride="+std::to_string(capture.native_positions->declaration.stride_words)+
                " dcl_offset="+std::to_string(capture.native_positions->declaration.offset_words)+
                " dcl_format="+std::to_string(capture.native_positions->declaration.format)+
                " dcl_swizzle="+std::to_string(capture.native_positions->declaration.swizzle[0])+
                std::to_string(capture.native_positions->declaration.swizzle[1])+
                std::to_string(capture.native_positions->declaration.swizzle[2])+
                std::to_string(capture.native_positions->declaration.swizzle[3])+
                " dcl_endian="+std::to_string(capture.native_positions->endian)):std::string())+
            " buffer="+std::to_string(capture.guest_positions.size())+
            " raw="+raw+" prefix="+prefix+" values="+vertex_lanes(source[vertex])+" transform="+transform;
    };
    // The triangles this draw can use. Dropping is what the clip path does with a triangle it
    // cannot place; if that leaves nothing, every vertex the draw references was unusable and
    // the message above says which and what produced it.
    auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
    if(unusable_count) {
        const std::size_t first=std::size_t(std::find(usable.begin(),usable.end(),false)-usable.begin());
        std::erase_if(triangles,[&](const std::array<uint32_t,3>& t) {
            return !usable[t[0]]||!usable[t[1]]||!usable[t[2]];
        });
        if(triangles.empty())throw Error(ErrorCode::invalid_input,unusable_message(first).c_str());
    }
    struct PlainOutput{float x,y,z,a,b,c,d;};struct TexturedOutput{float x,y,z,u,v;};
    static_assert(sizeof(PlainOutput)==28&&sizeof(TexturedOutput)==20);
    std::vector<PlainOutput> plain_vertices;std::vector<TexturedOutput> textured_vertices;std::vector<std::uint32_t> indices;
    indices.reserve(triangles.size()*3);
    if(capture.textured)textured_vertices.reserve(triangles.size()*3);else plain_vertices.reserve(triangles.size()*3);
    // Measurement (native_caster_area_log): the cascade area each caster draw covers after clip and face test, to name the draw that lays a
    // plane over the near cascade (tutorial, pad-f24: 80-95% coverage where the emulator's cascade holds only the skater).
    float covered_area=0.f,z_low=1e30f,z_high=-1e30f;std::size_t emitted=0,culled=0,behind=0;
    for(const auto& triangle:triangles){std::vector<SkyVertex> polygon{source[triangle[0]],source[triangle[1]],source[triangle[2]]};
        // A caster triangle in front of the projection (w > 0 at every vertex) goes to the GPU whole: the rasterizer clips it to the cascade and its
        // depth range. The CPU clip below turned the warehouse's walls and roof - large triangles reaching far outside the cascade - into fans over
        // the whole map (pad-dv11 cascade0/1.png; native_scene_clip_off removed them, pad-clipoff, owner). Only a triangle with a vertex behind the
        // projection still needs the CPU clip, since its divided position would be meaningless.
        const bool in_front=polygon[0][3]>0.f && polygon[1][3]>0.f && polygon[2][3]>0.f;
        if(!in_front || !thps::scene_clip::CasterGpuClip())
            polygon=clip_scene_ndc(std::move(polygon),{1.f,-1.f,1.f},
                {capture.ndc_offset[0],capture.ndc_offset[1],0.f},"Scene depth");
        if(polygon.size()>=3 && (capture.raster_control&3u)) {
            // Guest face selection applies after clipping. The native vertex
            // shader's Y flip is canceled by the attachment viewport.
            const auto point=[](const auto& v){return std::array<float,2>{v[0]/v[3],v[1]/v[3]};};
            const auto a=point(polygon[0]),b=point(polygon[1]),c=point(polygon[2]);
            const float area=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
            // Measurement (native_caster_cull_flip): the winding sign of the casters' CPU face test. A single-sided roof (the tutorial warehouse's) is
            // back-facing from the sun; with the sign wrong it stays in the cascade and covers the floor, turning on and off with the camera (owner,
            // pad-dv16 packs 6-9).
            const bool front=((capture.raster_control&4u)?area<0.f:area>0.f)!=thps::scene_clip::CasterCullFlip();
            if(area==0.f || (front?(capture.raster_control&1u):(capture.raster_control&2u))){++culled;continue;}
        }
        if(!in_front)++behind;
        if(polygon.size()>=3)++emitted;
        for(std::size_t i=1;i+1<polygon.size();++i){
            const auto& a=polygon[0];const auto& b=polygon[i];const auto& c=polygon[i+1];
            covered_area+=0.5f*std::abs((b[0]/b[3]-a[0]/a[3])*(c[1]/c[3]-a[1]/a[3])-(b[1]/b[3]-a[1]/a[3])*(c[0]/c[3]-a[0]/a[3]));
            for(const auto& v:{a,b,c}){z_low=std::min(z_low,v[2]/v[3]);z_high=std::max(z_high,v[2]/v[3]);}
        }
        for(std::size_t i=1;i+1<polygon.size();++i)for(const auto& v:{polygon[0],polygon[i],polygon[i+1]}){
            indices.push_back(std::uint32_t(capture.textured?textured_vertices.size():plain_vertices.size()));
            // The guest adds its NDC half-pixel offset after the vertex export.
            // scene_depth.vert flips Y for Vulkan, so negate Y's pre-flip offset.
            const float x=v[0]/v[3]+capture.ndc_offset[0];
            const float y=v[1]/v[3]-capture.ndc_offset[1];
            if(capture.textured)textured_vertices.push_back({x,y,v[2]/v[3],v[4],v[5]});
            else plain_vertices.push_back({x,y,v[2]/v[3],0,0,0,0});}}
    if(thps::scene_clip::CasterAreaLog() && covered_area>1.f) {   // NDC is 2x2: more than a quarter of the cascade
        static std::atomic<std::uint32_t> logged{0};
        if(logged.fetch_add(1,std::memory_order_relaxed)<400u)
            std::fprintf(stderr,"native caster area: order=%llu vs=%016llX ps=%016llX raster=%08X textured=%d triangles=%zu emitted=%zu culled=%zu behind=%zu "
                         "area=%.3f z=%.4f..%.4f\n",(unsigned long long)capture.order,(unsigned long long)capture.vertex_shader_hash,
                         (unsigned long long)capture.pixel_shader_hash,capture.raster_control,int(capture.textured),triangles.size(),emitted,culled,behind,
                         covered_area,z_low,z_high);
        // The vertex behind an absurd extent, every lane finite (pad-area: z/w to 1e35 on 4A38 casters; w is not near zero, pad-tinyw).
        static std::atomic<std::uint32_t> described{0};
        if(!(z_low>=-4.f && z_high<=4.f) && described.fetch_add(1,std::memory_order_relaxed)<12u)
            for(const auto& t:triangles){
                const auto found=std::find_if(t.begin(),t.end(),[&](uint32_t i){const auto& v=source[i];return v[3]>0.f && !(std::abs(v[2]/v[3])<=4.f && std::abs(v[0]/v[3])<=1e3f && std::abs(v[1]/v[3])<=1e3f);});
                if(found==t.end())continue;
                std::fprintf(stderr,"native caster area: absurd vertex %s\n",unusable_message(*found).c_str());
                break;
            }
    }
    if(indices.empty()){indices={0,0,0};if(capture.textured)textured_vertices.push_back({2,2,1,0,0});else plain_vertices.push_back({2,2,1,0,0,0,0});}
    DrawPacket packet;packet.abi=capture.textured?DrawPacket::Abi::scene_depth_textured_v2:DrawPacket::Abi::scene_depth_v1;
    packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);
    packet.vertex_shader.source_hash=capture.vertex_shader_hash;packet.pixel_shader.source_hash=capture.pixel_shader_hash;
    packet.stride=capture.textured?20:28;packet.vertices.resize(capture.textured?textured_vertices.size()*20:plain_vertices.size()*28);
    if(capture.textured)std::memcpy(packet.vertices.data(),textured_vertices.data(),packet.vertices.size());else std::memcpy(packet.vertices.data(),plain_vertices.data(),packet.vertices.size());
    packet.indices=std::move(indices);if(capture.textured)packet.textures.push_back(std::move(capture.texture));packet.width=width;packet.height=height;packet.samples=capture.samples;
    packet.viewport={0,0,float(width),float(height),0,1};packet.scissor={0,0,int(width),int(height)};
    if(elide_default_snapshots_setting()) packet.initial_clear=DrawPacket::AttachmentClear{};
    else {packet.initial_color.resize(std::size_t(width)*height*packet.samples*4);packet.initial_depth.resize(std::size_t(width)*height*packet.samples,1.f);}
    packet.depth_test=true;packet.depth_write=true;packet.depth_compare=DrawPacket::Compare::less_equal;packet.color_write_mask=0;
    packet.depth_bias_constant_factor=capture.depth_bias_constant_factor;
    packet.depth_bias_slope_factor=capture.depth_bias_slope_factor;
    // The SDK enables depth clamp when the title disables clipping (PA_CL_CLIP_CNTL.clip_disable): a caster between the light and the near plane
    // is flattened onto it rather than cut away. Clipping it instead lost the tutorial warehouse's roof from the cascade at some camera angles.
    packet.depth_clamp=(capture.clip_control&(1u<<16))!=0;
    if(capture.textured){packet.alpha_test=true;packet.alpha_compare=DrawPacket::Compare::greater;packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);}
    validate_packet(packet);return packet;
}

// Throws when the polygon was fully clipped. The dispatch uses the prepare form
// and records that case as a no-op; this wrapper exists for the callers that
// really do need a packet - the offline replay and the material-pass bridge.
DrawPacket adapt_scene_atmosphere_capture(SceneAtmosphereCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    auto packet=prepare_scene_atmosphere_capture(std::move(capture),std::move(vertex_shader),std::move(pixel_shader));
    if(!packet)throw Error(ErrorCode::invalid_input,"Scene atmosphere fully clipped");
    return std::move(*packet);
}
std::optional<DrawPacket> prepare_scene_atmosphere_capture(SceneAtmosphereCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    const auto attributes=scene_attributes(capture);
    if(!capture.frame||!capture.order||capture.primitive!=6||capture.index_element_size!=2||capture.vertex_fetch!=95||
       capture.guest_indices.empty()||capture.guest_indices.size()%2||capture.guest_vertices.empty()||capture.guest_vertices.size()%40||
       vertex_shader.spirv.empty()||pixel_shader.spirv.empty())throw Error(ErrorCode::invalid_input,"Scene atmosphere capture shape/state");
    for(const auto& texture:capture.textures)if(texture.bytes().empty()||texture.format>TexturePacket::Format::r32_float)
        throw Error(ErrorCode::invalid_input,"Scene atmosphere texture");
    for(const auto index:{0u,155u,224u,225u,226u,227u,253u,254u,255u})if(!capture.vertex_constants.contains(index))
        throw Error(ErrorCode::invalid_input,"Scene atmosphere vertex constants");
    if(capture.vertex_shader_hash==0xBAFD836703B3EE5Aull)
        for(const auto index:{1u,2u,3u,4u,5u,6u,7u})if(!capture.vertex_constants.contains(index))
            throw Error(ErrorCode::invalid_input,"Scene atmosphere BAFD vertex constants");
    const auto width=std::uint32_t(capture.viewport[2]),height=std::uint32_t(capture.viewport[3]);
    if(!width||!height||width>4096||height>4096)throw Error(ErrorCode::invalid_input,"Scene atmosphere viewport");
    using AtmosphereVertex=std::array<float,12>;std::vector<AtmosphereVertex> source;
    for(std::size_t offset=0;offset<capture.guest_vertices.size();offset+=40){const auto* bytes=capture.guest_vertices.data()+offset;
        const auto position=scene_position(capture.native_positions,bytes,40,offset/40);AtmosphereVertex value{};
        if(capture.vertex_shader_hash==0xBAFD836703B3EE5Aull) {
            // Preserve the retail shader's four separate vector instructions.
            // Xenos multiply also canonicalizes either signed-zero operand to +0.
            const auto mul=[](float a,float b){volatile float product=(a==0.f||b==0.f)?0.f:a*b;return product;};
            const auto& c224=capture.vertex_constants.at(224);const auto& c225=capture.vertex_constants.at(225);
            const auto& c226=capture.vertex_constants.at(226);const auto& c227=capture.vertex_constants.at(227);
            std::array<float,4> r5{
                mul(position[1],constant_float(c225,3)),mul(position[1],constant_float(c225,2)),
                mul(position[1],constant_float(c225,1)),mul(position[1],constant_float(c225,0))};
            r5={mul(position[0],constant_float(c224,0))+r5[3],mul(position[0],constant_float(c224,2))+r5[1],
                mul(position[0],constant_float(c224,3))+r5[0],mul(position[0],constant_float(c224,1))+r5[2]};
            r5={mul(position[2],constant_float(c226,1))+r5[3],mul(position[2],constant_float(c226,2))+r5[1],
                mul(position[2],constant_float(c226,0))+r5[0],mul(position[2],constant_float(c226,3))+r5[2]};
            value[0]=r5[2]+constant_float(c227,0);value[1]=r5[0]+constant_float(c227,1);
            value[2]=r5[1]+constant_float(c227,2);value[3]=r5[3]+constant_float(c227,3);
        } else {
            for(std::size_t column=0;column<4;++column)for(std::size_t row=0;row<4;++row)
                value[column]+=position[row]*constant_float(capture.vertex_constants.at(224+row),column);
        }
        // vf95 is k8in32. After FMT_8_8_8_8 unpacking and the retail
        // r4.zyxw destination swizzle, RGBA is guest bytes 21,22,23,20.
        attributes.color(bytes+20,value.data()+4);
        const auto c=[&](std::uint32_t index,std::size_t word){return constant_float(capture.vertex_constants.at(index),word);};
        const bool alternate=capture.vertex_shader_hash==0x59F026591AE87B4Bull;
        if(alternate) {
            const float phase=c(0,0)*c(254,1);
            value[8]=attributes.half(bytes+24)+signed_fraction(phase)*c(254,2);
            value[9]=attributes.half(bytes+26);
        } else {
            // BAFD instructions 20--75 animate both lanes of o1.xy through
            // independent fractional sine phases before adding the
            // source half2. o1.zw remains the second source half2.
            // Instruction 37 is scalar frcs: x-floor(x), also for x<0.
            // The later UV wraps use separate abs/frc/sign operations.
            const float raw_phase_x=(c(6,0)*c(155,0)+c(7,0))*c(254,3)+c(254,0);
            const float phase_x=raw_phase_x-std::floor(raw_phase_x);
            const float x=c(4,0)*c(155,0)+std::sin(phase_x*c(254,2)+c(254,1))*c(5,0);
            const float phase_y=(c(2,0)*c(155,0)+c(3,0))*c(254,3)+c(254,0);
            const float y=c(0,0)*c(155,0)+std::sin((phase_y-std::floor(phase_y))*c(254,2)+c(254,1))*c(1,0);
            value[8]=attributes.half(bytes+24)+signed_fraction(y*c(255,0))*c(253,3);
            value[9]=attributes.half(bytes+26)+signed_fraction(x*c(255,0))*c(253,3);
        }
        value[10]=attributes.half(bytes+28);value[11]=attributes.half(bytes+30);
        const auto raw=value;
        value[0]=raw[0]*capture.ndc_scale[0]+raw[3]*capture.ndc_offset[0];
        value[1]=-(raw[1]*capture.ndc_scale[1]+raw[3]*capture.ndc_offset[1]);
        value[2]=raw[2]*capture.ndc_scale[2]+raw[3]*capture.ndc_offset[2];
        source.push_back(value);}
    const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
    struct Output{float x,y,z,w;std::uint32_t color;float u0,v0,u1,v1;};static_assert(sizeof(Output)==36);
    std::vector<Output> vertices;std::vector<std::uint32_t> indices;
    for(const auto& triangle:triangles){std::vector<AtmosphereVertex> polygon{source[triangle[0]],source[triangle[1]],source[triangle[2]]};
        // Keep homogeneous source vertices so Vulkan performs clipping and
        // perspective interpolation at raster precision, as the guest does.
        auto clipped=polygon;
        clipped=clip_vertex(std::move(clipped),[](const auto& v){return v[0]+v[3];});clipped=clip_vertex(std::move(clipped),[](const auto& v){return v[3]-v[0];});
        clipped=clip_vertex(std::move(clipped),[](const auto& v){return v[1]+v[3];});clipped=clip_vertex(std::move(clipped),[](const auto& v){return v[3]-v[1];});
        clipped=clip_vertex(std::move(clipped),[](const auto& v){return v[2];});clipped=clip_vertex(std::move(clipped),[](const auto& v){return v[3]-v[2];});
        if(clipped.size()>=3 && (capture.raster_control&3u)) {
            // Xenia's native-attachment viewport orientation cancels the
            // authored vertex shader's Y flip for front-face classification.
            const auto point=[](const auto& v){return std::array<float,2>{v[0]/v[3],v[1]/v[3]};};
            const auto a=point(clipped[0]),b=point(clipped[1]),c=point(clipped[2]);
            const float area=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
            const bool front=(capture.raster_control&4u)?area<0.f:area>0.f;
            if(area==0.f || (front?(capture.raster_control&1u):(capture.raster_control&2u)))continue;
        }
        for(std::size_t i=1;i+1<polygon.size();++i)for(const auto& v:{polygon[0],polygon[i],polygon[i+1]}){
            const auto channel=[](float x){return uint32_t(std::lround(std::clamp(x,0.f,1.f)*255.f));};
            const uint32_t color=channel(v[4])|(channel(v[5])<<8)|(channel(v[6])<<16)|(channel(v[7])<<24);
            indices.push_back(std::uint32_t(vertices.size()));vertices.push_back({v[0],v[1],v[2],v[3],color,v[8],v[9],v[10],v[11]});}}
    // Leaves as a no-op rather than an error. The other three fully-clipped
    // families do: a polygon the audited clipping convention removed entirely is
    // not unsupported state, and refusing it made the draw unprepared, which
    // fails publication for the whole frame. The shape and state checks above
    // still throw - those are not clipping.
    if(indices.empty())return std::nullopt;
    DrawPacket packet;packet.abi=DrawPacket::Abi::scene_atmosphere_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;
    packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;
    packet.pixel_shader.source_hash=capture.pixel_shader_hash;packet.stride=36;packet.vertices.resize(vertices.size()*36);std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());
    packet.indices=std::move(indices);for(auto& texture:capture.textures)packet.textures.push_back(std::move(texture));packet.width=width;packet.height=height;packet.samples=2;
    packet.viewport={0,0,float(width),float(height),0,1};packet.scissor={0,0,int(width),int(height)};
    if(elide_default_snapshots_setting()) packet.initial_clear=DrawPacket::AttachmentClear{};
    else {packet.initial_color.resize(std::size_t(width)*height*2*4);packet.initial_depth.resize(std::size_t(width)*height*2,1.f);}
    packet.depth_test=capture.depth_control&2;packet.depth_write=capture.depth_control&4;
    packet.alpha_test=capture.color_control&8;packet.blend=true;packet.depth_compare=compare((capture.depth_control>>4)&7);
    packet.alpha_compare=compare(capture.color_control&7);packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);
    packet.color_blend={factor(capture.blend_control&31),factor((capture.blend_control>>8)&31),operation((capture.blend_control>>5)&7)};
    packet.alpha_blend={factor((capture.blend_control>>16)&31),factor((capture.blend_control>>24)&31),operation((capture.blend_control>>21)&7)};
    packet.color_write_mask=capture.color_mask;validate_packet(packet);return packet;
}

static DrawPacket adapt_scene_material_capture_untransformed(SceneMaterialCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    const auto attributes=scene_attributes(capture);
    const bool compact_lit=capture.vertex_shader_hash==0x1A807CB5CAF9350Eull&&
        capture.pixel_shader_hash==0xB6CE960981B58CC2ull;
    const bool simple_lit=capture.vertex_shader_hash==0x7AA3E7438F0570A9ull&&
        (capture.pixel_shader_hash==0xC7D3012D35182136ull||capture.pixel_shader_hash==0xDB8B041AD72C44A9ull);
    const bool reflective=capture.vertex_shader_hash==0xBAB3EAA3371DBD7Bull&&capture.pixel_shader_hash==0xA2300AF1AA66DC54ull;
    const bool cinematic=capture.vertex_shader_hash==0x1CBFF704987E8BC9ull&&capture.pixel_shader_hash==0xFBB69C4CC944E9F2ull;
    const bool retail_a564=capture.vertex_shader_hash==0x0A56446023493031ull&&capture.pixel_shader_hash==0x83EDDE918C18FD73ull;
    if(!capture.frame||!capture.order||capture.primitive!=6||capture.index_element_size!=2||capture.attribute_fetch!=94||capture.position_fetch!=95||
       (capture.attribute_stride!=16&&capture.attribute_stride!=20&&capture.attribute_stride!=24&&capture.attribute_stride!=32)||capture.guest_indices.empty()||capture.guest_indices.size()%2||
       capture.guest_attributes.empty()||capture.guest_attributes.size()%capture.attribute_stride||capture.guest_positions.empty()||capture.guest_positions.size()%24||
       capture.guest_attributes.size()/capture.attribute_stride!=capture.guest_positions.size()/24||
       vertex_shader.spirv.empty()||pixel_shader.spirv.empty())throw Error(ErrorCode::invalid_input,"Scene material capture shape");
    // Split out of the shape condition above so this one names itself. It is the whole of what
    // remains in the factory sweep - 171 refusals, one class - and the question it asks is a
    // routing one: scene_material_7410 declares fetches 0..6 plus the two native shadow
    // cascades, so its seven maps do not fit the six descriptor slots this staging admits. A
    // bare "capture shape" cannot say whether that or a vertex count is the term that fired.
    const std::uint32_t admitted=capture.declared_textures?capture.declared_textures:6u;
    if(capture.textures.size()<(compact_lit?3u:4u)||capture.textures.size()>admitted)
        throw Error(ErrorCode::invalid_input,("Scene material texture count "
            +std::to_string(capture.textures.size())+" admitted "+(compact_lit?"3..":"4..")
            +std::to_string(admitted)+(capture.declared_textures?" declared by the recipe"
            :" (no declaration; the historical six)")
            +refused_pair(capture.vertex_shader_hash,capture.pixel_shader_hash)).c_str());
    const bool swap=capture.vertex_shader_hash==0x0A56446023493031ull&&capture.pixel_shader_hash==0x83EDDE918C18FD73ull||
                    capture.vertex_shader_hash==0x7AA3E7438F0570A9ull&&capture.pixel_shader_hash==0x2F3A906149E98635ull||reflective;
    if(swap)std::swap(capture.textures[0],capture.textures[1]);
    // The four positional format terms - bc5 first, colour after - were a claim about which map
    // is a normal map, and the draw's own shader is the authority on that, not its compression.
    // scene_material_7410's material binds seven maps and every one is bc1: the guest stored its
    // normal in DXT1, which is legal, decodable, and indistinguishable by format from the colour
    // maps beside it. What this path needs is that every staged texture is a format it decodes,
    // which is exactly what the three family loops below already require - so the terms were
    // narrower than their siblings for no reason the renderer acts on.
    const auto decodable=[](TexturePacket::Format format) {
        return format==TexturePacket::Format::bc1_rgba||format==TexturePacket::Format::bc3_rgba||
               format==TexturePacket::Format::bc5_unorm||format==TexturePacket::Format::rgba8;
    };
    if(!compact_lit&&!simple_lit&&!reflective&&[&] {
        for(size_t index=0;index<4&&index<capture.textures.size();++index)
            if(!decodable(capture.textures[index].format))return true;
        return false;
    }()) {
        // Which of the four, and what it carried. The positional format set is a claim about
        // the family, so a refusal that names neither the index nor the format cannot say
        // which of the four it is or whether one arrived absent.
        std::ostringstream message;
        message<<"Scene material texture family";
        // Every slot, not just the four positional ones. The staging now lists the fetches the
        // recipe names in ascending order, so index i is fetch i, and whether a normal map
        // exists anywhere in the list is the question this refusal has to answer.
        for(size_t index=0;index<capture.textures.size();++index)
            message<<" ["<<index<<"]="<<int(capture.textures[index].format);
        message<<refused_pair(capture.vertex_shader_hash,capture.pixel_shader_hash);
        throw Error(ErrorCode::invalid_input,message.str().c_str());
    }
    if(compact_lit) for(const auto& texture:capture.textures)
        if(texture.format!=TexturePacket::Format::bc1_rgba&&texture.format!=TexturePacket::Format::bc3_rgba&&
           texture.format!=TexturePacket::Format::bc5_unorm&&texture.format!=TexturePacket::Format::rgba8)
            throw Error(ErrorCode::invalid_input,"Compact lit texture family");
    if(simple_lit) for(const auto& texture:capture.textures)
        if(texture.format!=TexturePacket::Format::bc1_rgba&&texture.format!=TexturePacket::Format::bc3_rgba&&
           texture.format!=TexturePacket::Format::bc5_unorm&&texture.format!=TexturePacket::Format::rgba8)
            throw Error(ErrorCode::invalid_input,"Simple lit texture family");
    if(reflective) for(const auto& texture:capture.textures)
        if(texture.format!=TexturePacket::Format::bc1_rgba&&texture.format!=TexturePacket::Format::bc3_rgba&&
           texture.format!=TexturePacket::Format::bc5_unorm&&texture.format!=TexturePacket::Format::rgba8)
            throw Error(ErrorCode::invalid_input,"Reflective texture family");
    // The three family loops above all admit rgba8 and bc5 beside the two compressed colour
    // formats. This loop admitted only the compressed pair, so a sampled authored map carrying
    // rgba8 refused here for a format the compact, simple and reflective paths already decode:
    // scene_material_83ed.frag.spv declares an image at binding 6, which is fetch 3, and the
    // capture appends that fetch. The inconsistency was the bug, not the texture - 470
    // refusals over three pairs, every one a binding its own fragment declares.
    for(size_t index=4;index<capture.textures.size();++index)
        if(capture.textures[index].format!=TexturePacket::Format::bc1_rgba&&
           capture.textures[index].format!=TexturePacket::Format::bc3_rgba&&
           capture.textures[index].format!=TexturePacket::Format::bc5_unorm&&
           capture.textures[index].format!=TexturePacket::Format::rgba8)
            throw Error(ErrorCode::invalid_input,("Scene material optional texture family ["
                +std::to_string(index)+"]="+std::to_string(int(capture.textures[index].format))
                +refused_pair(capture.vertex_shader_hash,capture.pixel_shader_hash)).c_str());
    // Keep the statically declared fetch 3 and 4 descriptor slots valid when
    // this shader family omits them. The admitted programs do not sample those
    // slots; fetch 13 remains the authored material map used by their ALU.
    while(capture.textures.size()<6)capture.textures.push_back(capture.textures[compact_lit?2:3]);
    for(unsigned i=0;i<2;++i){TexturePacket shadow;shadow.width=shadow.height=1;shadow.row_bytes=4;shadow.format=TexturePacket::Format::d24fs8_bits;
        shadow.rgba.resize(4);capture.textures.push_back(std::move(shadow));}
    const auto width=std::uint32_t(capture.viewport[2]),height=std::uint32_t(capture.viewport[3]);
    if(!width||!height||width>4096||height>4096)throw Error(ErrorCode::invalid_input,"Scene material viewport");
    const bool five_uv_shader=capture.vertex_shader_hash==0x96F25390C28C87E3ull||
                              capture.vertex_shader_hash==0x1A1DAC5EAE5A0774ull;
    bool fifth_uv_authored=five_uv_shader&&capture.attribute_stride>=24;
    if(fifth_uv_authored) for(std::size_t vertex=0;vertex<capture.guest_attributes.size()/capture.attribute_stride;++vertex) {
        const auto* fifth=capture.guest_attributes.data()+vertex*capture.attribute_stride+20;
        if(!std::isfinite(attributes.half(fifth))||!std::isfinite(attributes.half(fifth+2))) {fifth_uv_authored=false;break;}
    }
    using MaterialVertex=std::array<float,40>;std::vector<MaterialVertex> source;
    auto transform=[&](const std::array<float,4>& input,std::uint32_t base){std::array<float,4> output{};
        for(std::size_t column=0;column<4;++column)for(std::size_t row=0;row<4;++row)
            output[column]+=input[row]*constant_float(capture.vertex_constants[base+row],column);return output;};
    for(std::size_t offset=0,vertex=0;offset<capture.guest_positions.size();offset+=24,++vertex){const auto* bytes=capture.guest_positions.data()+offset;
        const auto position=scene_position(capture.native_positions,bytes,24,vertex);MaterialVertex value{};
        const auto clip_position=transform(position,224),world=transform(position,220),shadow0=transform(world,144),shadow1=transform(world,148);
        if(!compact_lit&&(shadow0[3]==0||shadow1[3]==0))throw Error(ErrorCode::invalid_input,"Scene material shadow projection W");
        std::copy(clip_position.begin(),clip_position.end(),value.begin());
        if(capture.vertex_shader_hash==0xA6C61FE21ED264EEull) {
            // The translated A6C6 vertex tail applies the captured NDC
            // scale/offset after c224--c227. The authored vertex shader flips
            // Y later, so store its pre-flip position here.
            value[0]=clip_position[0]*capture.ndc_scale[0]+clip_position[3]*capture.ndc_offset[0];
            value[1]=-(clip_position[1]*capture.ndc_scale[1]+clip_position[3]*capture.ndc_offset[1]);
            value[2]=clip_position[2]*capture.ndc_scale[2]+clip_position[3]*capture.ndc_offset[2];
        }
        if(compact_lit||simple_lit||reflective||retail_a564) {
            const auto* color=capture.guest_attributes.data()+vertex*capture.attribute_stride;
            attributes.color(color,value.data()+4);
        } else value[4]=value[5]=value[6]=value[7]=1.f;
        const auto uv=vertex*capture.attribute_stride+4;if(uv+12>capture.guest_attributes.size())throw Error(ErrorCode::invalid_input,"Scene material UV range");
        const size_t uv_pairs=(capture.attribute_stride-4)/4;
        // The common 8-in-32 fetch endian reverses the two packed halves, and
        // the retail yx destination reverses them again. Decode the complete
        // fetch operation here, leaving authored (u,v) order intact.
        for(size_t pair=0;pair<uv_pairs;++pair) {
            value[8+pair*2]=attributes.half(capture.guest_attributes.data()+uv+pair*4);
            value[9+pair*2]=attributes.half(capture.guest_attributes.data()+uv+pair*4+2);
            if(pair==4&&!fifth_uv_authored)value[16]=value[17]=0.f;
        }
        if(capture.vertex_shader_hash==0x71C205B096F13FA5ull) {
            const float u=value[14],v=value[15];
            value[14]=constant_float(capture.vertex_constants[0],0)*u+constant_float(capture.vertex_constants[0],1)*v+constant_float(capture.vertex_constants[0],3);
            value[15]=constant_float(capture.vertex_constants[1],0)*u+constant_float(capture.vertex_constants[1],1)*v+constant_float(capture.vertex_constants[1],3);
            value[16]=value[17]=0.f;
        } else if(cinematic) {
            const float u=value[14],v=value[15];
            value[16]=constant_float(capture.vertex_constants[0],0)*u+constant_float(capture.vertex_constants[0],1)*v+constant_float(capture.vertex_constants[0],3);
            value[17]=constant_float(capture.vertex_constants[1],0)*u+constant_float(capture.vertex_constants[1],1)*v+constant_float(capture.vertex_constants[1],3);
        } else if(five_uv_shader) {
            // These programs form o1.zw from the fourth pair through c0/c1,
            // and o2.xy from the fifth pair through c2/c3.
            const auto transform_uv=[&](size_t pair,uint32_t first_constant) {
                const float u=value[pair],v=value[pair+1];
                value[pair]=constant_float(capture.vertex_constants[first_constant],0)*u+
                    constant_float(capture.vertex_constants[first_constant],1)*v+
                    constant_float(capture.vertex_constants[first_constant],3);
                value[pair+1]=constant_float(capture.vertex_constants[first_constant+1],0)*u+
                    constant_float(capture.vertex_constants[first_constant+1],1)*v+
                    constant_float(capture.vertex_constants[first_constant+1],3);
            };
            transform_uv(14,0);transform_uv(16,2);
        } else if(capture.attribute_stride<24) {
            value[14]=value[10];value[15]=value[11];value[16]=value[8];value[17]=value[9];
        }
        const auto normal=attributes.direction(bytes+12);
        const auto direction=[&](const std::array<float,3>& input,std::uint32_t base) {std::array<float,3> output{};
            for(std::size_t column=0;column<3;++column)for(std::size_t row=0;row<3;++row)
                output[column]+=input[row]*constant_float(capture.vertex_constants[base+row],column);return output;};
        if(compact_lit) {
            auto n=direction(normal,216);const float length=std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
            if(length>0)for(auto& component:n)component/=length;
            const auto p=direction({position[0],position[1],position[2]},216);
            for(std::size_t i=0;i<3;++i){value[22+i]=n[i];value[25+i]=p[i]+constant_float(capture.vertex_constants[219],i);}
            value[28]=0.f;value[29]=value[30]=value[31]=0.f;
        } else {
            const auto material_position=direction({position[0],position[1],position[2]},216);
            value[18]=.5f+.5f*shadow0[0]/shadow0[3];value[19]=.5f-.5f*shadow0[1]/shadow0[3];value[20]=shadow0[2]/shadow0[3];
            value[21]=.5f+.5f*shadow1[0]/shadow1[3];value[22]=.5f-.5f*shadow1[1]/shadow1[3];value[23]=shadow1[2]/shadow1[3];
            // The three packed directions this branch reconstructs, taken from the declaration
            // in order - the same rule the shape-lit path follows for its normal and tangent.
            // The seven-map materials declare one format-16 field at byte 12; bytes 16 and 20
            // are the rest of a 24-byte stride the guest never named, so the reads that stood
            // here were reading padding as a normal and the reader refused them. Where the
            // declaration carries no second or third field the varying is zero, which is the
            // answer the shape-lit tangent already gets from the same evidence.
            //
            // A capture that carries no prepared declaration at all keeps the three fixed
            // offsets. That is not the same case: the reader serves such a capture from its own
            // defaults, so the offsets are the only description available, and removing the
            // fallback moved values the fixture assertions pin - which is how this was caught.
            std::array<std::array<float,3>,3> packed_directions{};
            std::size_t packed_seen=0;
            if(capture.native_attributes)
                for(const auto& field:capture.native_attributes->fields) {
                    if(field.declaration.format!=16 || packed_seen>=3u)continue;
                    packed_directions[packed_seen++]=attributes.direction(
                        bytes+std::size_t(field.declaration.offset_words)*4);
                }
            if(!packed_seen) {
                packed_directions[0]=attributes.direction(bytes+12);
                packed_directions[1]=attributes.direction(bytes+16);
                packed_directions[2]=attributes.direction(bytes+20);
            }
            const auto retail_o5_xyz=direction(packed_directions[0],216),
                       retail_o4_xyz=direction(packed_directions[1],216),
                       retail_o3_xyz=direction(packed_directions[2],216);
            for(std::size_t i=0;i<3;++i){value[24+i]=retail_o3_xyz[i];value[28+i]=retail_o4_xyz[i];value[32+i]=retail_o5_xyz[i];}
            value[27]=constant_float(capture.vertex_constants[219],0)+material_position[0];
            value[31]=constant_float(capture.vertex_constants[219],1)+material_position[1];
            value[35]=constant_float(capture.vertex_constants[219],2)+material_position[2];
        }
        for(std::size_t i=0;i<3;++i)value[36+i]=value[27]*constant_float(capture.vertex_constants[156],i)-
            value[35]*constant_float(capture.vertex_constants[157],i)+value[31]*constant_float(capture.vertex_constants[158],i)+
            constant_float(capture.vertex_constants[159],i);
        value[39]=1.f;
        if(capture.vertex_shader_hash==0xA6C61FE21ED264EEull||retail_a564||
           capture.vertex_shader_hash==0x71C205B096F13FA5ull||
           capture.vertex_shader_hash==0x1A1DAC5EAE5A0774ull) {
            // These vertex programs write the shadow factor from the first
            // packed direction and c140, floored by c255.z. A564 exports the
            // result in o6.w; the other admitted variants use o7.w.
            const auto shadow_normal=direction(normal,220);
            const float shadow_dot=shadow_normal[0]*constant_float(capture.vertex_constants[140],0)+
                shadow_normal[1]*constant_float(capture.vertex_constants[140],1)+
                shadow_normal[2]*constant_float(capture.vertex_constants[140],2);
            value[39]=std::max(shadow_dot,constant_float(capture.vertex_constants[255],2));
        }
        source.push_back(value);}
    const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size(),capture.index_offset);
    struct Output{float x,y,z,w;std::uint32_t color;std::array<float,32> values;};static_assert(sizeof(Output)==148);
    std::vector<Output> vertices;std::vector<std::uint32_t> indices;
    for(const auto& triangle:triangles){std::vector<MaterialVertex> polygon{source[triangle[0]],source[triangle[1]],source[triangle[2]]};
        // A6C6 already applied the tail while building source vertices.
        // Other split-stream families retain raw coordinates for source culling.
        const bool transformed=capture.vertex_shader_hash==0xA6C61FE21ED264EEull;
        polygon=clip_scene_ndc(std::move(polygon),
            transformed?std::array<float,3>{1.f,-1.f,1.f}:capture.ndc_scale,
            transformed?std::array<float,3>{}:capture.ndc_offset);
        if(polygon.size()>=3 && (capture.raster_control&3u)) {
            // Cull in guest clip space after clipping; the native Y flip and
            // attachment viewport cancel, as on the depth-material path.
            const auto point=[](const auto& v){return std::array<float,2>{v[0]/v[3],v[1]/v[3]};};
            const auto a=point(polygon[0]),b=point(polygon[1]),c=point(polygon[2]);
            const float area=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
            const bool front=(capture.raster_control&4u)?area<0.f:area>0.f;
            if(area==0.f || (front?(capture.raster_control&1u):(capture.raster_control&2u)))continue;
        }
        for(std::size_t i=1;i+1<polygon.size();++i)for(const auto& v:{polygon[0],polygon[i],polygon[i+1]}){Output output{v[0],v[1],v[2],v[3],(compact_lit||simple_lit||reflective||retail_a564)?pack_unorm4x8({v[4],v[5],v[6],v[7]}):0xffffffffu,{}};
            std::copy(v.begin()+8,v.end(),output.values.begin());indices.push_back(std::uint32_t(vertices.size()));vertices.push_back(output);}}
    if(indices.empty())throw Error(ErrorCode::invalid_input,"Scene material fully clipped");
    DrawPacket packet;packet.abi=DrawPacket::Abi::scene_material_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;
    packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;
    packet.pixel_shader.source_hash=capture.pixel_shader_hash;packet.stride=148;packet.vertices.resize(vertices.size()*148);std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());
    packet.indices=std::move(indices);packet.textures=std::move(capture.textures);
    packet.vertex_constants.assign(capture.vertex_constants.begin(),capture.vertex_constants.end());
    packet.pixel_constants.assign(capture.pixel_constants.begin(),capture.pixel_constants.end());
    packet.width=width;packet.height=height;packet.samples=2;packet.viewport={0,0,float(width),float(height),0,1};packet.scissor={0,0,int(width),int(height)};
    if(capture.elide_default_snapshots) packet.initial_clear=DrawPacket::AttachmentClear{};
    else {packet.initial_color.resize(std::size_t(width)*height*2*4);packet.initial_depth.resize(std::size_t(width)*height*2,1.f);}
    packet.color_write_mask=capture.color_mask&15;packet.depth_test=capture.depth_control&2;packet.depth_write=capture.depth_control&4;
    packet.depth_compare=compare((capture.depth_control>>4)&7);packet.alpha_test=capture.color_control&8;
    packet.alpha_compare=packet.alpha_test?compare(capture.color_control&7):DrawPacket::Compare::always;
    packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);
    packet.blend=true;packet.color_blend={factor(capture.blend_control&31),factor((capture.blend_control>>8)&31),operation((capture.blend_control>>5)&7)};
    packet.alpha_blend={factor((capture.blend_control>>16)&31),factor((capture.blend_control>>24)&31),operation((capture.blend_control>>21)&7)};
    validate_packet(packet);return packet;
}

std::atomic<std::uint64_t> g_scene_conversion_ns[12]{};
bool& convert_quiet_setting() {static bool on=false;return on;}
namespace {
struct ConversionClock {
    std::size_t phase;
    // native_convert_quiet: no clock read and nothing added (the stage times are then zero in the log).
    bool on=!convert_quiet_setting();
    std::chrono::steady_clock::time_point started=on?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    explicit ConversionClock(std::size_t p):phase(p) {}
    ~ConversionClock() {
        if(!on) return;
        g_scene_conversion_ns[phase].fetch_add(std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now()-started).count()),std::memory_order_relaxed);
    }
};
}
DrawPacket adapt_scene_material_capture(SceneMaterialCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    const auto scale=capture.ndc_scale,offset=capture.ndc_offset;
    const bool tail_already_applied=capture.vertex_shader_hash==0xA6C61FE21ED264EEull;
    std::optional<DrawPacket> built;
    {
        ConversionClock untransformed(3);
        built.emplace(adapt_scene_material_capture_untransformed(std::move(capture),std::move(vertex_shader),std::move(pixel_shader)));
    }
    DrawPacket packet=std::move(*built);
    if(!tail_already_applied) {
        ConversionClock tail(4);
        apply_scene_material_ndc_tail(packet,scale,offset);
    }
    return packet;
}

namespace {
template<class V> std::vector<V> clip_environment(std::vector<V> input,auto distance,
    const char* const context) {
    std::vector<V> output;
    for(size_t i=0;i<input.size();++i) {
        const auto& a=input[i];const auto& b=input[(i+1)%input.size()];
        if(!std::all_of(a.begin(),a.end(),[](float x){return std::isfinite(x);}))
            throw Error(ErrorCode::invalid_input,(std::string(context)+" nonfinite transformed vertex index="+
                std::to_string(i)+" values="+vertex_lanes(a)).c_str());
        const float da=distance(a),db=distance(b);
        if(!std::isfinite(da) || !std::isfinite(db))
            throw Error(ErrorCode::invalid_input,(std::string(context)+" nonfinite clip distance index="+
                std::to_string(i)+" values="+vertex_lanes(a)+" distances="+lane_text(da)+","+lane_text(db)).c_str());
        const bool ai=da>=0,bi=db>=0;
        if(ai)output.push_back(a);
        if(ai!=bi) {
            if(!std::isfinite(da-db))throw Error(ErrorCode::invalid_input,std::string(context)+" clip distance overflow");
            const float amount=da/(da-db);V v{};
            for(size_t j=0;j<v.size();++j)v[j]=a[j]+amount*(b[j]-a[j]);
            if(!std::all_of(v.begin(),v.end(),[](float x){return std::isfinite(x);}))
                throw Error(ErrorCode::invalid_input,std::string(context)+" nonfinite clip intersection");
            output.push_back(v);
        }
    }
    return output;
}
template<class V> std::vector<V> clip_scene_ndc(std::vector<V> input,
    const std::array<float,3>& scale,const std::array<float,3>& offset,
    const char* const context) {
    // Measurement (`native_scene_clip_off`): keep every triangle, so a draw that reappears was removed by this test and not by the title.
    if (thps::scene_clip::Disabled()) return input;
    // The guest translator applies its NDC scale/offset before host clipping.
    // Clipping against the untransformed volume first loses the half-pixel
    // border shifted into the viewport. Keep the original vertex values for
    // interpolation and source winding, but measure every plane after that tail.
    //
    // A polygon wholly inside the six planes comes out of the six passes below exactly as it went in (every vertex is kept, no intersection is
    // made), after six allocations and copies; nearly every triangle is such a polygon, and the clip was 250 us of a shadow caster's conversion.
    // The same finiteness conditions the passes enforce are checked here, and anything else takes the passes (which throw the same messages).
    {
        bool inside=true;
        for(const auto& v:input) {
            for(const float lane:v)if(!std::isfinite(lane)){inside=false;break;}
            for(size_t axis=0;axis<3 && inside;++axis) {
                float coordinate=v[axis]*scale[axis]+v[3]*offset[axis];
                if(axis==1)coordinate=-coordinate;
                const float low=coordinate+(axis==2?0.f:v[3]),high=v[3]-coordinate;
                if(!std::isfinite(low)||!std::isfinite(high)||!(low>=0.f)||!(high>=0.f))inside=false;
            }
            if(!inside)break;
        }
        if(inside)return input;
    }
    for(size_t axis=0;axis<3;++axis) {
        const auto coordinate=[&](const V& v) {
            const float value=v[axis]*scale[axis]+v[3]*offset[axis];
            return axis==1?-value:value; // Native vertex shaders flip Y again.
        };
        input=clip_environment(std::move(input),[&](const V& v){return coordinate(v)+(axis==2?0.f:v[3]);},context);
        input=clip_environment(std::move(input),[&](const V& v){return v[3]-coordinate(v);},context);
    }
    return input;
}
std::optional<DrawPacket> environment_clipped(const SceneEnvironmentCapture& c,size_t triangles) {
    if(!triangles)throw Error(ErrorCode::unsupported,"Environment empty source topology");
    // Face culling/winding cannot restore geometry removed by these six
    // planes. Other clipping, viewport-transform and raster conventions must
    // be qualified separately. No pixel or depth/stencil work survives.
    const auto raster=c.raster_control&~7u;
    const bool qualified_raster=raster==0x218000 ||
        (is_wide_shadow_depth(c.vertex_shader_hash,c.pixel_shader_hash) && raster==0x219800);
    if(c.mode_control!=4 || c.clip_control!=0x80000 || c.vte_control!=0x43f ||
       !qualified_raster)
        throw Error(ErrorCode::unsupported,"Environment unqualified clipping convention");
    return {};
}
}

static std::optional<DrawPacket> prepare_scene_environment_capture_untransformed(SceneEnvironmentCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    const auto attributes=scene_attributes(capture);
    const bool refractive=is_refractive_material(capture.vertex_shader_hash,capture.pixel_shader_hash);
    const bool gameplay_environment=capture.vertex_shader_hash==0x0C9C861F0B07F49Bull&&capture.pixel_shader_hash==0xB6CE960981B58CC2ull;
    const bool alternate_layer=capture.vertex_shader_hash==0x0C9C861F0B07F49Bull&&capture.pixel_shader_hash==0xB3FCD145CDF460C1ull;
    const bool gameplay_layered=capture.vertex_shader_hash==0x0C9C861F0B07F49Bull&&(capture.pixel_shader_hash==0x1E9F04DCBABD7AE5ull||alternate_layer);
    const bool gameplay_seven_layer=capture.vertex_shader_hash==0x0C9C861F0B07F49Bull&&capture.pixel_shader_hash==0x0D4F6E005F24DA71ull;
    const bool gameplay_six_layer=capture.vertex_shader_hash==0x0C9C861F0B07F49Bull&&capture.pixel_shader_hash==0xDD13F86BD7D13E4Cull;
    const bool gameplay_lit=capture.vertex_shader_hash==0xACF273A52EE8AC9Aull&&
        (capture.pixel_shader_hash==0x103EE3B9F99A45FEull||capture.pixel_shader_hash==0x19F010CFC32DF232ull);
    const bool gameplay_103e=capture.vertex_shader_hash==0xACF273A52EE8AC9Aull&&
        capture.pixel_shader_hash==0x103EE3B9F99A45FEull;
    const bool late_gameplay_lit=capture.vertex_shader_hash==0xF660E2C6F8C25B8Cull&&
        capture.pixel_shader_hash==0x633E98AB4B7DC314ull;
    const bool late_three_texture=capture.vertex_shader_hash==0x117ED964325D72C4ull&&
        capture.pixel_shader_hash==0xB6CC68F1C11CCFBEull;
    const bool late_four_texture=capture.vertex_shader_hash==0x117ED964325D72C4ull&&
        (capture.pixel_shader_hash==0x289AC59C92E69231ull||capture.pixel_shader_hash==0x227EEA26D1AC808Dull);
    const bool late_289a=late_four_texture&&capture.pixel_shader_hash==0x289AC59C92E69231ull;
    const bool gameplay_cross_lit=is_cross_lit_material(capture.vertex_shader_hash,capture.pixel_shader_hash);
    const bool cross_6f1d=capture.vertex_shader_hash==0x8066E5BA7C82AB10ull &&
        capture.pixel_shader_hash==0x6F1D519B2934E7E7ull;
    const bool gameplay_vertex_lit=capture.vertex_shader_hash==0xEF0E19B166E9EA75ull&&
        (capture.pixel_shader_hash==0xAA31CCA7AFF6A6C5ull||capture.pixel_shader_hash==0xD58BE2A06833FAE1ull);
    const bool vertex_lit_aa31=gameplay_vertex_lit&&capture.pixel_shader_hash==0xAA31CCA7AFF6A6C5ull;
    const bool gameplay_five_layer=capture.vertex_shader_hash==0x73FCB3D9A8812F27ull&&
        (capture.pixel_shader_hash==0x37786BDB18089489ull||capture.pixel_shader_hash==0x3F8DC5BC2BA7E98Eull);
    const bool gameplay_four_uv_lit=four_uv_material_texture_count(capture.vertex_shader_hash,capture.pixel_shader_hash)!=0;
    const bool f114_foliage=capture.vertex_shader_hash==0xF11494320624E15Cull &&
        capture.pixel_shader_hash==0xC81B64DF30BCF07Dull;
    const bool blended_color=capture.vertex_shader_hash==0xBBD9FF1CA5D2A49Eull&&capture.pixel_shader_hash==0x1A2B2C548832C4A5ull;
    const auto five_uv_textures=five_uv_material_texture_count(capture.vertex_shader_hash,capture.pixel_shader_hash);
    const bool gameplay_five_uv_lit=five_uv_textures!=0;
    const bool blended_normal=gameplay_five_uv_lit && capture.pixel_shader_hash==0x5C0F5EA40AFEE6CCull;
    const bool late_material=capture.vertex_shader_hash==0x163FF9EE2835ADADull&&capture.pixel_shader_hash==0x61C1D654D2652D28ull;
    const bool late_environment=capture.vertex_shader_hash==0x0C9C861F0B07F49Bull&&capture.pixel_shader_hash==0x31D59E40C95A7A55ull;
    const bool shadow_composite=capture.vertex_shader_hash==0x12BC3257E2AF3736ull&&capture.pixel_shader_hash==0x326FD5E95C5B994Dull;
    const auto wide_material_textures=wide_material_texture_count(capture.vertex_shader_hash,capture.pixel_shader_hash);
    const bool gameplay_wide_material=wide_material_textures!=0;
    const bool reflected_3be1=capture.vertex_shader_hash==0x24A752FF1236C93Eull &&
        capture.pixel_shader_hash==0x3BE16D6DAB38EC59ull;
    const bool reflected_c3c0=capture.vertex_shader_hash==0x24A752FF1236C93Eull &&
        capture.pixel_shader_hash==0xC3C0321FEDC0B225ull;
    const bool reflected_883d=capture.vertex_shader_hash==0x24A752FF1236C93Eull &&
        capture.pixel_shader_hash==0x883D66ED23BD21ECull;
    const bool reflected_raster=reflected_3be1||reflected_c3c0||reflected_883d;
    const bool three_uv_wide=capture.vertex_shader_hash==0x7201670929BE650Bull &&
        capture.pixel_shader_hash==0xEE8699C6656551C5ull;
    const bool wide_shadow_depth=is_wide_shadow_depth(capture.vertex_shader_hash,capture.pixel_shader_hash);
    const bool three_layer=capture.vertex_shader_hash==0x5EF7D3976A2B9F53ull&&capture.pixel_shader_hash==0x3A940D06F158F99Full;
    const bool biased_texture=capture.vertex_shader_hash==0x8ACF7AAA9CA51833ull&&capture.pixel_shader_hash==0xB994B31B816FDB77ull;
    const bool compact_textured=capture.vertex_shader_hash==0xC269FEE5D056F6EDull&&capture.pixel_shader_hash==0x9567C79307ACC6F5ull;
    const bool compact_reflection=capture.vertex_shader_hash==0x5271E66C354355CEull&&capture.pixel_shader_hash==0x63A4C3C42DD46336ull;
    const bool cf63_material=capture.vertex_shader_hash==0xCF63C4DAC689BAE8ull&&capture.pixel_shader_hash==0x1E237FE2F03436E4ull;
    if(compact_textured||compact_reflection) {
        constexpr size_t guest_stride=24;
        if(!capture.frame||!capture.order||capture.primitive!=4||capture.index_element_size!=2||capture.vertex_fetch!=95||
           capture.guest_indices.empty()||capture.guest_indices.size()%2||capture.guest_vertices.empty()||
           capture.guest_vertices.size()%guest_stride||capture.textures.size()!=(compact_reflection?3u:1u)||
           vertex_shader.spirv.empty()||pixel_shader.spirv.empty())
            throw Error(ErrorCode::invalid_input,"Compact material capture shape");
        if(capture.textures[0].dimension!=TexturePacket::Dimension::image_2d||(compact_reflection&&(
           capture.textures[1].dimension!=TexturePacket::Dimension::image_2d||
           capture.textures[2].dimension!=TexturePacket::Dimension::cube)))
            throw Error(ErrorCode::unsupported,"Compact material texture dimension");
        using V=std::array<float,16>;std::vector<V> source;
        auto transform=[&](const std::array<float,4>& input,uint32_t base){std::array<float,4> out{};
            for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)out[c]+=input[r]*constant_float(capture.vertex_constants[base+r],c);return out;};
        for(size_t offset=0;offset<capture.guest_vertices.size();offset+=guest_stride) {
            const auto* b=capture.guest_vertices.data()+offset;V v{};
            const auto position=scene_position(capture.native_positions,b,guest_stride,offset/guest_stride);
            const auto clip=transform(position,224),world=transform(position,216);
            std::copy(clip.begin(),clip.end(),v.begin());
            const auto uv=attributes.float2(b+16);v[4]=uv[0];v[5]=uv[1];
            const auto color=attributes.color(b+12);std::copy(color.begin(),color.end(),v.begin()+6);
            std::copy(world.begin(),world.end(),v.begin()+12);source.push_back(v);
        }
        const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
        struct Out{float x,y,z,w;uint32_t color;std::array<float,32> values;};static_assert(sizeof(Out)==148);
        std::vector<Out> vertices;std::vector<uint32_t> indices;
        for(const auto& t:triangles){std::vector<V> polygon{source[t[0]],source[t[1]],source[t[2]]};
            polygon=clip_scene_ndc(std::move(polygon),capture.ndc_scale,capture.ndc_offset,"Scene environment");
            for(size_t i=1;i+1<polygon.size();++i)for(const auto& v:{polygon[0],polygon[i],polygon[i+1]}) {
                const std::array<float,4> color=compact_reflection?std::array<float,4>{1.f,1.f,1.f,v[9]}:
                    std::array<float,4>{v[6],v[7],v[8],v[9]};
                Out out{v[0],v[1],v[2],v[3],pack_unorm4x8(color),{}};
                out.values[0]=v[4];out.values[1]=v[5];std::copy(v.begin()+12,v.begin()+16,out.values.begin()+16);
                indices.push_back(uint32_t(vertices.size()));vertices.push_back(out);
            }}
        if(indices.empty())return environment_clipped(capture,triangles.size());
        DrawPacket packet;packet.abi=DrawPacket::Abi::scene_material_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;
        packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;packet.pixel_shader.source_hash=capture.pixel_shader_hash;
        packet.stride=148;packet.vertices.resize(vertices.size()*sizeof(Out));std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());packet.indices=std::move(indices);
        packet.textures=std::move(capture.textures);packet.vertex_constants.assign(capture.vertex_constants.begin(),capture.vertex_constants.end());packet.pixel_constants.assign(capture.pixel_constants.begin(),capture.pixel_constants.end());
        packet.width=uint32_t(capture.viewport[2]);packet.height=uint32_t(capture.viewport[3]);packet.samples=2;packet.viewport={0,0,float(packet.width),float(packet.height),0,1};packet.scissor={0,0,int(packet.width),int(packet.height)};
        if(capture.elide_default_snapshots) packet.initial_clear=DrawPacket::AttachmentClear{};
        else {packet.initial_color.resize(size_t(packet.width)*packet.height*2*4);packet.initial_depth.resize(size_t(packet.width)*packet.height*2,1.f);}
        packet.color_write_mask=capture.color_mask&15;
        packet.depth_test=capture.depth_control&2;packet.depth_write=capture.depth_control&4;packet.depth_compare=compare((capture.depth_control>>4)&7);
        packet.alpha_test=capture.color_control&8;packet.alpha_compare=packet.alpha_test?compare(capture.color_control&7):DrawPacket::Compare::always;packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);
        packet.blend=true;packet.color_blend={factor(capture.blend_control&31),factor((capture.blend_control>>8)&31),operation((capture.blend_control>>5)&7)};
        packet.alpha_blend={factor((capture.blend_control>>16)&31),factor((capture.blend_control>>24)&31),operation((capture.blend_control>>21)&7)};
        validate_packet(packet);return packet;
    }
    if(cf63_material) {
        constexpr size_t guest_stride=32;
        if(!capture.frame||!capture.order||capture.primitive!=6||capture.index_element_size!=2||capture.vertex_fetch!=95||
           capture.guest_indices.empty()||capture.guest_indices.size()%2||capture.guest_vertices.empty()||
           capture.guest_vertices.size()%guest_stride||capture.textures.size()!=4||vertex_shader.spirv.empty()||pixel_shader.spirv.empty())
            throw Error(ErrorCode::invalid_input,"CF63 material capture shape");
        for(size_t slot=0;slot<3;++slot)if(capture.textures[slot].dimension!=TexturePacket::Dimension::image_2d)
            throw Error(ErrorCode::unsupported,"CF63 material 2D texture dimension");
        if(capture.textures[3].dimension!=TexturePacket::Dimension::cube)
            throw Error(ErrorCode::unsupported,"CF63 material cube texture dimension");
        using V=std::array<float,40>;std::vector<V> source;
        auto transform=[&](const std::array<float,4>& input,uint32_t base){std::array<float,4> out{};
            for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)out[c]+=input[r]*constant_float(capture.vertex_constants[base+r],c);return out;};
        auto direction=[&](const std::array<float,3>& input){std::array<float,3> out{};
            for(size_t c=0;c<3;++c)for(size_t r=0;r<3;++r)out[c]+=input[r]*constant_float(capture.vertex_constants[216+r],c);return out;};
        for(size_t offset=0;offset<capture.guest_vertices.size();offset+=guest_stride) {
            const auto* b=capture.guest_vertices.data()+offset;V v{};
            const auto position=scene_position(capture.native_positions,b,guest_stride,offset/guest_stride);
            const auto clip=transform(position,224);
            const auto world_direction=direction({position[0],position[1],position[2]});
            const auto direction8=direction(attributes.direction(b+12)),direction7=direction(attributes.direction(b+16));
            std::array<float,3> perpendicular{
                direction8[1]*direction7[2]-direction8[2]*direction7[1],
                direction8[2]*direction7[0]-direction8[0]*direction7[2],
                direction8[0]*direction7[1]-direction8[1]*direction7[0]};
            const float length=std::sqrt(perpendicular[0]*perpendicular[0]+perpendicular[1]*perpendicular[1]+perpendicular[2]*perpendicular[2]);
            if(length>0)for(auto& component:perpendicular)component/=length;
            std::copy(clip.begin(),clip.end(),v.begin());attributes.color(b+20,v.data()+4);
            v[8]=attributes.half(b+24);v[9]=attributes.half(b+26);v[10]=attributes.half(b+28);v[11]=attributes.half(b+30);
            std::copy(clip.begin(),clip.end(),v.begin()+24);
            std::copy(perpendicular.begin(),perpendicular.end(),v.begin()+28);v[31]=constant_float(capture.vertex_constants[219],0)+world_direction[2];
            std::copy(direction7.begin(),direction7.end(),v.begin()+32);v[35]=constant_float(capture.vertex_constants[219],1)+world_direction[0];
            std::copy(direction8.begin(),direction8.end(),v.begin()+36);v[39]=constant_float(capture.vertex_constants[219],2)+world_direction[1];
            source.push_back(v);
        }
        const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
        struct Out{float x,y,z,w;uint32_t color;std::array<float,32> values;};static_assert(sizeof(Out)==148);
        std::vector<Out> vertices;std::vector<uint32_t> indices;
        for(const auto& t:triangles){std::vector<V> polygon{source[t[0]],source[t[1]],source[t[2]]};
            polygon=clip_scene_ndc(std::move(polygon),capture.ndc_scale,capture.ndc_offset,"Scene environment");
            for(size_t i=1;i+1<polygon.size();++i)for(const auto& v:{polygon[0],polygon[i],polygon[i+1]}) {
                Out out{v[0],v[1],v[2],v[3],pack_unorm4x8({v[4],v[5],v[6],v[7]}),{}};
                std::copy(v.begin()+8,v.end(),out.values.begin());indices.push_back(uint32_t(vertices.size()));vertices.push_back(out);
            }}
        if(indices.empty())return environment_clipped(capture,triangles.size());
        DrawPacket packet;packet.abi=DrawPacket::Abi::scene_material_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;
        packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;packet.pixel_shader.source_hash=capture.pixel_shader_hash;
        packet.stride=148;packet.vertices.resize(vertices.size()*sizeof(Out));std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());packet.indices=std::move(indices);
        packet.textures=std::move(capture.textures);packet.vertex_constants.assign(capture.vertex_constants.begin(),capture.vertex_constants.end());packet.pixel_constants.assign(capture.pixel_constants.begin(),capture.pixel_constants.end());
        packet.width=uint32_t(capture.viewport[2]);packet.height=uint32_t(capture.viewport[3]);packet.samples=2;packet.viewport={0,0,float(packet.width),float(packet.height),0,1};packet.scissor={0,0,int(packet.width),int(packet.height)};
        if(capture.elide_default_snapshots) packet.initial_clear=DrawPacket::AttachmentClear{};
        else {packet.initial_color.resize(size_t(packet.width)*packet.height*2*4);packet.initial_depth.resize(size_t(packet.width)*packet.height*2,1.f);}
        packet.color_write_mask=capture.color_mask&15;
        packet.depth_test=capture.depth_control&2;packet.depth_write=capture.depth_control&4;packet.depth_compare=compare((capture.depth_control>>4)&7);
        packet.alpha_test=capture.color_control&8;packet.alpha_compare=packet.alpha_test?compare(capture.color_control&7):DrawPacket::Compare::always;packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);
        packet.blend=true;packet.color_blend={factor(capture.blend_control&31),factor((capture.blend_control>>8)&31),operation((capture.blend_control>>5)&7)};
        packet.alpha_blend={factor((capture.blend_control>>16)&31),factor((capture.blend_control>>24)&31),operation((capture.blend_control>>21)&7)};
        validate_packet(packet);return packet;
    }
    // The 32-byte depth-alpha member of the environment vertex family:
    // position(3x32f), two 10_11_11 directions, an 8_8_8_8 color and two
    // 16_16 UV pairs. Its pixel writes no color (color_mask==0) and reads only
    // o0, so the draw survives as a depth pass gated by the alpha test on
    // o0.w. The vertex artifact is scene_material_4356, whose o0 matches this
    // program's o0=(0,0,u,v) packing.
    const bool depth_alpha_9bf0=capture.vertex_shader_hash==0xDF1F771CD4F2F5B3ull&&
        capture.pixel_shader_hash==0x9BF00102BA5646B6ull;
    if(depth_alpha_9bf0) {
        constexpr size_t guest_stride=32;
        if(!capture.frame||!capture.order||capture.primitive!=6||capture.index_element_size!=2||capture.vertex_fetch!=95||
           capture.guest_indices.empty()||capture.guest_indices.size()%2||capture.guest_vertices.empty()||
           capture.guest_vertices.size()%guest_stride||capture.textures.size()!=1||
           vertex_shader.spirv.empty()||pixel_shader.spirv.empty())
            throw Error(ErrorCode::invalid_input,"Depth alpha environment capture shape");
        if(capture.textures[0].dimension!=TexturePacket::Dimension::image_2d)
            throw Error(ErrorCode::unsupported,"Depth alpha environment texture dimension");
        using V=std::array<float,14>;std::vector<V> source;
        auto transform=[&](const std::array<float,4>& input){std::array<float,4> output{};
            for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)output[c]+=input[r]*constant_float(capture.vertex_constants[224+r],c);return output;};
        for(size_t offset=0;offset<capture.guest_vertices.size();offset+=guest_stride) {
            const auto* b=capture.guest_vertices.data()+offset;V v{};
            const auto clip=transform(scene_position(capture.native_positions,b,uint32_t(guest_stride),offset/guest_stride));
            std::copy(clip.begin(),clip.end(),v.begin());
            // vf0 offset 5 is the packed color with the retail .zyxw write.
            attributes.color(b+20,v.data()+4);
            // Only uv0 is observable; the second pair feeds an unused lane.
            v[8]=attributes.half(b+24);v[9]=attributes.half(b+26);
            source.push_back(v);
        }
        const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
        struct Out{float x,y,z,w;uint32_t color;std::array<float,32> values;};static_assert(sizeof(Out)==148);
        std::vector<Out> vertices;std::vector<uint32_t> indices;
        for(const auto& t:triangles){std::vector<V> polygon{source[t[0]],source[t[1]],source[t[2]]};
            polygon=clip_scene_ndc(std::move(polygon),capture.ndc_scale,capture.ndc_offset,"Scene environment");
            for(size_t i=1;i+1<polygon.size();++i)for(const auto& v:{polygon[0],polygon[i],polygon[i+1]}) {
                Out out{v[0],v[1],v[2],v[3],pack_unorm4x8({v[4],v[5],v[6],v[7]}),{}};
                out.values[0]=v[8];out.values[1]=v[9];
                indices.push_back(uint32_t(vertices.size()));vertices.push_back(out);
            }}
        if(indices.empty())return environment_clipped(capture,triangles.size());
        DrawPacket packet;packet.abi=DrawPacket::Abi::scene_material_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;
        packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;packet.pixel_shader.source_hash=capture.pixel_shader_hash;
        packet.stride=148;packet.vertices.resize(vertices.size()*sizeof(Out));std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());packet.indices=std::move(indices);
        packet.textures=std::move(capture.textures);packet.vertex_constants.assign(capture.vertex_constants.begin(),capture.vertex_constants.end());packet.pixel_constants.assign(capture.pixel_constants.begin(),capture.pixel_constants.end());
        packet.width=uint32_t(capture.viewport[2]);packet.height=uint32_t(capture.viewport[3]);packet.samples=2;packet.viewport={0,0,float(packet.width),float(packet.height),0,1};packet.scissor={0,0,int(packet.width),int(packet.height)};
        if(capture.elide_default_snapshots) packet.initial_clear=DrawPacket::AttachmentClear{};
        else {packet.initial_color.resize(size_t(packet.width)*packet.height*2*4);packet.initial_depth.resize(size_t(packet.width)*packet.height*2,1.f);}
        packet.color_write_mask=capture.color_mask&15;
        packet.depth_test=(capture.depth_control&2)!=0;packet.depth_write=(capture.depth_control&4)!=0;packet.depth_compare=compare((capture.depth_control>>4)&7);
        packet.alpha_test=capture.color_control&8;packet.alpha_compare=packet.alpha_test?compare(capture.color_control&7):DrawPacket::Compare::always;packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);
        validate_packet(packet);return packet;
    }
    // A draw this block owns by its vertex program's own layout rather than by a pair
    // flag. Membership is the stride table, which is vertex-keyed; the offsets come out
    // of the declaration below. Excluding the flagged pairs keeps every existing path
    // bit-for-bit, so what changes is only the draws that previously fell through to the
    // environment branch and were refused there.
    // The four vertices of the third family, named rather than "any vertex in the stride
    // table": the wider form was tried and cost 56 presented scene draws on the base gate
    // (607 -> 551), because the table also covers vertices whose pairs belong to other
    // branches and were being handled better there. Narrowing to the four is the change
    // that was measured, and it is vertex-keyed like the stride table itself.
    const bool gameplay_shape_lit=capture.vertex_shader_hash==0x9D204F4DF91FAB64ull ||
        capture.vertex_shader_hash==0x60C8B50E73C76C03ull ||
        capture.vertex_shader_hash==0x96B14AFDAFF78D48ull ||
        capture.vertex_shader_hash==0xBD46E0785E89B986ull;
    // The colour fetch is the one with format 6 - the rule both variants of this family
    // follow, checked against 0c9c861f (word 4, byte 16) and 8066e5ba (word 5, byte 20) -
    // and the uv pair begins one word after it.
    size_t shape_color_offset=0;
    // Format 31 is the uv pair. Its first offset is where the pairs begin and its count is
    // how many the program reads, and both differ across the refractive pair:
    // 7868734BBC76C399 fetches two (bytes 24 and 28) where 0xA6FF39AD88F92E30 fetches one
    // (byte 24). The block passed 2 at offset 20 for both, and 20 is the colour's offset,
    // so the second vertex read a format-31 attribute on the colour fetch and the packed
    // reader refused it as undeclared. Refractive's own comment says "four UV pairs", so
    // the constant was wrong in the first place.
    size_t shape_uv_offset=0,shape_uv_pairs=0;
    // The normal is the first format-16 fetch and the tangent the second. A vertex whose
    // declaration carries only one has no tangent at all, and its slots hold zero rather
    // than a read of whatever sits where the tangent used to be: 96b14afd declares 16@12
    // then 6@16, so the tangent read landed on the colour and the reader refused it.
    // 9d204f4d declares both (16@12 and 16@16) and is unaffected.
    size_t shape_normal_offset=0,shape_tangent_offset=0;bool shape_has_tangent=false;
    if(capture.native_attributes)
        for(const auto& field:capture.native_attributes->fields) {
            if(field.declaration.format==16) {
                const size_t at=size_t(field.declaration.offset_words)*4;
                if(!shape_normal_offset) shape_normal_offset=at;
                else if(!shape_has_tangent) {shape_tangent_offset=at;shape_has_tangent=true;}
            }
            const size_t at=size_t(field.declaration.offset_words)*4;
            // The colour. The comment above states this rule and the loop below used not to
            // implement it: only format 31 was derived, so shape_color_offset stayed at its
            // initialiser and the whole family read the colour at byte 0 of the attributes
            // stream. Byte 0 is the position fetch's word for every one of the four; the
            // colour is at byte 20 for 9d204f4d/60c8b50e and byte 16 for 96b14afd/bd46e078.
            if(field.declaration.format==6) shape_color_offset=at;
            if(field.declaration.format==31) {
                if(!shape_uv_offset||at<shape_uv_offset) shape_uv_offset=at;
                ++shape_uv_pairs;
            }
        }
    if(gameplay_lit||late_gameplay_lit||late_three_texture||late_four_texture||gameplay_cross_lit||gameplay_vertex_lit||gameplay_five_layer||gameplay_four_uv_lit||gameplay_five_uv_lit||gameplay_wide_material||refractive||gameplay_shape_lit) {
        const size_t guest_stride=gameplay_lit_vertex_stride(capture.vertex_shader_hash);
        // The expected count depends on which variant matched, so it is computed
        // once and both numbers are reported. A shape refusal that does not say
        // how many textures it wanted cannot be answered from the log.
        // A draw admitted on its layout has no flag to read its texture count from, and
        // the artifact states it: the fragment's image bindings are one per texture under
        // the adapter's `index * 2` convention.
        const auto shape_descriptors=shader_descriptors(pixel_shader.spirv);
        const size_t expected_textures=gameplay_shape_lit&&shape_descriptors.texture_count()?
            shape_descriptors.texture_count():
            late_three_texture?3u:
            late_four_texture||refractive||late_gameplay_lit?4u:
            gameplay_wide_material?wide_material_textures:
            gameplay_five_uv_lit?five_uv_textures:
            gameplay_four_uv_lit?four_uv_material_texture_count(capture.vertex_shader_hash,capture.pixel_shader_hash):
            gameplay_five_layer?7u:gameplay_vertex_lit?4u:5u;
        // Twelve conditions, one message, and a coverage sweep that reads it
        // four hundred times without learning which one fired.
        const auto requires_shape=[&](bool ok,const std::string& term) {
            if(!ok)throw Error(ErrorCode::invalid_input,
                (std::string("Gameplay lit capture shape: ")+term+
                 refused_pair(capture.vertex_shader_hash,capture.pixel_shader_hash)).c_str());
        };
        requires_shape(capture.frame!=0,"frame id absent");
        requires_shape(capture.order!=0,"draw order absent");
        requires_shape(capture.primitive==6,"primitive is not a strip");
        requires_shape(capture.index_element_size==2,"index element is not 16-bit");
        requires_shape(capture.vertex_fetch==95,"vertex fetch is not 95");
        requires_shape(!capture.guest_indices.empty() && capture.guest_indices.size()%2==0,"guest indices absent or misaligned");
        requires_shape(!capture.guest_vertices.empty(),"guest vertices absent");
        requires_shape(capture.guest_vertices.size()%guest_stride==0,
            "guest vertices are not a whole number of "+std::to_string(guest_stride)+"-byte strides");
        // A draw may supply fewer textures than its fragment reads, and the registry's own
        // header comment says what that means: "optional slots outside the asset mask are
        // absent from this shader interface; retain the existing all-or-none
        // supplemental-map fallback". The fragment reads its whole interface either way, so
        // an absent slot needs a null binding rather than a refusal.
        //
        // This is the case 9d204f4d was refused for: its mask is 0x007f, seven assets, and
        // its regenerated fragment declares nine image bindings. Both numbers are right -
        // the draw supplies seven, the guest program reads nine - so the count check could
        // only ever say no. The dimension for each padded slot comes from the declaration,
        // the same source the offsets and the count already come from.
        if(gameplay_shape_lit && capture.textures.size()<expected_textures) {
            for(size_t slot=capture.textures.size();slot<expected_textures;++slot) {
                TexturePacket zero;zero.width=zero.height=1;zero.row_bytes=4;
                zero.format=TexturePacket::Format::rgba8;
                zero.dimension=shape_descriptors.cube_at_binding(uint32_t(slot*2))?
                    TexturePacket::Dimension::cube:TexturePacket::Dimension::image_2d;
                zero.min_filter=zero.mag_filter=TexturePacket::Filter::nearest;
                zero.address_u=zero.address_v=TexturePacket::Address::clamp;
                zero.rgba.assign(zero.dimension==TexturePacket::Dimension::cube?24u:4u,0);
                capture.textures.push_back(std::move(zero));
            }
        }
        requires_shape(capture.textures.size()==expected_textures,
            "textures="+std::to_string(capture.textures.size())+" expected="+std::to_string(expected_textures));
        requires_shape(!vertex_shader.spirv.empty(),"vertex artifact missing");
        requires_shape(!pixel_shader.spirv.empty(),"pixel artifact missing");
        if(f114_foliage) {
            if((capture.raster_control&~7u)!=0x218000u)
                throw Error(ErrorCode::unsupported,"F114 foliage raster control");
            if((capture.color_control&8) && (capture.color_control&7)!=4)
                throw Error(ErrorCode::unsupported,"F114 foliage alpha comparison");
        }
        if(late_gameplay_lit) {
            if((capture.raster_control&~7u)!=0x218000u)
                throw Error(ErrorCode::unsupported,"F660 diffuse raster control");
            if((capture.color_control&8) && (capture.color_control&7)!=4)
                throw Error(ErrorCode::unsupported,"F660 diffuse alpha comparison");
            if((capture.color_control&0x10u) || (capture.depth_control&1u))
                throw Error(ErrorCode::unsupported,"F660 diffuse alpha coverage or stencil");
        }
        if(reflected_raster) {
            if((capture.raster_control&~7u)!=0x218000u)
                throw Error(ErrorCode::unsupported,"3BE1/C3C0/883D reflection raster control");
            if((capture.color_control&8) && (capture.color_control&7)!=4)
                throw Error(ErrorCode::unsupported,"3BE1/C3C0/883D reflection alpha comparison");
            if((capture.color_control&0x10u) || (capture.depth_control&1u))
                throw Error(ErrorCode::unsupported,"3BE1/C3C0/883D reflection alpha coverage or stencil");
        }
        if(cross_6f1d && (capture.raster_control&~7u)!=0x218000u)
            throw Error(ErrorCode::unsupported,"6F1D cross-lit raster control");
        if(vertex_lit_aa31 && (capture.raster_control&~7u)!=0x218000u)
            throw Error(ErrorCode::unsupported,"AA31 vertex-lit raster control");
        if(late_289a && (capture.raster_control&~7u)!=0x218000u)
            throw Error(ErrorCode::unsupported,"289A material raster control");
        if(gameplay_103e) {
            if((capture.raster_control&~7u)!=0x218000u)
                throw Error(ErrorCode::unsupported,"103E gameplay raster control");
            if((capture.color_control&8) && (capture.color_control&7)!=4)
                throw Error(ErrorCode::unsupported,"103E gameplay alpha comparison");
            if((capture.color_control&0x10u) || (capture.depth_control&1u))
                throw Error(ErrorCode::unsupported,"103E gameplay alpha coverage or stencil");
        }
        if(refractive) {
            if(!capture.shader_controls)throw Error(ErrorCode::unsupported,"Refractive material lacks owned shader controls");
            for(size_t i=0;i<3;++i)if(capture.textures[i].dimension!=TexturePacket::Dimension::image_2d)
                throw Error(ErrorCode::unsupported,"Refractive material normal/perturbation dimension");
            if(capture.textures[3].dimension==TexturePacket::Dimension::image_2d) {
                // The matched SDK binds a zero null cube when a cube fetch sees
                // a 2D resource; never reinterpret those bytes as cube faces.
                TexturePacket zero;zero.width=zero.height=1;zero.row_bytes=4;
                zero.format=TexturePacket::Format::rgba8;zero.dimension=TexturePacket::Dimension::cube;
                zero.min_filter=zero.mag_filter=TexturePacket::Filter::nearest;
                zero.address_u=zero.address_v=TexturePacket::Address::clamp;
                zero.rgba.assign(24,0);capture.textures[3]=std::move(zero);
            } else if(capture.textures[3].dimension!=TexturePacket::Dimension::cube)
                throw Error(ErrorCode::unsupported,"Refractive material environment dimension");
        }
        // The dimension each slot is expected to have is the fragment's own
        // declaration, read from the artifact the packet carries - not a list of pairs.
        //
        // This replaces six hash comparisons written as "vertex X, except for these four
        // pixels, or this one other pair", plus two pair-keyed repairs that substituted a
        // zero resource. The repairs were instances of the same rule the check now
        // states: the guest bound a resource whose dimension does not match what the
        // fragment reads, and the matched SDK samples a zero null view of the expected
        // dimension rather than reinterpreting the bytes. Generalised, both observed cases
        // and any future one behave the same way.
        //
        // A slot the fragment does not declare is not checked: "optional slots outside the
        // asset mask are absent from this shader interface", in the registry's own words.
        //
        // The substitution is generalised, and that is an inference rather than a
        // measurement. Two mismatches had been observed and repaired by hand - EFA6 fetch3
        // wanted a cube and got 2D, C3C0 fetch4 wanted 2D and got a cube - and both were
        // repaired to a zero null view, with the matched SDK named as the reason. The other
        // mismatches were refused. Extending the repair to every mismatch says the SDK's
        // null-view path is what happens generally, which two observations support and do
        // not prove. What makes it checkable rather than a guess is that the refusal is
        // gone: a wrong substitution renders as black where a refusal would have stopped
        // the frame, and a sweep's frame image shows it.
        const auto descriptors=shader_descriptors(pixel_shader.spirv);
        if(gameplay_wide_material)for(size_t slot=0;slot<capture.textures.size();++slot) {
            const auto binding=uint32_t(slot*2);
            if(!descriptors.has_binding(binding))
                continue;
            const auto expected=descriptors.cube_at_binding(binding)?
                TexturePacket::Dimension::cube:TexturePacket::Dimension::image_2d;
            if(capture.textures[slot].dimension==expected)
                continue;
            // The SDK's zero null view of the dimension the fragment samples. A cube is
            // six 4-byte faces; a 2D image is one.
            TexturePacket zero;zero.width=zero.height=1;zero.row_bytes=4;
            zero.format=TexturePacket::Format::rgba8;zero.dimension=expected;
            zero.min_filter=zero.mag_filter=TexturePacket::Filter::nearest;
            zero.address_u=zero.address_v=TexturePacket::Address::clamp;
            zero.rgba.assign(expected==TexturePacket::Dimension::cube?24u:4u,0);
            capture.textures[slot]=std::move(zero);
        }
        if(blended_normal||blended_color)for(const auto& texture:capture.textures)
            if(texture.dimension!=TexturePacket::Dimension::image_2d)
                throw Error(ErrorCode::unsupported,"Blended normal texture dimension");
        if((three_layer||biased_texture||blended_normal||blended_color||refractive) && (capture.color_control&8) && (capture.color_control&7)!=4)
            throw Error(ErrorCode::unsupported,"Native material alpha comparison");
        using V=std::array<float,40>;std::vector<V> source;
        auto transform=[&](const std::array<float,4>& input,uint32_t base){std::array<float,4> out{};
            for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)out[c]+=input[r]*constant_float(capture.vertex_constants[base+r],c);return out;};
        auto direction=[&](const std::array<float,3>& input){std::array<float,3> out{};
            for(size_t c=0;c<3;++c)for(size_t r=0;r<3;++r)out[c]+=input[r]*constant_float(capture.vertex_constants[216+r],c);return out;};
        for(size_t offset=0;offset<capture.guest_vertices.size();offset+=guest_stride){const auto* b=capture.guest_vertices.data()+offset;V v{};
            const auto position=scene_position(capture.native_positions,b,uint32_t(guest_stride),offset/guest_stride);auto clip=transform(position,224);
            if(biased_texture) {
                const float scale=constant_float(capture.vertex_constants[0],0),bias=constant_float(capture.vertex_constants[255],0);
                // Xenos D3D9 multiplication maps a zero/denormal operand to
                // zero even when the other operand is NaN or infinity.
                clip[2]+=(std::abs(scale)<std::numeric_limits<float>::min() || std::abs(bias)<std::numeric_limits<float>::min())?0.f:scale*bias;
                std::copy(clip.begin(),clip.end(),v.begin());attributes.color(b+16,v.data()+4);
                v[8]=attributes.half(b+20);v[9]=attributes.half(b+22);
                // The paired pixel program consumes no normal/world exports.
                source.push_back(v);continue;
            }
            const auto world=transform(position,216);
            const bool funpark_four_uv=capture.vertex_shader_hash==0x7490944DBC3D4B62ull||capture.vertex_shader_hash==0xF11494320624E15Cull;
            const bool simple_four_uv=capture.vertex_shader_hash==0x65D8783091AD4366ull;
            const bool funpark_six_uv=capture.vertex_shader_hash==0x206488F3A45E6EB8ull ||
                capture.vertex_shader_hash==0xE12F4482848FA2F0ull;
            std::copy(clip.begin(),clip.end(),v.begin());const size_t color_offset=gameplay_shape_lit?shape_color_offset:(gameplay_vertex_lit||gameplay_five_layer||three_layer||simple_four_uv)?16u:three_uv_wide||funpark_six_uv?20u:funpark_four_uv?24u:(gameplay_cross_lit||late_three_texture||late_four_texture||gameplay_four_uv_lit||gameplay_five_uv_lit||refractive)?20u:24u;
            attributes.color(b+color_offset,v.data()+4);
            // The 8-in-32 fetch reverses each packed half pair before ACF's yx
            // destination reverses it back, preserving authored (u,v) order.
            const size_t uv_offset=gameplay_shape_lit?shape_color_offset+4:
                refractive&&shape_uv_pairs?shape_uv_offset:(gameplay_vertex_lit||gameplay_five_layer||three_layer||simple_four_uv)?20u:three_uv_wide||funpark_six_uv?24u:funpark_four_uv?28u:(gameplay_cross_lit||late_three_texture||late_four_texture||gameplay_four_uv_lit||gameplay_five_uv_lit||refractive)?24u:28u;
            // Without a declaration the count has to come from the buffer: two is what
            // 7868734bbc76c399 declares and one is what a6ff39ad88f92e30 declares, and the
            // constant said two for both, so the second read a pair past the end of its own
            // vertex. The stride and the uv offset are the only two numbers that survive
            // when a capture was never prepared, and they are enough.
            const size_t uv_pairs=refractive&&shape_uv_pairs?shape_uv_pairs:refractive?
                (guest_stride>uv_offset?(guest_stride-uv_offset)/4:1u):three_uv_wide?3u:gameplay_wide_material?((capture.vertex_shader_hash==0xA67094102B3B810Aull||capture.vertex_shader_hash==0x1B0C072A3A86CE60ull||capture.vertex_shader_hash==0xEEB60DC788FC7901ull)?5u:6u):gameplay_five_uv_lit||gameplay_five_layer||late_four_texture||(gameplay_cross_lit&&capture.vertex_shader_hash==0x117ED964325D72C4ull)?5u:gameplay_four_uv_lit?4u:3u;
            // The loop reads uv_offset+uv_pairs*4 bytes from b, so that is what the bound has
            // to cover. It used to check a flat twelve bytes from the vertex start, which is
            // three pairs and no offset: for a declaration with more pairs, or an offset that
            // is not four, the check passed and the read left the buffer - AddressSanitizer
            // reports the last pair of the last vertex landing two bytes past an 84-byte
            // stream, which is 56+20+8 for stride 28, three pairs from byte 20.
            if(size_t(b-capture.guest_vertices.data())+uv_offset+uv_pairs*4>capture.guest_vertices.size())
                throw Error(ErrorCode::invalid_input,("Scene environment UV range offset="+
                    std::to_string(b-capture.guest_vertices.data())+" uv="+std::to_string(uv_offset)+
                    " pairs="+std::to_string(uv_pairs)+" stream="+
                    refused_pair(capture.vertex_shader_hash,capture.pixel_shader_hash)).c_str());
            for(size_t pair=0;pair<uv_pairs;++pair){v[8+pair*2]=attributes.half(b+uv_offset+pair*4);v[9+pair*2]=attributes.half(b+uv_offset+2+pair*4);}
            const auto normal=direction(attributes.direction(b+(gameplay_shape_lit&&shape_normal_offset?shape_normal_offset:12)));
            // A capture with no declaration has no fields to read, so shape_normal_offset is
            // zero there and this falls back to the constants. Without that fallback the rule
            // below zeroes the tangent for every declaration-less shape-lit capture, which
            // moved 24 vertices in the NDC-restoration case - the check that caught it. The
            // zero tangent is a claim about a declaration that exists and has no second
            // format-16 field, not about one that was never prepared.
            const auto tangent=gameplay_shape_lit?
                (!shape_normal_offset?direction(attributes.direction(b+16)):
                 shape_has_tangent?direction(attributes.direction(b+shape_tangent_offset)):std::array<float,3>{}):
                (gameplay_vertex_lit||gameplay_five_layer||three_layer||simple_four_uv)?std::array<float,3>{}:direction(attributes.direction(b+16));
            const auto perpendicular=[&](const std::array<float,3>& other) {
                std::array<float,3> out{normal[1]*other[2]-normal[2]*other[1],normal[2]*other[0]-normal[0]*other[2],normal[0]*other[1]-normal[1]*other[0]};
                const float length=std::sqrt(out[0]*out[0]+out[1]*out[1]+out[2]*out[2]);
                if(length>0)for(auto& component:out)component/=length;
                return out;
            };
            if(gameplay_vertex_lit||gameplay_five_layer||three_layer||simple_four_uv) {
                // These programs export the transformed normal directly;
                // only the 0C9 family below normalizes it explicitly.
                std::copy(normal.begin(),normal.end(),v.begin()+24);
                std::copy_n(world.begin(),3,v.begin()+28);
            } else {
                const auto binormal=perpendicular(tangent);
                if(capture.vertex_shader_hash==0xF11494320624E15Cull) {
                    const auto second_tangent=direction(attributes.direction(b+20));
                    std::copy(second_tangent.begin(),second_tangent.end(),v.begin()+18);
                    const auto second_binormal=perpendicular(second_tangent);
                    std::copy(second_binormal.begin(),second_binormal.end(),v.begin()+36);
                }
                std::copy(binormal.begin(),binormal.end(),v.begin()+24);
                std::copy(tangent.begin(),tangent.end(),v.begin()+28);
                std::copy(normal.begin(),normal.end(),v.begin()+32);
                // c219 is already included by transform(position,216).
                v[27]=world[0];v[31]=world[1];v[35]=world[2];
                if(three_uv_wide) {
                    // 7201 exports projected texture-13 coordinates in o5,
                    // using the transformed position stored in o2/o3/o4.w.
                    for(size_t component=0;component<3;++component)
                        v[36+component]=world[0]*constant_float(capture.vertex_constants[156],component)-
                            world[2]*constant_float(capture.vertex_constants[157],component)+
                            world[1]*constant_float(capture.vertex_constants[158],component)+
                            constant_float(capture.vertex_constants[159],component);
                }
                if(gameplay_lit||late_gameplay_lit||(gameplay_wide_material&&!funpark_six_uv&&!three_uv_wide)) {
                    const auto second_tangent=direction(attributes.direction(b+20));
                    const auto second_binormal=perpendicular(second_tangent);
                    std::copy(second_binormal.begin(),second_binormal.end(),v.begin()+36);
                    // Both layouts retain the second tangent after their UVs.
                    // Wide materials reserve six pairs (A670 uses five); ACF uses three.
                    std::copy(second_tangent.begin(),second_tangent.end(),v.begin()+(gameplay_wide_material?20:14));
                }
            }
            source.push_back(v);}
        const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
        struct Out{float x,y,z,w;uint32_t color;std::array<float,32> values;};static_assert(sizeof(Out)==148);std::vector<Out> vertices;std::vector<uint32_t> indices;
        for(const auto& t:triangles){std::vector<V> p{source[t[0]],source[t[1]],source[t[2]]};
            p=clip_scene_ndc(std::move(p),capture.ndc_scale,capture.ndc_offset,"Scene environment");
            if((f114_foliage||late_gameplay_lit||reflected_raster||cross_6f1d||gameplay_103e||vertex_lit_aa31||late_289a) && p.size()>=3 && (capture.raster_control&3u)) {
                const auto point=[](const auto& v){return std::array<float,2>{v[0]/v[3],v[1]/v[3]};};
                const auto a=point(p[0]);float area=0.f;
                // Clipping can duplicate an endpoint lying on a clip plane.
                // Its first fan triangle is then degenerate even though the
                // remaining convex polygon has visible, consistently wound area.
                for(size_t i=1;i+1<p.size();++i) {
                    const auto b=point(p[i]),c=point(p[i+1]);
                    const float candidate=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
                    if(std::isfinite(candidate) && candidate!=0.f){area=candidate;break;}
                }
                const bool front=(capture.raster_control&4u)?area<0.f:area>0.f;
                if(area==0.f || (front?(capture.raster_control&1u):(capture.raster_control&2u)))continue;
            }
            for(size_t i=1;i+1<p.size();++i)for(const auto& v:{p[0],p[i],p[i+1]}){Out o{v[0],v[1],v[2],v[3],pack_unorm4x8({v[4],v[5],v[6],v[7]}),{}};std::copy(v.begin()+8,v.end(),o.values.begin());indices.push_back(uint32_t(vertices.size()));vertices.push_back(o);}}
        if(indices.empty())return environment_clipped(capture,triangles.size());
        DrawPacket packet;packet.abi=DrawPacket::Abi::scene_material_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;
        packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;packet.pixel_shader.source_hash=capture.pixel_shader_hash;packet.stride=148;packet.vertices.resize(vertices.size()*sizeof(Out));std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());packet.indices=std::move(indices);packet.textures=std::move(capture.textures);packet.vertex_constants.assign(capture.vertex_constants.begin(),capture.vertex_constants.end());packet.pixel_constants.assign(capture.pixel_constants.begin(),capture.pixel_constants.end());packet.width=uint32_t(capture.viewport[2]);packet.height=uint32_t(capture.viewport[3]);packet.samples=wide_shadow_depth?1u:2u;packet.viewport={0,0,float(packet.width),float(packet.height),0,1};packet.scissor={0,0,int(packet.width),int(packet.height)};if(capture.elide_default_snapshots)packet.initial_clear=DrawPacket::AttachmentClear{};else{packet.initial_color.resize(size_t(packet.width)*packet.height*packet.samples*4);packet.initial_depth.resize(size_t(packet.width)*packet.height*packet.samples,1.f);}packet.color_write_mask=capture.color_mask&15;packet.depth_test=(capture.depth_control&2)!=0;packet.depth_write=(capture.depth_control&4)!=0;packet.depth_compare=DrawPacket::Compare::less_equal;
        packet.depth_bias_constant_factor=capture.depth_bias_constant_factor;packet.depth_bias_slope_factor=capture.depth_bias_slope_factor;
        if(refractive)packet.shader_controls=capture.shader_controls;
        if(three_layer||biased_texture||blended_normal||blended_color||refractive||wide_shadow_depth||f114_foliage||late_gameplay_lit||reflected_raster||gameplay_103e) {
            packet.alpha_test=capture.color_control&8;packet.alpha_compare=DrawPacket::Compare::greater;
            packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);
            packet.depth_compare=compare((capture.depth_control>>4)&7);
        }
        if(three_layer||biased_texture||blended_normal||blended_color||refractive||wide_shadow_depth||f114_foliage||late_gameplay_lit||reflected_raster||gameplay_103e) {
            // These materials carry variable captured blend state. Partially
            // transparent output must retain the destination RGB/A contribution.
            packet.blend=capture.blend_control!=0x00010001;
            packet.color_blend={factor(capture.blend_control&31),factor((capture.blend_control>>8)&31),operation((capture.blend_control>>5)&7)};
            packet.alpha_blend={factor((capture.blend_control>>16)&31),factor((capture.blend_control>>24)&31),operation((capture.blend_control>>21)&7)};
        }
        validate_packet(packet);return packet;
    }
    if(gameplay_environment||gameplay_layered||gameplay_seven_layer||gameplay_six_layer) {
        constexpr size_t guest_stride=48;
        if(!capture.frame||!capture.order||capture.primitive!=6||capture.index_element_size!=2||capture.vertex_fetch!=95||
           capture.guest_indices.empty()||capture.guest_indices.size()%2||capture.guest_vertices.empty()||
           capture.guest_vertices.size()%guest_stride||capture.textures.size()!=(gameplay_seven_layer?7u:gameplay_six_layer?6u:gameplay_layered?5u:3u)||vertex_shader.spirv.empty()||pixel_shader.spirv.empty())
            throw Error(ErrorCode::invalid_input,"Gameplay environment capture shape");
        if(gameplay_six_layer)for(const auto& texture:capture.textures)
            if(texture.dimension!=TexturePacket::Dimension::image_2d)
                throw Error(ErrorCode::unsupported,"Six-layer environment texture dimension");
        if(gameplay_environment||gameplay_six_layer) {
            if((capture.raster_control&~7u)!=0x218000u)
                throw Error(ErrorCode::unsupported,"Gameplay environment raster control");
            if((capture.color_control&8) && (capture.color_control&7)!=4)
                throw Error(ErrorCode::unsupported,"Gameplay environment alpha comparison");
        }
        if(alternate_layer) {
            for(const auto& texture:capture.textures)if(texture.dimension!=TexturePacket::Dimension::image_2d)
                throw Error(ErrorCode::unsupported,"Alternate layer texture dimension");
            if((capture.color_control&8) && (capture.color_control&7)!=4)
                throw Error(ErrorCode::unsupported,"Alternate layer alpha comparison");
        }
        using V=std::array<float,40>;std::vector<V> source;
        auto transform=[&](const std::array<float,4>& input,uint32_t base){std::array<float,4> out{};
            for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)out[c]+=input[r]*constant_float(capture.vertex_constants[base+r],c);return out;};
        auto direction=[&](const std::array<float,3>& input){std::array<float,3> out{};
            for(size_t c=0;c<3;++c)for(size_t r=0;r<3;++r)out[c]+=input[r]*constant_float(capture.vertex_constants[216+r],c);return out;};
        for(size_t offset=0;offset<capture.guest_vertices.size();offset+=guest_stride){const auto* b=capture.guest_vertices.data()+offset;V v{};
            const auto position=scene_position(capture.native_positions,b,uint32_t(guest_stride),offset/guest_stride);
            const auto clip=transform(position,224),world=transform(position,216);std::copy(clip.begin(),clip.end(),v.begin());
            attributes.color(b+16,v.data()+4);
            // The vertex program exports seven pairs. The paired pixel
            // programs select their live pairs without changing source UV numbering.
            // Dead pairs may contain NaNs in retail buffers; do not transport
            // them as live native inputs or renumber the pairs that are used.
            const unsigned used_uv_pairs=gameplay_seven_layer?0x7fu:gameplay_six_layer?0x7eu:alternate_layer?0x79u:gameplay_layered?0x67u:0x61u;
            for(size_t pair=0;pair<7;++pair) {
                if(!(used_uv_pairs&(1u<<pair)))continue;
                v[8+pair*2]=attributes.half(b+20+pair*4);v[9+pair*2]=attributes.half(b+22+pair*4);
            }
            auto normal=direction(attributes.direction(b+12));const float length=std::sqrt(normal[0]*normal[0]+normal[1]*normal[1]+normal[2]*normal[2]);
            if(length>0)for(auto& component:normal)component/=length;
            v[22]=normal[0];v[23]=normal[1];v[24]=normal[2];
            v[25]=world[0];v[26]=world[1];v[27]=world[2];
            source.push_back(v);}
        const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
        struct Out{float x,y,z,w;uint32_t color;std::array<float,32> values;};static_assert(sizeof(Out)==148);std::vector<Out> vertices;std::vector<uint32_t> indices;
        for(const auto& t:triangles){std::vector<V> polygon{source[t[0]],source[t[1]],source[t[2]]};
            polygon=clip_scene_ndc(std::move(polygon),capture.ndc_scale,capture.ndc_offset,"Scene environment");
            if((gameplay_environment||gameplay_six_layer) && polygon.size()>=3 && (capture.raster_control&3u)) {
                const auto point=[](const auto& v){return std::array<float,2>{v[0]/v[3],v[1]/v[3]};};
                const auto a=point(polygon[0]);float area=0.f;
                // Use source winding before the NDC tail. A duplicated clip
                // endpoint can make the first fan triangle degenerate.
                for(size_t i=1;i+1<polygon.size();++i) {
                    const auto b=point(polygon[i]),c=point(polygon[i+1]);
                    const float candidate=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
                    if(std::isfinite(candidate) && candidate!=0.f){area=candidate;break;}
                }
                const bool front=(capture.raster_control&4u)?area<0.f:area>0.f;
                if(area==0.f || (front?(capture.raster_control&1u):(capture.raster_control&2u)))continue;
            }
            for(size_t i=1;i+1<polygon.size();++i)for(const auto& v:{polygon[0],polygon[i],polygon[i+1]}){Out o{v[0],v[1],v[2],v[3],pack_unorm4x8({v[4],v[5],v[6],v[7]}),{}};std::copy(v.begin()+8,v.end(),o.values.begin());indices.push_back(uint32_t(vertices.size()));vertices.push_back(o);}}
        if(indices.empty())return environment_clipped(capture,triangles.size());
        DrawPacket packet;packet.abi=DrawPacket::Abi::scene_material_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;
        packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;packet.pixel_shader.source_hash=capture.pixel_shader_hash;packet.stride=148;packet.vertices.resize(vertices.size()*sizeof(Out));std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());packet.indices=std::move(indices);packet.textures=std::move(capture.textures);packet.vertex_constants.assign(capture.vertex_constants.begin(),capture.vertex_constants.end());packet.pixel_constants.assign(capture.pixel_constants.begin(),capture.pixel_constants.end());packet.width=uint32_t(capture.viewport[2]);packet.height=uint32_t(capture.viewport[3]);packet.samples=2;packet.viewport={0,0,float(packet.width),float(packet.height),0,1};packet.scissor={0,0,int(packet.width),int(packet.height)};if(capture.elide_default_snapshots)packet.initial_clear=DrawPacket::AttachmentClear{};else{packet.initial_color.resize(size_t(packet.width)*packet.height*2*4);packet.initial_depth.resize(size_t(packet.width)*packet.height*2,1.f);}packet.color_write_mask=capture.color_mask&15;packet.depth_test=(capture.depth_control&2)!=0;packet.depth_write=(capture.depth_control&4)!=0;packet.depth_compare=DrawPacket::Compare::less_equal;packet.blend=true;packet.color_blend={factor(capture.blend_control&31),factor((capture.blend_control>>8)&31),operation((capture.blend_control>>5)&7)};packet.alpha_blend={factor((capture.blend_control>>16)&31),factor((capture.blend_control>>24)&31),operation((capture.blend_control>>21)&7)};
        if(gameplay_environment||gameplay_six_layer) {
            packet.alpha_test=capture.color_control&8;
            packet.alpha_compare=packet.alpha_test?DrawPacket::Compare::greater:DrawPacket::Compare::always;
            packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);
        }
        if(alternate_layer) {
            packet.alpha_test=capture.color_control&8;packet.alpha_compare=DrawPacket::Compare::greater;
            packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);
            packet.depth_compare=compare((capture.depth_control>>4)&7);
        }
        validate_packet(packet);return packet;
    }
    if(shadow_composite) {
        if(!capture.frame||!capture.order||capture.primitive!=6||capture.index_element_size!=2||capture.vertex_fetch!=95||capture.guest_indices.empty()||capture.guest_indices.size()%2||capture.guest_vertices.empty()||capture.guest_vertices.size()%20||!capture.textures.empty()||vertex_shader.spirv.empty()||pixel_shader.spirv.empty())throw Error(ErrorCode::invalid_input,"Shadow composite capture shape");
        using V=std::array<float,40>;std::vector<V> source;auto transform=[&](const std::array<float,4>& input,uint32_t base){std::array<float,4> out{};for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)out[c]+=input[r]*constant_float(capture.vertex_constants[base+r],c);return out;};
        for(size_t offset=0;offset<capture.guest_vertices.size();offset+=20){const auto* b=capture.guest_vertices.data()+offset;V v{};const auto p=scene_position(capture.native_positions,b,20,offset/20);auto clip=transform(p,224),world=transform(p,216),light=transform(p,220),s0=transform(light,144),s1=transform(light,148);std::copy(clip.begin(),clip.end(),v.begin());attributes.color(b+16,v.data()+4);std::copy(world.begin(),world.end(),v.begin()+24);if(s0[3]!=0){v[28]=.5f+.5f*s0[0]/s0[3];v[29]=.5f-.5f*s0[1]/s0[3];v[30]=s0[2]/s0[3];v[31]=1;}if(s1[3]!=0){v[32]=.5f+.5f*s1[0]/s1[3];v[33]=.5f-.5f*s1[1]/s1[3];v[34]=s1[2]/s1[3];v[35]=1;}source.push_back(v);}
        const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
        struct Out{float x,y,z,w;uint32_t color;std::array<float,32> values;};static_assert(sizeof(Out)==148);std::vector<Out> vertices;std::vector<uint32_t> indices;for(const auto& t:triangles){std::vector<V> p{source[t[0]],source[t[1]],source[t[2]]};p=clip_scene_ndc(std::move(p),capture.ndc_scale,capture.ndc_offset);for(size_t i=1;i+1<p.size();++i)for(const auto& v:{p[0],p[i],p[i+1]}){Out o{v[0],v[1],v[2],v[3],pack_unorm4x8({v[4],v[5],v[6],v[7]}),{}};std::copy(v.begin()+8,v.end(),o.values.begin());indices.push_back(uint32_t(vertices.size()));vertices.push_back(o);}}
        if(indices.empty())return environment_clipped(capture,triangles.size());for(unsigned i=0;i<2;++i){TexturePacket shadow;shadow.width=shadow.height=1;shadow.row_bytes=4;shadow.format=TexturePacket::Format::d24fs8_bits;shadow.rgba.resize(4);capture.textures.push_back(std::move(shadow));}
        DrawPacket packet;packet.abi=DrawPacket::Abi::scene_material_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;packet.pixel_shader.source_hash=capture.pixel_shader_hash;packet.stride=148;packet.vertices.resize(vertices.size()*sizeof(Out));std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());packet.indices=std::move(indices);packet.textures=std::move(capture.textures);packet.vertex_constants.assign(capture.vertex_constants.begin(),capture.vertex_constants.end());packet.pixel_constants.assign(capture.pixel_constants.begin(),capture.pixel_constants.end());packet.width=uint32_t(capture.viewport[2]);packet.height=uint32_t(capture.viewport[3]);packet.samples=2;packet.viewport={0,0,float(packet.width),float(packet.height),0,1};packet.scissor={0,0,int(packet.width),int(packet.height)};if(capture.elide_default_snapshots)packet.initial_clear=DrawPacket::AttachmentClear{};else{packet.initial_color.resize(size_t(packet.width)*packet.height*2*4);packet.initial_depth.resize(size_t(packet.width)*packet.height*2,1);}packet.color_write_mask=capture.color_mask&15;packet.depth_test=(capture.depth_control&2)!=0;packet.depth_write=(capture.depth_control&4)!=0;packet.depth_compare=DrawPacket::Compare::less_equal;packet.blend=true;packet.color_blend={DrawPacket::BlendFactor::source_alpha,DrawPacket::BlendFactor::inverse_source_alpha,DrawPacket::BlendOperation::add};packet.alpha_blend=packet.color_blend;validate_packet(packet);return packet;
    }
    if(late_environment) {
        if(!capture.frame||!capture.order||capture.primitive!=6||capture.index_element_size!=2||capture.vertex_fetch!=95||capture.guest_indices.empty()||capture.guest_indices.size()%2||capture.guest_vertices.empty()||capture.guest_vertices.size()%48||capture.textures.size()!=4||vertex_shader.spirv.empty()||pixel_shader.spirv.empty())throw Error(ErrorCode::invalid_input,"Late environment capture shape");
        if((capture.raster_control&~7u)!=0x218000u)
            throw Error(ErrorCode::unsupported,"31D5 environment raster control");
        if((capture.color_control&8) && (capture.color_control&7)!=4)
            throw Error(ErrorCode::unsupported,"31D5 environment alpha comparison");
        if((capture.color_control&0x10u) || (capture.depth_control&1u))
            throw Error(ErrorCode::unsupported,"31D5 environment alpha coverage or stencil");
        using V=std::array<float,40>;std::vector<V> source;auto transform=[&](const std::array<float,4>& input,uint32_t base){std::array<float,4> out{};for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)out[c]+=input[r]*constant_float(capture.vertex_constants[base+r],c);return out;};
        for(size_t offset=0;offset<capture.guest_vertices.size();offset+=48){const auto* b=capture.guest_vertices.data()+offset;V v{};const auto p=scene_position(capture.native_positions,b,48,offset/48);auto clip=transform(p,224),world=transform(p,216);std::copy(clip.begin(),clip.end(),v.begin());attributes.color(b+16,v.data()+4);for(size_t pair=0;pair<7;++pair){v[8+pair*2]=attributes.half(b+20+pair*4);v[9+pair*2]=attributes.half(b+20+pair*4+2);}auto n=attributes.direction(b+12);std::array<float,3> normal{};for(size_t c=0;c<3;++c)for(size_t r=0;r<3;++r)normal[c]+=n[r]*constant_float(capture.vertex_constants[216+r],c);float len=std::sqrt(normal[0]*normal[0]+normal[1]*normal[1]+normal[2]*normal[2]);if(len>0)for(auto& x:normal)x/=len;for(size_t i=0;i<3;++i){v[28+i]=normal[i];v[32+i]=world[i];}v[35]=1;source.push_back(v);}
        const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
        struct Out{float x,y,z,w;uint32_t color;std::array<float,32> values;};static_assert(sizeof(Out)==148);std::vector<Out> vertices;std::vector<uint32_t> indices;
        for(const auto& t:triangles){std::vector<V> p{source[t[0]],source[t[1]],source[t[2]]};
            p=clip_scene_ndc(std::move(p),capture.ndc_scale,capture.ndc_offset,"Scene environment");
            if(p.size()>=3 && (capture.raster_control&3u)) {
                // Source-space facing precedes the native NDC tail. Clipping
                // can duplicate an on-plane endpoint, so skip zero-area fans.
                const auto point=[](const auto& v){return std::array<float,2>{v[0]/v[3],v[1]/v[3]};};
                const auto a=point(p[0]);float area=0.f;
                for(size_t i=1;i+1<p.size();++i) {
                    const auto b=point(p[i]),c=point(p[i+1]);
                    const float candidate=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
                    if(std::isfinite(candidate) && candidate!=0.f){area=candidate;break;}
                }
                const bool front=(capture.raster_control&4u)?area<0.f:area>0.f;
                if(area==0.f || (front?(capture.raster_control&1u):(capture.raster_control&2u)))continue;
            }
            for(size_t i=1;i+1<p.size();++i)for(const auto& v:{p[0],p[i],p[i+1]}){Out o{v[0],v[1],v[2],v[3],pack_unorm4x8({v[4],v[5],v[6],v[7]}),{}};std::copy(v.begin()+8,v.end(),o.values.begin());indices.push_back(uint32_t(vertices.size()));vertices.push_back(o);}}
        if(indices.empty())return environment_clipped(capture,triangles.size());while(capture.textures.size()<6)capture.textures.push_back(capture.textures.back());for(unsigned i=0;i<2;++i){TexturePacket shadow;shadow.width=shadow.height=1;shadow.row_bytes=4;shadow.format=TexturePacket::Format::d24fs8_bits;shadow.rgba.resize(4);capture.textures.push_back(std::move(shadow));}
        DrawPacket packet;packet.abi=DrawPacket::Abi::scene_material_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;packet.pixel_shader.source_hash=capture.pixel_shader_hash;packet.stride=148;packet.vertices.resize(vertices.size()*sizeof(Out));std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());packet.indices=std::move(indices);packet.textures=std::move(capture.textures);packet.vertex_constants.assign(capture.vertex_constants.begin(),capture.vertex_constants.end());packet.pixel_constants.assign(capture.pixel_constants.begin(),capture.pixel_constants.end());packet.width=uint32_t(capture.viewport[2]);packet.height=uint32_t(capture.viewport[3]);packet.samples=2;packet.viewport={0,0,float(packet.width),float(packet.height),0,1};packet.scissor={0,0,int(packet.width),int(packet.height)};if(capture.elide_default_snapshots)packet.initial_clear=DrawPacket::AttachmentClear{};else{packet.initial_color.resize(size_t(packet.width)*packet.height*2*4);packet.initial_depth.resize(size_t(packet.width)*packet.height*2,1);}packet.color_write_mask=capture.color_mask&15;packet.depth_test=(capture.depth_control&2)!=0;packet.depth_write=(capture.depth_control&4)!=0;
        packet.depth_compare=compare((capture.depth_control>>4)&7);
        packet.alpha_test=capture.color_control&8;packet.alpha_compare=DrawPacket::Compare::greater;
        packet.alpha_reference=std::bit_cast<float>(capture.alpha_reference_bits);
        packet.blend=capture.blend_control!=0x00010001;
        packet.color_blend={factor(capture.blend_control&31),factor((capture.blend_control>>8)&31),operation((capture.blend_control>>5)&7)};
        packet.alpha_blend={factor((capture.blend_control>>16)&31),factor((capture.blend_control>>24)&31),operation((capture.blend_control>>21)&7)};
        validate_packet(packet);return packet;
    }
    if(late_material) {
        constexpr size_t guest_stride=44;
        if(!capture.frame||!capture.order||capture.primitive!=6||capture.index_element_size!=2||capture.vertex_fetch!=95||
           capture.guest_indices.empty()||capture.guest_indices.size()%2||capture.guest_vertices.empty()||
           capture.guest_vertices.size()%guest_stride||capture.textures.size()!=6||vertex_shader.spirv.empty()||pixel_shader.spirv.empty())
            throw Error(ErrorCode::invalid_input,"Late material capture shape");
        using V=std::array<float,40>;std::vector<V> source;
        auto transform=[&](const std::array<float,4>& input,uint32_t base){std::array<float,4> out{};
            for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)out[c]+=input[r]*constant_float(capture.vertex_constants[base+r],c);return out;};
        auto direction=[&](const std::array<float,3>& input){std::array<float,3> out{};
            for(size_t c=0;c<3;++c)for(size_t r=0;r<3;++r)out[c]+=input[r]*constant_float(capture.vertex_constants[216+r],c);return out;};
        for(size_t offset=0;offset<capture.guest_vertices.size();offset+=guest_stride){const auto* b=capture.guest_vertices.data()+offset;V v{};
            const auto position=scene_position(capture.native_positions,b,uint32_t(guest_stride),offset/guest_stride);auto clip=transform(position,224),world=transform(position,220);
            std::copy(clip.begin(),clip.end(),v.begin());attributes.color(b+20,v.data()+4);
            for(size_t pair=0;pair<5;++pair){v[8+pair*2]=attributes.half(b+24+pair*4);v[9+pair*2]=attributes.half(b+24+pair*4+2);}
            auto normal=direction(attributes.direction(b+12)),tangent=direction(attributes.direction(b+16));
            std::array<float,3> binormal{tangent[1]*normal[2]-tangent[2]*normal[1],tangent[2]*normal[0]-tangent[0]*normal[2],tangent[0]*normal[1]-tangent[1]*normal[0]};
            for(size_t i=0;i<3;++i){v[24+i]=binormal[i];v[28+i]=tangent[i];v[32+i]=normal[i];v[36+i]=world[i];}
            v[27]=world[2]+constant_float(capture.vertex_constants[219],2);v[31]=world[0]+constant_float(capture.vertex_constants[219],0);
            v[35]=world[1]+constant_float(capture.vertex_constants[219],1);v[39]=1.f;source.push_back(v);}
        const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
        struct Out{float x,y,z,w;uint32_t color;std::array<float,32> values;};static_assert(sizeof(Out)==148);std::vector<Out> vertices;std::vector<uint32_t> indices;
        for(const auto& t:triangles){std::vector<V> p{source[t[0]],source[t[1]],source[t[2]]};
            p=clip_scene_ndc(std::move(p),capture.ndc_scale,capture.ndc_offset,"Scene environment");
            for(size_t i=1;i+1<p.size();++i)for(const auto& v:{p[0],p[i],p[i+1]}){Out o{v[0],v[1],v[2],v[3],pack_unorm4x8({v[4],v[5],v[6],v[7]}),{}};std::copy(v.begin()+8,v.end(),o.values.begin());indices.push_back(uint32_t(vertices.size()));vertices.push_back(o);}}
        if(indices.empty())return environment_clipped(capture,triangles.size());
        for(unsigned i=0;i<2;++i){TexturePacket shadow;shadow.width=shadow.height=1;shadow.row_bytes=4;shadow.format=TexturePacket::Format::d24fs8_bits;shadow.rgba.resize(4);capture.textures.push_back(std::move(shadow));}
        DrawPacket packet;packet.abi=DrawPacket::Abi::scene_material_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;packet.pixel_shader.source_hash=capture.pixel_shader_hash;packet.stride=148;packet.vertices.resize(vertices.size()*sizeof(Out));std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());packet.indices=std::move(indices);packet.textures=std::move(capture.textures);packet.vertex_constants.assign(capture.vertex_constants.begin(),capture.vertex_constants.end());packet.pixel_constants.assign(capture.pixel_constants.begin(),capture.pixel_constants.end());packet.width=uint32_t(capture.viewport[2]);packet.height=uint32_t(capture.viewport[3]);packet.samples=2;packet.viewport={0,0,float(packet.width),float(packet.height),0,1};packet.scissor={0,0,int(packet.width),int(packet.height)};if(capture.elide_default_snapshots)packet.initial_clear=DrawPacket::AttachmentClear{};else{packet.initial_color.resize(size_t(packet.width)*packet.height*2*4);packet.initial_depth.resize(size_t(packet.width)*packet.height*2,1.f);}packet.color_write_mask=capture.color_mask&15;packet.depth_test=(capture.depth_control&2)!=0;packet.depth_write=(capture.depth_control&4)!=0;packet.depth_compare=DrawPacket::Compare::less_equal;validate_packet(packet);return packet;
    }
    // One identity test, and it is the only one in this branch. It asks whether the
    // *vertex* is one of the two the environment path handles - not whether the pair
    // matches, which is what it used to ask. The six numbers that vary between them
    // are vertex-side layout facts, so keying on the vertex lets a new pixel shader
    // on a known vertex through instead of needing a hand-added row. In sweep 5 that
    // was 43% of the refusals reaching this branch.
    //
    // It comes first because it is the dispatch, and it must not be reported by the
    // helper below that prefixes every term with "shape": this is an identity test and
    // no wording inside that helper could say so. It read "no environment variant
    // matched" - a shape claim over an identity test - and a sweep spent 2441 refusals
    // interpreting it as a shape problem that did not exist. gameplay_environment is
    // deliberately not tested here: the block at 1391 handles it and returns on every
    // path, so testing it was dead.
    EnvironmentVertexLayout environment_layout{};
    if(!environment_vertex_layout(capture.vertex_shader_hash,environment_layout))
        throw Error(ErrorCode::invalid_input,
            ("Scene environment pair is not one of the handled environment vertices"+
             refused_pair(capture.vertex_shader_hash,capture.pixel_shader_hash)).c_str());
    const size_t guest_stride=environment_layout.stride;
    // One message for twelve conditions means a run can only say "shape", and
    // twelve guesses is how a coverage sweep stalls. Each term names itself.
    // std::string, not const char*, so a term can carry its own numbers - the
    // gameplay-lit block already does this, and a shape refusal that cannot say
    // "textures=5 expected=3" is one a sweep has to guess at.
    const auto requires_shape=[&](bool ok,const std::string& term) {
        if(!ok)throw Error(ErrorCode::invalid_input,
            ("Scene environment capture shape: "+term+
             refused_pair(capture.vertex_shader_hash,capture.pixel_shader_hash)).c_str());
    };
    requires_shape(capture.frame!=0,"frame id absent");
    requires_shape(capture.order!=0,"draw order absent");
    requires_shape(capture.primitive==6,"primitive is not a strip");
    requires_shape(capture.index_element_size==2,"index element is not 16-bit");
    requires_shape(capture.vertex_fetch==95,"vertex fetch is not 95");
    requires_shape(!capture.guest_indices.empty() && capture.guest_indices.size()%2==0,"guest indices absent or misaligned");
    requires_shape(!capture.guest_vertices.empty(),"guest vertices absent");
    requires_shape(capture.guest_vertices.size()%guest_stride==0,"guest vertices are not a whole number of strides");
    // The generator's bound, not a copy of the two pairs that happened to be handled
    // first. The compact descriptor layout reserves binding 20 for the pixel constants
    // and puts textures at `index * 2`, so it serves at most ten; `--wide` exists for
    // programs past that and says so in its own words. Three registered pairs reached
    // this check with masks of 5, 4 and 2 assets and stopped here - 197 refusals in one
    // sweep, reported as a shape failure.
    //
    // `==3` was never about the packet: this branch passes the capture's textures
    // through unchanged and appends nothing. It was a description of the two pairs the
    // branch was written for, kept as if it were a property of the shape, and it refused
    // every other count without saying which. The generated fragments settle what the
    // real expectation is - `scene_material_4362.frag` reads its five at bindings
    // 0,2,4,6,8 and `scene_material_a523.frag` its two at 0,2, each exactly the popcount
    // of that pair's registry mask, with no cascade reads at all. The fragment is built
    // from the draw's own mask, so the two agree by construction, and what is left to
    // check is that the count fits the layout.
    requires_shape(capture.textures.size()<=10,
        "textures="+std::to_string(capture.textures.size())+" exceeds the compact layout's ten slots");
    requires_shape(!vertex_shader.spirv.empty(),"vertex artifact missing");
    requires_shape(!pixel_shader.spirv.empty(),"pixel artifact missing");
    using V=std::array<float,14>;std::vector<V> source;
    auto transform=[&](const std::array<float,4>& input){std::array<float,4> output{};
        for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)output[c]+=input[r]*constant_float(capture.vertex_constants[224+r],c);return output;};
    for(size_t offset=0;offset<capture.guest_vertices.size();offset+=guest_stride) {
        const auto* b=capture.guest_vertices.data()+offset;V v{};
        auto clip=transform(scene_position(capture.native_positions,b,uint32_t(guest_stride),offset/guest_stride));std::copy(clip.begin(),clip.end(),v.begin());
        // vf0 offset 4 is fetched as 8_8_8_8 and written with .zyxw.
        const size_t color=environment_layout.color;
        attributes.color(b+color,v.data()+4);
        // The 8-in-32 fetch reverses each packed half pair before the retail
        // yx destination reverses it back. Keep authored (u,v) order. The three
        // pair offsets are the variant's, so this is not a branch on which variant
        // it is - both layouts place their pairs at different offsets and the
        // offsets are the whole difference.
        // The uv pairs, taken from the declaration's format-31 fields in order - the rule the
        // normal and tangent offsets already follow. 2EB5814100655522 declares two pairs on a
        // 7-word stride and nothing else, so a third fixed offset would either read past the
        // vertex or repeat one of the two and call it a third. Where the declaration carries no
        // third pair the coordinate is zero, which is what the shape-lit tangent does with the
        // same evidence; the layout's own offsets are the fallback for a capture that declares
        // none, and in that fallback a zero offset means absent because byte 0 is the
        // position's first word and never a uv pair.
        std::array<std::size_t,3> uv_offsets{environment_layout.uv0,environment_layout.uv1,
                                             environment_layout.uv2};
        if(capture.native_attributes) {
            std::array<std::size_t,3> declared{};std::size_t seen=0;
            for(const auto& field:capture.native_attributes->fields) {
                if(field.declaration.format!=31 || seen>=3u)continue;
                declared[seen++]=std::size_t(field.declaration.offset_words)*4;
            }
            if(seen) {
                uv_offsets=declared;
                for(std::size_t slot=seen;slot<3;++slot)uv_offsets[slot]=0;
            }
        }
        for(std::size_t slot=0;slot<3;++slot) {
            const std::size_t offset=uv_offsets[slot];
            v[8+slot*2]=offset?attributes.half(b+offset):0.f;
            v[9+slot*2]=offset?attributes.half(b+offset+2):0.f;
        }
        source.push_back(v);
    }
    const auto triangles=scene_index_triangles(capture.native_indices,capture.guest_indices,source.size());
    struct Out{float x,y,z,w;uint32_t color;float uv0[2],uv1[2],uv2[2];};static_assert(sizeof(Out)==44);
    std::vector<Out> vertices;std::vector<uint32_t> indices;
    for(const auto& t:triangles){std::vector<V> p{source[t[0]],source[t[1]],source[t[2]]};
        p=clip_scene_ndc(std::move(p),capture.ndc_scale,capture.ndc_offset,"Scene environment");
        for(size_t i=1;i+1<p.size();++i)for(const auto& v:{p[0],p[i],p[i+1]}){Out o{v[0],v[1],v[2],v[3],0,{v[8],v[9]},{v[10],v[11]},{v[12],v[13]}};
            const auto c0=capture.pixel_constants[0];float scale[4];for(size_t c=0;c<4;++c)scale[c]=constant_float(c0,c);
            uint8_t rgba[4];for(size_t c=0;c<4;++c)rgba[c]=uint8_t(std::clamp(v[4+c]*scale[c],0.f,1.f)*255.f+.5f);
            std::memcpy(&o.color,rgba,4);indices.push_back(uint32_t(vertices.size()));vertices.push_back(o);}}
    if(indices.empty())return environment_clipped(capture,triangles.size());
    DrawPacket packet;packet.abi=DrawPacket::Abi::scene_material_v1;packet.frame_id=capture.frame;packet.draw_id=capture.order;packet.resource_generation=1;
    packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);packet.vertex_shader.source_hash=capture.vertex_shader_hash;packet.pixel_shader.source_hash=capture.pixel_shader_hash;
    packet.stride=44;packet.vertices.resize(vertices.size()*sizeof(Out));std::memcpy(packet.vertices.data(),vertices.data(),packet.vertices.size());packet.indices=std::move(indices);
    packet.textures=std::move(capture.textures);packet.vertex_constants.assign(capture.vertex_constants.begin(),capture.vertex_constants.end());packet.pixel_constants.assign(capture.pixel_constants.begin(),capture.pixel_constants.end());
    packet.width=uint32_t(capture.viewport[2]);packet.height=uint32_t(capture.viewport[3]);packet.samples=2;packet.viewport={0,0,float(packet.width),float(packet.height),0,1};packet.scissor={0,0,int(packet.width),int(packet.height)};
    if(capture.elide_default_snapshots)packet.initial_clear=DrawPacket::AttachmentClear{};else{packet.initial_color.resize(size_t(packet.width)*packet.height*2*4);packet.initial_depth.resize(size_t(packet.width)*packet.height*2,1.f);}packet.color_write_mask=capture.color_mask&15;
    packet.depth_test=(capture.depth_control&2)!=0;packet.depth_write=(capture.depth_control&4)!=0;packet.depth_compare=DrawPacket::Compare::less_equal;
    validate_packet(packet);return packet;
}

// The packet's sample count is the draw's own attachment (RB_SURFACE_INFO::msaa_samples), not the assembly's RT0 assumption of 2 - but only when the
// assembly elided its default snapshots: those are sized for 2x here, and a capture path that builds them has a 2x target by construction.
static void take_draw_samples(DrawPacket& packet,std::uint32_t samples) {
    if(samples==0u||!packet.initial_color.empty()||!packet.initial_depth.empty())return;
    packet.samples=samples;
}

std::optional<DrawPacket> prepare_scene_environment_capture(SceneEnvironmentCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    const auto scale=capture.ndc_scale,offset=capture.ndc_offset;
    const std::uint32_t samples=capture.samples;
    auto packet=prepare_scene_environment_capture_untransformed(std::move(capture),std::move(vertex_shader),std::move(pixel_shader));
    if(packet){take_draw_samples(*packet,samples);apply_scene_material_ndc_tail(*packet,scale,offset);}
    return packet;
}

std::optional<DrawPacket> prepare_missing_material_checker(SceneEnvironmentCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    // The environment family's own vertex program defines the 44-byte layout the adapter below writes, and its identity is the one whose layout lookup
    // succeeds. Naming it here is what lets the same, unmodified packet assembly draw a family it was never written for: the only thing that differs is
    // where the attribute bytes come from, and the checker reads none.
    constexpr std::uint64_t kCheckerVertexIdentity=0x117ED964325D72C4ull;
    EnvironmentVertexLayout layout{};
    if(!environment_vertex_layout(kCheckerVertexIdentity,layout))return std::nullopt;
    const std::size_t count=capture.native_positions?capture.native_positions->values.size():std::size_t(0);
    if(count==0u)return std::nullopt;
    capture.vertex_shader_hash=kCheckerVertexIdentity;
    capture.vertex_fetch=95u;   // the fetch the interdependency checks describe; the vertices below are declared in that layout
    capture.guest_vertices.assign(count*layout.stride,0u);
    // The same NDC tail `prepare_scene_environment_capture` applies after the untransformed assembly, so the checker lands in the draw's own screen space.
    const auto scale=capture.ndc_scale,offset=capture.ndc_offset;
    const std::uint32_t samples=capture.samples;
    auto packet=prepare_scene_environment_capture_untransformed(std::move(capture),std::move(vertex_shader),std::move(pixel_shader));
    if(packet){take_draw_samples(*packet,samples);apply_scene_material_ndc_tail(*packet,scale,offset);}
    return packet;
}

DrawPacket adapt_scene_environment_capture(SceneEnvironmentCapture capture,ShaderArtifact vertex_shader,ShaderArtifact pixel_shader) {
    auto packet=prepare_scene_environment_capture(std::move(capture),std::move(vertex_shader),std::move(pixel_shader));
    if(!packet)throw Error(ErrorCode::invalid_input,"Scene environment fully clipped");
    return std::move(*packet);
}

}
