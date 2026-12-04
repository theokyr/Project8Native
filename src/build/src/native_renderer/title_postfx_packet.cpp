#include <unordered_map>
#include <string>
#include <mutex>
#include "title_postfx_packet.h"
#include "postfx_capture_adapter.h"
#include "renderer.h"
#include <algorithm>

namespace thps::native_renderer {
std::span<const TitleSceneShaderRecipe> title_postfx_shader_recipes() {
    static constexpr TitleSceneShaderRecipe recipes[]={
        {0x11215C54F02E6FF6ull,0xFE4C9B95A407AD0Aull,"postfx_downsample.vert.spv","postfx_downsample.frag.spv",1},
        {0x11215C54F02E6FF6ull,0xB483156AEF85FDEAull,"postfx_downsample.vert.spv","postfx_exposure.frag.spv",3},
        {0x11215C54F02E6FF6ull,0x1044AFD5C9BF3823ull,"postfx_downsample.vert.spv","postfx_brightpass.frag.spv",3},
        {0x11215C54F02E6FF6ull,0x6EA4B85B45D0E13Cull,"postfx_downsample.vert.spv","title_blur_kernel.frag.spv",1},
        {0x11215C54F02E6FF6ull,0x56C9906C9805B191ull,"postfx_downsample.vert.spv","title_blur_kernel.frag.spv",1},
        {0x11215C54F02E6FF6ull,0x9214AF3A8F5F1948ull,"postfx_downsample.vert.spv","postfx_modulate.frag.spv",1},
        {0x11215C54F02E6FF6ull,0x1B890C65197D3C74ull,"postfx_downsample.vert.spv","postfx_cutoff.frag.spv",3},
        {0x11215C54F02E6FF6ull,0x946979CF1B08E7E3ull,"postfx_downsample.vert.spv","postfx_color_transform.frag.spv",1},
        {0x11215C54F02E6FF6ull,0xC2E9B6D9E8798D7Bull,"postfx_downsample.vert.spv","postfx_depth_blend.frag.spv",3},
        {0x11215C54F02E6FF6ull,0x1A446F06C114E88Cull,"postfx_downsample.vert.spv","postfx_dof_composite.frag.spv",3},
    };
    return recipes;
}
PreparedTitlePostfxPacket prepare_title_postfx_packet(const TitlePostfxInputs& in,
    const TitleSceneShaderLibrary& library) {
    const auto& id=in.operation;
    if(!id.frame.device || !id.call || !id.order || id.entry!=0x823B3DF8 || id.segment)
        throw Error(ErrorCode::invalid_input,"CPU postfx packet allocation identity");
    auto shaders=library.select(in.vertex_code,in.pixel_code,4);
    if(!shaders)throw Error(ErrorCode::unsupported,"CPU postfx shader pair unavailable");
    const auto recipes=title_postfx_shader_recipes();
    const auto recipe=std::find_if(recipes.begin(),recipes.end(),[&](const auto& r) {
        return r.vertex_hash==shaders->vertex.source_hash && r.pixel_hash==shaders->pixel.source_hash &&
            r.vertex_file==shaders->vertex_file && r.pixel_file==shaders->pixel_file &&
            r.asset_mask==shaders->asset_mask && !shaders->optional_asset_mask;
    });
    if(recipe==recipes.end() || in.texture_mask!=recipe->asset_mask)
        throw Error(ErrorCode::unsupported,"CPU postfx shader resource plan differs");
    PostfxCapture capture;capture.frame=1;capture.order=id.order;capture.cpu_geometry=true;
    capture.vertex_shader_hash=shaders->vertex.source_hash;capture.pixel_shader_hash=shaders->pixel.source_hash;
    capture.guest_vertices=in.vertices;
    for(size_t i=0;i<in.pixel.size();++i)capture.pixel_constants[TitlePostfxInputs::constants[i]]=in.pixel[i];
    if(shaders->pixel.source_hash==0xC2E9B6D9E8798D7Bull)capture.pixel_constants[52]=in.pixel[0];
    capture.raster={in.raster[0],in.raster[1],in.raster[2],in.raster[3],in.raster[4]};
    const bool exposure=shaders->pixel.source_hash==0xB483156AEF85FDEAull;
    for(uint32_t slot=0;slot<2;++slot)if(in.texture_mask&(1u<<slot)) {
        auto texture=exposure && slot==1?TitlePostfxTexture{prepare_title_exposure_bootstrap(in),false}:
            prepare_title_postfx_texture(in,slot,false,nullptr,nullptr);
        capture.native_texture_mask|=uint32_t(texture.native)<<slot;
        capture.textures.push_back(std::move(texture.texture));
    }
    auto packet=adapt_postfx_capture(std::move(capture),shaders->vertex,shaders->pixel);
    packet.postfx_source_draws=title_postfx_source_draws(in);
    packet.postfx_graph=title_postfx_graph_inputs(in);
    if(exposure)packet.exposure_history=title_exposure_history(in);
    validate_packet(packet);
    return {id,std::move(packet),std::move(shaders)};
}
PreparedTitlePostfxPacket prepare_title_postfx_packet_by_identity(const TitlePostfxInputs& in,uint64_t vertex_hash,uint64_t pixel_hash,
    const std::function<std::vector<uint32_t>(const char*)>& load) {
    const auto& id=in.operation;
    if(!id.frame.device || !id.call || !id.order || id.entry!=0x823B3DF8 || id.segment)
        throw Error(ErrorCode::invalid_input,"CPU postfx packet allocation identity");
    const auto recipes=title_postfx_shader_recipes();
    const auto recipe=std::find_if(recipes.begin(),recipes.end(),[&](const auto& r) {
        return r.vertex_hash==vertex_hash && r.pixel_hash==pixel_hash;
    });
    if(recipe==recipes.end() || in.texture_mask!=recipe->asset_mask)
        throw Error(ErrorCode::unsupported,"CPU postfx shader resource plan differs");
    // The chain's artifacts are loaded once each and handed out shared, with their digest: copied from the loader for every op of every frame (on
    // the guest's thread) and digestless, they cost the presenter a declared-binding scan per pass (~1 cpu-s each side on the Deck, dk296-cpu).
    // A file the loader cannot give yet (the artifacts load after boot) is not kept.
    const auto artifact=[&](const char* file,uint64_t hash) {
        static std::mutex mutex;
        static std::unordered_map<std::string,ShaderArtifact> loaded;
        std::lock_guard lock(mutex);
        auto found=loaded.find(file);
        if(found==loaded.end()) {
            ShaderArtifact made;
            auto words=load(file);
            if(words.empty())return ShaderArtifact{};
            made.spirv_digest=digest_spirv(words);
            made.spirv=std::move(words);
            found=loaded.emplace(file,std::move(made)).first;
        }
        ShaderArtifact out=found->second;
        out.source_hash=hash;
        return out;
    };
    ShaderArtifact vertex=artifact(recipe->vertex_file,vertex_hash),pixel=artifact(recipe->pixel_file,pixel_hash);
    if(vertex.spirv.empty() || pixel.spirv.empty())
        throw Error(ErrorCode::unsupported,"CPU postfx shader artifact missing");
    PostfxCapture capture;capture.frame=1;capture.order=id.order;capture.cpu_geometry=true;
    capture.vertex_shader_hash=vertex_hash;capture.pixel_shader_hash=pixel_hash;
    capture.guest_vertices=in.vertices;
    for(size_t i=0;i<in.pixel.size();++i)capture.pixel_constants[TitlePostfxInputs::constants[i]]=in.pixel[i];
    if(pixel_hash==0xC2E9B6D9E8798D7Bull)capture.pixel_constants[52]=in.pixel[0];
    capture.raster={in.raster[0],in.raster[1],in.raster[2],in.raster[3],in.raster[4]};
    // Z_ENABLE (bit 1) with Z_WRITE off (bit 2) tests against a depth buffer, and a postfx target is colour only: nothing is tested.
    // The menu's own ops carry it (0x00700772), so it is dropped here, for this path only.
    if(!(capture.raster.depth_control&4u)) capture.raster.depth_control&=~2u;
    const bool exposure=pixel_hash==0xB483156AEF85FDEAull;
    for(uint32_t slot=0;slot<2;++slot)if(in.texture_mask&(1u<<slot)) {
        auto texture=exposure && slot==1?TitlePostfxTexture{prepare_title_exposure_bootstrap(in),false}:
            prepare_title_postfx_texture(in,slot,false,nullptr,nullptr);
        capture.native_texture_mask|=uint32_t(texture.native)<<slot;
        capture.textures.push_back(std::move(texture.texture));
    }
    auto packet=adapt_postfx_capture(std::move(capture),std::move(vertex),std::move(pixel));
    packet.postfx_source_draws=title_postfx_source_draws(in);
    packet.postfx_graph=title_postfx_graph_inputs(in);
    if(exposure)packet.exposure_history=title_exposure_history(in);
    validate_packet(packet);
    return {id,std::move(packet),nullptr};
}
DrawPacket bind_title_postfx_packet(const PreparedTitlePostfxPacket& prepared,const DrawPacket& oracle) {
    const auto& id=prepared.operation;
    if(!id.frame.device || !id.call || !id.order || id.entry!=0x823B3DF8 || id.segment ||
       prepared.packet.frame_id!=1 || prepared.packet.draw_id!=id.order || !oracle.frame_id ||
       oracle.draw_id!=id.order || !prepared.shaders ||
       prepared.packet.abi!=DrawPacket::Abi::postfx_downsample_v1)
        throw Error(ErrorCode::invalid_input,"CPU postfx packet identity binding");
    auto packet=prepared.packet;packet.frame_id=oracle.frame_id;
    if(!same_draw_packet(packet,oracle))
        throw Error(ErrorCode::invalid_input,"CPU postfx packet differs from late adapter oracle");
    return packet;
}
}
