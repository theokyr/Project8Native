#pragma once

#include "retail_ui_draw_capture.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace thps8::retail_ui {

struct CpuPoint { double x = 0, y = 0; };
struct CpuClipRect { double left = 0, top = 0, right = 0, bottom = 0; };
inline bool CpuCoordinateDomain(double v) noexcept {
  return std::isfinite(v) && std::abs(v) <= std::numeric_limits<float>::max() &&
         (v == 0 || std::abs(v) >= std::numeric_limits<float>::denorm_min());
}
// Sign of the coordinate-form determinant. Accumulate each product's rounded
// value and FMA residual with error-free sums; endpoint subtraction must not
// erase a one-unit turn next to a 2^60 coordinate. Float-range inputs keep
// these products away from double overflow/underflow.
inline int CpuOrientation(CpuPoint a, CpuPoint b, CpuPoint c) noexcept {
  std::array<double, 16> expansion{};
  size_t count = 0;
  const auto add = [&](double term) {
    std::array<double, 16> next{};
    size_t used = 0;
    double sum = term;
    for (size_t i = 0; i < count; ++i) {
      const double combined = sum + expansion[i];
      const double recovered = combined - sum;
      const double error = (sum - (combined - recovered)) + (expansion[i] - recovered);
      if (error != 0) next[used++] = error;
      sum = combined;
    }
    if (sum != 0) next[used++] = sum;
    expansion = next; count = used;
  };
  const auto product = [&](double x, double y, double sign) {
    const double rounded = x * y;
    add(sign * std::fma(x, y, -rounded)); add(sign * rounded);
  };
  product(a.x, b.y, 1); product(a.y, b.x, -1);
  product(b.x, c.y, 1); product(b.y, c.x, -1);
  product(c.x, a.y, 1); product(c.y, a.x, -1);
  return !count ? 0 : expansion[count - 1] > 0 ? 1 : -1;
}
struct CachedCpuClip { Status status = Status::Unavailable; CpuClipRect rect; };

// Signed 15-bit cached retail rectangle, NOT the emitted 14-bit GPU scissor.
// Bits15/31 are preserved flags with no interpreted meaning here. Disabled
// requested scissor does not disable this cached-rectangle observation.
inline CachedCpuClip DecodeCachedCpuClip(const DrawCapture& draw) noexcept {
  CachedCpuClip result;
  result.status = draw.scissor_status;
  if (result.status != Status::Complete) return result;
  const auto signed15 = [](uint32_t value) {
    const int32_t v = static_cast<int32_t>(value & 0x7fff);
    return v >= 0x4000 ? v - 0x8000 : v;
  };
  result.rect = {double(signed15(draw.packed_scissor_tl)),
                 double(signed15(draw.packed_scissor_tl >> 16)),
                 double(signed15(draw.packed_scissor_br)),
                 double(signed15(draw.packed_scissor_br >> 16))};
  if (result.rect.right < result.rect.left || result.rect.bottom < result.rect.top)
    result.status = Status::NegativeDimension;
  return result;
}
struct CpuClippedPolygon {
  Status status = Status::Unavailable;
  CpuClipRect clip;
  std::array<CpuPoint, 8> points{};
  size_t count = 0;

  // Analytic CPU polygon containment, not pixel coverage or input eligibility.
  // Rectangle ownership is half-open; other polygon edges are inclusive.
  bool Contains(CpuPoint p) const noexcept {
    if (status != Status::Complete || count < 3 || count > points.size() ||
        !CpuCoordinateDomain(p.x) || !CpuCoordinateDomain(p.y) ||
        p.x < clip.left || p.x >= clip.right || p.y < clip.top || p.y >= clip.bottom) return false;
    constexpr double limit = std::numeric_limits<float>::max();
    for (const auto& point : points) {
      if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
          std::abs(point.x) > limit || std::abs(point.y) > limit) return false;
    }
    bool positive = false, negative = false;
    for (size_t i = 0; i < count; ++i) {
      const auto a = points[i], b = points[(i + 1) % count];
      const int cross = CpuOrientation(a, b, p);
      positive |= cross > 0; negative |= cross < 0;
    }
    return !(positive && negative);
  }
};

// This intersects an explicitly supplied rectangle with a convex XY outline.
// It does not decode renderer state or prove shader, raster, alpha, depth,
// presentation or lifetime behavior. Convexity makes either quad diagonal's
// geometric union identical; concave/self-crossing quads require a known route.
inline CpuClippedPolygon ClipCpuQuad(const std::array<CpuPoint, 4>& input,
                                    CpuClipRect clip) noexcept {
  CpuClippedPolygon out;
  out.clip = clip;
  const auto valid = [](double v) { return CpuCoordinateDomain(v); };
  for (const auto& p : input) if (!valid(p.x) || !valid(p.y)) {
    out.status = Status::NonFinite; return out;
  }
  for (double v : {clip.left, clip.top, clip.right, clip.bottom}) if (!valid(v)) {
    out.status = Status::NonFinite; return out;
  }
  if (clip.right < clip.left || clip.bottom < clip.top) {
    out.status = Status::NegativeDimension; return out;
  }
  bool positive = false, negative = false;
  for (size_t i = 0; i < input.size(); ++i) {
    const auto a = input[i], b = input[(i + 1) % 4], c = input[(i + 2) % 4];
    const int cross = CpuOrientation(a, b, c);
    positive |= cross > 0; negative |= cross < 0;
  }
  if (positive && negative) { out.status = Status::Malformed; return out; }
  out.status = Status::Complete;
  if ((!positive && !negative) || clip.left == clip.right || clip.top == clip.bottom) return out;
  std::array<CpuPoint, 8> polygon{};
  size_t count = 4;
  std::copy(input.begin(), input.end(), polygon.begin());
  for (size_t edge = 0; edge < 4 && count; ++edge) {
    std::array<CpuPoint, 8> next{};
    size_t used = 0;
    const auto coordinate = [edge](CpuPoint p) { return edge < 2 ? p.x : p.y; };
    const double bound = edge == 0 ? clip.left : edge == 1 ? clip.right : edge == 2 ? clip.top : clip.bottom;
    const auto inside = [&](CpuPoint p) {
      return edge % 2 == 0 ? coordinate(p) >= bound : coordinate(p) <= bound;
    };
    const auto append = [&](CpuPoint p) {
      if (used && p.x == next[used - 1].x && p.y == next[used - 1].y) return true;
      if (used == next.size()) return false;
      next[used++] = p; return true;
    };
    for (size_t i = 0; i < count; ++i) {
      const auto a = polygon[(i + count - 1) % count], b = polygon[i];
      const bool a_in = inside(a), b_in = inside(b);
      if (a_in != b_in) {
        const double aa = coordinate(a), ba = coordinate(b);
        const double ao = edge < 2 ? a.y : a.x, bo = edge < 2 ? b.y : b.x;
        // Solve the line equation at the boundary rather than lerping from
        // a huge endpoint: t rounding to 1/2 must not erase a small bound.
        const double p = ao * ba, q = bo * aa;
        const double determinant = (p - q) + (std::fma(ao, ba, -p) - std::fma(bo, aa, -q));
        const double other = (determinant + bound * (bo - ao)) / (ba - aa);
        CpuPoint intersection = edge < 2 ? CpuPoint{bound, other} : CpuPoint{other, bound};
        if (!append(intersection)) { out.status = Status::Overflow; return out; }
      }
      if (b_in && !append(b)) { out.status = Status::Overflow; return out; }
    }
    if (used > 1 && next[0].x == next[used - 1].x && next[0].y == next[used - 1].y) --used;
    polygon = next; count = used;
  }
  if (count < 3) return out;
  bool has_area = false;
  for (size_t i = 1; i + 1 < count; ++i)
    has_area |= CpuOrientation(polygon[0], polygon[i], polygon[i + 1]) != 0;
  if (!has_area) return out;
  out.points = polygon; out.count = count;
  return out;
}

}  // namespace thps8::retail_ui
