#pragma once

#include "camera_continuity_ingress.h"

#include <cstddef>
#include <cstdint>

namespace thps8::camera_lifecycle {

using OriginalCall = void (*)(void *context, void *guest_context,
                              std::uint8_t *base);
using CheckedRead = bool (*)(void *context, std::uint32_t address,
                             void *destination, std::size_t size);
using ResultRegister = std::uint32_t (*)(void *guest_context);
using EvidenceSink = void (*)(void *context, Observation observation,
                              std::uint32_t private_owner,
                              camera_continuity::CheckedSlot private_pre,
                              camera_continuity::CheckedSlot private_post,
                              std::uint32_t private_requested,
                              camera_continuity::BoundaryOwner producer);

struct CaptureOps {
  void *original_context = nullptr;
  OriginalCall original = nullptr;
  void *read_context = nullptr;
  CheckedRead read = nullptr;
  ResultRegister result_register = nullptr;
  void *sink_context = nullptr;
  EvidenceSink sink = nullptr;
};

inline constexpr std::uint32_t kCameraSlotOffset = 0x24u;

constexpr CallerRole ClassifyCreateCaller(std::uint32_t lr) noexcept {
  return lr == 0x822B2404u   ? CallerRole::RoleA
         : lr == 0x82396BD0u ? CallerRole::RoleB
                             : CallerRole::Unknown;
}

constexpr CallerRole ClassifyRetireCaller(std::uint32_t lr) noexcept {
  return lr == 0x822B243Cu   ? CallerRole::RoleA
         : lr == 0x82396A38u ? CallerRole::RoleB
                             : CallerRole::Unknown;
}

constexpr CallerRole ClassifyAssignmentCaller(std::uint32_t lr) noexcept {
  return lr == 0x822CF0A0u   ? CallerRole::RoleA
         : lr == 0x82291E8Cu ? CallerRole::RoleB
         : lr == 0x82396BDCu ? CallerRole::RoleC
                             : CallerRole::Unknown;
}

// All adapters require a non-null original. They call it exactly once and do
// not write the guest context after it returns. Reads are checked big-endian
// U32 diagnostics. Create null/unreadable results are emitted as unavailable,
// never accepted as a normal generation begin.
void CaptureCreate(const CaptureOps &ops, void *guest_context,
                   std::uint8_t *base, CallerRole caller,
                   camera_continuity::BoundaryOwner producer) noexcept;
void CaptureAssignment(const CaptureOps &ops, void *guest_context,
                       std::uint8_t *base, std::uint32_t owner,
                       std::uint32_t requested, CallerRole caller,
                       camera_continuity::BoundaryOwner producer) noexcept;
void CaptureLogicalRetire(const CaptureOps &ops, void *guest_context,
                          std::uint8_t *base, CallerRole caller,
                          camera_continuity::BoundaryOwner producer) noexcept;
void CaptureClearHelper(const CaptureOps &ops, void *guest_context,
                        std::uint8_t *base, std::uint32_t owner,
                        std::uint32_t lr,
                        camera_continuity::BoundaryOwner producer) noexcept;

} // namespace thps8::camera_lifecycle
