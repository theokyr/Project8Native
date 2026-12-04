#include "skater_lifetime_capture.h"

#include <limits>

namespace thps8::skater {
namespace {

bool AddOffset(std::uint32_t address, std::uint32_t offset,
               std::uint32_t& result) noexcept {
  if (address > std::numeric_limits<std::uint32_t>::max() - offset) {
    return false;
  }
  result = address + offset;
  return true;
}

bool ReadWord(const RegistryCaptureOps& ops, std::uint32_t address,
              std::uint32_t& value) noexcept {
  if (ops.read == nullptr) return false;
  std::uint8_t bytes[4]{};
  if (!ops.read(ops.read_context, address, bytes, sizeof(bytes))) return false;
  value = (static_cast<std::uint32_t>(bytes[0]) << 24) |
          (static_cast<std::uint32_t>(bytes[1]) << 16) |
          (static_cast<std::uint32_t>(bytes[2]) << 8) |
          static_cast<std::uint32_t>(bytes[3]);
  return true;
}

}  // namespace

void CaptureRegistryOperationAfterOriginal(
    const RegistryCaptureOps& ops, void* guest_context, std::uint8_t* base,
    std::uint32_t manager, std::uint32_t object,
    std::uint32_t requested_key, BoundaryOwnerToken producer,
    RegistryCallerClass caller) {
  ops.original(ops.original_context, guest_context, base);
  if (ops.observe == nullptr) return;

  RegistryObservation observation{.caller = caller};
  observation.object_present = object != 0;
  std::uint32_t global_manager = 0;
  observation.manager_global_valid =
      ReadWord(ops, kRegistryManagerGlobal, global_manager);
  observation.manager_matches_global =
      observation.manager_global_valid && manager != 0 &&
      global_manager == manager;

  std::uint32_t address = 0;
  std::uint32_t post_key = 0;
  if (observation.object_present && AddOffset(object, 0x14Cu, address)) {
    observation.post_key_valid = ReadWord(ops, address, post_key);
  }
  const bool register_caller =
      caller == RegistryCallerClass::RekeyInsert ||
      caller == RegistryCallerClass::FinalAttach;
  observation.requested_key_matches_post =
      register_caller && observation.post_key_valid &&
      requested_key == post_key;

  std::uint32_t previous = 0;
  std::uint32_t next = 0;
  bool previous_valid = false;
  bool next_valid = false;
  if (observation.object_present && AddOffset(object, 0x150u, address)) {
    previous_valid = ReadWord(ops, address, previous);
  }
  if (observation.object_present && AddOffset(object, 0x154u, address)) {
    next_valid = ReadWord(ops, address, next);
  }
  std::uint32_t node = 0;
  const bool node_valid =
      observation.object_present && AddOffset(object, 0x144u, node);
  observation.post_links_valid = node_valid && previous_valid && next_valid;
  if (observation.post_links_valid) {
    const bool previous_self = previous == node;
    const bool next_self = next == node;
    observation.link_shape =
        previous_self && next_self
            ? LinkShape::Detached
            : (!previous_self && !next_self && previous != 0 && next != 0
                   ? LinkShape::Attached
                   : LinkShape::Partial);
  }

  // The post key is the private identity for remove; the requested key is the
  // private identity for insert/attach. Invalid post keys use zero and cannot
  // form a corroborated rekey pair.
  const KeyToken key = register_caller
                           ? requested_key
                           : (observation.post_key_valid ? post_key : 0u);
  ops.observe(ops.observation_context, observation,
              {.producer = producer,
               .object = object,
               .key = key,
               .key_valid = register_caller
                                ? observation.post_key_valid &&
                                      observation.requested_key_matches_post
                                : observation.post_key_valid});
}

}  // namespace thps8::skater
