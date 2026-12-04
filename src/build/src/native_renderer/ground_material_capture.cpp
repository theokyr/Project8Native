#include "ground_material_capture.h"
#include "scene_color_capture_adapter.h"
#include "title_scene_packet.h"  // elide_default_snapshots_setting
#include "shader_descriptors.h"
#include "renderer.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <sstream>

namespace thps::native_renderer {
namespace {
std::array<float,3> cross_normalized(const std::array<float,3>& n,const std::array<float,3>& t) {
    std::array<float,3> b{n[1]*t[2]-n[2]*t[1],n[2]*t[0]-n[0]*t[2],n[0]*t[1]-n[1]*t[0]};
    const float length=std::sqrt(b[0]*b[0]+b[1]*b[1]+b[2]*b[2]);
    if(!std::isfinite(length))throw Error(ErrorCode::invalid_input,"Ground tangent basis is nonfinite");
    // Retail rsq followed by its zero-multiply path leaves a parallel or zero
    // tangent basis at zero; several captured D8A7 vertices use opposite axes.
    if(length==0)return {};
    for(auto& component:b)component/=length;return b;
}
DrawPacket::BlendFactor factor(uint32_t value) {
    using F=DrawPacket::BlendFactor;
    switch(value){case 0:return F::zero;case 1:return F::one;case 4:return F::source_color;
    case 5:return F::inverse_source_color;case 6:return F::source_alpha;case 7:return F::inverse_source_alpha;
    case 8:return F::destination_color;case 9:return F::inverse_destination_color;
    case 10:return F::destination_alpha;case 11:return F::inverse_destination_alpha;case 16:return F::source_alpha_saturate;}
    throw Error(ErrorCode::unsupported,"Ground blend factor");
}
DrawPacket::BlendOperation operation(uint32_t value) {
    using O=DrawPacket::BlendOperation;
    switch(value){case 0:return O::add;case 1:return O::subtract;case 2:return O::minimum;
    case 3:return O::maximum;case 4:return O::reverse_subtract;}
    throw Error(ErrorCode::unsupported,"Ground blend operation");
}
}
DrawPacket adapt_ground_material_capture(GroundMaterialCapture c,ShaderArtifact vertex,ShaderArtifact pixel) {
    const auto attributes=scene_attributes(c);
    const auto* spec=ground_material_spec(c.vertex_shader_hash,c.pixel_shader_hash);
    if(!spec||!c.frame||!c.order||c.primitive!=6||c.index_element_size!=2||c.index_offset||
       c.vertex_fetch!=95||c.vertex_endian!=2||c.vertices.empty()||c.vertices.size()%spec->guest_stride||
       c.indices.empty()||c.indices.size()%2||c.assets.size()!=spec->asset_textures)
        throw Error(ErrorCode::invalid_input,"Ground material source shape");
    // Expected from the fragment, not from the table's `cube_asset_mask`.
    //
    // A cube is not a convention this table can get wrong or right: it is an `OpTypeImage`
    // with `Dim` = Cube, in the artifact the adapter is about to bind, and the descriptor
    // reader already extracts exactly that list - its own comment says the cube list "is
    // what the wide path currently decides by comparing the vertex hash against one value".
    // The ground path was the other half of that hand-fix, so it is now the artifact too.
    // `cube_asset_mask` stays in the table as a cross-check and is asserted against the
    // fragment rather than trusted.
    const auto descriptors=shader_descriptors(pixel.spirv);
    // A stub artifact declares no images, and this test has no artifact directory, so an
    // empty list means "the fragment says nothing" rather than "nothing is a cube" - the
    // same fallback the shape-lit normal and tangent use for a capture with no declaration.
    // The table is then the only answer available, which is what it was for all along.
    const bool from_artifact=!descriptors.image_bindings.empty();
    for(size_t i=0;i<c.assets.size();++i) {
        // The adapter's convention is `slot * 2`; the ground slots follow it, which the
        // sorted binding list confirms - 12 images of which ten are the assets at 0..18.
        const bool want_cube=from_artifact?descriptors.cube_at_binding(uint32_t(i*2)):
            bool(spec->cube_asset_mask&(1u<<i));
        // Only the dimension disagreement is repaired here.
        //
        // An earlier version of this also substituted whenever the slot looked unbound, read
        // from `c.fetch_words`. `common<GroundMaterialCapture>` never fills that array - it is
        // a member of the capture struct, not of TitleSceneInputs - so every slot read as
        // zero, every asset was replaced by the null view, and the late oracle refused the
        // packet 3347 times on "texture[0]:width a={4} b={10928}". The unbound case already
        // has an owner: `asset(in,slot)` returns the bc1 null asset for an optional slot the
        // mask omits, so by the time this runs a slot with no guest binding already carries the
        // fallback that path chose, and re-deciding it here from an unpopulated array is how a
        // repair turns into the fault.
        const bool got_cube=c.assets[i].dimension==TexturePacket::Dimension::cube;
        if(got_cube!=want_cube) {
            // One rule for the reason a slot can disagree with the fragment: the guest bound a
            // resource of the other dimension. The answer is the SDK's zero null view of the
            // dimension the fragment samples - the repair the wide-material path already
            // applies to every mismatch, and the case the scene adapter names for cubes: a cube
            // fetch that sees a 2D resource gets a zero null cube, and those bytes are never
            // reinterpreted as cube faces.
            //
            // Refusing instead stopped the whole frame. Every candidate frame of the
            // 2026-10-16 factory run died here on
            // "Ground material texture dimension: slot=3 binding=6 got_cube=0 expected_cube=1",
            // the catch in title_constant_order_bridge.cpp logged it and returned, and because
            // a refused capture publishes no packet the coordinator never saw a candidate at
            // all and failed on an fd packet deadline at frame=0. The repair is visible: the
            // frame publishes, and a wrong substitution renders as black where the refusal
            // rendered nothing. `native ground scene capture:` counts the ones that publish.
            TexturePacket zero;
            zero.dimension=want_cube?TexturePacket::Dimension::cube
                                    :TexturePacket::Dimension::image_2d;
            zero.width=zero.height=1;zero.row_bytes=4;
            zero.format=TexturePacket::Format::rgba8;
            zero.min_filter=zero.mag_filter=TexturePacket::Filter::nearest;
            zero.address_u=zero.address_v=TexturePacket::Address::clamp;
            zero.rgba.assign(want_cube?24u:4u,0);
            c.assets[i]=std::move(zero);
        }
        // The table's own claim about this slot, checked rather than believed, wherever
        // there is an artifact to check it against.
        if(from_artifact && bool(spec->cube_asset_mask&(1u<<i))!=want_cube)
            throw Error(ErrorCode::unsupported,("Ground material cube mask disagrees with the "
                "fragment: slot="+std::to_string(i)+" table="+
                std::to_string(bool(spec->cube_asset_mask&(1u<<i)))+" fragment="+
                std::to_string(want_cube)+" table_mask=0x"+
                std::to_string(spec->cube_asset_mask)+refused_pair(c.vertex_shader_hash,
                c.pixel_shader_hash)).c_str());
    }
    // Stencil is disabled in every observed word (0x700736, 0x708736, 0x708536, 0x700236, ...), which differ only in the stencil fields the
    // hardware ignores then: the state is the z state (enabled, writing, less-equal), 0x36 once the stencil fields are set aside.
    if(c.mode_control!=4||scene_depth_state(c.depth_control)!=0x36||c.color_mask>15||
       (c.color_control!=0x87000004 && c.color_control!=0x8700000C)) {
        std::ostringstream detail;
        detail<<"Ground material raster state mode=0x"<<std::hex<<c.mode_control
              <<" depth=0x"<<c.depth_control<<" color=0x"<<c.color_control
              <<" blend=0x"<<c.blend_control<<" mask=0x"<<c.color_mask;
        throw Error(ErrorCode::unsupported,detail.str());
    }
    if(c.viewport[0]!=0||c.viewport[1]!=0||c.viewport[2]<=0||c.viewport[3]<=0||
       c.viewport[2]>4096||c.viewport[3]>4096||std::floor(c.viewport[2])!=c.viewport[2]||std::floor(c.viewport[3])!=c.viewport[3])
        throw Error(ErrorCode::invalid_input,"Ground material viewport");
    auto constant=[&](uint32_t row,size_t col){return std::bit_cast<float>(c.vertex_constants[row][col]);};
    auto transform=[&](const std::array<float,4>& p,uint32_t base) {
        std::array<float,4> result{};
        for(size_t row=0;row<4;++row)for(size_t col=0;col<4;++col)result[col]+=p[row]*constant(base+row,col);
        return result;
    };
    auto direction=[&](const std::array<float,3>& p) {
        std::array<float,3> result{};
        for(size_t row=0;row<3;++row)for(size_t col=0;col<3;++col)result[col]+=p[row]*constant(216+row,col);
        return result;
    };
    std::vector<GroundVertex> vertices;vertices.reserve(c.vertices.size()/spec->guest_stride);
    for(size_t offset=0;offset<c.vertices.size();offset+=spec->guest_stride) {
        const auto* raw=c.vertices.data()+offset;GroundVertex out{};
        const auto p=scene_position(c.native_positions,raw,spec->guest_stride,offset/spec->guest_stride);
        out.position=transform(p,224);const auto world=transform(p,216),light=transform(p,220);
        const auto n=direction(attributes.direction(raw+12)),t=direction(attributes.direction(raw+16)),b=cross_normalized(n,t);
        for(size_t k=0;k<3;++k){out.basis_position[0][k]=b[k];out.basis_position[1][k]=t[k];out.basis_position[2][k]=n[k];}
        for(size_t k=0;k<3;++k)out.basis_position[k][3]=world[k];
        if(spec->second_normal){out.second_basis[1]=direction(attributes.direction(raw+20));out.second_basis[0]=cross_normalized(n,out.second_basis[1]);}
        const auto* color=raw+(spec->second_normal?24:20);
        // 8-in-32 fetch plus the source zyxw destination: ARGB bytes -> RGBA.
        out.color=attributes.rgba8(color);
        const auto* uv=color+4;
        for(size_t k=0;k<spec->uv_pairs;++k)out.uv[k]={attributes.half(uv+k*4),attributes.half(uv+k*4+2)};
        for(size_t k=0;k<2;++k) {
            const auto q=transform(light,144+4*k);
            if(!std::isfinite(q[3])||q[3]==0)throw Error(ErrorCode::invalid_input,"Ground shadow projection W");
            out.shadow[k]={constant(255,0)+q[0]*constant(255,0)/q[3],constant(255,0)+q[1]*constant(255,1)/q[3],q[2]/q[3]};
        }
        vertices.push_back(out);
    }
    DrawPacket p;p.abi=DrawPacket::Abi::scene_material_v1;p.frame_id=c.frame;p.draw_id=c.order;p.resource_generation=1;
    for(const auto& triangle:scene_index_triangles(c.native_indices,c.indices,vertices.size()))
        p.indices.insert(p.indices.end(),triangle.begin(),triangle.end());
    p.vertex_shader=std::move(vertex);p.pixel_shader=std::move(pixel);
    p.vertex_shader.source_hash=c.vertex_shader_hash;p.pixel_shader.source_hash=c.pixel_shader_hash;
    p.stride=sizeof(GroundVertex);p.vertices.resize(vertices.size()*sizeof(GroundVertex));std::memcpy(p.vertices.data(),vertices.data(),p.vertices.size());
    p.vertex_constants.assign(c.vertex_constants.begin(),c.vertex_constants.end());p.pixel_constants.assign(c.pixel_constants.begin(),c.pixel_constants.end());
    p.textures=std::move(c.assets);
    // Codec markers only. The backend requires both same-frame GPU cascades
    // and never uploads these bytes as a substitute for a missing shadow map.
    for(size_t k=0;k<2;++k){TexturePacket shadow;shadow.width=shadow.height=1;shadow.row_bytes=4;shadow.format=TexturePacket::Format::d24fs8_bits;shadow.rgba.resize(4);p.textures.push_back(std::move(shadow));}
    p.width=uint32_t(c.viewport[2]);p.height=uint32_t(c.viewport[3]);p.samples=2;p.viewport=c.viewport;p.scissor=c.scissor;
    // The default attachments as an explicit clear on the product path (see SceneMaterialCapture::elide_default_snapshots).
    if(elide_default_snapshots_setting())p.initial_clear=DrawPacket::AttachmentClear{};
    else{p.initial_color.resize(size_t(p.width)*p.height*2*4);p.initial_depth.resize(size_t(p.width)*p.height*2,1.f);}
    p.color_write_mask=c.color_mask;p.depth_test=p.depth_write=true;p.depth_compare=DrawPacket::Compare::less_equal;
    p.alpha_test=c.color_control&8;p.alpha_compare=DrawPacket::Compare::greater;p.alpha_reference=std::bit_cast<float>(c.alpha_reference_bits);
    p.color_blend={factor(c.blend_control&31),factor((c.blend_control>>8)&31),operation((c.blend_control>>5)&7)};
    p.alpha_blend={factor((c.blend_control>>16)&31),factor((c.blend_control>>24)&31),operation((c.blend_control>>21)&7)};
    p.blend=c.blend_control!=0x10001;
    apply_scene_material_ndc_tail(p,c.ndc_scale,c.ndc_offset);
    validate_packet(p);return p;
}
}
