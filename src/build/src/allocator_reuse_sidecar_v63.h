#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace thps8::allocator_reuse_sidecar_v63 {

using PrivateOwnerToken = std::uintptr_t;
using ProducerToken = std::uintptr_t;

struct CompletedObservation {
  PrivateOwnerToken owner = 0;
  ProducerToken producer = 0;
};

enum class FreeDisposition : std::uint8_t {
  Recorded,
  DuplicateRecorded,
  Invalid,
  ProducerMismatch,
  CapacityLoss,
  Closed,
};

enum class AllocationDisposition : std::uint8_t {
  Fresh,
  ReuseCorrelated,
  ActiveCollision,
  ActiveCapacityLoss,
  Invalid,
  ProducerMismatch,
  Ambiguous,
  Closed,
};

struct AllocationResult {
  AllocationDisposition disposition = AllocationDisposition::Invalid;
  // True only when this exact allocation consumed one unique tombstone whose
  // lineage began with an allocation observed by this sidecar. An orphan free
  // can still correlate by address for the legacy census, but cannot authorize
  // a composed registry-generation restart.
  bool known_lineage_reuse = false;
};

// Public aggregate diagnostics. Private owner identity never leaves Sidecar.
struct Counters {
  std::uint64_t free_observations = 0;
  std::uint64_t allocation_observations = 0;
  std::uint64_t accepted_frees = 0;
  std::uint64_t fresh_allocations = 0;
  std::uint64_t reuse_correlations = 0;
  std::uint64_t rejected_frees = 0;
  std::uint64_t rejected_allocations = 0;
  std::uint64_t free_rejected_invalid = 0;
  std::uint64_t free_rejected_producer = 0;
  std::uint64_t free_rejected_capacity = 0;
  std::uint64_t free_rejected_closed = 0;
  std::uint64_t allocation_rejected_invalid = 0;
  std::uint64_t allocation_rejected_producer = 0;
  std::uint64_t allocation_rejected_ambiguous = 0;
  std::uint64_t allocation_rejected_active_collision = 0;
  std::uint64_t allocation_rejected_active_capacity = 0;
  std::uint64_t allocation_rejected_closed = 0;
  std::uint64_t invalid_observations = 0;
  std::uint64_t duplicate_frees = 0;
  std::uint64_t ambiguous_allocations = 0;
  std::uint64_t capacity_losses = 0;
  std::uint64_t active_collisions = 0;
  std::uint64_t active_capacity_losses = 0;
  std::uint64_t producer_mismatches = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t late_frees = 0;
  std::uint64_t late_allocations = 0;
  std::uint64_t outstanding_tombstones = 0;
  std::uint64_t unmatched_frees = 0;
  std::uint64_t orphan_frees = 0;
  std::uint64_t frees_closed_fresh = 0;
  std::uint64_t frees_closed_reused = 0;
  std::uint64_t reuse_from_fresh = 0;
  std::uint64_t reuse_from_reused = 0;
  std::uint64_t reuse_from_unknown = 0;
  std::uint64_t active_allocations = 0;
  std::uint64_t active_fresh = 0;
  std::uint64_t active_reused = 0;
  std::uint64_t tombstones_from_fresh = 0;
  std::uint64_t tombstones_from_reused = 0;
  std::uint64_t tombstones_from_unknown = 0;
  bool closed = false;
  bool equations = true;
  bool clean = true;
  bool lineage_equations = true;
  bool lineage_clean = true;
};

class Sidecar {
 public:
  static constexpr std::size_t kTombstoneCapacity = 64;

  explicit Sidecar(ProducerToken expected_producer) noexcept
      : expected_producer_(expected_producer) {}
  Sidecar(const Sidecar&) = delete;
  Sidecar& operator=(const Sidecar&) = delete;

  [[nodiscard]] FreeDisposition ObserveFree(
      CompletedObservation observation) noexcept;
  [[nodiscard]] AllocationDisposition ObserveAllocation(
      CompletedObservation observation) noexcept;
  [[nodiscard]] AllocationResult ObserveAllocationWithLineage(
      CompletedObservation observation) noexcept;
  void Close() noexcept;
  [[nodiscard]] Counters Snapshot() const noexcept;

 private:
  struct Tombstone {
    PrivateOwnerToken owner = 0;
    enum class Lineage : std::uint8_t { Unknown, Fresh, Reused } lineage =
        Lineage::Unknown;
  };

  struct ActiveAllocation {
    PrivateOwnerToken owner = 0;
    Tombstone::Lineage lineage = Tombstone::Lineage::Unknown;
  };

  void Refresh() noexcept;

  mutable std::mutex mutex_;
  std::array<Tombstone, kTombstoneCapacity> tombstones_{};
  std::size_t tombstone_size_ = 0;
  std::array<ActiveAllocation, kTombstoneCapacity> active_allocations_{};
  std::size_t active_allocation_size_ = 0;
  ProducerToken expected_producer_ = 0;
  bool closed_ = false;
  Counters counters_{};
};

}  // namespace thps8::allocator_reuse_sidecar_v63
