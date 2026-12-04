#pragma once

#include "level_launch_followup_capture.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>

namespace thps8::level_launch_followup {

struct Evidence {
  Observation observation{};
  std::uint64_t sequence = 0;
  bool usable = false;
  bool producer_owner_match = false;
  bool operation_match = false;
  bool structural_match = false;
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

struct IngressCounters {
  std::uint64_t submitted = 0;
  std::uint64_t accepted = 0;
  std::uint64_t dropped = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t drained = 0;
  std::uint64_t pending = 0;
  std::uint64_t wrong_owner_drains = 0;
  std::uint64_t producer_owner_mismatches = 0;
  std::uint64_t operation_mismatches = 0;
  std::uint64_t structural_mismatches = 0;
  bool integrity = true;
};

// Owner-bound, allocation-free evidence transport. Observations remain
// structural records of the table-named LaunchGame operation; acceptance or
// drainage does not assert launch completion, residency, or level lifetime.
class Ingress {
 public:
  static constexpr std::size_t kCapacity = 64;

  explicit Ingress(BoundaryOwnerToken boundary_owner) noexcept
      : boundary_owner_(boundary_owner) {}
  Ingress(const Ingress &) = delete;
  Ingress &operator=(const Ingress &) = delete;

  [[nodiscard]] Admission Submit(Observation observation,
                                 BoundaryOwnerToken producer) noexcept;
  void Close() noexcept;
  [[nodiscard]] DrainResult Drain(BoundaryOwnerToken owner,
                                  std::span<Evidence> destination) noexcept;
  [[nodiscard]] IngressCounters SnapshotCounters() const noexcept;
  [[nodiscard]] std::size_t Pending() const noexcept;
  [[nodiscard]] bool Closed() const noexcept;

 private:
  struct QueuedEvidence {
    Evidence evidence{};
    BoundaryOwnerToken producer = 0;
  };

  [[nodiscard]] static bool StructuralMatch(
      const Observation &observation) noexcept;
  void RefreshIntegrity() noexcept;

  mutable std::mutex mutex_;
  std::array<QueuedEvidence, kCapacity> queue_{};
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  std::uint64_t next_sequence_ = 1;
  BoundaryOwnerToken boundary_owner_ = 0;
  bool closed_ = false;
  IngressCounters counters_{};
};

}  // namespace thps8::level_launch_followup
