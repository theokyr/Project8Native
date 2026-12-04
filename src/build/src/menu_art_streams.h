// The title's stream-zero and index bindings, recorded where the title binds them (SetStreamSource `sub_823B8E50` and SetIndices
// `sub_823B9000`, in guest_d3d_census_hooks.h), so the menu-art probe reads the geometry the title actually drew from. The index
// base is the census's own arithmetic (`native_draw_queue::NoteIndexBuffer`); the vertex buffer object is read at draw time with the
// census's vertex-buffer arithmetic. Header-only and atomic, so the binding hooks and the draw hook need no shared translation unit.
#ifndef THPS_MENU_ART_STREAMS_H_
#define THPS_MENU_ART_STREAMS_H_

#include <atomic>
#include <cstdint>

namespace thps::menu_art {

struct Binding {
  std::atomic<std::uint32_t> vertex_buffer{0};   // the vertex buffer object bound to stream 0 (SetStreamSource r5)
  std::atomic<std::uint32_t> offset{0};          // its byte offset (r6)
  std::atomic<std::uint32_t> stride{0};          // its stride (r7)
  std::atomic<std::uint32_t> index_base{0};      // the bound index data's guest address (census arithmetic)
  std::atomic<std::uint32_t> index_element{0};   // 2 or 4 bytes
  std::atomic<std::uint32_t> index_object{0};    // the index buffer object (SetIndices r4), for measurement
};

inline Binding& State() {
  static Binding binding;
  return binding;
}

// Called from the SetStreamSource hook. Only stream zero is the title's geometry stream for these draws.
inline void NoteStream(std::uint32_t stream, std::uint32_t vertex_buffer, std::uint32_t offset, std::uint32_t stride) {
  if (stream != 0u) return;
  State().vertex_buffer.store(vertex_buffer, std::memory_order_relaxed);
  State().offset.store(offset, std::memory_order_relaxed);
  State().stride.store(stride, std::memory_order_relaxed);
}

// Called from the SetIndices hook, with the census's own index base and element size.
inline void NoteIndices(std::uint32_t index_base, std::uint32_t index_element, std::uint32_t index_object) {
  State().index_base.store(index_base, std::memory_order_relaxed);
  State().index_element.store(index_element, std::memory_order_relaxed);
  State().index_object.store(index_object, std::memory_order_relaxed);
}

}  // namespace thps::menu_art

#endif  // THPS_MENU_ART_STREAMS_H_
