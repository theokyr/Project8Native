#pragma once
#include "scene_color_capture_adapter.h"

namespace thps::native_renderer {
struct SceneShadowLayeredCapture : SceneEnvironmentCapture {
    uint32_t mode_control=0;
    std::array<int32_t,4> scissor{};
};
struct ShadowLayeredLayout {
    uint32_t stride=0,assets=0,uv_pairs=0;
    bool normalize_normal=false;
    bool tangent_normal=false;
    uint32_t tangent_offset=16,color_offset=16;
    uint32_t shadow_offset() const {return assets<6?6:assets;}
};
inline ShadowLayeredLayout shadow_layered_layout(uint64_t vertex,uint64_t pixel) {
    if(vertex==0x62687D71C1822AA9ull && pixel==0x526C73593E1D3EE6ull)return {24,1,1,true};
    if(vertex==0x96B14AFDAFF78D48ull) {
        if(pixel==0xDDB0F0623C18C5D3ull)return {48,5,7,true};
        if(pixel==0x5FD2AB7C058BE27Full)return {48,5,7,true};
        if(pixel==0x58263FD92B58CFD7ull)return {48,3,7,true};
        if(pixel==0x47A1169829F2BB5Aull)return {48,3,7,true};
        if(pixel==0x3CB30A72FBDCFF12ull)return {48,4,7,true};
        if(pixel==0xEA9B993AD6CFC0A8ull)return {48,7,7,true};
    }
    if(vertex==0x835D5FD9597702F5ull && pixel==0x89330BA267C186F0ull)return {32,4,3,false};
    if(vertex==0x835D5FD9597702F5ull && pixel==0xD5C9F298D804D1DAull)return {32,4,3,false};
    if(vertex==0xF32F76C4903921CAull && pixel==0xF96977A860B352F2ull)return {40,5,3,false,true,16,24};
    if(vertex==0xF32F76C4903921CAull && pixel==0xC9661314B76C117Bull)return {40,5,3,false,true,16,24};
    if(vertex==0x43569E53C6F172F7ull && pixel==0x226AECBB7585FBC9ull)return {44,6,4,false,true,20,24};
    if(vertex==0xF81044A00FE830A7ull && pixel==0x6F69939770F9256Eull)return {44,4,5,false,true,16,20};
    if(vertex==0xF81044A00FE830A7ull && pixel==0x25568CBCFDAEFC96ull)return {44,5,5,false,true,16,20};
    if(vertex==0x12302B5403455E79ull && pixel==0xDEDA5BD9E1D0DE98ull)return {40,4,3,false,false,16,24};
    if(vertex==0x9D204F4DF91FAB64ull && pixel==0xA596D292460FE279ull)return {40,7,4,false,true,16,20};
    if(vertex==0x5A70D05F9714FC09ull && pixel==0x410E4B17C9AEF04Eull)return {40,7,4,false,true,16,20};
    if(vertex==0x7B15B2A22B8B974Bull && pixel==0x741074DBB9C3F50Dull)return {40,7,5,false,false,16,16};
    if(vertex==0xBDD3990484DDB872ull && pixel==0x04E22EC4DD5BBE4Aull)return {44,9,6,false,false,16,16};
    return {};
}
// Shared native interface for flat and tangent-space shadow materials.
// Unused UVs/bases stay zero; only the 96B1 source normal is normalized.
struct ShadowLayeredVertex {
    std::array<float,4> position{};
    uint32_t color=0;
    std::array<std::array<float,2>,7> uv{};
    std::array<float,3> normal{},world{};
    std::array<std::array<float,3>,2> shadow{};
    std::array<float,3> binormal{},tangent{};
};
static_assert(sizeof(ShadowLayeredVertex)==148);
inline bool is_shadow_layered_packet(const DrawPacket& p) {
    return p.abi==DrawPacket::Abi::scene_material_v1 &&
        shadow_layered_layout(p.vertex_shader.source_hash,p.pixel_shader.source_hash).stride!=0;
}
DrawPacket adapt_scene_shadow_layered_capture(SceneShadowLayeredCapture,
    ShaderArtifact vertex,ShaderArtifact pixel);
// A fully culled qualified source draw has no packet, but must still join the
// original CPU input and its late no-op witness.
std::optional<DrawPacket> prepare_scene_shadow_layered_capture(SceneShadowLayeredCapture,
    ShaderArtifact vertex,ShaderArtifact pixel);
}
