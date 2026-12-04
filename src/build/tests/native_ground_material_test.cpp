#include "native_renderer/ground_material_capture.h"
#include "native_renderer/renderer.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;
namespace {
void be32(std::vector<uint8_t>& v,size_t offset,uint32_t word){for(size_t i=0;i<4;++i)v[offset+i]=uint8_t(word>>(24-i*8));}
GroundMaterialCapture fixture(const GroundMaterialSpec& spec) {
    GroundMaterialCapture c;c.frame=71;c.order=102;c.vertex_shader_hash=spec.vertex_shader;c.pixel_shader_hash=spec.pixel_shader;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.vertex_endian=2;
    c.viewport={0,0,32,24,0,1};c.scissor={2,3,30,23};c.mode_control=4;c.depth_control=0x700736;
    c.color_mask=15;c.color_control=0x87000004;c.blend_control=0x10001;
    for(uint32_t base:{144u,148u,216u,220u,224u})for(uint32_t i=0;i<4;++i)c.vertex_constants[base+i][i]=std::bit_cast<uint32_t>(1.f);
    c.vertex_constants[255][0]=std::bit_cast<uint32_t>(.5f);c.vertex_constants[255][1]=std::bit_cast<uint32_t>(-.5f);
    c.vertices.resize(spec.guest_stride*4);
    for(size_t i=0;i<4;++i) {
        const size_t off=i*spec.guest_stride;be32(c.vertices,off,std::bit_cast<uint32_t>((i&1)*.5f));
        be32(c.vertices,off+4,std::bit_cast<uint32_t>((i>>1)*.5f));be32(c.vertices,off+8,std::bit_cast<uint32_t>(.25f));
        be32(c.vertices,off+12,511u<<22);be32(c.vertices,off+16,1023);
        if(spec.second_normal)be32(c.vertices,off+20,1023u<<11);
        const size_t color=off+(spec.second_normal?24:20);be32(c.vertices,color,0x80402010);
        for(size_t uv=0;uv<spec.uv_pairs;++uv)be32(c.vertices,color+4+uv*4,0x34003800); // BE half2 (0.25,0.5).
    }
    c.indices={0,0,0,1,0,2,0,3,0x7f,0xff,0,0,0,2,0,3};
    for(size_t i=0;i<spec.asset_textures;++i) {
        TexturePacket t;t.width=t.height=4;
        t.format=(spec.normal_asset_mask&(1u<<i))?TexturePacket::Format::bc5_unorm:TexturePacket::Format::bc1_rgba;
        t.row_bytes=t.format==TexturePacket::Format::bc5_unorm?16:8;
        if(spec.cube_asset_mask&(1u<<i)){
            t.dimension=TexturePacket::Dimension::cube;t.format=TexturePacket::Format::rgba8;t.row_bytes=t.width*4;
            t.address_u=t.address_v=TexturePacket::Address::clamp;
        }
        const auto rows=t.format==TexturePacket::Format::rgba8?t.height:(t.height+3)/4;
        t.rgba.resize(t.row_bytes*rows*t.array_layers());c.assets.push_back(t);
        // A bound slot has a nonzero fetch constant. The adapter reads a zero fetch as "the
        // guest bound nothing here" and substitutes a zero texture of the declared dimension,
        // so a fixture that leaves these zero is a fixture where no asset is bound at all.
        c.fetch_words[i][0]=0x10000u+i;
    }
    return c;
}
ShaderArtifact shader(){ShaderArtifact a;a.spirv={0x07230203,0x10000,0,1,0};return a;}
}
int main() {
    int failures=0;
    auto rejects=[&](GroundMaterialCapture c){try{adapt_ground_material_capture(std::move(c),shader(),shader());++failures;}catch(const Error&) {}};
    for(const auto& spec:ground_material_specs) {
        auto c=fixture(spec);auto p=adapt_ground_material_capture(c,shader(),shader());GroundVertex v;std::memcpy(&v,p.vertices.data(),sizeof(v));
        for(const auto depth:{0x708736u,0x708536u}) {
            auto inert_stencil=c;inert_stencil.depth_control=depth;
            const auto same=adapt_ground_material_capture(inert_stencil,shader(),shader());
            if(same.vertices!=p.vertices||same.indices!=p.indices||same.depth_test!=p.depth_test||
               same.depth_write!=p.depth_write||same.depth_compare!=p.depth_compare||
               same.stencil_equal!=p.stencil_equal||same.color_write_mask!=p.color_write_mask)++failures;
            inert_stencil.depth_control|=1;rejects(inert_stencil);
        }
        if(spec.vertex_shader==0xD8A7C6C9422B5728ull &&
           (spec.pixel_shader==0xCA7AD8EAB515B691ull || spec.pixel_shader==0xD9F534C4C36B03E2ull)) {
            auto parallel=c;
            be32(parallel.vertices,12,0x000003ff); // Normal +X.
            be32(parallel.vertices,16,0x00000401); // First tangent -X.
            be32(parallel.vertices,20,0x00000401); // Second tangent -X.
            const auto flat=adapt_ground_material_capture(parallel,shader(),shader());
            GroundVertex first{};std::memcpy(&first,flat.vertices.data(),sizeof(first));
            if(first.basis_position[0]!=std::array<float,4>{0,0,0,0} ||
               first.second_basis[0]!=std::array<float,3>{0,0,0} ||
               first.second_basis[1]!=std::array<float,3>{-1,0,0})++failures;
        }
        if(spec.vertex_shader==0x5F660D40B7EA01ECull) {
            auto ndc=c;ndc.ndc_offset={1.f/32,1.f/24,0.f};
            const auto shifted=adapt_ground_material_capture(ndc,shader(),shader());GroundVertex first{};
            std::memcpy(&first,shifted.vertices.data(),sizeof(first));
            if(first.position!=std::array<float,4>{1.f/32,-1.f/24,.25f,1.f} ||
               first.uv!=v.uv || first.shadow!=v.shadow || shifted.indices!=p.indices)++failures;
        }
        auto owned=c;TitleShaderResources resources;TitleVertexFetch declaration;
        declaration.fetch=95;declaration.stride_words=spec.guest_stride/4;declaration.format=57;
        declaration.is_signed=true;declaration.swizzle={0,1,2,7};resources.fetches.push_back(declaration);
        owned.native_positions=prepare_title_scene_positions(resources,owned.vertices,2);
        const auto field=[&](uint32_t offset,uint32_t format) {
            auto d=declaration;d.offset_words=offset;d.format=format;d.is_signed=format!=6;d.is_normalized=format!=31;
            resources.fetches.push_back(d);
        };
        field(3,16);field(4,16);if(spec.second_normal)field(5,16);
        const uint32_t color_word=spec.second_normal?6:5;field(color_word,6);
        for(uint32_t uv=0;uv<spec.uv_pairs;++uv)field(color_word+1+uv,31);
        owned.native_attributes=prepare_title_scene_attributes(resources,{std::span<const uint8_t>{},owned.vertices},{0,2});
        std::fill(owned.vertices.begin(),owned.vertices.end(),0);
        const auto cpu_positions=adapt_ground_material_capture(owned,shader(),shader());
        if(cpu_positions.vertices!=p.vertices || cpu_positions.indices!=p.indices)++failures;
        auto little=c;little.indices={0,0,1,0,2,0,3,0,99,0,0,0,2,0,3,0};
        little.native_indices=prepare_title_scene_indices(little.indices,6,2,0,99,1u<<21,0,0,3);
        const auto prepared=adapt_ground_material_capture(little,shader(),shader());
        if(prepared.indices!=p.indices || prepared.vertices!=p.vertices)++failures;
        little.indices[0]=1;rejects(little);
        if(p.stride!=sizeof(v)||p.vertices.size()!=4*sizeof(v)||p.indices!=std::vector<uint32_t>{0,1,2,2,1,3,0,2,3}||
           p.textures.size()!=spec.asset_textures+2||p.scissor!=c.scissor||p.blend||p.alpha_test||p.depth_compare!=DrawPacket::Compare::less_equal)++failures;
        if(v.position!=std::array<float,4>{0,0,.25f,1}||v.color!=0x80102040||
           v.basis_position[0]!=std::array<float,4>{0,1,0,0}||v.basis_position[1]!=std::array<float,4>{1,0,0,0}||
           v.basis_position[2]!=std::array<float,4>{0,0,1,.25f}||v.shadow[0]!=std::array<float,3>{.5f,.5f,.25f})++failures;
        for(size_t i=0;i<spec.uv_pairs;++i)if(v.uv[i]!=std::array<float,2>{.25f,.5f})++failures;
        if(spec.second_normal && (v.second_basis[0]!=std::array<float,3>{-1,0,0}||v.second_basis[1]!=std::array<float,3>{0,1,0}))++failures;
        if(ground_material_fetch(spec,spec.asset_textures)!=14||ground_material_fetch(spec,spec.asset_textures+1)!=15)++failures;
        // Source signed-normalized fetch maps both negative endpoints to -1;
        // it preserves component quantization instead of normalizing vectors.
        auto endpoint=fixture(spec);be32(endpoint.vertices,12,512u<<22);
        auto decoded=adapt_ground_material_capture(endpoint,shader(),shader());
        std::memcpy(&v,decoded.vertices.data(),sizeof(v));
        if(v.basis_position[2][2]!=-1.f)++failures;
        be32(endpoint.vertices,12,513u<<22);decoded=adapt_ground_material_capture(endpoint,shader(),shader());
        std::memcpy(&v,decoded.vertices.data(),sizeof(v));
        if(v.basis_position[2][2]!=-1.f)++failures;
        be32(endpoint.vertices,12,(256u<<22)|512u);decoded=adapt_ground_material_capture(endpoint,shader(),shader());
        std::memcpy(&v,decoded.vertices.data(),sizeof(v));
        if(std::abs(v.basis_position[2][0]-.50048876f)>1e-7f || std::abs(v.basis_position[2][2]-.50097847f)>1e-7f)++failures;
        c.color_control|=8;c.alpha_reference_bits=std::bit_cast<uint32_t>(.25f);p=adapt_ground_material_capture(c,shader(),shader());
        if(!p.alpha_test||p.alpha_compare!=DrawPacket::Compare::greater||p.alpha_reference!=.25f)++failures;
        c=fixture(spec);c.vertex_endian=0;rejects(c);c=fixture(spec);c.index_offset=1;rejects(c);
        c=fixture(spec);c.indices[1]=4;rejects(c);c=fixture(spec);c.pixel_shader_hash^=1;rejects(c);
        c=fixture(spec);c.mode_control=0;rejects(c);c=fixture(spec);c.assets.pop_back();rejects(c);
        if(spec.cube_asset_mask){
            // A slot the fragment samples as a cube while the guest bound it as 2D is the SDK's
            // null-view case, not a refusal. This assertion used to be `rejects(c)`, and that
            // refusal stopped every candidate frame of the 2026-10-16 factory run.
            c=fixture(spec);c.assets[3].dimension=TexturePacket::Dimension::image_2d;
            const auto repaired=adapt_ground_material_capture(c,shader(),shader());
            if(repaired.textures[3].dimension!=TexturePacket::Dimension::cube||
               repaired.textures[3].width!=1||repaired.textures[3].height!=1||
               repaired.textures[3].rgba.size()!=24||
               std::any_of(repaired.textures[3].rgba.begin(),repaired.textures[3].rgba.end(),
                           [](uint8_t byte){return byte!=0;}))++failures;
            // And the other direction: a cube bound where the fragment samples 2D, on the
            // first slot the table does not call a cube.
            for(uint32_t slot=0;slot<spec.asset_textures;++slot) {
                if(spec.cube_asset_mask&(1u<<slot))continue;
                c=fixture(spec);c.assets[slot].dimension=TexturePacket::Dimension::cube;
                const auto flattened=adapt_ground_material_capture(c,shader(),shader());
                if(flattened.textures[slot].dimension!=TexturePacket::Dimension::image_2d||
                   flattened.textures[slot].rgba.size()!=4)++failures;
                break;
            }
            // A slot that already agrees with the fragment keeps its own bytes. The unbound
            // half of the earlier rule read `c.fetch_words`, which `common<>` never fills, so
            // it was true for every slot and replaced every asset with the null view - the
            // late oracle refused that packet 3347 times on "texture[0]:width a={4} b={10928}".
            {
                uint32_t slot=0;while(slot<spec.asset_textures && !(spec.cube_asset_mask&(1u<<slot)))++slot;
                if(slot<spec.asset_textures) {
                    // Zeroed first: `common<GroundMaterialCapture>` never fills this array, so
                    // in production it is all zero for every slot. The fixture sets it, which
                    // is exactly what hid the fault from this test the first time.
                    c=fixture(spec);for(auto& words:c.fetch_words)words={};
                    const auto before=c.assets[slot];
                    const auto kept=adapt_ground_material_capture(c,shader(),shader());
                    if(kept.textures[slot].width!=before.width||kept.textures[slot].height!=before.height||
                       kept.textures[slot].format!=before.format||kept.textures[slot].row_bytes!=before.row_bytes||
                       kept.textures[slot].rgba.size()!=before.rgba.size())++failures;
                }
            }
        }
    }
    try {
        auto c=fixture(ground_material_specs[0]);c.mode_control=0;
        adapt_ground_material_capture(std::move(c),shader(),shader());++failures;
    } catch(const Error& error) {
        if(error.code!=ErrorCode::unsupported ||
           std::string(error.what()).find("mode=0x0 depth=0x700736 color=0x87000004 blend=0x10001 mask=0xf")==std::string::npos)
            ++failures;
    }
    std::cout<<"native ground material failures="<<failures<<'\n';return failures?1:0;
}
