#include "camera_registry_producer_capture.h"

#include <limits>

namespace thps8::camera_registry_producer {

void CaptureRegistryProducer(const CaptureOps &ops, void *guest_context,
                             std::uint8_t *base, std::uintptr_t descriptor,
                             Caller caller,
                             BoundaryOwnerToken producer) noexcept {
  ops.original(ops.original_context, guest_context, base);

  if (ops.observe == nullptr)
    return;

  std::uint32_t owner = 0;
  bool read_valid = false;
  if (descriptor != 0 &&
      descriptor <= std::numeric_limits<std::uint32_t>::max() &&
      ops.read != nullptr) {
    std::uint8_t bytes[4]{};
    if (ops.read(ops.read_context, static_cast<std::uint32_t>(descriptor),
                 bytes, sizeof(bytes))) {
      owner = (static_cast<std::uint32_t>(bytes[0]) << 24) |
              (static_cast<std::uint32_t>(bytes[1]) << 16) |
              (static_cast<std::uint32_t>(bytes[2]) << 8) |
              static_cast<std::uint32_t>(bytes[3]);
      read_valid = true;
    }
  }

  bool slot_read_valid = false;
  bool slot_zero = false;
  constexpr std::uint32_t kSlotOffset = 0x24u;
  if (read_valid && owner != 0 &&
      owner <= std::numeric_limits<std::uint32_t>::max() - kSlotOffset) {
    std::uint8_t bytes[4]{};
    if (ops.read(ops.read_context, owner + kSlotOffset, bytes,
                 sizeof(bytes))) {
      const std::uint32_t slot =
          (static_cast<std::uint32_t>(bytes[0]) << 24) |
          (static_cast<std::uint32_t>(bytes[1]) << 16) |
          (static_cast<std::uint32_t>(bytes[2]) << 8) |
          static_cast<std::uint32_t>(bytes[3]);
      slot_read_valid = true;
      slot_zero = slot == 0;
    }
  }

  ops.observe(ops.observation_context,
              {.caller = caller,
               .descriptor_present = descriptor != 0,
               .post_read_valid = read_valid,
               .owner_present = read_valid && owner != 0,
               .slot_read_valid = slot_read_valid,
               .slot_zero = slot_zero},
              owner, producer);
}

} // namespace thps8::camera_registry_producer
