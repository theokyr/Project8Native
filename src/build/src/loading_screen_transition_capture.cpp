#include "loading_screen_transition_capture.h"

namespace thps8::loading_screen {
namespace {

bool ReadByte(const CaptureOps &ops, std::uint32_t address,
              std::uint8_t &destination) noexcept {
  return ops.read != nullptr &&
         ops.read(ops.read_context, address, &destination, sizeof(destination));
}

} // namespace

void CaptureAfterOriginal(const CaptureOps &ops, void *guest_context,
                          std::uint8_t *base, Operation operation,
                          CallerClass caller,
                          BoundaryOwnerToken producer) noexcept {
  ops.original(ops.original_context, guest_context, base);
  if (ops.observe == nullptr)
    return;

  Observation observation{.operation = operation, .caller = caller};
  observation.active_valid =
      ReadByte(ops, kActiveByteAddress, observation.active_byte);
  ops.observe(ops.observation_context, observation, producer);
}

} // namespace thps8::loading_screen
