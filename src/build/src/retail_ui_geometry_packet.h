#pragma once

#include "retail_ui_draw_capture.h"
#include "retail_ui_cpu_clip.h"

#include <algorithm>
#include <cmath>

namespace thps8::retail_ui {

struct GeometryEnvelope {
  uint32_t element = 0, id = 0, parent = 0;
  PrimitiveRole role = PrimitiveRole::Sprite;
  size_t quads = 0;
  float min_x = 0, min_y = 0, max_x = 0, max_y = 0;
};
struct GeometryClippedShape {
  size_t envelope = 0;
  CpuClippedPolygon polygon;
};

// Numeric CPU-submit observations only: no guest references, raster clipping, hit
// bounds, rendered visibility, complete UI coverage, or presentation proof.
// Complete describes capture validity; ownership_status separately describes
// attribution coverage. Independent scissor observations never clip envelopes.
class GeometryPacket {
 public:
  static constexpr size_t kMaxDraws = 256;
  static constexpr size_t kMaxEntries = 128;
  static constexpr size_t kMaxClippedShapes = 512;
  Status status = Status::Complete, ownership_status = Status::Complete;
  size_t draws = 0, quads = 0, matched = 0, unmatched = 0;
  size_t scissor_incomplete = 0, count = 0;
  std::array<GeometryEnvelope, kMaxEntries> entries{};
  // Independent source-space diagnostic: never a raster/input region.
  Status clip_status = Status::Complete;
  size_t shape_count = 0, nonempty_shapes = 0;
  std::array<GeometryClippedShape, kMaxClippedShapes> shapes{};

  void InvalidateClips(Status reason) noexcept {
    if (clip_status != Status::Complete) return;
    clip_status = reason == Status::Complete ? Status::Malformed : reason;
    shapes = {}; shape_count = nonempty_shapes = 0;
  }

  // Fatal failures erase usable envelopes. Counters retain only the accepted
  // prefix (draws also counts the rejected attempt), never an entire-packet
  // coverage claim. A failed packet cannot become complete again.
  void Invalidate(Status reason) noexcept {
    if (status != Status::Complete) return;
    status = reason == Status::Complete ? Status::Malformed : reason;
    ownership_status = Status::Unavailable;
    entries = {};
    count = 0;
    InvalidateClips(Status::Unavailable);
  }

  void Add(const DrawCapture& draw,
           const std::array<PrimitiveMatch, 64>& owners) noexcept {
    if (status != Status::Complete) return;
    if (draws == kMaxDraws) { Invalidate(Status::Overflow); return; }
    ++draws;
    if (draw.status != Status::Complete) { Invalidate(draw.status); return; }
    const size_t n = draw.captured_vertices;
    if (!n || n > draw.vertices.size() || n % 4 ||
        n != draw.request.vertex_count || draw.kind == DrawKind::Unknown ||
        (draw.kind != DrawKind::TextBatch && draw.kind != DrawKind::Sprite &&
         draw.kind != DrawKind::AuxiliaryQuad && draw.kind != DrawKind::TexturedRect) ||
        (draw.kind != DrawKind::TextBatch && n != 4)) {
      Invalidate(Status::Malformed);
      return;
    }
    // Work on a bounded value copy, so even the last quad failing cannot leave
    // a partially admitted draw's ownership or envelopes behind.
    auto next = *this;
    if (draw.scissor_status != Status::Complete) ++next.scissor_incomplete;
    for (size_t i = 0; i < n / 4; ++i) {
      GeometryEnvelope bounds;
      bounds.min_x = bounds.max_x = draw.vertices[4 * i].x;
      bounds.min_y = bounds.max_y = draw.vertices[4 * i].y;
      for (size_t j = 0; j < 4; ++j) {
        const auto& v = draw.vertices[4 * i + j];
        if (!std::isfinite(v.x) || !std::isfinite(v.y) ||
            !std::isfinite(v.z) || !std::isfinite(v.w)) {
          Invalidate(Status::NonFinite);
          return;
        }
        bounds.min_x = std::min(bounds.min_x, v.x);
        bounds.min_y = std::min(bounds.min_y, v.y);
        bounds.max_x = std::max(bounds.max_x, v.x);
        bounds.max_y = std::max(bounds.max_y, v.y);
      }
      ++next.quads;
      const auto& owner = owners[i];
      // This recovered auxiliary draw has no proven tree membership bridge.
      if (owner.status != Status::Complete || draw.kind == DrawKind::AuxiliaryQuad ||
          draw.kind == DrawKind::TexturedRect) {
        ++next.unmatched;
        next.ownership_status = Status::Partial;
        continue;
      }
      const auto& member = owner.member;
      if (!member.element ||
          (member.role != PrimitiveRole::Sprite &&
           member.role != PrimitiveRole::TextPrimary &&
           member.role != PrimitiveRole::TextShadow) ||
          ((draw.kind == DrawKind::Sprite) !=
           (member.role == PrimitiveRole::Sprite))) {
        Invalidate(Status::Malformed);
        return;
      }
      size_t target = next.count;
      for (size_t j = 0; j < next.count; ++j) {
        const auto& entry = next.entries[j];
        if ((entry.id == member.id &&
             (entry.element != member.element || entry.parent != member.parent)) ||
            (entry.element == member.element && entry.id != member.id)) {
          Invalidate(Status::Malformed);
          return;
        }
        if (entry.id == member.id && entry.role == member.role) target = j;
      }
      if (target == next.count) {
        if (next.count == kMaxEntries) { Invalidate(Status::Overflow); return; }
        bounds.element = member.element;
        bounds.id = member.id;
        bounds.parent = member.parent;
        bounds.role = member.role;
        bounds.quads = 1;
        next.entries[next.count++] = bounds;
      } else {
        auto& entry = next.entries[target];
        entry.min_x = std::min(entry.min_x, bounds.min_x);
        entry.min_y = std::min(entry.min_y, bounds.min_y);
        entry.max_x = std::max(entry.max_x, bounds.max_x);
        entry.max_y = std::max(entry.max_y, bounds.max_y);
        ++entry.quads;
      }
      ++next.matched;
      if (next.clip_status == Status::Complete) {
        const auto clip = DecodeCachedCpuClip(draw);
        if (clip.status != Status::Complete) next.InvalidateClips(clip.status);
        else if (next.shape_count == kMaxClippedShapes) next.InvalidateClips(Status::Overflow);
        else {
          std::array<CpuPoint, 4> outline{};
          for (size_t j = 0; j < 4; ++j)
            outline[j] = {draw.vertices[4 * i + j].x, draw.vertices[4 * i + j].y};
          auto polygon = ClipCpuQuad(outline, clip.rect);
          if (polygon.status != Status::Complete) next.InvalidateClips(polygon.status);
          else {
            next.nonempty_shapes += polygon.count != 0;
            next.shapes[next.shape_count++] = {target, polygon};
          }
        }
      }
    }
    *this = next;
  }
};

}  // namespace thps8::retail_ui
