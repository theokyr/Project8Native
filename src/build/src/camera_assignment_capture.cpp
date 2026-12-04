#include "camera_assignment_capture.h"

#include <limits>

namespace thps8::camera_assignment {
namespace {

bool AssignedCameraAddress(std::uint32_t owner,
                           std::uint32_t &address) noexcept {
  if (owner == 0 || owner > std::numeric_limits<std::uint32_t>::max() -
                                kAssignedCameraOffset) {
    return false;
  }
  address = owner + kAssignedCameraOffset;
  return true;
}

bool ReadWord(const CaptureOps &ops, std::uint32_t address,
              std::uint32_t &destination) noexcept {
  if (ops.read == nullptr)
    return false;
  std::uint8_t bytes[4]{};
  if (!ops.read(ops.read_context, address, bytes, sizeof(bytes)))
    return false;
  destination = (static_cast<std::uint32_t>(bytes[0]) << 24) |
                (static_cast<std::uint32_t>(bytes[1]) << 16) |
                (static_cast<std::uint32_t>(bytes[2]) << 8) |
                static_cast<std::uint32_t>(bytes[3]);
  return true;
}

CandidateKind ClassifyCandidate(bool pre_valid, std::uint32_t pre,
                                bool post_valid, std::uint32_t post,
                                std::uint32_t requested) noexcept {
  if (!pre_valid || !post_valid || post != requested) {
    return CandidateKind::Unavailable;
  }
  if (pre == requested)
    return CandidateKind::CandidateUnchanged;
  if (pre == 0)
    return CandidateKind::CandidateAttach;
  if (requested == 0)
    return CandidateKind::CandidateDetach;
  return CandidateKind::CandidateReplace;
}

} // namespace

void CaptureAssignmentInterval(const CaptureOps &ops, void *guest_context,
                               std::uint8_t *base, std::uint32_t owner,
                               std::uint32_t requested_camera,
                               CallerClass caller,
                               BoundaryOwnerToken producer) noexcept {
  if (ops.observe == nullptr) {
    ops.original(ops.original_context, guest_context, base);
    return;
  }

  std::uint32_t address = 0;
  const bool address_valid = AssignedCameraAddress(owner, address);
  std::uint32_t pre = 0;
  const bool pre_valid = address_valid && ReadWord(ops, address, pre);

  ops.original(ops.original_context, guest_context, base);

  std::uint32_t post = 0;
  const bool post_valid = address_valid && ReadWord(ops, address, post);
  const bool postcondition = post_valid && post == requested_camera;
  ops.observe(ops.observation_context,
              {.caller = caller,
               .kind = ClassifyCandidate(pre_valid, pre, post_valid, post,
                                         requested_camera),
               .owner_present = owner != 0,
               .requested_present = requested_camera != 0,
               .pre_read_valid = pre_valid,
               .post_read_valid = post_valid,
               .retail_postcondition_match = postcondition},
              producer);
}

} // namespace thps8::camera_assignment
