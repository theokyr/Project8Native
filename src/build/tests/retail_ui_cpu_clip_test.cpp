#include "retail_ui_cpu_clip.h"

#include <cstdlib>
#include <iostream>

namespace {
using namespace thps8::retail_ui;
using Quad = std::array<CpuPoint, 4>;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "retail_ui_cpu_clip_test: " << message << '\n';
    std::exit(1);
  }
}

Quad Box(double left, double top, double right, double bottom) {
  return {{{left, top}, {right, top}, {right, bottom}, {left, bottom}}};
}

void Empty(const Quad& quad, CpuClipRect rect) {
  const auto result = ClipCpuQuad(quad, rect);
  Check(result.status == Status::Complete && result.count == 0,
        "empty intersection is complete with zero vertices");
  Check(!result.Contains({0, 0}), "empty intersection cannot contain a point");
}

void Boxes() {
  const CpuClipRect rect{0, 0, 10, 10};
  for (bool reverse : {false, true}) {
    auto quad = Box(-2, -3, 12, 14);
    if (reverse) std::reverse(quad.begin(), quad.end());
    const auto result = ClipCpuQuad(quad, rect);
    Check(result.status == Status::Complete && result.count == 4, "clipped axis box");
    Check(result.clip.left == 0 && result.clip.top == 0 && result.clip.right == 10 &&
          result.clip.bottom == 10, "preserve explicit rectangle");
    Check(result.Contains({0, 0}) && result.Contains({5, 5}), "left/top included");
    Check(!result.Contains({10, 5}) && !result.Contains({5, 10}), "right/bottom excluded");
    Check(result.Contains({std::nextafter(10.0, 0.0), 5}), "point immediately before right");
    Check(!result.Contains({-0.01, 5}), "outside rectangle excluded");
  }
  const auto inner = ClipCpuQuad(Box(2, 2, 8, 8), rect);
  Check(inner.count == 4 && inner.Contains({8, 8}), "non-rectangle polygon edges inclusive");
  Check(!inner.Contains({8.01, 8}), "outside polygon rejected despite rectangle containment");
}

void Diamonds() {
  const Quad diamond{{{0, -3}, {3, 0}, {0, 3}, {-3, 0}}};
  const CpuClipRect rect{-2, -2, 2, 2};
  for (bool reverse : {false, true}) {
    auto quad = diamond;
    if (reverse) std::reverse(quad.begin(), quad.end());
    const auto result = ClipCpuQuad(quad, rect);
    Check(result.status == Status::Complete && result.count == 8, "maximum eight vertices");
    Check(!result.Contains({1.75, 1.75}), "diamond corner must not become clamped AABB");
    Check(result.Contains({1.5, 1.5}), "slanted polygon edge inclusive");
    // Independent L1-distance oracle, with exact quarter-unit arithmetic.
    for (int x = -12; x <= 12; ++x) for (int y = -12; y <= 12; ++y) {
      const CpuPoint p{x / 4.0, y / 4.0};
      const bool expected = p.x >= -2 && p.x < 2 && p.y >= -2 && p.y < 2 &&
                            std::abs(p.x) + std::abs(p.y) <= 3;
      Check(result.Contains(p) == expected, "diamond independent containment oracle");
    }
  }
  const auto corner = ClipCpuQuad(diamond, {1, 1, 3, 3});
  Check(corner.status == Status::Complete && corner.count == 3, "corner intersection triangle");
  Check(corner.Contains({1, 2}) && !corner.Contains({2, 2}), "corner retains slanted edge");
}

void InvalidAndEmpty() {
  const auto box = Box(0, 0, 10, 10);
  Empty(box, {20, 20, 30, 30});
  Empty(box, {10, 0, 20, 10});
  Empty(box, {10, 10, 20, 20});
  Empty(box, {0, 0, 0, 10});
  Empty(box, {0, 2, 10, 2});
  Empty(Box(2, 2, 2, 2), {0, 0, 10, 10});
  Empty(Quad{{{0, 0}, {1, 1}, {2, 2}, {3, 3}}}, {0, 0, 10, 10});
  for (const auto rect : {CpuClipRect{10, 0, 0, 10}, CpuClipRect{0, 10, 10, 0}})
    Check(ClipCpuQuad(box, rect).status == Status::NegativeDimension, "inverted rectangle");
  for (const auto quad : {Quad{{{0, 0}, {4, 0}, {1, 1}, {0, 4}}},
                          Quad{{{0, 0}, {4, 4}, {0, 4}, {4, 0}}}}) {
    const auto result = ClipCpuQuad(quad, {-10, -10, 10, 10});
    Check(result.status == Status::Malformed && result.count == 0,
          "concave and self-crossing outlines rejected");
  }
  const double limit = std::numeric_limits<float>::max();
  for (double bad : {std::numeric_limits<double>::infinity(),
                     -std::numeric_limits<double>::infinity(),
                     std::numeric_limits<double>::quiet_NaN(),
                     1e-300, -1e-300,
                     std::nextafter(limit, std::numeric_limits<double>::infinity()),
                     -std::nextafter(limit, std::numeric_limits<double>::infinity()),
                     std::numeric_limits<double>::max()}) {
    for (size_t index = 0; index < 8; ++index) {
      auto quad = box;
      if (index % 2) quad[index / 2].y = bad; else quad[index / 2].x = bad;
      const auto result = ClipCpuQuad(quad, {0, 0, 10, 10});
      Check(result.status == Status::NonFinite && result.count == 0, "invalid input coordinate");
    }
    for (size_t index = 0; index < 4; ++index) {
      CpuClipRect rect{0, 0, 10, 10};
      switch (index) {
        case 0: rect.left = bad; break;
        case 1: rect.top = bad; break;
        case 2: rect.right = bad; break;
        case 3: rect.bottom = bad; break;
      }
      Check(ClipCpuQuad(box, rect).status == Status::NonFinite, "invalid rectangle coordinate");
    }
    const auto result = ClipCpuQuad(box, {0, 0, 10, 10});
    Check(!result.Contains({bad, 5}) && !result.Contains({5, bad}), "invalid query point");
  }
  const auto extreme = ClipCpuQuad(Box(-limit, -limit, limit, limit), {1, 1, 2, 2});
  Check(extreme.status == Status::Complete && extreme.count == 4 && extreme.Contains({1.5, 1.5}),
        "full finite float domain box does not overflow intermediate arithmetic");
}

void LargeSlantedStrip() {
  // Every source coordinate is exactly representable as a float. The lower
  // edge is y=x even though the clip is tiny relative to its endpoints.
  const double magnitude = std::ldexp(1.0, 60), width = std::ldexp(1.0, 37);
  Quad quad{{{-magnitude, -magnitude}, {magnitude, magnitude},
              {magnitude, magnitude + width}, {-magnitude, -magnitude + width}}};
  for (bool reverse : {false, true}) {
    if (reverse) std::reverse(quad.begin(), quad.end());
    const auto result = ClipCpuQuad(quad, {1, 1, 2, 2});
    Check(result.status == Status::Complete && result.count == 3,
          "large slanted strip retains tiny triangular intersection");
    for (int x = 4; x <= 8; ++x) for (int y = 4; y <= 8; ++y) {
      const CpuPoint p{x / 4.0, y / 4.0};
      Check(result.Contains(p) == (p.x < 2 && p.y < 2 && p.y >= p.x),
            "large slanted strip independent containment oracle");
    }
  }
}

void CachedRectangle() {
  DrawCapture draw;
  draw.status = Status::Unavailable; // Geometry validity is independent here.
  draw.scissor_status = Status::Complete;
  draw.scissor_enabled = 0;
  draw.requested_scissor = {123, 456, -1, -2}; // Not the packed observation.
  const auto pack = [](int32_t x, int32_t y) {
    return (static_cast<uint32_t>(x) & 0x7fff) |
           ((static_cast<uint32_t>(y) & 0x7fff) << 16);
  };
  for (uint32_t flags : {0u, 0x8000u, 0x80000000u, 0x80008000u}) {
    draw.packed_scissor_tl = pack(-16384, -1) | flags;
    draw.packed_scissor_br = pack(16383, 0) | flags;
    const auto result = DecodeCachedCpuClip(draw);
    Check(result.status == Status::Complete && result.rect.left == -16384 &&
          result.rect.top == -1 && result.rect.right == 16383 && result.rect.bottom == 0,
          "signed fifteen-bit boundaries and flags ignored by coordinate decode");
    Check(draw.packed_scissor_tl == (pack(-16384, -1) | flags) &&
          draw.packed_scissor_br == (pack(16383, 0) | flags), "decode preserves raw flags");
  }
  draw.packed_scissor_tl = pack(-1, -16384);
  draw.packed_scissor_br = pack(0, 16383);
  auto result = DecodeCachedCpuClip(draw);
  Check(result.status == Status::Complete && result.rect.left == -1 && result.rect.top == -16384 &&
        result.rect.right == 0 && result.rect.bottom == 16383, "both axes sign extend independently");
  for (const auto br : {pack(-2, 16383), pack(0, -16384)}) {
    draw.packed_scissor_tl = pack(-1, 0);
    draw.packed_scissor_br = br;
    Check(DecodeCachedCpuClip(draw).status == Status::NegativeDimension,
          "negative packed extents rejected on each axis");
  }
  draw.packed_scissor_tl = draw.packed_scissor_br = pack(-5, 7);
  result = DecodeCachedCpuClip(draw);
  Check(result.status == Status::Complete && result.rect.left == result.rect.right &&
        result.rect.top == result.rect.bottom, "zero packed extent is valid empty rectangle");
  for (const auto status : {Status::Unavailable, Status::Unreadable, Status::Partial,
                             Status::CallbackException, Status::Malformed}) {
    draw.scissor_status = status;
    draw.packed_scissor_tl = pack(100, 100);
    draw.packed_scissor_br = pack(-100, -100);
    result = DecodeCachedCpuClip(draw);
    Check(result.status == status && result.rect.left == 0 && result.rect.top == 0 &&
          result.rect.right == 0 && result.rect.bottom == 0,
          "incomplete cached capture propagates status without decoding stale words");
  }
}

void LargeNearlyCollinearTurns() {
  const double magnitude = std::ldexp(1.0, 60);
  Quad quad{{{-magnitude, -magnitude}, {magnitude, magnitude}, {0, 1}, {-1, 0}}};
  for (bool reverse : {false, true}) {
    if (reverse) std::reverse(quad.begin(), quad.end());
    const auto result = ClipCpuQuad(quad, {0, 0, 1, 1});
    Check(result.status == Status::Complete && result.count >= 3,
          "large nearly collinear convex turns must retain nonempty intersection");
    // For the half-open unit square, the first edge requires y>=x.
    // The others require M*(1+x-y)-x>=0, 1+x-y>=0, and
    // M*(1+x-y)+y>=0, all satisfied there when y>=x.
    for (int x = 0; x <= 8; ++x) for (int y = 0; y <= 8; ++y) {
      const CpuPoint p{x / 8.0, y / 8.0};
      Check(result.Contains(p) == (p.x < 1 && p.y < 1 && p.y >= p.x),
            "nearly collinear turn regression independent point oracle");
    }
  }
}
}  // namespace

int main() {
  Boxes();
  Diamonds();
  InvalidAndEmpty();
  LargeSlantedStrip();
  CachedRectangle();
  LargeNearlyCollinearTurns();
}
