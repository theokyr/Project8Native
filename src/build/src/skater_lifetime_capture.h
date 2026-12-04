#pragma once

#include "skater_lifetime_ingress.h"

#include <cstddef>
#include <cstdint>

namespace thps8::skater {

inline constexpr std::uint32_t kRegistryManagerGlobal = 0x8276F3DCu;

using RegistryOriginalCall = void (*)(void* context, void* guest_context,
                                      std::uint8_t* base);
using RegistryCheckedRead = bool (*)(void* context, std::uint32_t address,
                                     void* destination, std::size_t size);
using RegistryObservationSink = void (*)(
    void* context, RegistryObservation observation,
    PrivateRegistryEnvelope envelope);

struct RegistryCaptureOps {
  void* original_context = nullptr;
  RegistryOriginalCall original = nullptr;
  void* read_context = nullptr;
  RegistryCheckedRead read = nullptr;
  void* observation_context = nullptr;
  RegistryObservationSink observe = nullptr;
};

// `original` is a required production adapter precondition. Calls retail first
// and exactly once, then takes checked Xbox-big-endian U32
// post-state reads. Addresses and identity tokens remain private to the sink
// envelope and never enter RegistryObservation.
void CaptureRegistryOperationAfterOriginal(
    const RegistryCaptureOps& ops, void* guest_context, std::uint8_t* base,
    std::uint32_t manager, std::uint32_t object,
    std::uint32_t requested_key, BoundaryOwnerToken producer,
    RegistryCallerClass caller);

}  // namespace thps8::skater
