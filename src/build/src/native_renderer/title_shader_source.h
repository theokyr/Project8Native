#pragma once
#include "title_ui_geometry.h"
#include <map>

namespace thps::native_renderer {
// Owner 823C28D8 selects a vertex variant through the object-relative table
// at +896/+904. Each entry leads to a source offset and byte count, not a
// fixed-size prefix. The caller must recover the selected variant and any
// later declaration patching; copying this source alone does not qualify a draw.
std::vector<uint32_t> copy_title_vertex_shader_variant(uint32_t object,uint32_t variant,
    uint32_t expected_words,ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context);
uint32_t title_vertex_shader_variant_words(uint32_t object,uint32_t variant,
    ReadUiBytes virtual_read,void* context);
std::vector<uint32_t> copy_title_pixel_shader_source(uint32_t object,uint32_t expected_words,
    ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context);
// Where the copies above read the program from: its physical address, after the same metadata checks (they throw the same errors), so a
// caller that memoizes programs can compare the guest's bytes in place instead of copying them. The size is expected_words*4.
uint32_t title_shader_source_physical(uint32_t object,bool pixel,uint32_t variant,uint32_t expected_words,
    ReadUiBytes virtual_read,void* context);
// Copy the actual CPU patch destination after 823C1C98 returns. It may be an
// inline command copy rather than the shader object's original allocation.
std::vector<uint32_t> copy_title_vertex_shader_output(uint32_t object,uint32_t variant,
    uint32_t expected_words,uint32_t destination,ReadUiBytes virtual_read,void* context);

// 823C1C98 patches declaration-specific command copies while the shader-object
// source remains unchanged. Retain the bounded set of producer-owned outputs;
// a later indexed draw may select one only by exact equality with the command
// processor oracle, then rerun the complete CPU preparation path.
class TitleFinalizedVertexShaderLibrary {
    struct Entry {std::vector<uint32_t> baseline;std::vector<std::vector<uint32_t>> finalized;};
    std::map<std::pair<uint32_t,uint32_t>,Entry> entries;
public:
    static constexpr size_t capacity=4096;
    void update(uint32_t object,uint32_t variant,
        std::span<const uint32_t> before,std::span<const uint32_t> after);
    std::optional<std::vector<uint32_t>> select(uint32_t object,uint32_t variant,
        std::span<const uint32_t> exact) const;
    // CPU preparation may use a producer-owned output only when this object
    // and baseline have exactly one recorded finalized variant.
    std::optional<std::vector<uint32_t>> unique_finalized(uint32_t object,uint32_t variant,
        std::span<const uint32_t> baseline) const;
    size_t size() const noexcept {return entries.size();}
};
}
