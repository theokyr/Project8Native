#pragma once
#include "title_shader_constants.h"

namespace thps::native_renderer {
struct TitleIndexedConstants {
    TitleShaderConstants constants;
    uint32_t vertex_shader=0,pixel_shader=0;
    // Variant describes this shader update only; an unchanged binding is not
    // re-established by inspecting the current shader object.
    std::optional<uint32_t> vertex_variant;
    bool vertex_defaults=false,pixel_defaults=false,incompatible=false;
};
// Own the ALU state that indexed entry 823B4710 will emit, before calling it.
// This projects dirty CPU ALU/control banks and 823C28D8's common shader defaults.
// It neither qualifies patched shader code/null-PS execution nor owns raster,
// geometry, command order or GPU frame identity.
// `previous` is taken by value: a caller done with its copy moves it in, and the result is built on it without another copy.
TitleIndexedConstants prepare_title_indexed_constants(uint32_t device,
    TitleShaderConstants previous,ReadUiBytes virtual_read,
    ReadUiBytes physical_read,void* context,uint32_t pixel_fallback=0);
// Only the draw's shader objects (with the same pixel fallback): no constants are loaded, so `constants` stays empty and the default flags clear.
TitleIndexedConstants prepare_title_indexed_shaders(uint32_t device,ReadUiBytes virtual_read,void* context,uint32_t pixel_fallback=0);
// The same into `out` in place (its constants untouched): building and moving a whole TitleIndexedConstants a draw was a zero fill and a move of
// its constant set for two words (~0.5 cpu-s of the Deck's render thread, dk304-cpu).
void set_title_indexed_shaders(TitleIndexedConstants& out,uint32_t device,ReadUiBytes virtual_read,void* context,uint32_t pixel_fallback=0);
}
