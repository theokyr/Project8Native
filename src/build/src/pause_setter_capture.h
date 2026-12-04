#pragma once

#include "pause_transition_ingress.h"

#include <cstdint>

namespace thps8::pause {

using PauseSetterOriginalCall = void (*)(void* context, void* guest_context,
                                         std::uint8_t* base);
using PauseSetterByteRead = bool (*)(void* context, std::uint32_t address,
                                     std::uint8_t* value);
using PauseSetterObservationSink = void (*)(
    void* context, PauseSetterObservation observation);

struct PauseSetterCaptureOps {
  void* original_context = nullptr;
  PauseSetterOriginalCall original = nullptr;
  void* read_context = nullptr;
  PauseSetterByteRead read = nullptr;
  void* observation_context = nullptr;
  PauseSetterObservationSink observe = nullptr;
};

// Calls the retail setter first and exactly once, then captures its two
// published bytes without retaining a guest address. A missing or unreadable
// byte fails closed by emitting no observation.
void CapturePauseSetterAfterOriginal(
    const PauseSetterCaptureOps& ops, void* guest_context, std::uint8_t* base,
    std::uint32_t owner, std::uint8_t requested, PauseCallerClass caller);

}  // namespace thps8::pause
