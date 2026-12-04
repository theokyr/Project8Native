#include "movie_updater_capture.h"

#include <limits>

namespace thps8::movie {
namespace {

bool ReadByte(const MovieUpdaterCaptureOps& ops, std::uint32_t address,
              std::uint8_t& destination) {
  if (ops.read == nullptr) return false;
  return ops.read(ops.read_context, address, &destination, sizeof(destination));
}

bool ReadWord(const MovieUpdaterCaptureOps& ops, std::uint32_t address,
              std::uint32_t& destination) {
  if (ops.read == nullptr) return false;
  std::uint8_t bytes[4]{};
  if (!ops.read(ops.read_context, address, bytes, sizeof(bytes))) return false;
  destination = (static_cast<std::uint32_t>(bytes[0]) << 24) |
                (static_cast<std::uint32_t>(bytes[1]) << 16) |
                (static_cast<std::uint32_t>(bytes[2]) << 8) |
                static_cast<std::uint32_t>(bytes[3]);
  return true;
}

bool AddOffset(std::uint32_t address, std::uint32_t offset,
               std::uint32_t& result) {
  if (address > std::numeric_limits<std::uint32_t>::max() - offset) {
    return false;
  }
  result = address + offset;
  return true;
}

}  // namespace

void CaptureMovieUpdaterAfterOriginal(
    const MovieUpdaterCaptureOps& ops, void* guest_context,
    std::uint8_t* base, std::uint32_t owner, std::uint8_t caller_state_byte,
    BoundaryOwnerToken producer_owner, MovieCallerClass caller) {
  // The strong adapter supplies the evidence-bound retail import. Calling it
  // first preserves retail behavior on every diagnostic failure path.
  ops.original(ops.original_context, guest_context, base);

  if (ops.observe == nullptr) return;

  MovieUpdaterObservation observation{
      .caller = caller,
      .caller_state_byte = caller_state_byte,
  };

  observation.global_gate_valid =
      ReadByte(ops, kMovieGlobalGateByte, observation.global_gate_byte);

  std::uint32_t address = 0;
  if (AddOffset(owner, 0x20Cu, address)) {
    observation.enabled_valid = ReadByte(ops, address, observation.enabled_byte);
  }
  if (AddOffset(owner, 0x20Du, address)) {
    observation.playing_latch_valid =
        ReadByte(ops, address, observation.playing_latch_byte);
  }

  std::uint32_t primary = 0;
  if (AddOffset(owner, 0x210u, address)) {
    observation.primary_present_valid = ReadWord(ops, address, primary);
    if (observation.primary_present_valid) {
      observation.primary_present = primary != 0;
      if (observation.primary_present &&
          AddOffset(primary, 0x64u, address)) {
        observation.primary_plus_64_word_valid =
            ReadWord(ops, address, observation.primary_plus_64_word);
      }
    }
  }

  std::uint32_t secondary = 0;
  if (AddOffset(owner, 0x214u, address)) {
    observation.secondary_present_valid = ReadWord(ops, address, secondary);
    if (observation.secondary_present_valid) {
      observation.secondary_present = secondary != 0;
    }
  }

  ops.observe(ops.observation_context, observation, producer_owner);
}

}  // namespace thps8::movie
