#include "scene_shadow_layered_capture.h"
#include "title_scene_packet.h"  // elide_default_snapshots_setting
#include "renderer.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <sstream>

namespace thps::native_renderer {
std::optional<DrawPacket> prepare_scene_shadow_layered_capture(SceneShadowLayeredCapture c,ShaderArtifact vs,ShaderArtifact ps) {
    const auto layout=shadow_layered_layout(c.vertex_shader_hash,c.pixel_shader_hash);
    const auto stride=layout.stride,assets=layout.assets;
    const bool captured_cull=(c.vertex_shader_hash==0x96B14AFDAFF78D48ull &&
        c.pixel_shader_hash==0x58263FD92B58CFD7ull) ||
        (c.vertex_shader_hash==0x12302B5403455E79ull && c.pixel_shader_hash==0xDEDA5BD9E1D0DE98ull);
    if(captured_cull && (c.raster_control&~7u)!=0x218000u)
        throw Error(ErrorCode::unsupported,"Shadow layered material raster control");
    if(!stride ||
       !c.frame || !c.order || c.primitive!=6 || c.index_element_size!=2 || c.vertex_fetch!=95 ||
       c.guest_vertices.empty() || c.guest_vertices.size()%stride || c.guest_indices.empty() ||
       c.guest_indices.size()%2 || c.textures.size()!=assets || vs.spirv.empty() || ps.spirv.empty())
        throw Error(ErrorCode::invalid_input,"Shadow layered source shape");
    // Stencil is disabled in every observed word (0x700736, 0x708736, 0x708536, 0x700236, ...), which differ only in the stencil fields the
    // hardware ignores then: the state is the z state (enabled, writing, less-equal), 0x36 once the stencil fields are set aside.
    if(c.mode_control!=4 || scene_depth_state(c.depth_control)!=0x36 || (c.color_control!=0x87000004 && c.color_control!=0x8700000C) ||
       (c.blend_control!=0x10001 && c.blend_control!=0x07060706) || c.color_mask!=15) {
        std::ostringstream detail;
        detail<<"Shadow layered raster state mode=0x"<<std::hex<<c.mode_control
              <<" depth=0x"<<c.depth_control<<" color=0x"<<c.color_control
              <<" blend=0x"<<c.blend_control<<" mask=0x"<<c.color_mask;
        throw Error(ErrorCode::unsupported,detail.str());
    }
    if(c.viewport[0]!=0 || c.viewport[1]!=0 || c.viewport[4]!=0 || c.viewport[5]!=1 ||
       !std::isfinite(c.viewport[2]) || !std::isfinite(c.viewport[3]) ||
       c.viewport[2]<=0 || c.viewport[3]<=0 || c.viewport[2]>4096 || c.viewport[3]>4096 ||
       std::floor(c.viewport[2])!=c.viewport[2] || std::floor(c.viewport[3])!=c.viewport[3])
        throw Error(ErrorCode::invalid_input,"Shadow layered viewport");
    if(layout.tangent_normal || c.pixel_shader_hash==0xDEDA5BD9E1D0DE98ull ||
       c.pixel_shader_hash==0x526C73593E1D3EE6ull)for(const auto& texture:c.textures)
        if(texture.dimension!=TexturePacket::Dimension::image_2d)
            throw Error(ErrorCode::unsupported,"Normal shadow asset dimension");
    const auto attributes=scene_attributes(c);
    const auto constant=[&](uint32_t row,size_t col){return std::bit_cast<float>(c.vertex_constants[row][col]);};
    const auto transform=[&](const std::array<float,4>& p,uint32_t base) {
        std::array<float,4> out{};
        for(size_t row=0;row<4;++row)for(size_t col=0;col<4;++col)out[col]+=p[row]*constant(base+row,col);
        return out;
    };
    std::vector<ShadowLayeredVertex> vertices(c.guest_vertices.size()/stride);
    for(size_t i=0;i<vertices.size();++i) {
        auto& out=vertices[i];const auto* raw=c.guest_vertices.data()+i*stride;
        const auto p=scene_position(c.native_positions,raw,stride,i);
        // The source's _xzy fetch writes are undone by its position ALU.
        out.position=transform(p,224);const auto world=transform(p,216),light=transform(p,220);
        std::copy_n(world.begin(),3,out.world.begin());
        const auto normal=attributes.direction(raw+12);
        for(size_t row=0;row<3;++row)for(size_t col=0;col<3;++col)
            out.normal[col]+=normal[row]*constant(216+row,col);
        if(layout.normalize_normal) {
            float length=0;for(float v:out.normal)length+=v*v;
            if(length>0)for(float& v:out.normal)v/=std::sqrt(length);
        }
        if(layout.tangent_normal) {
            const auto tangent=attributes.direction(raw+layout.tangent_offset);
            for(size_t row=0;row<3;++row)for(size_t col=0;col<3;++col)
                out.tangent[col]+=tangent[row]*constant(216+row,col);
            const auto& n=out.normal;const auto& t=out.tangent;
            out.binormal={n[1]*t[2]-n[2]*t[1],n[2]*t[0]-n[0]*t[2],n[0]*t[1]-n[1]*t[0]};
            float squared=0;for(float v:out.binormal)squared+=v*v;
            if(squared>0)for(float& v:out.binormal)v/=std::sqrt(squared);
            // F969 consumes the first basis; 226A consumes only the second.
        }
        const size_t color_offset=layout.color_offset;
        out.color=attributes.rgba8(raw+color_offset);
        for(size_t k=0;k<layout.uv_pairs;++k)out.uv[k]={attributes.half(raw+color_offset+4+k*4),attributes.half(raw+color_offset+6+k*4)};
        for(size_t k=0;k<2;++k) {
            const auto q=transform(light,144+4*k);
            if(!std::isfinite(q[3]) || q[3]==0)throw Error(ErrorCode::unsupported,"Shadow layered projection W");
            out.shadow[k]={constant(255,0)+q[0]*constant(255,0)/q[3],
                constant(255,0)+q[1]*constant(255,1)/q[3],q[2]/q[3]};
        }
    }
    DrawPacket p;p.abi=DrawPacket::Abi::scene_material_v1;p.frame_id=c.frame;p.draw_id=c.order;p.resource_generation=1;
    p.vertex_shader=std::move(vs);p.pixel_shader=std::move(ps);
    p.vertex_shader.source_hash=c.vertex_shader_hash;p.pixel_shader.source_hash=c.pixel_shader_hash;
    p.stride=sizeof(ShadowLayeredVertex);p.vertices.resize(vertices.size()*p.stride);
    std::memcpy(p.vertices.data(),vertices.data(),p.vertices.size());
    for(const auto& triangle:scene_index_triangles(c.native_indices,c.guest_indices,vertices.size())) {
        if(captured_cull && (c.raster_control&3u)) {
            // Homogeneous source facing remains valid across W=0. Dividing
            // each original vertex by W would reverse camera-crossing faces.
            // The native NDC tail is applied later and must not change which
            // source face the captured cull bits select.
            const auto& a=vertices[triangle[0]].position;
            const auto& b=vertices[triangle[1]].position;
            const auto& d=vertices[triangle[2]].position;
            const double area=double(a[0])*(double(b[1])*d[3]-double(b[3])*d[1])-
                double(a[1])*(double(b[0])*d[3]-double(b[3])*d[0])+
                double(a[3])*(double(b[0])*d[1]-double(b[1])*d[0]);
            if(!std::isfinite(area))throw Error(ErrorCode::invalid_input,"Shadow layered nonfinite source facing");
            const bool front=(c.raster_control&4u)?area<0:area>0;
            if(area==0 || (front?(c.raster_control&1u):(c.raster_control&2u)))continue;
        }
        p.indices.insert(p.indices.end(),triangle.begin(),triangle.end());
    }
    if(captured_cull && p.indices.empty())return {};
    p.vertex_constants.assign(c.vertex_constants.begin(),c.vertex_constants.end());
    p.pixel_constants.assign(c.pixel_constants.begin(),c.pixel_constants.end());p.textures=std::move(c.textures);
    // Keep legacy padding through slot5, then place the two native shadow
    // markers after all assets. Seven-asset materials use bindings14/16.
    while(p.textures.size()<layout.shadow_offset()) {TexturePacket unused;unused.width=unused.height=1;unused.row_bytes=4;unused.rgba.resize(4);p.textures.push_back(std::move(unused));}
    for(size_t i=0;i<2;++i) {
        TexturePacket shadow;shadow.width=shadow.height=1;shadow.row_bytes=4;
        shadow.format=TexturePacket::Format::d24fs8_bits;shadow.rgba.resize(4);p.textures.push_back(std::move(shadow));
    }
    p.width=uint32_t(c.viewport[2]);p.height=uint32_t(c.viewport[3]);p.samples=2;p.viewport=c.viewport;p.scissor=c.scissor;
    // The default attachments as an explicit clear on the product path (see SceneMaterialCapture::elide_default_snapshots).
    if(elide_default_snapshots_setting())p.initial_clear=DrawPacket::AttachmentClear{};
    else{p.initial_color.resize(size_t(p.width)*p.height*2*4);p.initial_depth.resize(size_t(p.width)*p.height*2,1.f);}
    p.depth_test=p.depth_write=true;p.depth_compare=DrawPacket::Compare::less_equal;
    p.blend=c.blend_control==0x07060706;
    if(p.blend)p.color_blend=p.alpha_blend={DrawPacket::BlendFactor::source_alpha,
        DrawPacket::BlendFactor::inverse_source_alpha,DrawPacket::BlendOperation::add};
    p.alpha_test=c.color_control&8;p.alpha_compare=DrawPacket::Compare::greater;
    p.alpha_reference=std::bit_cast<float>(c.alpha_reference_bits);
    apply_scene_material_ndc_tail(p,c.ndc_scale,c.ndc_offset);
    validate_packet(p);return p;
}
DrawPacket adapt_scene_shadow_layered_capture(SceneShadowLayeredCapture c,ShaderArtifact vs,ShaderArtifact ps) {
    auto packet=prepare_scene_shadow_layered_capture(std::move(c),std::move(vs),std::move(ps));
    if(!packet)throw Error(ErrorCode::invalid_input,"Shadow layered fully culled");
    return std::move(*packet);
}
}
