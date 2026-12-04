#pragma once

#include "frame_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace thps8::geometry {

// One observed composition. The full signed content rectangle may extend
// beyond the output when cropped. Source dimensions are the presented guest
// image, not a guessed camera, UI canvas or padded render allocation.
struct PresentedPointerGeometry {
  std::uint32_t output_width = 0;
  std::uint32_t output_height = 0;
  std::uint32_t source_width = 0;
  std::uint32_t source_height = 0;
  std::int32_t content_x = 0;
  std::int32_t content_y = 0;
  std::uint32_t content_width = 0;
  std::uint32_t content_height = 0;
  bool has_guest_output = false;
};

[[nodiscard]] inline PointerToRenderResult
MapPresentedPointer(const PresentedPointerGeometry &geometry,
                    OutputPixelPoint point) noexcept {
  if (!geometry.has_guest_output || geometry.output_width == 0 ||
      geometry.output_height == 0 || geometry.source_width == 0 ||
      geometry.source_height == 0 || geometry.content_width == 0 ||
      geometry.content_height == 0 || !std::isfinite(point.x) ||
      !std::isfinite(point.y)) {
    return {};
  }

  // Convert before addition: signed origins plus unsigned extents can exceed
  // either 32-bit integer domain, but their sum is exact in double.
  const double left = geometry.content_x;
  const double top = geometry.content_y;
  const double right = left + double(geometry.content_width);
  const double bottom = top + double(geometry.content_height);
  if (point.x < 0.0 || point.y < 0.0 || point.x >= geometry.output_width ||
      point.y >= geometry.output_height || point.x < left || point.y < top ||
      point.x >= right || point.y >= bottom) {
    return {};
  }

  // Keep the original full rectangle for the inverse: clipping its origin
  // would wrongly map the visible crop edge to source pixel zero.
  const double x =
      (point.x - left) / geometry.content_width * geometry.source_width;
  const double y =
      (point.y - top) / geometry.content_height * geometry.source_height;
  // A valid point immediately below the far edge can round up during scaling.
  // Preserve half-open source ownership without accepting an outside point.
  return {PointerMappingStatus::Mapped,
          {std::min(x, std::nextafter(double(geometry.source_width), 0.0)),
           std::min(y, std::nextafter(double(geometry.source_height), 0.0))}};
}

} // namespace thps8::geometry
