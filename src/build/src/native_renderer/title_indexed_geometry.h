#pragma once
#include "title_ui_geometry.h"
#include <optional>

namespace thps::native_renderer {
struct TitleIndexRange {
    uint32_t address=0,byte_size=0,first_index=0,index_count=0;
    uint32_t element_bytes=0,endian=0,primitive=0;
    std::optional<uint32_t> restart_index;
};
struct TitleVertexRange {
    uint32_t address=0,byte_size=0,stride=0,endian=0;
};
struct OwnedVertexStream {
    uint32_t stride=0;
    std::vector<uint8_t> bytes;
};
struct IndexedGeometry {
    std::vector<uint32_t> indices;
    std::vector<OwnedVertexStream> streams;
};
// Decode a selected range from storage whose beginning is aligned to the
// requested endian group. This is literal byte swapping, not Xenos admission.
std::vector<uint32_t> decode_title_index_values(std::span<const uint8_t> source,
    uint32_t byte_offset,uint32_t index_count,uint32_t element_bytes,uint32_t endian);

// Synchronous physical-memory copy for selected title streams. Index endian
// modes are 0=none, 1=8-in-16, 2=8-in-32, 3=16-in-32. Stream words are converted
// to the same little-endian convention without interpreting vertex attributes.
// Preserve source vertex IDs by copying the referenced prefix, never rebasing.
// The caller must qualify shader/layout, base-vertex/clamp and publication order.
// This function does not infer those semantics or retain guest pointers.
IndexedGeometry copy_title_indexed_geometry(const TitleIndexRange&,
    std::span<const TitleVertexRange>,ReadUiBytes physical_read,void* context);
}
