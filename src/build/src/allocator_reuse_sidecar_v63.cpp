#include "allocator_reuse_sidecar_v63.h"

namespace thps8::allocator_reuse_sidecar_v63 {

void Sidecar::Refresh() noexcept {
  counters_.outstanding_tombstones = tombstone_size_;
  counters_.unmatched_frees = closed_ ? tombstone_size_ : 0;
  counters_.active_allocations = active_allocation_size_;
  counters_.active_fresh = 0;
  counters_.active_reused = 0;
  for (std::size_t i = 0; i < active_allocation_size_; ++i) {
    if (active_allocations_[i].lineage == Tombstone::Lineage::Fresh)
      ++counters_.active_fresh;
    else if (active_allocations_[i].lineage == Tombstone::Lineage::Reused)
      ++counters_.active_reused;
  }
  counters_.tombstones_from_fresh = 0;
  counters_.tombstones_from_reused = 0;
  counters_.tombstones_from_unknown = 0;
  for (std::size_t i = 0; i < tombstone_size_; ++i) {
    if (tombstones_[i].lineage == Tombstone::Lineage::Fresh)
      ++counters_.tombstones_from_fresh;
    else if (tombstones_[i].lineage == Tombstone::Lineage::Reused)
      ++counters_.tombstones_from_reused;
    else
      ++counters_.tombstones_from_unknown;
  }
  counters_.closed = closed_;
  const bool free_partition =
      counters_.free_observations ==
      counters_.accepted_frees + counters_.rejected_frees;
  const bool allocation_partition =
      counters_.allocation_observations == counters_.fresh_allocations +
          counters_.reuse_correlations + counters_.rejected_allocations;
  const bool tombstone_balance =
      counters_.accepted_frees ==
      counters_.reuse_correlations + counters_.outstanding_tombstones;
  const bool late_partition =
      counters_.rejected_closed ==
      counters_.late_frees + counters_.late_allocations;
  const bool free_rejection_partition =
      counters_.rejected_frees == counters_.free_rejected_invalid +
          counters_.free_rejected_producer +
          counters_.free_rejected_capacity + counters_.free_rejected_closed;
  const bool allocation_rejection_partition =
      counters_.rejected_allocations ==
          counters_.allocation_rejected_invalid +
              counters_.allocation_rejected_producer +
              counters_.allocation_rejected_ambiguous +
              counters_.allocation_rejected_active_collision +
              counters_.allocation_rejected_active_capacity +
              counters_.allocation_rejected_closed;
  const bool duplicate_bound =
      counters_.duplicate_frees <= counters_.accepted_frees;
  const bool ambiguity_requires_duplicate =
      counters_.ambiguous_allocations == 0 || counters_.duplicate_frees != 0;
  const bool aggregate_causes =
      counters_.invalid_observations == counters_.free_rejected_invalid +
          counters_.allocation_rejected_invalid &&
      counters_.producer_mismatches == counters_.free_rejected_producer +
          counters_.allocation_rejected_producer &&
      counters_.capacity_losses == counters_.free_rejected_capacity +
          counters_.allocation_rejected_active_capacity &&
      counters_.ambiguous_allocations ==
          counters_.allocation_rejected_ambiguous;
  const bool terminal_unmatched =
      !closed_ || counters_.unmatched_frees == counters_.outstanding_tombstones;
  const bool active_partition = counters_.active_allocations ==
      counters_.active_fresh + counters_.active_reused;
  const bool tombstone_lineage_partition =
      counters_.outstanding_tombstones == counters_.tombstones_from_fresh +
          counters_.tombstones_from_reused + counters_.tombstones_from_unknown;
  const bool allocation_lineage_balance =
      counters_.fresh_allocations + counters_.reuse_correlations ==
      counters_.frees_closed_fresh + counters_.frees_closed_reused +
          counters_.active_allocations;
  const bool free_lineage_partition = counters_.accepted_frees ==
      counters_.frees_closed_fresh + counters_.frees_closed_reused +
          counters_.orphan_frees;
  const bool fresh_tombstone_balance = counters_.frees_closed_fresh ==
      counters_.reuse_from_fresh + counters_.tombstones_from_fresh;
  const bool reused_tombstone_balance = counters_.frees_closed_reused ==
      counters_.reuse_from_reused + counters_.tombstones_from_reused;
  const bool unknown_tombstone_balance = counters_.orphan_frees ==
      counters_.reuse_from_unknown + counters_.tombstones_from_unknown;
  const bool reuse_lineage_partition = counters_.reuse_correlations ==
      counters_.reuse_from_fresh + counters_.reuse_from_reused +
          counters_.reuse_from_unknown;
  counters_.lineage_equations =
      active_partition && tombstone_lineage_partition &&
      allocation_lineage_balance && free_lineage_partition &&
      fresh_tombstone_balance && reused_tombstone_balance &&
      unknown_tombstone_balance && reuse_lineage_partition;
  counters_.equations = free_partition && allocation_partition &&
                        free_rejection_partition &&
                        allocation_rejection_partition && tombstone_balance &&
                        late_partition && duplicate_bound &&
                        ambiguity_requires_duplicate && aggregate_causes &&
                        terminal_unmatched;
  counters_.clean = counters_.equations && counters_.invalid_observations == 0 &&
      counters_.duplicate_frees == 0 &&
      counters_.ambiguous_allocations == 0 && counters_.capacity_losses == 0 &&
      counters_.active_collisions == 0 &&
      counters_.producer_mismatches == 0 &&
      counters_.rejected_closed == 0 &&
      (!closed_ || counters_.unmatched_frees == 0);
  counters_.lineage_clean = counters_.equations &&
      counters_.lineage_equations && counters_.active_collisions == 0 &&
      counters_.active_capacity_losses == 0 && counters_.orphan_frees == 0 &&
      counters_.reuse_from_unknown == 0 &&
      counters_.tombstones_from_unknown == 0 &&
      counters_.invalid_observations == 0 && counters_.duplicate_frees == 0 &&
      counters_.ambiguous_allocations == 0 && counters_.capacity_losses == 0 &&
      counters_.producer_mismatches == 0 && counters_.rejected_closed == 0 &&
      (!closed_ || counters_.active_allocations == 0);
}

FreeDisposition Sidecar::ObserveFree(
    CompletedObservation observation) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.free_observations;
  if (closed_) {
    ++counters_.rejected_frees;
    ++counters_.rejected_closed;
    ++counters_.late_frees;
    ++counters_.free_rejected_closed;
    Refresh();
    return FreeDisposition::Closed;
  }
  if (observation.owner == 0) {
    ++counters_.rejected_frees;
    ++counters_.invalid_observations;
    ++counters_.free_rejected_invalid;
    Refresh();
    return FreeDisposition::Invalid;
  }
  if (observation.producer != expected_producer_) {
    ++counters_.rejected_frees;
    ++counters_.producer_mismatches;
    ++counters_.free_rejected_producer;
    Refresh();
    return FreeDisposition::ProducerMismatch;
  }
  if (tombstone_size_ == tombstones_.size()) {
    ++counters_.rejected_frees;
    ++counters_.capacity_losses;
    ++counters_.free_rejected_capacity;
    Refresh();
    return FreeDisposition::CapacityLoss;
  }
  bool duplicate = false;
  for (std::size_t i = 0; i < tombstone_size_; ++i)
    duplicate = duplicate || tombstones_[i].owner == observation.owner;
  Tombstone::Lineage lineage = Tombstone::Lineage::Unknown;
  std::size_t active_match = active_allocation_size_;
  for (std::size_t i = 0; i < active_allocation_size_; ++i) {
    if (active_allocations_[i].owner == observation.owner) {
      active_match = i;
      break;
    }
  }
  if (active_match == active_allocation_size_) {
    ++counters_.orphan_frees;
  } else {
    lineage = active_allocations_[active_match].lineage;
    active_allocations_[active_match] =
        active_allocations_[--active_allocation_size_];
    if (lineage == Tombstone::Lineage::Fresh)
      ++counters_.frees_closed_fresh;
    else if (lineage == Tombstone::Lineage::Reused)
      ++counters_.frees_closed_reused;
  }
  tombstones_[tombstone_size_++] = {observation.owner, lineage};
  ++counters_.accepted_frees;
  if (duplicate) ++counters_.duplicate_frees;
  Refresh();
  return duplicate ? FreeDisposition::DuplicateRecorded
                   : FreeDisposition::Recorded;
}

AllocationDisposition Sidecar::ObserveAllocation(
    CompletedObservation observation) noexcept {
  return ObserveAllocationWithLineage(observation).disposition;
}

AllocationResult Sidecar::ObserveAllocationWithLineage(
    CompletedObservation observation) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.allocation_observations;
  if (closed_) {
    ++counters_.rejected_allocations;
    ++counters_.rejected_closed;
    ++counters_.late_allocations;
    ++counters_.allocation_rejected_closed;
    Refresh();
    return {AllocationDisposition::Closed};
  }
  if (observation.owner == 0) {
    ++counters_.rejected_allocations;
    ++counters_.invalid_observations;
    ++counters_.allocation_rejected_invalid;
    Refresh();
    return {AllocationDisposition::Invalid};
  }
  if (observation.producer != expected_producer_) {
    ++counters_.rejected_allocations;
    ++counters_.producer_mismatches;
    ++counters_.allocation_rejected_producer;
    Refresh();
    return {AllocationDisposition::ProducerMismatch};
  }
  for (std::size_t i = 0; i < active_allocation_size_; ++i) {
    if (active_allocations_[i].owner == observation.owner) {
      ++counters_.rejected_allocations;
      ++counters_.active_collisions;
      ++counters_.allocation_rejected_active_collision;
      Refresh();
      return {AllocationDisposition::ActiveCollision};
    }
  }
  if (active_allocation_size_ == active_allocations_.size()) {
    ++counters_.rejected_allocations;
    ++counters_.capacity_losses;
    ++counters_.active_capacity_losses;
    ++counters_.allocation_rejected_active_capacity;
    Refresh();
    return {AllocationDisposition::ActiveCapacityLoss};
  }
  std::size_t match = tombstone_size_;
  std::size_t matches = 0;
  for (std::size_t i = 0; i < tombstone_size_; ++i) {
    if (tombstones_[i].owner == observation.owner) {
      match = i;
      ++matches;
    }
  }
  if (matches == 0) {
    ++counters_.fresh_allocations;
    active_allocations_[active_allocation_size_++] = {
        observation.owner, Tombstone::Lineage::Fresh};
    Refresh();
    return {AllocationDisposition::Fresh};
  }
  if (matches != 1) {
    ++counters_.rejected_allocations;
    ++counters_.ambiguous_allocations;
    ++counters_.allocation_rejected_ambiguous;
    Refresh();
    return {AllocationDisposition::Ambiguous};
  }
  const auto lineage = tombstones_[match].lineage;
  tombstones_[match] = tombstones_[--tombstone_size_];
  ++counters_.reuse_correlations;
  if (lineage == Tombstone::Lineage::Fresh)
    ++counters_.reuse_from_fresh;
  else if (lineage == Tombstone::Lineage::Reused)
    ++counters_.reuse_from_reused;
  else
    ++counters_.reuse_from_unknown;
  active_allocations_[active_allocation_size_++] = {
      observation.owner, Tombstone::Lineage::Reused};
  Refresh();
  return {AllocationDisposition::ReuseCorrelated,
          lineage == Tombstone::Lineage::Fresh ||
              lineage == Tombstone::Lineage::Reused};
}

void Sidecar::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
  Refresh();
}

Counters Sidecar::Snapshot() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}

}  // namespace thps8::allocator_reuse_sidecar_v63
