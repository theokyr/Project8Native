#include "title_scene_packet.h"
#include "material_pass_textures.h"
#include "scene_translated_capture.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <string>
#include "title_fog_input.h"
#include "scene_shadow_layered_capture.h"
#include "scene_color_capture_adapter.h"
#include "ground_material_capture.h"
#include "scene_vertex_image_capture.h"
#include "renderer.h"
#include <algorithm>
#include <bit>
#include <cstring>

namespace thps::native_renderer {
namespace {
using R=TitleRasterState;
// Measurement: host time per conversion stage (see g_scene_conversion_ns in scene_color_capture_adapter.h).
struct ConversionClock {
    std::size_t phase;
    // native_convert_quiet (convert_quiet_setting): no clock read and no add on the shared line. Eight of these a translated
    // record, each two clock_gettime and a fetch_add that the four converting threads bounce: 0.67 ms of pool CPU a heavy present (dk404-cpu,
    // ConversionClock ctor 0.39 + stop 0.28, vDSO leaves under it 0.53), for a line only native_session_profile prints.
    bool stopped=convert_quiet_setting();
    std::chrono::steady_clock::time_point started=stopped?std::chrono::steady_clock::time_point{}:std::chrono::steady_clock::now();
    explicit ConversionClock(std::size_t p):phase(p) {}
    // Ends the measurement early (the prologue of convert ends before the material branch).
    void stop() {
        if(stopped) return;
        stopped=true;
        g_scene_conversion_ns[phase].fetch_add(std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now()-started).count()),std::memory_order_relaxed);
    }
    ~ConversionClock() { stop(); }
};
void require_default_attachments(const DrawPacket& p) {
    if(p.initial_clear) {
        const auto& c=*p.initial_clear;
        if(!p.initial_color.empty() || !p.initial_depth.empty() || c.color!=std::array<uint8_t,4>{} ||
           std::bit_cast<uint32_t>(c.depth)!=0x3f800000 || c.stencil)
            throw Error(ErrorCode::invalid_input,"Scene packet nondefault clear");
        return;
    }
    const uint64_t pixels=uint64_t(p.width)*p.height*p.samples;
    if(!pixels || pixels>SIZE_MAX/4 || p.initial_color.size()!=pixels*4 || p.initial_depth.size()!=pixels ||
       !std::all_of(p.initial_color.begin(),p.initial_color.end(),[](auto b){return b==0;}) ||
       !std::all_of(p.initial_depth.begin(),p.initial_depth.end(),[](auto f){return std::bit_cast<uint32_t>(f)==0x3f800000;}))
        throw Error(ErrorCode::invalid_input,"Scene packet initial snapshot is not an explicit default");
}
std::string hex_word(std::uint32_t value) {
    char buffer[16];std::snprintf(buffer,sizeof buffer,"0x%x",value);return buffer;
}
TexturePacket asset(const TitleSceneInputs& in,uint32_t slot) {
    // A slot the guest never bound is not a missing asset. Its fetch constant is zero, and
    // reading a zero fetch as a texture produced the whole "asset unavailable" class: the
    // capture fills from the shader recipe's mask, the draw's fetch list can name a slot the
    // mask omits, and the two disagree exactly where the guest bound nothing. The fragment
    // still has a binding to fill, so the answer is a null texture rather than a refusal -
    // the same all-or-none supplemental-map fallback the scene registry describes.
    const bool guest_bound=slot<in.fetch_words.size()/6 &&
        !std::all_of(in.fetch_words.begin()+std::ptrdiff_t(slot)*6,
                     in.fetch_words.begin()+std::ptrdiff_t(slot)*6+6,
                     [](std::uint32_t word){return word==0;});
    if(slot<in.textures.size() && !in.textures[slot] && !guest_bound) {
        // bc1_rgba, not rgba8: an absent optional slot has to satisfy the material path's
        // optional-texture family check, which admits bc1 and bc3 and nothing else. A null in
        // rgba8 passed the "is it present" gate this replaces and failed the format one two
        // lines later, which is how this landed as 501 new refusals instead of 168 cleared.
        TexturePacket null_asset;
        null_asset.width=null_asset.height=1;
        null_asset.format=TexturePacket::Format::bc1_rgba;
        null_asset.row_bytes=8;
        null_asset.rgba.assign(8,0);
        return null_asset;
    }
    if(slot>=in.textures.size() || !in.textures[slot]) {
        // Which slot, and what the input has. The input captures up to fourteen textures and
        // counts the ones it could not, so "unavailable" is two different things - a mask
        // naming a slot outside the array, and a slot inside it that the capture left null -
        // and the caller cannot tell them apart from the message. It also cannot see whether
        // the draw asked for a slot the guest never bound.
        std::string present;
        for(std::size_t i=0;i<in.textures.size();++i)
            if(in.textures[i]) present+=std::to_string(i)+",";
        throw Error(ErrorCode::unsupported,("CPU scene packet asset unavailable slot="+
            std::to_string(slot)+" of="+std::to_string(in.textures.size())+
            " asset_mask="+hex_word(in.shaders?in.shaders->asset_mask:0u)+
            " optional_mask="+hex_word(in.shaders?in.shaders->optional_asset_mask:0u)+
            " unavailable_mask="+hex_word(in.unavailable_textures)+
            " has_shaders="+std::to_string(in.shaders?1:0)+
            " present=["+(present.empty()?"none":present)+"] "+
            (in.shaders?refused_pair(in.shaders->vertex.source_hash,
                in.shaders->pixel.source_hash):std::string(" no-shaders"))).c_str());
    }
    const auto& snapshot=in.textures[slot];
    auto t=snapshot->layout.texture; // Empty descriptor, without a payload copy.
    t.mips=snapshot->texture.mips;
    // A k_8 plane (one-byte source blocks normalised to RGBA8: the Bink movie's Y/Cr/Cb) is new bytes every movie frame. Shared, the
    // backend's resident map pinned each frame's snapshot until it went idle, and the scene texture cache ran out of evictable entries within
    // a few frames ("live ownership exceeds cache budget", run fmv102-1). Its own copy is a per-draw image instead, and the snapshot goes.
    if(snapshot->layout.block_bytes==1 && t.format==TexturePacket::Format::rgba8) {
        t.rgba=snapshot->texture.rgba;
        return t;
    }
    t.shared_rgba=snapshot->texture.shared_rgba?snapshot->texture.shared_rgba:
        std::shared_ptr<const std::vector<uint8_t>>(snapshot,&snapshot->texture.rgba);
    std::array<uint32_t,6> fetch{};
    std::copy_n(in.fetch_words.begin()+slot*6,6,fetch.begin());
    apply_title_texture_anisotropy_override(t,fetch,in.anisotropic_override);
    return t;
}
std::array<int32_t,4> scissor(const TitleSceneInputs& in) {
    std::array<int32_t,4> result{};
    for(size_t k=0;k<2;++k) {
        const uint64_t start=in.viewport.scissor_offset[k],end=start+in.viewport.scissor_extent[k];
        if(end>INT32_MAX)throw Error(ErrorCode::unsupported,"CPU scene packet scissor overflow");
        result[k]=int32_t(start);result[k+2]=int32_t(end);
    }
    return result;
}
template<class Capture> Capture common(const TitleSceneInputs& in) {
    Capture c;c.frame=1;c.order=in.operation?in.operation->order:1;
    c.vertex_shader_hash=in.shaders->vertex.source_hash;c.pixel_shader_hash=in.shaders->pixel.source_hash;
    c.native_indices=in.index_sequence;c.native_positions=in.positions;c.native_attributes=in.attributes;
    c.primitive=in.primitive;c.index_element_size=in.index_element;c.viewport=in.viewport.viewport;
    if constexpr(requires {c.ndc_scale;c.ndc_offset;}) {
        c.ndc_scale=in.viewport.ndc_scale;c.ndc_offset=in.viewport.ndc_offset;
    }
    c.color_mask=in.raster.get(R::color_mask);c.depth_control=in.raster.get(R::depth_control);
    c.color_control=in.raster.get(R::color_control);
    if constexpr(requires {c.blend_control;})c.blend_control=in.raster.get(R::blend_control);
    if constexpr(requires {c.mode_control;})c.mode_control=in.raster.get(R::mode_control);
    if constexpr(requires {c.alpha_reference_bits;})c.alpha_reference_bits=in.raster.get(R::alpha_reference);
    if constexpr(requires {c.clip_control;})c.clip_control=in.raster.get(R::clip_control);
    if constexpr(requires {c.vte_control;})c.vte_control=in.raster.get(R::vte_control);
    if constexpr(requires {c.raster_control;})c.raster_control=in.raster.get(R::raster_control);
    if constexpr(requires {c.stencil_reference;})c.stencil_reference=in.raster.get(R::stencil_reference);
    if constexpr(requires {c.vertex_fetch;})c.vertex_fetch=95;
    if constexpr(requires {c.guest_indices;})c.guest_indices=in.indices.bytes;else c.indices=in.indices.bytes;
    if constexpr(requires {c.guest_vertices;})c.guest_vertices=in.vertices[1].bytes;
    else if constexpr(requires {c.guest_positions;})c.guest_positions=in.vertices[1].bytes;
    else if constexpr(std::is_same_v<Capture,SceneTranslatedCapture>) {}   // the program fetches its streams from guest_memory
    else c.vertices=in.vertices[1].bytes;
    return c;
}
template<class Capture> void full_constants(Capture& c,const TitleSceneInputs& in) {
    for(uint32_t i=0;i<256;++i) {
        c.vertex_constants[i]=in.shader_state.constants.vertex(i);
        c.pixel_constants[i]=in.shader_state.constants.pixel(i);
    }
}
// A translated capture's registers, packed in the order its stages index them (entry i is the ABI's i-th pair).
// Written once: a resize zero-filled both vectors before the copy over them (1.2 ms of converter CPU a heavy frame, walk-investigation-5 A2).
void translated_constants(SceneTranslatedCapture& c,const TitleSceneInputs& in,const TranslatedPairAbi& abi) {
    if(const auto* lean=in.lean_constants) {
        if(lean->abi!=&abi || lean->vertex_count!=abi.float_registers_vertex.size() || lean->pixel_count!=abi.float_registers_pixel.size())
            throw Error(ErrorCode::invalid_input,"Scene lean constants were taken for another pair");
        c.vertex_constants.assign(lean->vertex.begin(),lean->vertex.begin()+lean->vertex_count);
        c.pixel_constants.assign(lean->pixel.begin(),lean->pixel.begin()+lean->pixel_count);
        return;
    }
    c.vertex_constants.clear();
    c.pixel_constants.clear();
    c.vertex_constants.reserve(abi.float_registers_vertex.size());
    c.pixel_constants.reserve(abi.float_registers_pixel.size());
    for(const auto& r:abi.float_registers_vertex)c.vertex_constants.push_back(in.shader_state.constants.vertex(r.second));
    for(const auto& r:abi.float_registers_pixel)c.pixel_constants.push_back(in.shader_state.constants.pixel(r.second));
}
template<class Capture> void vertex_constants(Capture& c,const TitleSceneInputs& in,std::initializer_list<uint32_t> slots) {
    for(auto i:slots)c.vertex_constants[i]=in.shader_state.constants.vertex(i);
}
uint32_t attribute_stride(const TitleSceneInputs& in) {
    for(const auto& r:in.vertex_resources->vertices)if(r.fetch==94)return r.stride_words*4;
    throw Error(ErrorCode::unsupported,"CPU scene packet attribute stride unavailable");
}
std::optional<DrawPacket> convert(const TitleSceneInputs& in,TitleSceneNoOpReason& no_op) {
    ConversionClock prologue(6);
    // Each refusal names its own condition. Two of these shared one message and
    // the message was all a run could report, so a draw rejected for either
    // reason read identically and neither could be chased from the log.
    if(!in.shaders)
        throw Error(ErrorCode::unsupported,"CPU scene packet inputs unavailable: shader state absent");
    if(!in.index_sequence)
        throw Error(ErrorCode::unsupported,"CPU scene packet inputs unavailable: index sequence absent");
    const auto& s=*in.shaders;const auto& vs=s.vertex;const auto& ps=s.pixel;
    // A translated vertex program exports the guest's own position and reads the
    // guest register image, so it consumes neither the CPU position nor the CPU
    // attribute stream. Those two are prepared for every other family, and this
    // branch is the only one that does not need them.
    // Two forms own the vertex stage and consume neither CPU stream: the
    // retail_vertex_ artifacts (a register program over a CPU-decoded feed) and
    // a translated pair (guest memory, no feed at all). `translated_vertex`
    // stays the predicate for the first, because its branch below builds that
    // feed; the second is dispatched by its own branch after the prologue.
    const bool translated_vertex=s.vertex_file.rfind("retail_vertex_",0)==0;
    const bool translated_pair=s.kind==TitleSceneShaderKind::translated;
    // Lean constants hold only a translated pair's registers; every other family reads the whole bank.
    if(in.lean_constants && (!translated_pair || !s.translated))
        throw Error(ErrorCode::invalid_input,"Scene lean constants for a pair that is not translated");
    if(!translated_vertex && !translated_pair && (!in.positions || !in.attributes))
        throw Error(ErrorCode::unsupported,std::string("CPU scene packet inputs unavailable: ")+
            (in.positions?"":"position stream absent")+(in.positions||in.attributes?"":", ")+
            (in.attributes?"":"attribute stream absent")+" vertex="+s.vertex_file);
    // The missing-material checker: no family recipe, so the packet is the environment adapter's own assembly over the draw's decoded positions, with the
    // checker fragment and no textures. It keeps the draw's transform constants, attachment, depth state and blend, and it is the draw's geometry - which
    // is what makes a missing material visible where it belongs instead of leaving a hole.
    if(s.pixel_file=="missing_material.frag.spv") {
        auto c=common<SceneEnvironmentCapture>(in);full_constants(c,in);
        c.elide_default_snapshots=elide_default_snapshots_setting();
        // The draw's own attachment sample count, as the vertex-image and depth adapters take it: a checker packet that stands in for a draw into a
        // depth-only cascade (1x) must not claim RT0's 2x, or the frame is refused with "CPU target sample count differs".
        c.samples=1u<<((in.raster.get(R::surface)>>16)&3);
        auto packet=prepare_missing_material_checker(std::move(c),vs,ps);
        if(!packet)no_op=TitleSceneNoOpReason::fully_clipped_environment;
        return packet;
    }
    if(s.vertex_file=="ground.vert.spv") {
        const auto* spec=ground_material_spec(vs.source_hash,ps.source_hash);
        if(!spec)throw Error(ErrorCode::unsupported,"CPU ground recipe unavailable");
        auto c=common<GroundMaterialCapture>(in);full_constants(c,in);
        c.index_offset=in.raster.get(R::index_offset);c.vertex_endian=in.fetch_words[191]&3;c.scissor=scissor(in);
        // The assets the draw declares, not the first `asset_textures` of them. d6c4's own row
        // says it in a comment - "fetches 0,1,2,13 (four assets)" - while this loop asked slots
        // 0..3, so it wanted a fetch the mask does not name and never asked for the one it does,
        // by which time the capture had correctly staged the mask's bits and the refusal named a
        // missing asset for a slot with no texture behind it.
        //
        // The count and the mask are two descriptions of the same set, so a disagreement between
        // them is worth knowing about rather than silently resolving in favour of one.
        uint32_t staged=0;
        for(uint32_t slot=0;slot<32;++slot)
            if(s.asset_mask&(1u<<slot)){c.assets.push_back(asset(in,slot));++staged;}
        if(staged!=spec->asset_textures)
            throw Error(ErrorCode::unsupported,("CPU ground recipe asset count declared="
                +std::to_string(spec->asset_textures)+" mask="+std::to_string(staged)
                +refused_pair(vs.source_hash,ps.source_hash)).c_str());
        return adapt_ground_material_capture(std::move(c),vs,ps);
    }
    // A translated vertex program owns the whole transform, so nothing about
    // the draw's vertex stage is hand-authored. The fragment was generated from
    // the same program's fetch list, which is why the assets follow the guest's
    // own fetch order rather than a family's authored one.
    if(translated_vertex) {
        auto c=common<SceneVertexImageCapture>(in);full_constants(c,in);c.scissor=scissor(in);
        c.native_feed=prepare_title_vertex_feed(in.vertex_resources,
            {in.vertices[0].bytes,in.vertices[1].bytes},
            {in.fetch_words[94*2+1]&3,in.fetch_words[95*2+1]&3});
        c.vertices.assign(reinterpret_cast<const uint8_t*>(c.native_feed->values.data()),
            reinterpret_cast<const uint8_t*>(c.native_feed->values.data())+
            c.native_feed->values.size()*sizeof(float));
        std::vector<uint32_t> slots;
        for(const auto& texture:in.pixel_resources->textures)slots.push_back(texture.fetch);
        std::sort(slots.begin(),slots.end());
        slots.erase(std::unique(slots.begin(),slots.end()),slots.end());
        for(auto slot:slots) {
            if(slot<14) {c.assets.push_back(asset(in,slot));continue;}
            // The cascades are same-frame GPU attachments, so only their codec
            // is described here.
            if(slot>15)throw Error(ErrorCode::unsupported,"Scene vertex image fetch slot outside the asset and cascade set");
            TexturePacket shadow;shadow.width=shadow.height=1;shadow.row_bytes=4;
            shadow.format=TexturePacket::Format::d24fs8_bits;shadow.rgba.resize(4);
            c.assets.push_back(std::move(shadow));
        }
        c.samples=1u<<((in.raster.get(R::surface)>>16)&3);
        return adapt_scene_vertex_image_capture(std::move(c),vs,ps);
    }
    if(s.vertex_file=="scene_color.vert.spv" || s.vertex_file=="scene_color_homogeneous.vert.spv") {
        auto c=common<SceneColorCapture>(in);
        if(vs.source_hash==0xD29F793A3627368Full) {
            vertex_constants(c,in,{0,1,2,3,4,177,178,224,225,226,227,254,255});
            c.pixel_constant255=in.shader_state.constants.pixel(255);
        } else {
            vertex_constants(c,in,{0,224,225,226,227});
            if(vs.source_hash==0x0F30F0B79B26A1D5ull)c.pixel_constant255=in.shader_state.constants.pixel(255);
        }
        auto packet=prepare_scene_color_capture(std::move(c),vs,ps);
        if(!packet)no_op=TitleSceneNoOpReason::fully_clipped_color;
        return packet;
    }
    // Several source families share this native vertex ABI; their CPU
    // transforms and material constants still require distinct adapters.
    // Matched by hash, not by artifact name, so a translated upgrade of the same pair must not take it: it built this bridge packet around the
    // translated modules, which draws nothing - the sky (pad-xlate9: draws.txt abi=5 for this pair, the pair census "translated 0").
    if(!translated_pair && vs.source_hash==0xDE49B6743186CEB8ull && ps.source_hash==0x15941A9C1062510Full) {
        auto c=common<SceneTexturedCapture>(in);vertex_constants(c,in,{0,224,225,226,227});
        c.texture=asset(in,0);
        c.pixel_color=in.shader_state.constants.pixel(0);c.scissor=scissor(in);
        return adapt_scene_world_textured_capture(std::move(c),vs,ps);
    }
    if(s.vertex_file=="scene_depth.vert.spv" || s.vertex_file=="scene_depth_alpha.vert.spv") {
        // The position declaration is the only authority for the stream's stride, and the
        // size check cannot catch a wrong one: a buffer that divides by the declared stride
        // also divides by a smaller one, and the misread surfaces only as non-finite
        // coordinates. So this reads every vertex in the capture, which is what makes it a
        // stride detector - but it refuses only when a vertex the *draw* indexes is not
        // finite. The capture reads the guest's whole vertex buffer and only the indexed range
        // belongs to this draw, so a vertex outside it can hold anything, and refusing the draw
        // for one would be refusing it for a vertex it never reads. Both counts are named so a
        // run says which case it is.
        if(in.positions) {
            // No index snapshot means the used set is unknown, and then every vertex counts.
            std::vector<bool> referenced(in.positions->values.size(),!in.index_sequence);
            if(in.index_sequence)for(const auto& triangle:in.index_sequence->triangles)
                for(auto index:triangle)if(index<referenced.size())referenced[index]=true;
            size_t in_use=0,unindexed=0,first=0;bool have_first=false;
            for(size_t vertex=0;vertex<in.positions->values.size();++vertex) {
                const auto& value=in.positions->values[vertex];
                if(std::isfinite(value[0])&&std::isfinite(value[1])&&std::isfinite(value[2]))continue;
                if(referenced[vertex]) {++in_use;if(!have_first){have_first=true;first=vertex;}}
                else ++unindexed;
            }
            if(in_use) {
                std::string words;
                static const char* const hex="0123456789abcdef";
                for(uint32_t word:in.vertex_code)for(int shift=28;shift>=0;shift-=4)words+=hex[(word>>shift)&15u];
                const auto& d=in.positions->declaration;
                const auto& value=in.positions->values[first];
                throw Error(ErrorCode::invalid_input,("Scene depth position source nonfinite vertex="+
                    std::to_string(first)+" of="+std::to_string(in.positions->values.size())+
                    " value="+std::to_string(value[0])+","+std::to_string(value[1])+","+std::to_string(value[2])+
                    " used="+std::to_string(in_use)+" unindexed="+std::to_string(unindexed)+
                    " stride="+std::to_string(in.positions->stride)+" declared="+std::to_string(d.stride_words)+
                    " offset="+std::to_string(d.offset_words)+" format="+std::to_string(d.format)+
                    " words="+words).c_str());
            }
        }
        auto c=common<SceneDepthCapture>(in);vertex_constants(c,in,{224,225,226,227});
        c.samples=1u<<((in.raster.get(R::surface)>>16)&3);
        c.position_fetch=95;c.position_stride=in.positions->stride;c.textured=s.vertex_file=="scene_depth_alpha.vert.spv";
        c.raster_control=in.raster.get(R::raster_control);
        c.ndc_offset={in.viewport.ndc_offset[0],in.viewport.ndc_offset[1]};
        if(c.textured) {c.guest_attributes=in.vertices[0].bytes;c.attribute_fetch=94;
            c.attribute_stride=attribute_stride(in);c.texture=asset(in,0);}
        return adapt_scene_depth_capture(std::move(c),vs,ps);
    }
    if(s.vertex_file=="scene_atmosphere.vert.spv") {
        auto c=common<SceneAtmosphereCapture>(in);vertex_constants(c,in,{0,1,2,3,4,5,6,7,224,225,226,227,253,254,255,155});
        c.textures={asset(in,0),asset(in,1)};
        auto packet=prepare_scene_atmosphere_capture(std::move(c),vs,ps);
        if(!packet)no_op=TitleSceneNoOpReason::fully_clipped_atmosphere;
        return packet;
    }
    if(s.vertex_file=="scene_fog.vert.spv") {
        auto c=common<SceneSkyCapture>(in);vertex_constants(c,in,{0,1,2,3,4,177,178,224,225,226,227,254,255});
        for(auto i:{0u,152u,153u,255u})c.pixel_constants[i]=in.shader_state.constants.pixel(i);
        c.native_depth=true;c.texture=prepare_title_fog_input(in).texture;
        c.depth_resolve_order=in.preceding_resolve->operation.order;
        return adapt_scene_sky_capture(std::move(c),vs,ps);
    }
    prologue.stop();
    if(s.kind==TitleSceneShaderKind::translated) {
        // Both stages are the offline translation of this pair's own microcode.
        // The packet is the guest's data: its constant banks, its fetch block
        // (vertex fetch addresses rebased into the copied guest memory), the
        // guest memory itself, and the texture slots the translated pixel stage
        // declares. Nothing about the vertex stage is decoded on the CPU, so
        // there is no CPU position to clip and no NDC tail to apply.
        if(!s.translated)throw Error(ErrorCode::invalid_input,"Scene translated pair has no ABI");
        auto c=common<SceneTranslatedCapture>(in);
        if(packet_vector_recycle_setting()) {
            // native_packet_vector_recycle: the capture's vectors start with a finished packet's buffers; the adapter takes the rest.
            auto spare=take_packet_vectors();
            seed_vector(c.vertex_constants,spare.vertex_constants);seed_vector(c.pixel_constants,spare.pixel_constants);
            seed_vector(c.guest_memory,spare.vertices);seed_vector(c.assets,spare.textures);
            seed_vector(c.texture_bindings,spare.texture_bindings);
            stash_adapter_vectors(std::move(spare));
        }
        // Packed either way: a translated packet only ever carried the registers its stages read (the full-bank setting filled the rest of a
        // bank the adapter then dropped).
        translated_constants(c,in,*s.translated);
        // The bool and loop banks (eight packed bool words, then 32 loop words: the order the title emits and the translator's block reads), only
        // for a pair whose program reads them. A word the title has not written refuses the draw (control() throws) rather than running on zeros.
        if(s.translated->bool_bits || s.translated->loop_bits) {
            if(in.lean_constants && !in.lean_constants->control_known)
                throw Error(ErrorCode::invalid_input,"Scene lean constants lack the control bank");
            for(uint32_t i=0;i<c.bool_loop.size();++i)
                c.bool_loop[i]=in.lean_constants?in.lean_constants->control[i]:in.shader_state.constants.control(i);
        }
        c.abi=s.translated;c.scissor=scissor(in);
        // The draw's own target's sample count (RB_SURFACE_INFO::msaa_samples), as the other adapters take it since f932793a. Without it a
        // translated draw into a 1x target (the 1024x1024 pass, pair 7AA3E7438F0570A9/93AA152E704C802A, 16-20 a frame) claimed RT0's 2x and was
        // refused as "CPU target sample count differs" - the sky went with it (run pad-xlate6, every pack).
        c.samples=1u<<((in.raster.get(R::surface)>>16)&3);
        // Captured inputs only admit base_vertex 0 (copy_title_scene_inputs refuses
        // anything else), so the index sequence is already absolute.
        // The guest's vertex fetch constants address memory wherever the guest
        // put it: the two streams need not be adjacent, and in practice they are
        // not. The packet therefore *lays the streams out* instead of copying
        // the guest range between them: each distinct stream is placed at a
        // 16-byte-aligned offset of the packet's own buffer, and that fetch
        // constant's address word is rewritten to point at its placement. A
        // fetch whose base sits inside another stream keeps the same delta, so a
        // mini-fetch chain still reads the vertex the guest meant.
        struct Placed { uint32_t address=0,bytes=0,buffer_offset=0; const std::vector<uint8_t>* payload=nullptr; const GuestBytes* source=nullptr; };
        std::vector<Placed> placed;
        struct FetchPlacement { uint32_t fetch=0,buffer_offset=0,stride_words=0; };
        std::vector<FetchPlacement> placements;
        uint32_t cursor=0;
        for(const auto& binding:s.translated->vertex_fetches) {
            // The capture copies the guest's two vertex streams (fetch 94 and
            // 95). A program that fetches anything else needs the capture to
            // widen first; refuse by number instead of reading another range
            // that happens to be present.
            if(binding.fetch!=94 && binding.fetch!=95)
                throw Error(ErrorCode::unsupported,("Scene translated vertex fetch outside the captured streams: "+
                    std::to_string(binding.fetch)).c_str());
            const size_t slot=binding.fetch==94?0:1;
            const uint32_t word0=in.fetch_words[binding.fetch*2],word1=in.fetch_words[binding.fetch*2+1];
            if((word0&3u)!=3u)throw Error(ErrorCode::unsupported,"Scene translated vertex fetch is not a fetch constant");
            const uint32_t address=word0&~3u;
            // The snapshot holds at least the fetch constant's extent. It holds more when the draw's indices reach past that extent (the
            // presenter extends it at the program's own stride, as the console's vfetch reads guest memory with no bounds check).
            const uint32_t declared=((word1>>2)&0xffffffu)*4u;
            if(in.vertices[slot].bytes.size()<declared || in.vertices[slot].address!=address)
                throw Error(ErrorCode::invalid_input,"Scene translated stream differs from its fetch constant");
            const uint32_t bytes=uint32_t(in.vertices[slot].bytes.size());
            // Stride 0 is a per-draw constant stream: every vertex fetches the same element (1F62A35E518B858D/8C335C359997713B, a skater's
            // helmet). It needs its bytes, not a stride, and it does not bound the draw's vertex count.
            if(!bytes)throw Error(ErrorCode::invalid_input,"Scene translated stream extent/stride");
            uint32_t offset=0;
            bool reused=false;
            for(const auto& candidate:placed) {
                if(candidate.address==address && candidate.bytes==bytes) {offset=candidate.buffer_offset;reused=true;break;}
                // Contained in a stream already placed: keep the guest's delta.
                if(address>=candidate.address && address+bytes<=candidate.address+candidate.bytes) {
                    offset=candidate.buffer_offset+(address-candidate.address);reused=true;break;
                }
                // Partial overlap cannot be represented without copying bytes twice,
                // and a fetch that only partly overlaps another is not a layout the
                // guest's own constants describe.
                if(address<candidate.address+candidate.bytes && candidate.address<address+bytes)
                    throw Error(ErrorCode::unsupported,"Scene translated vertex streams overlap partially");
            }
            if(!reused) {
                offset=uint32_t((cursor+15u)&~15u);
                if(uint64_t(offset)+bytes>4u*1024u*1024u)
                    throw Error(ErrorCode::unsupported,"Scene translated guest memory budget");
                placed.push_back({address,bytes,offset,&in.vertices[slot].bytes.vector(),&in.vertices[slot].bytes});
                cursor=offset+bytes;
            }
            placements.push_back({binding.fetch,offset,binding.stride_words});
        }
        c.guest_base=0;
        const uint32_t composite=uint32_t((cursor+15u)&~15u);
        uint32_t vertices=0;
        // The composite's identity when every placed stream is a shared snapshot (the draw hook's stream snapshots): the snapshots' own
        // addresses, which cannot be reused while the packet (and the presenter's resident copy) holds them, and where each was placed.
        if(!placed.empty() && placed.size()<=c.guest_memory_sources.size()) {
            uint64_t identity=0x9E3779B97F4A7C15ull^uint64_t(composite);
            bool shared=true;
            for(size_t i=0;i<placed.size() && shared;++i) {
                const auto& source=placed[i].source->shared();
                if(!source) {shared=false;break;}
                c.guest_memory_sources[i]=source;
                for(const uint64_t value:{uint64_t(reinterpret_cast<uintptr_t>(source.get())),uint64_t(placed[i].buffer_offset),uint64_t(placed[i].bytes)})
                    {identity=(identity^value)*0xFF51AFD7ED558CCDull;identity^=identity>>32;}
            }
            if(shared)c.guest_memory_identity=identity|1;
            else c.guest_memory_sources={};
        }
        // native_deferred_guest_memory: a composite with an identity is bound from the presenter's resident copy on ~91% of draws
        // (walk-investigation-2 candidate 2), where only its size is read; its parts are kept instead and the presenter writes the
        // bytes on a miss.
        const uint32_t deferral=deferred_guest_memory_setting();
        const bool defer=deferral && c.guest_memory_identity;
        if(defer) {
            c.guest_memory_deferred=composite;
            for(size_t i=0;i<placed.size();++i)
                c.guest_memory_parts[i]={placed[i].payload->data(),placed[i].buffer_offset,placed[i].bytes};
        }
        if(!defer || deferral==2) {
            // Each stream copied into place with only the alignment gaps zeroed: zero-filling the whole buffer first was ~3 cpu-s of the
            // stream workers on the Deck (dk293-cpu). Placements ascend (each new one is past the cursor).
            c.guest_memory.clear();
            c.guest_memory.reserve(composite);
            for(const auto& entry:placed) {
                c.guest_memory.resize(entry.buffer_offset,0);
                c.guest_memory.insert(c.guest_memory.end(),entry.payload->begin(),entry.payload->begin()+entry.bytes);
            }
            c.guest_memory.resize(composite,0);
        }
        if(defer && deferral==2) {
            DrawPacket parts;
            parts.deferred_vertices=composite;parts.vertices_parts=c.guest_memory_parts;
            const bool same=vertex_bytes_copy(parts)==c.guest_memory;
            static std::atomic<uint64_t> checked{0},differ{0};
            const uint64_t n=checked.fetch_add(1,std::memory_order_relaxed)+1;
            const uint64_t d=same?differ.load(std::memory_order_relaxed):differ.fetch_add(1,std::memory_order_relaxed)+1;
            if(!same && d<=8u)
                std::fprintf(stderr,"native deferred guest memory: draw differs (size %u, %zu parts)\n",composite,placed.size());
            if(n%(1u<<20)==0u)
                std::fprintf(stderr,"native deferred guest memory: %llu compared, %llu differ\n",(unsigned long long)n,(unsigned long long)d);
            c.guest_memory.clear();   // the deferred form goes on, so the presenter's write is what draws
        }
        bool constant_only=true;
        for(const auto& placement:placements) {
            if(!placement.stride_words)continue;
            constant_only=false;
            vertices=std::max(vertices,uint32_t(in.vertices[placement.fetch==94?0:1].bytes.size()/(placement.stride_words*4)));
        }
        if(constant_only)vertices=0x00FFFFFFu;   // every fetch is a constant stream: no stream bounds the indices
        c.stream_vertices=vertices;
        // Measurement: the sky dome's first vertices as the guest holds them (pair BAFD836703B3EE5A/B1D8A40AFFC1CE16, fetch 95, 10-dword
        // stride). Its pixel stage is tex0.rgb x the per-vertex colour (dword 5, FMT_8_8_8_8), so whether the guest's colour is blue says
        // whether the dark sky is our input or the program's own result.
        if(vs.source_hash==0xBAFD836703B3EE5Aull && !placed.empty()) {
            static std::atomic<uint32_t> logged{0};
            if(log_once(logged,3u)) {
                const auto& bytes=*placed.front().payload;
                std::string text;
                for(size_t v=0;v<4 && (v+1)*40<=bytes.size();++v) {
                    char word[80];
                    const uint8_t* p=bytes.data()+v*40+20;
                    std::snprintf(word,sizeof word," v%zu colour=%02X%02X%02X%02X",v,p[0],p[1],p[2],p[3]);
                    text+=word;
                }
                std::fprintf(stderr,"sky dome vertices: fetch95 word1=%08X%s\n",in.fetch_words[95*2+1],text.c_str());
            }
        }
        c.fetch_words=in.fetch_words;
        for(const auto& placement:placements) {
            // word0 is `address | 3`; the type bits are preserved and the address
            // becomes the offset of the stream's placement in the packet's buffer.
            c.fetch_words[placement.fetch*2]=placement.buffer_offset|(in.fetch_words[placement.fetch*2]&3u);
        }
        // Reserved: the slots grown one push at a time moved every TexturePacket again at each doubling (~8 cpu-s of the Deck's stream
        // workers, dk304-cpu).
        c.assets.reserve(c.assets.size()+s.translated->textures.size());
        c.texture_bindings.reserve(c.texture_bindings.size()+s.translated->textures.size());
        for(const auto& texture:s.translated->textures) {
            if(texture.fetch<14) {
                auto bound=asset(in,texture.fetch);
                // The program fetches this slot as a cube (ABI dimension 3, xenos::DataDimension::kCube) and the guest bound a 2D texture there - the
                // ground pairs' fetch 3 does (packs of run pad-xlate4: "texture_cube=0 shader_cube=1", a floor missing in the Capitol). The console's
                // fetch of a texture of the wrong dimension is undefined; the SDK binds a null texture of the shader's dimension. A 1x1 zero cube is
                // that, so the draw renders without the reflection the slot would add, instead of being refused.
                if(texture.dimension==3 && bound.dimension!=TexturePacket::Dimension::cube) {
                    TexturePacket null_cube;
                    null_cube.width=null_cube.height=1;null_cube.row_bytes=4;
                    null_cube.format=TexturePacket::Format::rgba8;
                    null_cube.dimension=TexturePacket::Dimension::cube;
                    null_cube.rgba.assign(4u*6u,0);
                    bound=std::move(null_cube);
                }
                // The reverse: a 2D fetch where the guest bound a cube (24A752FF1236C93E's pixel shaders C3C0321F/41C63D10/EFA6F496, "texture_cube=1
                // shader_cube=0", ~28k refused draws on tour9 - a black floor). A 1x1 zero 2D texture, the SDK's null image of that dimension.
                if(texture.dimension==1 && bound.dimension==TexturePacket::Dimension::cube) {
                    TexturePacket null_2d;
                    null_2d.width=null_2d.height=1;null_2d.row_bytes=4;
                    null_2d.format=TexturePacket::Format::rgba8;
                    null_2d.rgba.assign(4u,0);
                    bound=std::move(null_2d);
                }
                c.assets.push_back(std::move(bound));
            } else {
                // Fetch 14/15 are the two native shadow cascades: same-frame GPU
                // attachments, so only their codec is described here.
                if(texture.fetch>15)throw Error(ErrorCode::unsupported,"Scene translated fetch slot outside the cascade set");
                TexturePacket cascade;cascade.width=cascade.height=1;cascade.row_bytes=4;
                cascade.format=TexturePacket::Format::d24fs8_bits;cascade.rgba.resize(4);
                // The cascade is sampled with the filter the title's fetch constant names (word 3: mag bits 19-20, min 21-22), as the SDK
                // does. The default (nearest) put the receivers' four +-0.5-texel taps on texel boundaries, where nearest rounding flips as
                // anything moves: every shadow edge shimmered at once - the skater's clothing, his feet, far objects (owner, dv43-dv46).
                if(std::size_t(texture.fetch)*6+3<in.fetch_words.size()) {
                    const uint32_t word=in.fetch_words[std::size_t(texture.fetch)*6+3];
                    const uint32_t mag=(word>>19)&3,min=(word>>21)&3;
                    if(mag<=1)cascade.mag_filter=TexturePacket::Filter(mag);
                    if(min<=1)cascade.min_filter=TexturePacket::Filter(min);
                    static std::atomic<uint32_t> logged{0};
                    if(log_once(logged,4u))
                        std::fprintf(stderr,"translated cascade filter: fetch=%u word3=%08X mag=%u min=%u\n",texture.fetch,word,mag,min);
                }
                c.assets.push_back(std::move(cascade));
            }
            c.texture_bindings.push_back(texture.image_binding);
        }
        return adapt_scene_translated_capture(std::move(c),vs,ps);
    }
    if(in.vertex_resources->vertices.size()==2) {
        ConversionClock material(0);
        auto c=common<SceneMaterialCapture>(in);full_constants(c,in);
        c.elide_default_snapshots=elide_default_snapshots_setting();
        c.guest_attributes=in.vertices[0].bytes;c.attribute_fetch=94;c.position_fetch=95;
        c.attribute_stride=attribute_stride(in);c.index_offset=int32_t(in.raster.get(R::index_offset));
        const bool compact=s.vertex_file=="scene_material_1a80.vert.spv";
        const bool simple=s.vertex_file=="scene_material_7aa_simple.vert.spv";
        const bool cinematic=s.vertex_file=="scene_material_1cbf.vert.spv";
        const bool authored_material=!compact && !simple && !cinematic;
        // The authored material family's slots are its recipe mask, ascending - the same
        // declaration the capture fills from, which is what makes "asset unavailable"
        // unreachable for this family rather than merely rarer. The literal {0,1,2,13} that
        // stood here named a fetch the draw's program does not sample: scene_material_7410's
        // mask is 0x7f, which is fetches 0..6 and exactly the nine bindings its fragment
        // declares, and that fragment never mentions 13. So the packet asked for a slot the
        // capture had not staged while the guest had bound something there, and asset()
        // refused on those two facts alone - 165 refusals in the last factory run, every one
        // of them with a message that named the wrong cause.
        //
        // The three named families keep their literals. Each pads with duplicates -
        // {0,0,0,13}, {13,13,13,13}, {0,1,2,13,3,3} - to reach the descriptor count the
        // adapter's positional checks expect, so for those the list is a declared convention
        // rather than a claim about which fetches exist, and collapsing the duplicates by
        // deriving would hand the adapter a shorter list than its own shape check admits.
        std::vector<uint32_t> slots;
        // The named families' orders come from the generated table, not from literals here. This
        // is one of the three places the order used to be written; `material_pass_textures.def`
        // is generated from all of them and fails when they disagree.
        if(!authored_material) {
            const MaterialFamily family=cinematic?MaterialFamily::cinematic:
                simple?(s.pixel_file=="scene_material_c7d3.frag.spv"?MaterialFamily::simple_c7d3
                                                                       :MaterialFamily::simple_other)
                      :MaterialFamily::compact;
            const auto order=material_family_textures(family);
            slots.assign(order.begin(),order.end());
        }
        bool from_mask=false;
        if(slots.empty() && authored_material) {
            for(uint32_t slot=0;slot<14;++slot)if(s.asset_mask&(1u<<slot))slots.push_back(slot);
            // The mask is the source whenever it names enough slots to be a material draw at
            // all. The adapter admits four to six textures, so a mask naming one or two is a
            // recipe that does not describe this draw's texture set - the packet test carries
            // asset_mask=1 - and the historical list stands in for it rather than handing the
            // adapter a list its own shape check refuses with a message about the capture.
            // There is deliberately no upper bound. A mask naming seven slots is a true answer
            // about a draw with seven maps, and the adapter's shape check says so in its own
            // words; capping the list to keep it under six would put the false "asset
            // unavailable" back, and scene_material_7410's mask is exactly 0x7f.
            from_mask=slots.size()>=4u;
            if(!from_mask)slots.clear();
        }
        // The recipe declares nothing usable. Keep the historical list rather than an empty
        // one: an empty list would ask for no textures at all, and the adapter's shape check
        // would report that as a capture problem rather than as the missing declaration it is.
        if(slots.empty()) {
            const auto order=material_family_textures(MaterialFamily::fallback);
            slots.assign(order.begin(),order.end());
        }
        // The bound the adapter enforces is the declaration the staging actually used. Setting it
        // from the recipe regardless is what made a stub with asset_mask=1 report "count 4
        // admitted 4..1": the staging had correctly fallen back to the padded list while the
        // bound still trusted a mask that does not describe the draw.
        c.declared_textures=from_mask?std::popcount(s.asset_mask):0u;
        {
            ConversionClock textures(1);
            for(auto slot:slots)c.textures.push_back(asset(in,slot));
        }
        if(authored_material && !from_mask) {
            // Only the literal path needs this. A mask-derived list already carries fetch 3 and
            // 4 when the draw has them, and the adapter pads a shortfall itself, so appending
            // here would count the same authored layer twice and push the list past the six
            // the material staging admits.
            // Preserve each optional authored layer independently. Four-UV
            // materials bind fetch 3 while fetch 4 is absent; the adapter pads
            // only the missing descriptor slot.
            if(in.textures.size()>3 && in.textures[3])c.textures.push_back(asset(in,3));
            if(in.textures.size()>4 && in.textures[4])c.textures.push_back(asset(in,4));
        }
        ConversionClock adapter(2);
        try {
            if(ps.source_hash==0x66CEEE9EC0308680ull &&
               scene_material_fetch0_mode(std::span(in.fetch_words.data(),6))==SceneMaterialFetch0Mode::unsigned_xy)
                return adapt_scene_material_capture(std::move(c),vs,s.pixel_fetch0_unsigned);
            return adapt_scene_material_capture(std::move(c),vs,ps);
        } catch(const Error& error) {
            if(std::string_view(error.what())!="Scene material fully clipped")throw;
            no_op=TitleSceneNoOpReason::fully_clipped_material;
            return {};
        }
    }
    const bool source_7201=vs.source_hash==0x7201670929BE650Bull &&
        ps.source_hash==0xEE8699C6656551C5ull && s.asset_mask==0x2007u;
    if(in.vertex_resources->vertices.size()!=1 || in.vertex_resources->vertices[0].fetch!=95 ||
       ((s.asset_mask&(s.asset_mask+1u)) && !source_7201))
        throw Error(ErrorCode::unsupported,"CPU environment packet recipe unavailable");
    if(shadow_layered_layout(vs.source_hash,ps.source_hash).stride) {
        auto c=common<SceneShadowLayeredCapture>(in);full_constants(c,in);c.scissor=scissor(in);
        for(uint32_t slot=0;slot<32;++slot)if(s.asset_mask&(1u<<slot))c.textures.push_back(asset(in,slot));
        auto packet=prepare_scene_shadow_layered_capture(std::move(c),vs,ps);
        if(!packet)no_op=TitleSceneNoOpReason::fully_clipped_environment;
        return packet;
    }
    auto c=common<SceneEnvironmentCapture>(in);full_constants(c,in);
        c.elide_default_snapshots=elide_default_snapshots_setting();
    c.samples=1u<<((in.raster.get(R::surface)>>16)&3);
    if(is_refractive_material(vs.source_hash,ps.source_hash)) {
        c.shader_controls.emplace();
        for(uint32_t i=0;i<40;++i)(*c.shader_controls)[i]=in.shader_state.constants.control(i);
    }
    // The mask's bits, not the first popcount of them. `0x2007` names assets 0, 1, 2 and 13 -
    // the 83ed family's four maps - and reading it as "slots 0..3" asked for a fetch the mask
    // does not name and the capture had not staged, while never asking for the one it does.
    // The hand-written `slot==3 ? 13 : slot` that stood beside this was the same repair for a
    // single mask; the mask's own bits subsume it and every other mask with a gap in it.
    for(uint32_t slot=0;slot<32;++slot)
        if(s.asset_mask&(1u<<slot))c.textures.push_back(asset(in,slot));
    auto packet=prepare_scene_environment_capture(std::move(c),vs,ps);
    if(!packet)no_op=TitleSceneNoOpReason::fully_clipped_environment;
    return packet;
}
}
void compact_title_scene_packet(DrawPacket& p) {
    require_default_attachments(p);p.initial_clear=DrawPacket::AttachmentClear{};
    std::vector<uint8_t>().swap(p.initial_color);std::vector<float>().swap(p.initial_depth);
}
bool& elide_default_snapshots_setting() {
    static bool elide=true;
    return elide;
}
bool& translated_packed_constants_setting() {
    static bool packed=true;
    return packed;
}
TitleScenePacketResult prepare_title_scene_packet(const TitleSceneInputs& in) {
    ConversionClock convert_clock(5);
    TitleScenePacketResult result;result.packet=convert(in,result.no_op);
    convert_clock.stop();
    ConversionClock post_clock(7);
    if(result.packet) {
        // The title's depth bias (PA_SU_POLY_OFFSET_*, enabled per face in PA_SU_SC_MODE_CNTL), chosen as the SDK's GetPreferredFacePolygonOffset
        // does and converted for the D32F attachment: a constant unit there is 2^-24 for depths in [0.5,1) - every scene depth - so the guest's
        // offset (in depth units) times 2^24, as the SDK's float24 factor; the slope in 1/16-subpixel units (the presenter scales it by the
        // output's stretch). Without it every decal the title offsets z-fought its wall (the Capitol's windowsills).
        const auto word=[&](R::Field f){return in.raster.owned(f);};
        const auto mode=word(R::raster_control);
        if(mode) {
            const uint32_t prim=in.primitive;
            const bool polygonal=prim!=1u && prim!=2u && prim!=3u && prim!=12u;
            const auto as_float=[&](R::Field f){const auto w=word(f);return w?std::bit_cast<float>(*w):0.f;};
            float scale=0.f,offset=0.f;
            if(polygonal) {
                if(((*mode>>11)&1u) && !(*mode&1u)) {scale=as_float(R::poly_front_scale);offset=as_float(R::poly_front_offset);}
                if(((*mode>>12)&1u) && !(*mode&2u) && scale==0.f && offset==0.f) {scale=as_float(R::poly_back_scale);offset=as_float(R::poly_back_offset);}
            } else if((*mode>>13)&1u) {
                scale=as_float(R::poly_front_scale);offset=as_float(R::poly_front_offset);
            }
            if(std::isfinite(scale) && std::isfinite(offset) && (scale!=0.f || offset!=0.f)) {
                result.packet->depth_bias_constant_factor=std::round(offset*16777216.f);
                result.packet->depth_bias_slope_factor=scale*(1.f/16.f);
                static std::atomic<uint32_t> logged{0};
                if(log_once(logged,6u))
                    std::fprintf(stderr,"native depth bias: prim=%u mode=%08X scale=%g offset=%g -> constant=%g slope=%g\n",prim,*mode,scale,offset,
                                 result.packet->depth_bias_constant_factor,result.packet->depth_bias_slope_factor);
            }
        }
        {
            ConversionClock attachment_clock(9);
            result.packet->attachment_target=DrawPacket::AttachmentTarget{in.raster.get(R::surface),in.raster.get(R::color_target),in.raster.get(R::depth_target)};
        }
        {
            ConversionClock compact_clock(8);
            compact_title_scene_packet(*result.packet);
        }
        if(in.preceding_clear) {
            const auto& dependency=*in.preceding_clear;
            const auto previous_call=dependency.no_ops.empty()?dependency.clear.operation.call:dependency.no_ops.back().operation.call;
            if(!in.operation || in.operation->frame!=in.frame || in.operation->entry!=0x823B4710 ||
               in.operation->segment || in.operation->call<=previous_call)
                throw Error(ErrorCode::invalid_input,"CPU scene clear consumer identity");
            bind_title_clear_initialization(*result.packet,in.preceding_clear->clear,in.frame,
                in.raster.get(R::surface),in.raster.get(R::color_target),in.raster.get(R::depth_target),in.preceding_clear->no_ops);
        }
    }
    return result;
}
TitleSceneNoOp bind_title_scene_no_op(const TitleSceneInputs& in,TitleSceneNoOpReason reason,uint64_t order) {
    if(!qualified_title_scene_no_op(reason) || in.no_op!=reason || in.packet ||
       !in.packet_rejection.empty() || !in.operation || !in.operation->call || !order ||
       in.operation->order!=order || in.operation->frame!=in.frame || !in.frame.device ||
       in.operation->entry!=0x823B4710)
        throw Error(ErrorCode::invalid_input,"CPU scene no-op outcome/identity differs");
    return {*in.operation,reason};
}
DrawPacket bind_title_scene_packet(const DrawPacket& prepared,const DrawPacket& oracle,uint64_t cpu_order,
    std::optional<DrawPacket::AttachmentTarget> oracle_target) {
    if(prepared.frame_id!=1 || prepared.draw_id!=(cpu_order?cpu_order:1) || (cpu_order && cpu_order!=oracle.draw_id) || !oracle.frame_id || !oracle.draw_id || !prepared.initial_clear)
        throw Error(ErrorCode::invalid_input,"CPU scene packet identity binding");
    if(prepared.initial_clear_order || oracle.initial_clear_order) {
        if(!prepared.initial_clear_order || prepared.initial_clear_order!=oracle.initial_clear_order ||
           !oracle.initial_clear || !prepared.initial_color.empty() || !prepared.initial_depth.empty() ||
           !oracle.initial_color.empty() || !oracle.initial_depth.empty() ||
           prepared.initial_clear->color!=oracle.initial_clear->color ||
           prepared.initial_clear->stencil!=oracle.initial_clear->stencil ||
           std::bit_cast<uint32_t>(prepared.initial_clear->depth)!=std::bit_cast<uint32_t>(oracle.initial_clear->depth))
            throw Error(ErrorCode::invalid_input,"CPU scene initialization differs from late clear oracle");
    } else {require_default_attachments(prepared);require_default_attachments(oracle);}
    if((oracle_target && oracle.attachment_target && oracle_target!=oracle.attachment_target) ||
       prepared.attachment_target!=(oracle_target?oracle_target:oracle.attachment_target))
        throw Error(ErrorCode::invalid_input,"CPU scene target differs from late oracle");
    auto result=prepared;result.frame_id=oracle.frame_id;if(!cpu_order)result.draw_id=oracle.draw_id;
    // Polygon offset is sampled by the synchronous late draw oracle because
    // these registers are outside the title's indexed CPU raster cache.
    result.depth_bias_constant_factor=oracle.depth_bias_constant_factor;
    result.depth_bias_slope_factor=oracle.depth_bias_slope_factor;
    // Target equality is already proven. Compare every remaining input using
    // the compact CPU copy, then retain its CPU target in the returned packet.
    result.attachment_target=oracle.attachment_target;
    if(!same_draw_packet_inputs(result,oracle)) {
        const auto detail="CPU scene packet differs from late adapter oracle component="+
            std::string(draw_packet_input_difference(result,oracle))+" prepared={abi="+
            std::to_string(uint32_t(result.abi))+",generation="+std::to_string(result.resource_generation)+
            ",stride="+std::to_string(result.stride)+",vertices="+std::to_string(result.vertices.size())+
            ",indices="+std::to_string(result.indices_size())+",vc="+std::to_string(result.vertex_constants.size())+
            ",pc="+std::to_string(result.pixel_constants.size())+",textures="+std::to_string(result.textures.size())+
            ",mask="+std::to_string(result.native_texture_mask)+",vs="+std::to_string(result.vertex_shader.source_hash)+
            ",ps="+std::to_string(result.pixel_shader.source_hash)+"} oracle={abi="+
            std::to_string(uint32_t(oracle.abi))+",generation="+std::to_string(oracle.resource_generation)+
            ",stride="+std::to_string(oracle.stride)+",vertices="+std::to_string(oracle.vertices.size())+
            ",indices="+std::to_string(oracle.indices_size())+",vc="+std::to_string(oracle.vertex_constants.size())+
            ",pc="+std::to_string(oracle.pixel_constants.size())+",textures="+std::to_string(oracle.textures.size())+
            ",mask="+std::to_string(oracle.native_texture_mask)+",vs="+std::to_string(oracle.vertex_shader.source_hash)+
            ",ps="+std::to_string(oracle.pixel_shader.source_hash)+"}";
        throw Error(ErrorCode::invalid_input,detail.c_str());
    }
    result.attachment_target=prepared.attachment_target;
    return result;
}
size_t title_scene_packet_bytes(const DrawPacket& p) {
    return draw_packet_owned_bytes(p);
}
}
