#pragma once

#include "loading_screen_transition_ingress.h"

#include <cstddef>
#include <cstdint>

namespace thps8::loading_screen {

inline constexpr std::uint32_t kActiveByteAddress = 0x82778F98u;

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

// `original` is a required adapter precondition. Retail is called first and
// exactly once. The exact active U8 is then checked-read; a failed diagnostic
// read remains explicit and cannot affect retail behavior.
void CaptureAfterOriginal(const CaptureOps &ops, void *guest_context,
                          std::uint8_t *base, Operation operation,
                          CallerClass caller,
                          BoundaryOwnerToken producer) noexcept;

} // namespace thps8::loading_screen
