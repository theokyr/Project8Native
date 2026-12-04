#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::camera_assignment {

enum class CallerClass : std::uint8_t { PathA, PathB, PathC, Unknown };

[[nodiscard]] constexpr CallerClass
ClassifyCaller(std::uint32_t link_register) noexcept {
  switch (link_register) {
  case 0x822CF0A0u:
    return CallerClass::PathA;
  case 0x82291E8Cu:
    return CallerClass::PathB;
  case 0x82396BDCu:
    return CallerClass::PathC;
  default:
    return CallerClass::Unknown;
  }
}

// Interval shapes only. The pre-read is not proven atomic with retail's own
// reads, so these must not be interpreted as camera lifetime or title state.
enum class CandidateKind : std::uint8_t {
  CandidateAttach,
  CandidateDetach,
  CandidateReplace,
  CandidateUnchanged,
  Unavailable,
};

// Pointer-free result derived while raw owner/camera identities are private to
// the capture adapter.
struct Observation {
  CallerClass caller = CallerClass::Unknown;
  CandidateKind kind = CandidateKind::Unavailable;
  bool owner_present = false;
  bool requested_present = false;
  bool pre_read_valid = false;
  bool post_read_valid = false;
  bool retail_postcondition_match = false;
};

static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);

using BoundaryOwnerToken = std::uintptr_t;

struct Evidence {
  Observation observation{};
  std::uint64_t sequence = 0;
  bool usable = false;
  bool producer_owner_match = false;
};

enum class AdmissionStatus : std::uint8_t { Accepted, QueueFull, Closed };

struct Admission {
  AdmissionStatus status = AdmissionStatus::QueueFull;
  std::uint64_t sequence = 0;
};

enum class DrainStatus : std::uint8_t { Drained, WrongBoundaryOwner };

struct DrainResult {
  DrainStatus status = DrainStatus::WrongBoundaryOwner;
  std::size_t count = 0;
};

struct Counters {
  std::uint64_t accepted = 0;
  std::uint64_t dropped = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t wrong_owner_drains = 0;
  std::uint64_t producer_owner_mismatches = 0;
  std::uint64_t unknown_callers = 0;
  std::uint64_t unavailable_intervals = 0;
  std::uint64_t invalid_pre_reads = 0;
  std::uint64_t invalid_post_reads = 0;
  std::uint64_t retail_postcondition_mismatches = 0;
  std::uint64_t drained = 0;
};

class AssignmentIngress {
public:
  static constexpr std::size_t kCapacity = 64;

  explicit AssignmentIngress(BoundaryOwnerToken boundary_owner) noexcept
      : boundary_owner_(boundary_owner) {}
  AssignmentIngress(const AssignmentIngress &) = delete;
  AssignmentIngress &operator=(const AssignmentIngress &) = delete;

  [[nodiscard]] Admission Submit(Observation observation,
                                 BoundaryOwnerToken producer) noexcept;
  void Close() noexcept;
  [[nodiscard]] DrainResult Drain(BoundaryOwnerToken owner,
                                  std::span<Evidence> destination) noexcept;
  [[nodiscard]] Counters SnapshotCounters() const noexcept;
  [[nodiscard]] std::size_t Pending() const noexcept;
  [[nodiscard]] bool Closed() const noexcept;

private:
  struct QueuedEvidence {
    Evidence evidence{};
    BoundaryOwnerToken producer = 0;
  };

  static bool IsStructurallyUsable(const Observation &observation) noexcept;

  mutable std::mutex mutex_;
  std::array<QueuedEvidence, kCapacity> queue_{};
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  std::uint64_t next_sequence_ = 1;
  BoundaryOwnerToken boundary_owner_ = 0;
  bool closed_ = false;
  Counters counters_{};
};

} // namespace thps8::camera_assignment
