#pragma once
#include "draw_packet.h"
#include <cstddef>
#include <span>
namespace thps::native_renderer {
struct UiGeometry {
    uint32_t stride=0;
    std::vector<uint8_t> vertices;
    std::vector<uint32_t> indices;
};
// Complete big-endian title vertices, including packed color and all UV words.
// Quad expansion preserves the source corner order. No guest pointer survives.
enum class UiByteOrder { big_endian, little_endian };
UiGeometry decode_ui_quads(std::span<const uint8_t> bytes, uint32_t stride, UiByteOrder order=UiByteOrder::big_endian);
struct UiSubmitRequest {
    uint32_t caller_lr=0, topology=0, vertex_count=0, vertices=0, stride=0;
};
using ReadUiBytes = bool (*)(void*,uint32_t,void*,size_t);
// Entry boundary of title submit 0x823B42A8, before allocation/reentry. Caller
// owns serialization of scratch and state while this synchronous copy runs.
// This only owns geometry; it never invents shader, texture or effective state.
UiGeometry copy_title_ui_geometry(const UiSubmitRequest&,ReadUiBytes,void*);
void bind_ui_geometry(DrawPacket&,UiGeometry&&);
}
