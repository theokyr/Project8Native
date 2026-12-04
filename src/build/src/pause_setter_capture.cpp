#include "pause_setter_capture.h"

#include "pause_state_reader.h"

#include <limits>

namespace thps8::pause {

void CapturePauseSetterAfterOriginal(
    const PauseSetterCaptureOps& ops, void* guest_context, std::uint8_t* base,
    std::uint32_t owner, std::uint8_t requested, PauseCallerClass caller) {
  // The strong adapter always supplies the evidence-bound retail import.
  // Keeping this first also makes every fail-closed path preserve retail
  // behavior.
  ops.original(ops.original_context, guest_context, base);

  if (ops.read == nullptr || ops.observe == nullptr ||
      owner > std::numeric_limits<std::uint32_t>::max() - 0x18u) {
    return;
  }

  std::uint8_t global = 0;
  std::uint8_t owner_byte = 0;
  if (!ops.read(ops.read_context, state::kPauseStateByte, &global) ||
      !ops.read(ops.read_context, owner + 0x18u, &owner_byte)) {
    return;
  }

  ops.observe(ops.observation_context,
              {.caller = caller,
               .requested_low_byte = requested,
               .global_byte = global,
               .owner_plus_18_byte = owner_byte});
}

}  // namespace thps8::pause
