#pragma once

#include <cstddef>
#include <cstdint>

namespace thps8::camera_registry_producer {

using BoundaryOwnerToken = std::uintptr_t;

enum class Caller : std::uint8_t {
  CanonicalCreate,
  SetupPrimary,
  SetupSecondary,
  Config,
  Unknown,
};

struct Observation {
  Caller caller = Caller::Unknown;
  bool descriptor_present = false;
  bool post_read_valid = false;
  bool owner_present = false;
  bool slot_read_valid = false;
  bool slot_zero = false;
};

using OriginalCall = void (*)(void *context, void *guest_context,
                              std::uint8_t *base);
using CheckedRead = bool (*)(void *context, std::uint32_t address,
                             void *destination, std::size_t size);
using ObservationSink = void (*)(void *context, Observation observation,
                                 std::uint32_t private_owner,
                                 BoundaryOwnerToken producer);

struct CaptureOps {
  void *original_context = nullptr;
  OriginalCall original = nullptr;
  void *read_context = nullptr;
  CheckedRead read = nullptr;
  void *observation_context = nullptr;
  ObservationSink observe = nullptr;
};

constexpr Caller ClassifyCaller(std::uint32_t lr) noexcept {
  return lr == 0x82323164u   ? Caller::CanonicalCreate
         : lr == 0x8232374Cu ? Caller::SetupPrimary
         : lr == 0x82323804u ? Caller::SetupSecondary
         : lr == 0x82323C50u ? Caller::Config
                             : Caller::Unknown;
}

// `descriptor` is captured by the adapter before retail executes. `original`
// is required and called exactly once. With a sink, the descriptor's BE U32
// owner at +0 is checked only after retail returns. When that yields a valid,
// non-null owner, its BE U32 slot at +0x24 is checked as structural evidence.
// The adapter never writes guest context; raw owner and producer identities
// remain private sink data, and the raw slot value is never exported.
void CaptureRegistryProducer(const CaptureOps &ops, void *guest_context,
                             std::uint8_t *base, std::uintptr_t descriptor,
                             Caller caller,
                             BoundaryOwnerToken producer) noexcept;

} // namespace thps8::camera_registry_producer
