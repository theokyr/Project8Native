#pragma once
// Pair-level ABI inspection and remapping for the offline Xenos microcode
// translator.
//
// The SDK translator emits a module against the emulated GPU plugin's
// descriptor ABI: two immutable sets (shared memory + EDRAM, guest constants),
// one set per stage for textures, guest constants in std140 uniform blocks, the
// guest vertex fetch constants in the same uniform block as the texture fetch
// constants, and guest vertex data read through a shared-memory storage buffer.
//
// The native renderer owns a single descriptor set whose image/sampler
// bindings are `fetch * 2` / `fetch * 2 + 1`. This pair of helpers reads what a
// translated module actually declares, and rewrites the descriptor decorations
// into that single-set layout so a packet can satisfy the module with the data
// it already captures (guest constant banks, guest fetch words, guest vertex
// streams, the draw's textures). No SPIR-V body changes: only OpDecorate
// DescriptorSet/Binding operands on descriptor variables.
#include <cstdint>
#include <string>
#include <vector>

namespace thp8::translator_abi {

// The single-set bindings the native packet form provides. 40 and up are
// uniform/storage buffers; 0..31 are the image/sampler pairs a texture fetch
// constant occupies, in the renderer's existing convention.
inline constexpr uint32_t kBindingSystemConstants = 40;
inline constexpr uint32_t kBindingFloatConstantsVertex = 41;
inline constexpr uint32_t kBindingFloatConstantsPixel = 42;
inline constexpr uint32_t kBindingBoolLoopConstants = 43;
// The vertex stage reads the guest *vertex* fetch constant block (96 entries of
// 2 dwords) through this block; the pixel stage reads the guest *texture* fetch
// constant block (32 entries of 6 dwords). One binding cannot hold both, which
// is why the translated ABI gives each stage its own.
inline constexpr uint32_t kBindingFetchConstantsVertex = 44;
inline constexpr uint32_t kBindingFetchConstantsPixel = 45;
// The guest vertex streams, rebased so that guest address `base + offset` is
// buffer offset `offset` (see the manifest's `guest_stream`).
inline constexpr uint32_t kBindingGuestVertexMemory = 46;

struct DescriptorVar {
    uint32_t id = 0;
    uint32_t set = 0;
    uint32_t binding = 0;
    uint32_t storage_class = 0;
    std::string name;
    // "image", "sampler", "uniform_block", "storage_buffer", "other".
    std::string kind;
};

struct ModuleInfo {
    std::vector<uint32_t> input_locations;
    std::vector<uint32_t> output_locations;
    std::vector<DescriptorVar> descriptors;
    bool has_vertex_index = false;
    bool has_frag_coord = false;
    bool has_front_facing = false;
    bool writes_position = false;
    bool writes_depth = false;
    // Set when the module reads or writes guest memory (the shared-memory
    // storage buffer), which the packet satisfies with the rebased streams.
    bool uses_shared_memory = false;
};

ModuleInfo Inspect(const std::vector<uint32_t>& spirv);

struct TextureBinding {
    uint32_t fetch_constant = 0;
    uint32_t dimension = 0;
    uint32_t is_signed = 0;
};
struct SamplerBinding {
    uint32_t fetch_constant = 0;
    uint32_t mag_filter = 0;
    uint32_t min_filter = 0;
    uint32_t mip_filter = 0;
    uint32_t aniso_filter = 0;
};

struct RemapResult {
    bool ok = false;
    std::string error;
    // Post-remap descriptor variables, in the manifest's order.
    std::vector<DescriptorVar> descriptors;
    // Bindings the packet must provide per texture slot.
    std::vector<uint32_t> texture_bindings;
};

// Rewrites the descriptor decorations of one stage's module. `textures` and
// `samplers` are that stage's ordered lists after translation (the binding
// index is the position). `vertex` selects which constant-buffer bindings the
// stage's uniforms get.
RemapResult RemapStage(std::vector<uint32_t>& spirv, bool vertex,
                       const std::vector<TextureBinding>& textures,
                       const std::vector<SamplerBinding>& samplers);

}  // namespace thp8::translator_abi
