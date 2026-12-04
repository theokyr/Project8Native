#pragma once

#include "frame_geometry.h"

#include <cstdint>
#include <optional>
#include <string>

namespace thps8::display {

// A successful presenter observation, never a launch request or UI canvas.
// A copy remains a historical snapshot if the window subsequently changes.
struct ObservedOutput {
  std::uint64_t generation = 0;
  geometry::DrawablePixelExtent extent;
};

[[nodiscard]] inline bool IsValidObservedOutput(
    const ObservedOutput& output) noexcept {
  return output.generation != 0 && output.extent.width != 0 &&
         output.extent.height != 0;
}

[[nodiscard]] inline std::string FormatObservedOutput(
    const std::optional<ObservedOutput>& output) {
  if (!output || !IsValidObservedOutput(*output))
    return "OUTPUT CHECK: UNAVAILABLE";
  return "OUTPUT CHECK: " + std::to_string(output->extent.width) + " X " +
         std::to_string(output->extent.height);
}

}  // namespace thps8::display
