#pragma once
#include "draw_packet.h"
#include "title_scene_indices.h"
#include "title_scene_positions.h"
#include "title_scene_attributes.h"
#include <cstddef>

namespace thps::native_renderer {
struct GroundMaterialSpec {
    uint64_t vertex_shader, pixel_shader;
    uint32_t guest_stride, uv_pairs, asset_textures, normal_asset_mask, cube_asset_mask;
    bool second_normal;
    const char* fragment;
};
inline constexpr GroundMaterialSpec ground_material_specs[]={
    // Sweep 4, factory and outschool. Both are ground-shaped and neither had a
    // row, so 64 draws were refused with "CPU ground recipe unavailable".
    //
    // Evidence per field, because this table is decomp-derived and the gap that
    // blocked these two was not knowing where the numbers come from:
    //   guest_stride    the parsed microcode's fetch stride, 11 words and 9
    //                   words, both matching structs the adapter already has.
    //   uv_pairs        the sibling with the same stride - 5 at 44, 3 at 36.
    //   asset_textures  popcount of the registry's asset mask, and independently
    //                   the fragment's own bindings: fb7d fetches 0..8 (nine
    //                   assets, bindings 0..16) and d6c4 fetches 0,1,2,13 (four
    //                   assets). Both then place the two shadow cascades at the
    //                   reserved bindings 28 and 30.
    //   normal_asset_mask
    //                   **derived for every hand-authored row** (2026-10-16). The
    //                   `ground_*` fragments write their normal reconstruction out, and
    //                   the slot is legible in it: a two-channel sample fed to a call that
    //                   builds in the tangent frame. `tools/ground_material_normals.py
    //                   --check` reads all 24 rows against their fragments and reports
    //                   **0 hand-authored disagreements**. The 11 `scene_material_*` rows
    //                   are generated literal translations and are out of that derivation's
    //                   scope - `scene_material_4a13.frag` mentions no tangent frame at
    //                   all - so their normal slot is a data-flow property of the
    //                   microcode, not an expression in the emitted GLSL.
    //   cube_asset_mask
    //                   the stride sibling's values, and cross-checked against the
    //                   fragment's own `OpTypeImage` dimension list at capture time.
    //   second_normal
    //                   **the justification that used to be written here was false, and
    //                   the sentence that replaced it was too.** The original claimed
    //                   second_normal "tracks bit 4 of normal_asset_mask across every row
    //                   above, which is what makes the sibling value meaningful rather
    //                   than copied"; re-measured over all 24 rows agreement is 12 and
    //                   disagreement 12 (17 rows true, 5 with bit 4). So the field is not
    //                   a function of the normal mask. What it selects is the vertex colour
    //                   offset - `second_normal?24:20` at the use site - which makes it a
    //                   vertex-layout property, and its derivation from the layouts is not
    //                   established.
    //
    // The invariants, re-measured over all 24 rows rather than the 13 that the previous
    // version of this comment was written against:
    //   * `normal_asset_mask` **always sets bit 1** (0x2). Holds, 24 of 24.
    //   * the masks present are **{0x2, 0x3, 0x12, 0x22, 0x42}**. The previous sentence
    //     claimed "0x2 plus any of bits 4, 5, 6", which is **false**: `ground_normal_blend`
    //     is 0x3, setting bit 0. That is not an anomaly - it is the one row whose fragment
    //     feeds **two** tangent-frame normals (slots 0 and 1, derived), so bit 0 is a second
    //     normal beside the first rather than a member of the 4/5/6 family, which names the
    //     dual material's second slot.
    //   * `cube_asset_mask` is only ever **0x0 or 0x8**. Holds, 24 of 24.
    // What is still argued rather than derived: `second_normal` (see above), and the two
    // `scene_material_*` rows' normal masks, whose fragments this derivation does not reach.
    // Everything else in these rows is measured - the masks by the derivation above, the
    // strides by the parsed microcode, `asset_textures` by the fragment's own bindings.
    {0x7614B378FD9F7BA3ull,0xFB7DAFAD3151AA51ull,44,5,9,0x2,0,false,"scene_material_fb7d.frag.spv"},
    {0xC5DE2D980453673Cull,0xD6C4647735A89CA1ull,36,3,4,0x2,0,false,"scene_material_d6c4.frag.spv"},
    {0x5F660D40B7EA01ECull,0xE8B122E1AB2E9770ull,44,5,10,0x3,0,false,"ground_normal_blend.frag.spv"},
    {0x5F660D40B7EA01ECull,0x0A1886B0ECF24E9Full,44,5,9,0x2,0,false,"ground_layered.frag.spv"},
    {0x59CF48B746C1BD62ull,0x9BCFA0BAF6D51D3Aull,36,3,5,0x2,0,false,"ground_lit.frag.spv"},
    {0x59529EEA22EB82BEull,0x503F0C1502886287ull,52,6,10,0x22,0,true,"ground_parallax_layer.frag.spv"},
    {0x59529EEA22EB82BEull,0xBD11F8B1B1895BDFull,52,6,6,0x2,0,true,"ground_parallax.frag.spv"},
    {0x59529EEA22EB82BEull,0xFD0028D69B31F170ull,52,6,8,0x2,0x8,true,"ground_reflection.frag.spv"},
    {0x59529EEA22EB82BEull,0x7F96BB3455D28F5Full,52,6,11,0x12,0,true,"ground_dual_normal.frag.spv"},
    {0x59529EEA22EB82BEull,0xCA585AB18310A237ull,52,6,11,0x12,0,true,"ground_dual_normal_shadow.frag.spv"},
    {0x59529EEA22EB82BEull,0x412164F3E67ABDB0ull,52,6,11,0x42,0x8,true,"ground_reflection_dual_layer.frag.spv"},
    {0x59529EEA22EB82BEull,0x738EF1214BD3A733ull,52,6,7,0x2,0x8,true,"ground_reflection_masked.frag.spv"},
    {0x59529EEA22EB82BEull,0x51A47B7B5590D315ull,52,6,10,0x22,0x8,true,"ground_reflection_dual_normal.frag.spv"},
    {0xD8A7C6C9422B5728ull,0xCA7AD8EAB515B691ull,48,5,9,0x12,0,true,"ground_dual_layer.frag.spv"},
    {0xD8A7C6C9422B5728ull,0xD9F534C4C36B03E2ull,48,5,9,0x12,0,true,"ground_dual_layer_shadow.frag.spv"},
    {0x59529EEA22EB82BEull,0x4A1378399F29ABDFull,52,6,10,0x2,0x8,true,"scene_material_4a13.frag.spv"},
    {0x59529EEA22EB82BEull,0x3BB4CEC71496FC3Cull,52,6,7,0x2,0x8,true,"scene_material_3bb4.frag.spv"},
    {0x59529EEA22EB82BEull,0x525B7FB9E9BD3FE7ull,52,6,11,0x2,0x8,true,"scene_material_525b.frag.spv"},
    {0x59529EEA22EB82BEull,0x543178BD8AF6CA7Eull,52,6,6,0x2,0x8,true,"scene_material_5431.frag.spv"},
    {0x59529EEA22EB82BEull,0xC2EB34AD71AA0F36ull,52,6,11,0x12,0x0,true,"scene_material_c2eb.frag.spv"},
    {0x59529EEA22EB82BEull,0xC8316647E2940ED7ull,52,6,6,0x2,0x0,true,"scene_material_c831.frag.spv"},
    {0x59529EEA22EB82BEull,0x136826F6BAEAC734ull,52,6,6,0x2,0x8,true,"scene_material_1368.frag.spv"},
    {0x59CF48B746C1BD62ull,0x2670084ED429BF2Dull,36,3,5,0x2,0x0,false,"scene_material_2670.frag.spv"},
    {0x5F660D40B7EA01ECull,0xA000FFEFF565A54Aull,44,5,9,0x2,0x0,false,"scene_material_a000.frag.spv"},
};
constexpr const GroundMaterialSpec* ground_material_spec(uint64_t vertex,uint64_t pixel) {
    for(const auto& spec:ground_material_specs)
        if(spec.vertex_shader==vertex && spec.pixel_shader==pixel)return &spec;
    return nullptr;
}
constexpr const GroundMaterialSpec* ground_material_spec(const DrawPacket& packet) {
    return packet.abi==DrawPacket::Abi::scene_material_v1?
        ground_material_spec(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash):nullptr;
}
// Assets occupy contiguous source fetches; the final two packet entries refer
// to native shadow cascades at fetches 14/15. Binding 32 holds pixel constants.
constexpr uint32_t ground_material_fetch(const GroundMaterialSpec& spec,uint32_t texture) {
    return texture<spec.asset_textures?texture:14+texture-spec.asset_textures;
}
struct GroundVertex {
    std::array<float,4> position;
    uint32_t color;
    std::array<std::array<float,2>,6> uv;
    std::array<std::array<float,4>,3> basis_position;
    std::array<std::array<float,3>,2> second_basis;
    std::array<std::array<float,3>,2> shadow;
};
static_assert(sizeof(GroundVertex)==164 && offsetof(GroundVertex,uv)==20 &&
              offsetof(GroundVertex,basis_position)==68 && offsetof(GroundVertex,second_basis)==116 &&
              offsetof(GroundVertex,shadow)==140);
struct GroundMaterialCapture {
    std::shared_ptr<const TitleSceneIndices> native_indices;
    std::shared_ptr<const TitleScenePositions> native_positions;
    std::shared_ptr<const TitleSceneAttributes> native_attributes;
    uint64_t frame=0,order=0,vertex_shader_hash=0,pixel_shader_hash=0;
    std::vector<uint8_t> indices,vertices;
    std::array<std::array<uint32_t,4>,256> vertex_constants{},pixel_constants{};
    std::vector<TexturePacket> assets;
    // The guest's raw fetch words, one entry per asset slot. The decoded dimension is what
    // the check compares, and when it disagrees with the fragment the fetch word is the only
    // thing that can say which side is wrong - the format/dimension field lives in it.
    std::array<std::array<std::uint32_t,6>,16> fetch_words{};
    std::array<float,6> viewport{};
    std::array<float,3> ndc_scale{1.f,-1.f,1.f},ndc_offset{};
    std::array<int32_t,4> scissor{};
    uint32_t primitive=0,index_element_size=0,index_offset=0,vertex_fetch=0,vertex_endian=0;
    uint32_t color_mask=0,depth_control=0,color_control=0,mode_control=0,blend_control=0,alpha_reference_bits=0;
};
DrawPacket adapt_ground_material_capture(GroundMaterialCapture,ShaderArtifact vertex,ShaderArtifact pixel);
}
