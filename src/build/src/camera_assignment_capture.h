#pragma once

#include "camera_assignment_ingress.h"

#include <cstddef>
#include <cstdint>

namespace thps8::camera_assignment {

inline constexpr std::uint32_t kAssignedCameraOffset = 0x24u;

using OriginalCall = void (*)(void *context, void *guest_context,
                              std::uint8_t *base);
using CheckedRead = bool (*)(void *context, std::uint32_t address,
                             void *destination, std::size_t size);
using ObservationSink = void (*)(void *context, Observation observation,
                                 BoundaryOwnerToken producer);

struct CaptureOps {
  void *original_context = nullptr;
  OriginalCall original = nullptr;
  void *read_context = nullptr;
  CheckedRead read = nullptr;
  void *observation_context = nullptr;
  ObservationSink observe = nullptr;
};

// `original` is a required adapter precondition. With a sink, capture performs
// checked pre-read -> retail exactly once -> checked post-read -> publish. An
// absent sink skips reads but still calls retail exactly once. Raw identities
// remain local; the published interval is not an atomic or lifecycle claim.
void CaptureAssignmentInterval(const CaptureOps &ops, void *guest_context,
                               std::uint8_t *base, std::uint32_t owner,
                               std::uint32_t requested_camera,
                               CallerClass caller,
                               BoundaryOwnerToken producer) noexcept;

} // namespace thps8::camera_assignment
