#include <chrono>
#include <cstdio>
#include <atomic>
#include "scene_translated_capture.h"
#include "title_scene_packet.h"  // elide_default_snapshots_setting
#include "renderer.h"
#include "scene_color_capture_adapter.h"   // log_once (native_convert_quiet)
#include "spirv_image_binding.h"   // first_sight_quiet_setting (native_first_sight_lean bit 2)
#include <bit>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <sstream>
#include <set>
#include <unordered_set>
#include <mutex>

namespace thps::native_renderer {
namespace {
// The fixed-function maps are the same guest registers the vertex-image
// adapter reads (scene_vertex_image_capture.cpp); a function the packet cannot
// express is refused by name rather than mapped to a near neighbour.
DrawPacket::Compare depth_compare(uint32_t depth_control) {
    switch ((depth_control >> 4) & 7u) {
        case 1: return DrawPacket::Compare::less;
        case 3: return DrawPacket::Compare::less_equal;
        case 4: return DrawPacket::Compare::greater;
        case 7: return DrawPacket::Compare::always;
        default: throw Error(ErrorCode::unsupported, "Scene translated depth function");
    }
}
DrawPacket::Compare alpha_compare(uint32_t color_control) {
    switch (color_control & 7u) {
        case 1: return DrawPacket::Compare::less;
        case 3: return DrawPacket::Compare::less_equal;
        case 4: return DrawPacket::Compare::greater;
        case 7: return DrawPacket::Compare::always;
        default: throw Error(ErrorCode::unsupported, "Scene translated alpha function");
    }
}
DrawPacket::BlendFactor blend_factor(uint32_t value) {
    using F = DrawPacket::BlendFactor;
    switch (value) {
        case 0: return F::zero;
        case 1: return F::one;
        case 4: return F::source_color;
        case 5: return F::inverse_source_color;
        case 6: return F::source_alpha;
        case 7: return F::inverse_source_alpha;
        case 8: return F::destination_color;
        case 9: return F::inverse_destination_color;
        case 10: return F::destination_alpha;
        case 11: return F::inverse_destination_alpha;
        case 16: return F::source_alpha_saturate;
        default: throw Error(ErrorCode::unsupported, "Scene translated blend factor");
    }
}
DrawPacket::BlendOperation blend_operation(uint32_t value) {
    using O = DrawPacket::BlendOperation;
    switch (value) {
        case 0: return O::add;
        case 1: return O::subtract;
        case 2: return O::minimum;
        case 3: return O::maximum;
        case 4: return O::reverse_subtract;
        default: throw Error(ErrorCode::unsupported, "Scene translated blend operation");
    }
}
std::string state_words(const SceneTranslatedCapture& c) {
    std::ostringstream out;
    out << std::hex << "mode=0x" << c.mode_control << " depth=0x" << c.depth_control << " color=0x"
        << c.color_control << " blend=0x" << c.blend_control << " mask=0x" << c.color_mask
        << " alpha_ref=0x" << c.alpha_reference_bits << " vte=0x" << c.vte_control << std::dec;
    return out.str();
}
// One write into the copied system constants block. The offsets come from the
// ABI sidecar, which the generator emitted from the SDK's own std140 layout.
void put(std::vector<uint32_t>& block, uint32_t offset, const void* bytes, size_t size) {
    if (offset + size > block.size() * 4 || offset % 4 || size % 4)
        throw Error(ErrorCode::invalid_input, "Translated system constants field bounds");
    std::memcpy(reinterpret_cast<uint8_t*>(block.data()) + offset, bytes, size);
}
void put_uint(std::vector<uint32_t>& block, uint32_t offset, uint32_t value) { put(block, offset, &value, 4); }
void put_float(std::vector<uint32_t>& block, uint32_t offset, float value) { put(block, offset, &value, 4); }
}  // namespace

namespace {
PacketVectors& adapter_vectors();   // native_packet_vector_recycle: this thread's stashed set
}  // namespace
namespace {
// native_shared_fetch_block: the converter's last blocks by content, per thread. A draw's fetch words are the same frame after frame (the
// same textures and streams), so a hit hands the packet the block it had last frame instead of a new 768-byte allocation. Exact: a hit is a
// full compare.
std::shared_ptr<const SharedFetchBlock> shared_fetch_block(const std::array<uint32_t, 192>& words) {
    struct Slot { uint64_t hash = 0; std::shared_ptr<const SharedFetchBlock> block; };
    static thread_local std::array<Slot, 1024> slots;
    uint64_t h = 0x9E3779B97F4A7C15ull;
    for (size_t i = 0; i < words.size(); i += 2) h = (h ^ (uint64_t(words[i]) << 32 | words[i + 1])) * 0xFF51AFD7ED558CCDull;
    h ^= h >> 29;
    Slot& slot = slots[size_t(h >> 54)];
    if (slot.block && slot.hash == h && slot.block->words == words) return slot.block;
    slot.hash = h;
    auto block = std::make_shared<SharedFetchBlock>();
    block->words = words;
    slot.block = std::move(block);
    return slot.block;
}
}  // namespace
DrawPacket adapt_scene_translated_capture(SceneTranslatedCapture&& c, ShaderArtifact vertex, ShaderArtifact pixel) {
    // The index sequence arrives already triangulated (title_scene_indices.cpp decodes lists, strips and quad lists, 16- or 32-bit, with the
    // guest's index offset and clamp applied), so the packet takes any of those; requiring a 16-bit strip at offset 0 refused list draws whose
    // bridge used to draw them (5271E66C354355CE/63A4C3C42DD46336, run pad-xlate8).
    if (!c.native_indices || !c.abi || !c.frame || !c.order || (c.primitive != 4 && c.primitive != 6 && c.primitive != 13) ||
        (c.index_element_size != 2 && c.index_element_size != 4))
        throw Error(ErrorCode::invalid_input, "Scene translated source shape");
    if (vertex.source_hash != c.vertex_shader_hash || pixel.source_hash != c.pixel_shader_hash)
        throw Error(ErrorCode::invalid_input, "Scene translated shader identity");
    if (c.samples != 1 && c.samples != 2) throw Error(ErrorCode::unsupported, "Scene translated sample count");
    // A draw with clipping off (PA_CL_CLIP_CNTL bit 16) and no viewport scale - the Bink movie quad, in pixels - gets the SDK's 8192-square
    // viewport, whose NDC mapping puts its pixel coordinates where they belong (derive_title_viewport). Its target is the scissor's extent, and the
    // packet's viewport is made that extent below (with the NDC mapping re-expressed for it).
    const bool unclipped = c.viewport[0] == 0 && c.viewport[1] == 0 && c.viewport[2] == 8192 && c.viewport[3] == 8192 && c.scissor[0] == 0 &&
                           c.scissor[1] == 0 && c.scissor[2] > 0 && c.scissor[3] > 0 && c.scissor[2] <= 4096 && c.scissor[3] <= 4096;
    if (!unclipped && (c.viewport[0] != 0 || c.viewport[1] != 0 || c.viewport[2] <= 0 || c.viewport[3] <= 0 ||
        c.viewport[2] > 4096 || c.viewport[3] > 4096 || std::floor(c.viewport[2]) != c.viewport[2] ||
        std::floor(c.viewport[3]) != c.viewport[3])) {
        static std::atomic<uint32_t> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 8u)
            std::fprintf(stderr, "scene translated viewport refused: vs=%016llX ps=%016llX viewport=%g,%g,%g,%g,%g,%g %s\n",
                         (unsigned long long)c.vertex_shader_hash, (unsigned long long)c.pixel_shader_hash, c.viewport[0], c.viewport[1],
                         c.viewport[2], c.viewport[3], c.viewport[4], c.viewport[5], state_words(c).c_str());
        throw Error(ErrorCode::invalid_input, "Scene translated viewport");
    }
    const size_t guest_memory_bytes = c.guest_memory_deferred ? c.guest_memory_deferred : c.guest_memory.size();
    if (guest_memory_bytes == 0 || guest_memory_bytes % 4 || c.guest_base % 4 || (c.guest_memory_deferred && !c.guest_memory.empty()))
        throw Error(ErrorCode::invalid_input, "Scene translated guest memory shape");
    if (c.texture_bindings.size() != c.assets.size())
        throw Error(ErrorCode::invalid_input, "Scene translated texture binding count");
    // The translated stages sample the guest's own fetch constants; the packet
    // carries one 192-dword block for both. A vertex fetch address rebase may
    // not touch a texture descriptor the pixel stage reads, because then the
    // block would no longer describe that texture.
    for (const auto& binding : c.abi->vertex_fetches) {
        for (const auto& texture : c.abi->textures) {
            const uint32_t vertex_first = binding.fetch * 2, texture_first = texture.fetch * 6;
            if (vertex_first < texture_first + 6 && texture_first < vertex_first + 2)
                throw Error(ErrorCode::unsupported, "Scene translated fetch constant overlap");
        }
    }

    DrawPacket packet;
    if (packet_vector_recycle_setting()) {
        seed_vector(packet.indices, adapter_vectors().indices);
        seed_vector(packet.fetch_constants, adapter_vectors().fetch_constants);
    }
    packet.abi = DrawPacket::Abi::scene_translated_v1;
    packet.frame_id = c.frame;
    packet.draw_id = c.order;
    packet.resource_generation = 1;
    packet.vertex_shader = std::move(vertex);
    packet.pixel_shader = std::move(pixel);
    packet.vertex_shader.source_hash = c.vertex_shader_hash;
    packet.pixel_shader.source_hash = c.pixel_shader_hash;
    // No CPU vertex layout: the translated program addresses guest memory. The
    // guest index buffer is the stream the guest itself binds, with the draw's
    // base vertex folded in on the CPU so the program's fetch addresses are the
    // ones the guest computed.
    packet.stride = 0;
    packet.vertices = std::move(c.guest_memory);
    packet.vertices_sources = std::move(c.guest_memory_sources);
    packet.vertices_identity = c.guest_memory_identity;
    packet.deferred_vertices = c.guest_memory_deferred;
    packet.vertices_parts = c.guest_memory_parts;
    packet.guest_base = c.guest_base;
    packet.guest_vertices = c.stream_vertices;
    if (!c.stream_vertices) throw Error(ErrorCode::invalid_input, "Scene translated stream vertex count");
    const auto& triangles = checked_scene_index_triangles(*c.native_indices, c.indices, c.stream_vertices);
    uint32_t highest = 0;
    if (c.base_vertex == 0 && c.native_indices->span != 0) {
        // The captured inputs only admit base vertex 0 and the decode recorded the span: the triangles are the indices as they are, copied whole
        // instead of an index at a time with a running maximum (~4 cpu-s of the Deck's stream workers, dk304-cpu).
        // assign, not resize and copy: the resize zero-filled what the copy overwrote (~0.95 ms a heavy frame of the stream workers,
        // converter-investigation-2026-10-28.md #5a).
        const uint32_t* first = triangles.empty() ? nullptr : triangles.front().data();
        if (RenderSession::indices_by_reference_setting()) {
            // native_indices_by_reference: the triangles live in c.native_indices, which the packet keeps as indices_source below.
            packet.indices.clear();
            packet.indices_view = first;
            packet.indices_view_count = triangles.size() * 3;
            // native_index_heap: the decode's GPU copy (on the triangles' line), for the view as it is now.
            const auto& heap = c.native_indices->heap;
            packet.indices_heap_view = heap.bytes ? first : nullptr;
            packet.indices_heap_offset = heap.offset;
            packet.indices_heap_generation = heap.generation;
        } else {
            packet.indices.assign(first, first + triangles.size() * 3);
        }
        highest = c.native_indices->span - 1;
    } else {
    packet.indices_view = nullptr;
    packet.indices_view_count = 0;
    packet.indices_heap_view = nullptr;
    packet.indices.reserve(triangles.size() * 3);   // one allocation, not a doubling series for every draw
    for (const auto& triangle : triangles)
        for (const auto index : triangle) {
            if (index + c.base_vertex > UINT32_MAX)
                throw Error(ErrorCode::invalid_input, "Scene translated index overflow");
            const uint32_t absolute = uint32_t(index + c.base_vertex);
            packet.indices.push_back(absolute);
            highest = absolute > highest ? absolute : highest;
        }
    }
    packet.highest_index = highest;
    packet.highest_index_known = true;
    {
        uint64_t identity = 0xC2B2AE3D27D4EB4Full ^ uint64_t(reinterpret_cast<uintptr_t>(c.native_indices.get()));
        for (const uint64_t value : {uint64_t(c.base_vertex), uint64_t(packet.indices_size())}) {
            identity = (identity ^ value) * 0xFF51AFD7ED558CCDull;
            identity ^= identity >> 32;
        }
        packet.indices_identity = identity | 1;
        packet.indices_source = c.native_indices;
    }
    // The packet's constant arrays are the *packed* arrays the translated
    // stages index, not the 256-register bank: the translator only counts the
    // registers a stage reads and indexes them in ascending order.
    // The capture packed them already (entry i for the ABI's i-th pair); the ABI's own order is checked where it is resolved.
    if (c.vertex_constants.size() != c.abi->float_registers_vertex.size())
        throw Error(ErrorCode::invalid_input, "Scene translated vertex constant packing");
    if (c.pixel_constants.size() != c.abi->float_registers_pixel.size())
        throw Error(ErrorCode::invalid_input, "Scene translated pixel constant packing");
    packet.vertex_constants = std::move(c.vertex_constants);
    packet.pixel_constants = std::move(c.pixel_constants);
    // A stage that reads no float constant (the atmosphere's pixel stage, a depth pass's) still gets one register: the packet validator and the
    // backend's constant buffers expect a non-empty bank, and the program indexes nothing, so a zero register is never read. Without it the sky
    // pairs (BAFD836703B3EE5A/59F026591AE87B4B with B1D8A40AFFC1CE16) were refused as "Unsupported vertex layout" (run pad-xlate11).
    if (packet.vertex_constants.empty()) packet.vertex_constants.push_back({0, 0, 0, 0});
    if (packet.pixel_constants.empty()) packet.pixel_constants.push_back({0, 0, 0, 0});
    if (RenderSession::shared_fetch_block_setting()) {
        packet.fetch_constants.clear();
        packet.fetch_block = shared_fetch_block(c.fetch_words);
    } else {
        packet.fetch_constants.assign(c.fetch_words.begin(), c.fetch_words.end());
    }
    if (c.abi->bool_bits || c.abi->loop_bits) packet.shader_controls = c.bool_loop;
    packet.textures = std::move(c.assets);
    packet.texture_bindings = std::move(c.texture_bindings);
    packet.width = unclipped ? uint32_t(c.scissor[2]) : uint32_t(c.viewport[2]);
    packet.height = unclipped ? uint32_t(c.scissor[3]) : uint32_t(c.viewport[3]);
    packet.samples = c.samples;
    packet.viewport = c.viewport;
    packet.scissor = c.scissor;
    std::copy(c.ndc_scale.begin(), c.ndc_scale.end(), packet.ndc_scale.begin());
    std::copy(c.ndc_offset.begin(), c.ndc_offset.end(), packet.ndc_offset.begin());
    if (elide_default_snapshots_setting()) {
        packet.initial_clear = DrawPacket::AttachmentClear{};
    } else {
        packet.initial_color.resize(size_t(packet.width) * packet.height * packet.samples * 4);
        packet.initial_depth.resize(size_t(packet.width) * packet.height * packet.samples, 1.f);
    }
    packet.color_write_mask = c.color_mask & 15u;
    packet.depth_test = (c.depth_control & 2u) != 0;
    packet.depth_write = (c.depth_control & 4u) != 0;
    packet.depth_compare = depth_compare(c.depth_control);
    if (c.depth_control & 1u) {
        const uint32_t d = c.depth_control;
        auto& s = packet.stencil;
        s.enabled = true;
        s.reference = uint8_t(c.stencil_reference);
        s.read_mask = uint8_t(c.stencil_reference >> 8);
        s.write_mask = uint8_t(c.stencil_reference >> 16);
        s.front = {uint8_t((d >> 8) & 7u), uint8_t((d >> 11) & 7u), uint8_t((d >> 17) & 7u), uint8_t((d >> 14) & 7u)};
        s.back = (d & 0x80u) ? DrawPacket::StencilFace{uint8_t((d >> 20) & 7u), uint8_t((d >> 23) & 7u), uint8_t((d >> 29) & 7u),
                                                       uint8_t((d >> 26) & 7u)}
                             : s.front;
    }
    if (c.depth_control & 1u) {
        // Measurement: the stencilled draws (STENCIL_ENABLE), once per pair and state. The backend has no stencil writes; a sun-glare overlay
        // masked by stencil drew over the whole frame (owner, pad-ntt138 packs 3-4, run orange138-2).
        static std::atomic<uint32_t> logged{0};
        if (log_once(logged, 48u))   // every stencilled draw of four threads added here; quiet, a full counter is only read
            std::fprintf(stderr, "native stencil draw: vs=%016llx ps=%016llx depth=%08x ref=%08x mask=%x prim=%u %ux%u\n",
                         (unsigned long long)c.vertex_shader_hash, (unsigned long long)c.pixel_shader_hash, c.depth_control, c.stencil_reference,
                         c.color_mask, c.primitive, uint32_t(c.viewport[2]), uint32_t(c.viewport[3]));
    }
    packet.alpha_test = (c.color_control & 8u) != 0;
    packet.alpha_compare = alpha_compare(c.color_control);
    packet.alpha_reference = std::bit_cast<float>(c.alpha_reference_bits);
    // Culling applies to polygons only (the SDK's primitive_polygonal): triangle lists, fans, strips, quads and rects.
    if (c.primitive == 4u || c.primitive == 5u || c.primitive == 6u || c.primitive == 8u || c.primitive == 13u) {
        packet.cull_front = (c.raster_control & 1u) != 0;
        packet.cull_back = (c.raster_control & 2u) != 0;
        packet.front_face_clockwise = (c.raster_control & 4u) != 0;
    }
    packet.color_blend = {blend_factor(c.blend_control & 31u), blend_factor((c.blend_control >> 8) & 31u),
                          blend_operation((c.blend_control >> 5) & 7u)};
    packet.alpha_blend = {blend_factor((c.blend_control >> 16) & 31u), blend_factor((c.blend_control >> 24) & 31u),
                          blend_operation((c.blend_control >> 21) & 7u)};
    packet.blend = c.blend_control != 0x10001u;
    // Measurement only (THPS_TRANSLATED_DEBUG_NO_DEPTH=1): drop depth testing,
    // depth writes and blending so a debug colour store identifies the draw's
    // coverage without state masking it.
    static const bool debug_no_depth = [] {   // read once: getenv scans the environment, and this ran for every translated draw
        const char* debug = std::getenv("THPS_TRANSLATED_DEBUG_NO_DEPTH");
        return debug && *debug == '1';
    }();
    if (debug_no_depth) {
        packet.depth_test = false;
        packet.depth_write = false;
        packet.depth_compare = DrawPacket::Compare::always;
        packet.blend = false;
        packet.color_write_mask = 15;
    }

    // The system constants block the translated stages read. Values come from
    // the draw's own registers; the layout and the flag positions come from the
    // manifest, so nothing here restates the SDK's struct.
    std::vector<uint32_t> system;
    if (packet_vector_recycle_setting()) seed_vector(system, adapter_vectors().system_constants);
    system.assign(512 / 4, 0);
    const auto& abi = *c.abi;
    uint32_t flags = 0;
    const auto flag = [&](int32_t shift, const char* name, bool set) {
        if (set) flags |= uint32_t(1) << abi.shift(shift, name);
    };
    // PA_CL_VTE_CNTL bits 8, 9, 10: the incoming position is already divided by
    // W in X/Y, in Z, and W is not the reciprocal.
    flag(abi.resolved.flag_xy_divided_by_w, "xy_divided_by_w", (c.vte_control & (1u << 8)) != 0);
    flag(abi.resolved.flag_z_divided_by_w, "z_divided_by_w", (c.vte_control & (1u << 9)) != 0);
    flag(abi.resolved.flag_w_not_reciprocal, "w_not_reciprocal", (c.vte_control & (1u << 10)) != 0);
    flag(abi.resolved.flag_primitive_polygonal, "primitive_polygonal", true);
    flag(abi.resolved.flag_primitive_line, "primitive_line", false);
    // The alpha test the pixel stage lowers is baked into the shader from the
    // alpha pass flags, which are the guest's 3-bit compare function written
    // *contiguously* at kSysFlag_AlphaPassIfLess_Shift - the SDK does
    // `flags |= uint32_t(alpha_test_function) << kSysFlag_AlphaPassIfLess_Shift`
    // with the function (0..7) taken from RB_COLORCONTROL. Setting one flag per
    // named comparison instead is wrong for every value that is not one of
    // less/equal/greater, and for ALWAYS (7) it sets no bit at all, which the
    // shader reads as NEVER: every fragment is discarded. That is what made the
    // translated upper body invisible, a constant-red final store included.
    const uint32_t alpha_function = packet.alpha_test ? (c.color_control & 7u) : 7u;
    if (alpha_function > 7u) throw Error(ErrorCode::unsupported, "Scene translated alpha function");
    flags |= alpha_function << abi.shift(abi.resolved.flag_alpha_pass_if_less, "alpha_pass_if_less");
    // Guard the layout assumption the shift encodes: the three pass bits are
    // adjacent in the SDK's flag word, in this order.
    if (abi.shift(abi.resolved.flag_alpha_pass_if_equal, "alpha_pass_if_equal") != abi.shift(abi.resolved.flag_alpha_pass_if_less, "alpha_pass_if_less") + 1 ||
        abi.shift(abi.resolved.flag_alpha_pass_if_greater, "alpha_pass_if_greater") != abi.shift(abi.resolved.flag_alpha_pass_if_less, "alpha_pass_if_less") + 2)
        throw Error(ErrorCode::unsupported, "Scene translated alpha flag layout");
    flags |= uint32_t(c.samples == 2 ? 1u : 0u) << abi.shift(abi.resolved.flag_msaa_samples, "msaa_samples");
    put_uint(system, abi.field(abi.resolved.flags, "flags"), flags);
    put_uint(system, abi.field(abi.resolved.vertex_base_index, "vertex_base_index"), 0);
    // The translated vertex stage computes UClamp(index + vertex_base_index, vertex_index_min, vertex_index_max) (the SDK's
    // StartVertexOrTessEvalShaderInMain), and the pixel stage scales each colour output by color_exp_bias[rt]
    // (spirv_translator_rb.cpp). Left zero, the first collapsed every vertex onto vertex 0 and the second made every pixel black and
    // transparent - which is why translated draws were admitted, recorded and invisible (runs pad-xlate1, xlate1-nodepth). The
    // packet's indices are already the guest's absolute indices into its own stream, so the range is the whole 24-bit index space,
    // as the SDK sets it for a non-clamped draw; the index needs no swap (native 16-bit indices, endian 0). The exponent bias is
    // 2^bias of RB_COLOR_INFO bits 20:25 as the SDK computes it. The scene targets measured so far carry colour word 0 (bias 0), so it
    // is 1.0 here; a target with a non-zero bias would need its colour word plumbed into the capture.
    put_uint(system, abi.field(abi.resolved.vertex_index_endian, "vertex_index_endian"), 0);
    put_uint(system, abi.field(abi.resolved.vertex_index_min, "vertex_index_min"), 0);
    put_uint(system, abi.field(abi.resolved.vertex_index_max, "vertex_index_max"), 0x00FFFFFFu);
    {
      const float exp_bias[4] = {1.f, 1.f, 1.f, 1.f};
      put(system, abi.field(abi.resolved.color_exp_bias, "color_exp_bias"), exp_bias, sizeof(exp_bias));
    }
    // The pixel-position scale: 1.0 here (the guest's own target), the presenter writes guest/host when it scales the viewport.
    if (abi.resolved.param_gen_scale_x >= 0 && abi.resolved.param_gen_scale_y >= 0) {
      packet.param_gen_scale_offset_x = int32_t(abi.field(abi.resolved.param_gen_scale_x, "param_gen_scale_x"));
      packet.param_gen_scale_offset_y = int32_t(abi.field(abi.resolved.param_gen_scale_y, "param_gen_scale_y"));
      put_float(system, uint32_t(packet.param_gen_scale_offset_x), 1.f);
      put_float(system, uint32_t(packet.param_gen_scale_offset_y), 1.f);
    }
    // The draw's NDC scale and offset, exactly as the title's viewport state
    // carries them. That state is already host-convention (scale[1] is -1, the
    // Vulkan Y flip); the CPU tail the bridge uses negates Y *again* because its
    // own vertices are built in guest convention, and copying that negation here
    // flipped the translated program's clip position a second time - the geometry
    // ended up mirrored out of the clip volume and nothing was rasterised (no
    // pixels from the pair at all, a constant-red final store included).
    float scale[3] = {c.ndc_scale[0], c.ndc_scale[1], c.ndc_scale[2]};
    float offset[3] = {c.ndc_offset[0], c.ndc_offset[1], c.ndc_offset[2]};
    if (unclipped) {
        // The 8192-square viewport's NDC re-expressed over the target's own extent, so the viewport is the target: pixel p of the 8192 frame is
        // pixel p of the target either way, but the host-convention Y flip (scale[1] < 0) is about the viewport's centre, and about 8192's centre
        // it put the movie's 584 rows at 7608..8192 - below the framebuffer, nothing rasterised (run fmv106-1). With k = 8192 / extent the map is
        // s' = s k, o' = o k + (k - 1) unflipped and o k - (k - 1) flipped.
        for (int axis = 0; axis < 2; ++axis) {
            const float k = 8192.f / float(axis == 0 ? c.scissor[2] : c.scissor[3]);
            offset[axis] = offset[axis] * k + (scale[axis] < 0.f ? -(k - 1.f) : (k - 1.f));
            scale[axis] *= k;
        }
        packet.viewport = {0.f, 0.f, float(c.scissor[2]), float(c.scissor[3]), c.viewport[4], c.viewport[5]};
    }
    put(system, abi.field(abi.resolved.ndc_scale, "ndc_scale"), scale, sizeof(scale));
    put(system, abi.field(abi.resolved.ndc_offset, "ndc_offset"), offset, sizeof(offset));
    put_float(system, abi.field(abi.resolved.alpha_test_reference, "alpha_test_reference"), packet.alpha_reference);
    // The guest fetch constants' destination swizzle. The offline profile has
    // no image-view format swizzle, so the translated program applies the
    // swizzle itself from this block - and a zeroed block selects the constant 0
    // for every component, which is how the clothing first came out with a black
    // vest and a washed-out tartan. Each fetch's 12-bit swizzle is the guest
    // fetch constant's dword 3 bits 1..12; our textures are decoded to RGBA in
    // the guest's own channel order, so no host-format mapping is needed.
    {
        std::array<uint32_t, 16> swizzles{};
        for (const auto& texture : abi.textures) {
            if (texture.fetch >= 14) continue;   // the cascades are bound separately
            const uint32_t word3 = c.fetch_words[texture.fetch * 6 + 3];
            const uint32_t swizzle = (word3 >> 1) & 0xFFFu;
            swizzles[texture.fetch >> 1] |= swizzle << (12 * (texture.fetch & 1));
        }
        put(system, abi.field(abi.resolved.texture_swizzles, "texture_swizzles"), swizzles.data(), sizeof(swizzles));
        packet.texture_swizzles_offset = int32_t(abi.field(abi.resolved.texture_swizzles, "texture_swizzles"));
    }
    // The guest fetch constants' per-component signs, permuted by each fetch's
    // destination swizzle - the same 8-bit value the emulated plugin builds in
    // TextureCache::GetActiveTextureSwizzledSigns. A gamma-encoded albedo, a
    // signed or biased channel and an unsigned one all request different
    // handling in the translated sampler, so a zeroed block is not "unsigned":
    // it is a wrong answer for anything that is not unsigned.
    {
        std::array<uint32_t, 8> signs{};
        for (const auto& texture : abi.textures) {
            if (texture.fetch >= 32) continue;
            const uint32_t word0 = c.fetch_words[texture.fetch * 6 + 0];
            const uint32_t word3 = c.fetch_words[texture.fetch * 6 + 3];
            const uint32_t component_sign[4] = {(word0 >> 2) & 3u, (word0 >> 4) & 3u, (word0 >> 6) & 3u,
                                                (word0 >> 8) & 3u};
            const uint32_t swizzle = (word3 >> 1) & 0xFFFu;
            uint32_t packed = 0;
            for (uint32_t component = 0; component < 4; ++component) {
                const uint32_t source = (swizzle >> (3 * component)) & 7u;
                // 4 and 5 select the constants 0 and 1, which are unsigned.
                const uint32_t sign = source < 4 ? component_sign[source] : 0u;
                packed |= sign << (2 * component);
            }
            signs[texture.fetch >> 2] |= packed << (8 * (texture.fetch & 3));
        }
        put(system, abi.field(abi.resolved.texture_swizzled_signs, "texture_swizzled_signs"), signs.data(), sizeof(signs));
    }
    put_uint(system, abi.field(abi.resolved.textures_resolution_scaled, "textures_resolution_scaled"), 0);
    packet.system_constants = std::move(system);
    // Measurement: the block the translated stages read, once per pair, with the
    // raster words it was built from. The SDK's own filler is the spec for these
    // fields, so a field that is wrong here is visible in one line instead of
    // inferred from a wrong pixel.
    // Measurement: the skater clothing pair's block on every change (its shirt flickers while the cascades are stable, dv49 bursts): a
    // per-frame field the receivers share (viewport, NDC scale/offset, flags) is the receiver-side input left to check.
    if (c.vertex_shader_hash == 0xA6C61FE21ED264EEull && c.pixel_shader_hash == 0x737360EDE3DFF6C4ull) {
        static std::mutex change_mutex;
        static std::array<float, 10> last{};
        static uint32_t lines = 0;
        const std::array<float, 10> now{scale[0], scale[1], scale[2], offset[0], offset[1], offset[2], c.viewport[0], c.viewport[1],
                                        c.viewport[2], c.viewport[3]};
        std::lock_guard lock(change_mutex);
        if (now != last && lines < 300) {
            ++lines;
            last = now;
            std::fprintf(stderr, "clothing system constants: flags=%08X vte=%08X ndc_scale=%.6g,%.6g,%.6g ndc_offset=%.6g,%.6g,%.6g viewport=%g,%g,%g,%g,%g,%g\n",
                         flags, c.vte_control, scale[0], scale[1], scale[2], offset[0], offset[1], offset[2], c.viewport[0], c.viewport[1],
                         c.viewport[2], c.viewport[3], c.viewport[4], c.viewport[5]);
        }
    }
    // Once per pair: each converting thread remembers the pairs it has seen, so the shared set and its lock are met once per pair and
    // thread instead of on every draw of three threads.
    struct PairHash {
        std::size_t operator()(const std::pair<uint64_t, uint64_t>& p) const { return std::size_t(p.first * 0x9E3779B97F4A7C15ull ^ p.second); }
    };
    // Hashed, not ordered: the std::set's tree walk every draw was ~0.4 cpu-s of the stream workers (converter-investigation-2026-10-28.md).
    thread_local std::unordered_set<std::pair<uint64_t,uint64_t>, PairHash> seen_here;
    // Looked up before inserting: emplace builds (allocates) a node before it finds the pair present, and frees it again - every draw
    // (~2.8 cpu-s of the Deck's stream workers, dk304-cpu).
    const std::pair<uint64_t, uint64_t> pair_key{c.vertex_shader_hash, c.pixel_shader_hash};
    if (!first_sight_quiet_setting() && !seen_here.contains(pair_key) && seen_here.insert(pair_key).second) {
        static std::mutex dump_mutex;
        static std::set<std::pair<uint64_t,uint64_t>> dumped;
        std::lock_guard lock(dump_mutex);
        if (dumped.emplace(c.vertex_shader_hash, c.pixel_shader_hash).second) {
            const auto log_started = std::chrono::steady_clock::now();
            std::fprintf(stderr, "translated system constants: vs=%016llX ps=%016llX vte=%08X alpha_ref=%08X color_control=%08X mode=%08X flags=%08X ndc_scale=%g,%g,%g ndc_offset=%g,%g,%g blend=%08X depth=%08X mask=%X blend_on=%d\n",
                (unsigned long long)c.vertex_shader_hash, (unsigned long long)c.pixel_shader_hash, c.vte_control,
                c.alpha_reference_bits, c.color_control, c.mode_control, flags, scale[0], scale[1], scale[2],
                offset[0], offset[1], offset[2], c.blend_control, c.depth_control, c.color_mask, packet.blend ? 1 : 0);
            stderr_log_ns() += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - log_started).count());
            if (packet.pixel_constants.size() <= 32) {
                std::string text;
                for (std::size_t i = 0; i < packet.pixel_constants.size(); ++i) {
                    const auto& v = packet.pixel_constants[i];
                    char item[96];
                    std::snprintf(item, sizeof item, " p%zu=(%g,%g,%g,%g)", i, std::bit_cast<float>(v[0]), std::bit_cast<float>(v[1]),
                                  std::bit_cast<float>(v[2]), std::bit_cast<float>(v[3]));
                    text += item;
                }
                std::fprintf(stderr, "translated pixel constants:%s\n", text.c_str());
            }
            std::string hex;
            for (size_t i = 0; i < packet.system_constants.size(); ++i) {
                char word[12];
                std::snprintf(word, sizeof word, "%08X ", packet.system_constants[i]);
                hex += word;
                if ((i % 8) == 7) { std::fprintf(stderr, "translated system constants block: %s\n", hex.c_str()); hex.clear(); }
            }
            if (!hex.empty()) std::fprintf(stderr, "translated system constants block: %s\n", hex.c_str());
            std::fprintf(stderr, "translated constants: vertex=%zu pixel=%zu\n", packet.vertex_constants.size(), packet.pixel_constants.size());
            // The transform registers the vertex stage reads: 140..159 (the
            // per-draw matrix rows) and 216..227 (world/view/projection). A zero
            // or garbage row here is a capture gap, not a shader fault.
            for (uint32_t reg : {140u, 141u, 142u, 143u, 144u, 145u, 146u, 147u, 148u, 149u, 150u, 151u, 152u, 153u,
                                 154u, 155u, 156u, 157u, 158u, 159u, 216u, 217u, 218u, 219u, 220u, 221u, 222u, 223u,
                                 224u, 225u, 226u, 227u}) {
                std::array<uint32_t, 4> row{};
                for (const auto& [packed, named] : c.abi->float_registers_vertex)
                    if (named == reg && packed < packet.vertex_constants.size()) row = packet.vertex_constants[packed];
                std::fprintf(stderr, "translated vertex constant c%u = %g %g %g %g\n", reg,
                             std::bit_cast<float>(row[0]), std::bit_cast<float>(row[1]),
                             std::bit_cast<float>(row[2]), std::bit_cast<float>(row[3]));
            }
            // The placed streams' first words and the fetch constants the shader
            // will read, plus the first indices: the vertex stage's entire input.
            for (const auto& binding : c.abi->vertex_fetches) {
                const uint32_t word0 = c.fetch_words[binding.fetch * 2], word1 = c.fetch_words[binding.fetch * 2 + 1];
                std::fprintf(stderr, "translated vertex fetch %u: word0=%08X word1=%08X stride=%u endian=%u\n",
                             binding.fetch, word0, word1, binding.stride_words, word1 & 3u);
            }
            for (uint32_t vertex = 0; vertex < 3 && uint64_t(vertex + 1) * 6 <= packet.vertices.size() / 4; ++vertex) {
                const uint32_t* words = reinterpret_cast<const uint32_t*>(packet.vertices.data()) + vertex * 6;
                std::fprintf(stderr, "translated vertex %u: %08X %08X %08X %08X %08X %08X\n", vertex,
                             words[0], words[1], words[2], words[3], words[4], words[5]);
            }
            for (size_t index = 0; index < 6 && index < packet.indices_size(); ++index)
                std::fprintf(stderr, "translated index %zu = %u\n", index, packet.indices_data()[index]);
        }
    }
    if (translated_adapt_validates_setting()) try {
        validate_packet(packet);
    } catch (const Error& error) {
        throw Error(error.code, (std::string(error.what()) + ": " + state_words(c)).c_str());
    }
    if (lean_packed_blocks_setting()) {
        const size_t system_bytes = packet.system_constants.size() * 4, vertex_bytes = packet.vertex_constants.size() * 16,
                     pixel_bytes = packet.pixel_constants.size() * 16, fetch_bytes = packet.fetch_size() * 4;
        const auto layout = lean_block_layout(system_bytes, vertex_bytes, pixel_bytes, fetch_bytes);
        packet.lean_blocks.assign(layout.total, 0);
        packet.lean_block_offsets = layout.offsets;
        std::memcpy(packet.lean_blocks.data() + layout.offsets[0], packet.system_constants.data(), system_bytes);
        std::memcpy(packet.lean_blocks.data() + layout.offsets[1], packet.vertex_constants.data(), vertex_bytes);
        std::memcpy(packet.lean_blocks.data() + layout.offsets[2], packet.pixel_constants.data(), pixel_bytes);
        if (packet.shader_controls)
            std::memcpy(packet.lean_blocks.data() + layout.offsets[3], packet.shader_controls->data(), sizeof(*packet.shader_controls));
        std::memcpy(packet.lean_blocks.data() + layout.offsets[4], packet.fetch_data(), fetch_bytes);
    }
    return packet;
}
bool& lean_packed_blocks_setting() {
    static bool packed = false;
    return packed;
}
bool& packet_vector_recycle_setting() {
    static bool recycle = false;
    return recycle;
}
uint32_t& deferred_guest_memory_setting() {
    static uint32_t mode = 0;
    return mode;
}
namespace {
std::mutex& packet_vector_mutex() {static auto* mutex = new std::mutex();return *mutex;}
std::vector<PacketVectors>& packet_vector_pool() {static auto* pool = new std::vector<PacketVectors>();return *pool;}   // never destroyed
constexpr size_t kPacketVectorPool = 8192, kPacketVectorBatch = 64;
thread_local PacketVectors t_adapter_vectors;
PacketVectors& adapter_vectors() {return t_adapter_vectors;}
}  // namespace
PacketVectors take_packet_vectors() {
    // A thread takes a batch under one lock and hands them out one a draw.
    thread_local std::vector<PacketVectors> local;
    if (local.empty()) {
        std::lock_guard lock(packet_vector_mutex());
        auto& pool = packet_vector_pool();
        const size_t n = std::min(pool.size(), kPacketVectorBatch);
        for (size_t i = 0; i < n; ++i) {
            local.push_back(std::move(pool.back()));
            pool.pop_back();
        }
    }
    if (local.empty()) return {};
    PacketVectors vectors = std::move(local.back());
    local.pop_back();
    return vectors;
}
void recycle_packet_vectors(std::vector<DrawPacket>& packets) {
    std::vector<DrawPacket*> each;
    each.reserve(packets.size());
    for (auto& packet : packets) each.push_back(&packet);
    recycle_packet_vectors(each);
}
// The records' packets (native_convert_by_reference keeps them in the records or the slab): harvested by the recycler before it destroys them.
void recycle_packet_vectors(const std::vector<DrawPacket*>& packets) {
    std::vector<PacketVectors> harvested;
    harvested.reserve(packets.size());
    // A buffer past this is dropped, not kept: the pool holds the common sizes, not a rare draw's large guest memory.
    constexpr size_t kLargest = 256u << 10;
    const auto keep = [](auto& from, auto& into) {
        if (from.capacity() * sizeof(from[0]) > kLargest) return;
        from.clear();
        into.swap(from);
    };
    for (DrawPacket* p : packets) {
        if (!p) continue;
        DrawPacket& packet = *p;
        if (packet.abi != DrawPacket::Abi::scene_translated_v1) continue;
        PacketVectors v;
        keep(packet.vertices, v.vertices);keep(packet.indices, v.indices);
        keep(packet.vertex_constants, v.vertex_constants);keep(packet.pixel_constants, v.pixel_constants);
        keep(packet.textures, v.textures);keep(packet.texture_bindings, v.texture_bindings);
        keep(packet.fetch_constants, v.fetch_constants);keep(packet.system_constants, v.system_constants);
        harvested.push_back(std::move(v));
    }
    std::lock_guard lock(packet_vector_mutex());
    auto& pool = packet_vector_pool();
    for (auto& v : harvested)
        if (pool.size() < kPacketVectorPool) pool.push_back(std::move(v));
}
void stash_adapter_vectors(PacketVectors&& vectors) {t_adapter_vectors = std::move(vectors);}
bool& translated_adapt_validates_setting() {
    static bool validates = true;
    return validates;
}
LeanBlockLayout lean_block_layout(size_t system_bytes, size_t vertex_bytes, size_t pixel_bytes, size_t fetch_bytes) {
    const auto up = [](size_t bytes) { return uint32_t((bytes + 255) & ~size_t(255)); };
    LeanBlockLayout layout;
    layout.offsets[0] = 0;
    layout.offsets[1] = layout.offsets[0] + up(system_bytes);
    layout.offsets[2] = layout.offsets[1] + up(vertex_bytes);
    layout.offsets[3] = layout.offsets[2] + up(pixel_bytes);
    layout.offsets[4] = layout.offsets[3] + up(160);   // the bool/loop block: 40 words
    layout.total = layout.offsets[4] + up(fetch_bytes);
    return layout;
}
}
