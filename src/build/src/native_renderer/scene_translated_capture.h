#pragma once
#include "draw_packet.h"
#include "title_scene_indices.h"
#include "title_scene_positions.h"
#include "title_scene_attributes.h"
#include "title_scene_shaders.h"

namespace thps::native_renderer {
// A pair whose two stages are the offline translation of the guest's own
// microcode. The capture is the guest's data, not a decoded layout:
//
//   - the float registers each stage reads, packed in the order the translated stage indexes them
//     (the pair ABI's float_registers_vertex/pixel), as the guest wrote them;
//   - the guest fetch-constant block, with the vertex-fetch addresses rebased
//     into `guest_memory` (see below);
//   - the guest vertex memory the program addresses: the union of the ranges
//     its vertex fetch constants name, so guest address `base + offset` is
//     buffer offset `offset`;
//   - the program's own texture slots, in the order the translated pixel stage
//     declares them, each at the manifest's binding.
//
// No CPU position and no CPU attribute stream: the translated vertex program
// computes the clip position itself, so there is nothing to clip against and no
// NDC tail to apply.
struct SceneTranslatedCapture {
    std::shared_ptr<const TitleSceneIndices> native_indices;
    std::shared_ptr<const TitleScenePositions> native_positions;
    std::shared_ptr<const TitleSceneAttributes> native_attributes;
    std::shared_ptr<const TranslatedPairAbi> abi;
    uint64_t frame = 0, order = 0, vertex_shader_hash = 0, pixel_shader_hash = 0;
    // Packed: entry i is the register the ABI's i-th (packed, register) pair names. Filling the two 256-register banks and packing them
    // here was a 4 KB zero fill and copy each, and a vector grown a register at a time, every draw (~15% of the stream workers, dk286-cpu).
    std::vector<std::array<uint32_t, 4>> vertex_constants, pixel_constants;
    std::array<uint32_t, 40> bool_loop{};
    // The draw's index bytes, a view of the inputs' copy (the capture lives inside the conversion of those inputs). No position stream: the
    // program fetches the position itself.
    std::span<const uint8_t> indices;
    std::vector<uint8_t> guest_memory;
    // When every placed stream is a shared snapshot: those snapshots (kept alive with the packet) and an identity for the composite
    // `guest_memory` built from them, so the presenter can keep one GPU copy of it across draws and frames. 0: no identity.
    std::array<std::shared_ptr<const void>, 2> guest_memory_sources;
    uint64_t guest_memory_identity = 0;
    // native_deferred_guest_memory: with an identity, the composite's size when it was not built (`guest_memory` empty) and where each
    // source goes in it (DrawPacket::deferred_vertices). 0: built.
    uint32_t guest_memory_deferred = 0;
    std::array<DrawPacket::VerticesPart, 2> guest_memory_parts{};
    uint32_t guest_base = 0;
    // The vertex count the captured streams can hold, which is what the index
    // sequence is checked against. Named distinctly from a vertex *byte* range
    // so the shared packet preamble does not mistake it for one.
    uint32_t stream_vertices = 0;
    std::array<uint32_t, 192> fetch_words{};
    std::vector<TexturePacket> assets;
    std::vector<uint32_t> texture_bindings;
    std::array<float, 6> viewport{};
    std::array<float, 3> ndc_scale{1.f, -1.f, 1.f}, ndc_offset{};
    std::array<int32_t, 4> scissor{};
    uint32_t primitive = 0, index_element_size = 0, index_offset = 0, base_vertex = 0;
    uint32_t color_mask = 0, depth_control = 0, color_control = 0, mode_control = 0;
    uint32_t blend_control = 0, alpha_reference_bits = 0, vte_control = 0, raster_control = 0;
    uint32_t stencil_reference = 0;   // RB_STENCILREFMASK: reference bits 0-7, read mask 8-15, write mask 16-23
    uint32_t samples = 2;
};
DrawPacket adapt_scene_translated_capture(SceneTranslatedCapture&&, ShaderArtifact vertex, ShaderArtifact pixel);
// native_lean_packed_blocks: the adapter also packs the packet's five guest blocks (DrawPacket::lean_blocks).
bool& lean_packed_blocks_setting();
// native_packet_vector_recycle: a translated packet's eight vectors, emptied with their capacity kept. The discard thread harvests them from
// finished scenes (recycle_packet_vectors) and the converters start each capture and packet with a set (take_packet_vectors), so a draw no
// longer allocates eight vectors on a converter and frees them on another thread. Only an empty vector takes a spare's buffer (seed_vector).
struct PacketVectors {
    std::vector<uint8_t> vertices;
    std::vector<uint32_t> indices;
    std::vector<std::array<uint32_t, 4>> vertex_constants, pixel_constants;
    std::vector<TexturePacket> textures;
    std::vector<uint32_t> texture_bindings, fetch_constants, system_constants;
};
bool& packet_vector_recycle_setting();
// native_deferred_guest_memory: 0 the composite is always built; 1 not built when it has an identity (the presenter writes it on a resident
// miss); 2 as 1, and also built and compared with what the parts write (counted, the first differences logged).
uint32_t& deferred_guest_memory_setting();
PacketVectors take_packet_vectors();
void recycle_packet_vectors(std::vector<DrawPacket>& packets);
void recycle_packet_vectors(const std::vector<DrawPacket*>& packets);
// The set the capture did not use, for the adapter on the same thread (its indices, fetch and system blocks).
void stash_adapter_vectors(PacketVectors&& vectors);
template <class T> void seed_vector(std::vector<T>& into, std::vector<T>& spare) {
    if (into.empty() && into.capacity() < spare.capacity()) into.swap(spare);
}
// Whether the adapter validates the packet it builds (default true). The stream converter turns it off: RenderSession::admits validates every
// packet it converts again right after (validate_packet twice a packet was ~4 cpu-s of the Deck's stream workers, dk304-cpu).
bool& translated_adapt_validates_setting();
// The packed buffer's layout for these block sizes (bytes): each block's offset, and the total, at 256-byte boundaries.
struct LeanBlockLayout {std::array<uint32_t,5> offsets{};uint32_t total=0;};
LeanBlockLayout lean_block_layout(size_t system_bytes,size_t vertex_bytes,size_t pixel_bytes,size_t fetch_bytes);
}
