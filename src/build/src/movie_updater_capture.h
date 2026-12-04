#pragma once

#include "movie_transition_ingress.h"

#include <cstddef>
#include <cstdint>

namespace thps8::movie {

inline constexpr std::uint32_t kMovieGlobalGateByte = 0x8276F3D8u;

using MovieUpdaterOriginalCall = void (*)(void* context, void* guest_context,
                                           std::uint8_t* base);
using MovieUpdaterCheckedRead = bool (*)(void* context,
                                         std::uint32_t address,
                                         void* destination,
                                         std::size_t size);
using MovieUpdaterObservationSink = void (*)(
    void* context, MovieUpdaterObservation observation,
    BoundaryOwnerToken producer_owner);

struct MovieUpdaterCaptureOps {
  void* original_context = nullptr;
  MovieUpdaterOriginalCall original = nullptr;
  void* read_context = nullptr;
  MovieUpdaterCheckedRead read = nullptr;
  void* observation_context = nullptr;
  MovieUpdaterObservationSink observe = nullptr;
};

// Calls the retail updater first and exactly once, then captures the recovered
// fields in a deterministic bounded post-return snapshot order. Unavailable reads remain explicit through the
// observation validity bits; guest addresses and pointer values are never
// passed to the sink.
void CaptureMovieUpdaterAfterOriginal(
    const MovieUpdaterCaptureOps& ops, void* guest_context,
    std::uint8_t* base, std::uint32_t owner, std::uint8_t caller_state_byte,
    BoundaryOwnerToken producer_owner, MovieCallerClass caller);

}  // namespace thps8::movie
