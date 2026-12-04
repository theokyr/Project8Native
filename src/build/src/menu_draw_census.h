// Which draw entry point paints the title's menu: the census step of slice 3, measured rather than assumed.
//
// Every draw the title issues passes one of three entry points: DrawIndexedPrimitive (sub_823B4710), DrawPrimitive (sub_823B4308)
// and DrawPrimitiveUP (sub_823B42A8). Each call is counted under its shape: the entry point, primitive type, the count argument,
// the stage-0 texture it sampled (object, and the format and size the title's own describe routine reports for it), and the vertex
// and pixel shader objects set at the call. Header-only and mutex-guarded; at most `kMaxRows` distinct shapes.
// NoteDraw, the per-hook entry, is defined beside the replacement hooks, where the guest describe call is made.
#ifndef THPS_MENU_DRAW_CENSUS_H_
#define THPS_MENU_DRAW_CENSUS_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

struct PPCContext;

namespace thps::menu_census {

enum Kind : std::uint8_t { kIndexed = 0, kNonIndexed = 1, kUserPointer = 2 };

struct Row {
  std::uint8_t kind = 0;
  std::uint32_t primitive = 0;
  // The count argument as the entry point passes it: the index count (indexed), the primitive count (non-indexed) and the
  // second argument (user pointer, r5).
  std::uint32_t count = 0;
  std::uint32_t base = 0;            // base vertex (indexed), start vertex (non-indexed), 0 (user pointer)
  std::uint32_t texture = 0;         // the stage-0 texture object at the call
  std::uint32_t texture_format = 0;  // word 0 of the title's describe result
  std::uint32_t texture_width = 0;   // word 6
  std::uint32_t texture_height = 0;  // word 7
  std::uint32_t vertex_shader = 0;   // the vertex shader object set at the call
  std::uint32_t pixel_shader = 0;    // the pixel shader object set at the call
  std::uint64_t calls = 0;
};

inline constexpr std::size_t kMaxRows = 512;

inline std::mutex& Mutex() {
  static std::mutex mutex;
  return mutex;
}

inline std::vector<Row>& Rows() {
  static std::vector<Row> rows;
  return rows;
}

inline bool SameShape(const Row& a, const Row& b) {
  return a.kind == b.kind && a.primitive == b.primitive && a.count == b.count && a.base == b.base &&
         a.texture == b.texture && a.vertex_shader == b.vertex_shader && a.pixel_shader == b.pixel_shader;
}

inline void Note(const Row& shape) {
  std::lock_guard guard(Mutex());
  auto& rows = Rows();
  for (auto& row : rows) {
    if (SameShape(row, shape)) {
      ++row.calls;
      return;
    }
  }
  if (rows.size() < kMaxRows) {
    Row row = shape;
    row.calls = 1;
    rows.push_back(row);
  }
}

// The `top` most-called shapes, most-called first.
inline std::vector<Row> Snapshot(std::size_t top) {
  std::vector<Row> copy;
  {
    std::lock_guard guard(Mutex());
    copy = Rows();
  }
  std::stable_sort(copy.begin(), copy.end(), [](const Row& a, const Row& b) { return a.calls > b.calls; });
  if (copy.size() > top) copy.resize(top);
  return copy;
}

// Forgets every shape: the next report counts from here.
inline void Clear() {
  std::lock_guard guard(Mutex());
  Rows().clear();
}

// Records one draw. Defined in title_replacement_hooks.cpp.
void NoteDraw(std::uint8_t kind, PPCContext& ctx, std::uint8_t* base, std::uint32_t primitive, std::uint32_t count,
              std::uint32_t base_vertex);

}  // namespace thps::menu_census

#endif  // THPS_MENU_DRAW_CENSUS_H_
