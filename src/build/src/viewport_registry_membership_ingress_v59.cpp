#include "viewport_registry_membership_ingress_v59.h"

#include <algorithm>
#include <limits>

namespace thps8::viewport_registry_membership_v59 {

std::size_t Ingress::FindActive(PrivateNodeToken node,
                                PrivateOwnerToken owner) const noexcept {
  for (std::size_t i = 0; i < active_size_; ++i)
    if (active_[i].node == node && active_[i].owner == owner) return i;
  return active_size_;
}

bool Ingress::NodeOrOwnerActive(PrivateNodeToken node,
                                PrivateOwnerToken owner) const noexcept {
  for (std::size_t i = 0; i < active_size_; ++i)
    if (active_[i].node == node || active_[i].owner == owner) return true;
  return false;
}

TombstoneOrientation ClassifyTombstoneOrientation(
    std::span<const PrivatePairView> tombstones, PrivateNodeToken node,
    PrivateOwnerToken owner) noexcept {
  std::size_t exact = 0, node_only = 0, owner_only = 0;
  for (const auto &tombstone : tombstones) {
    const bool node_match = tombstone.node == node;
    const bool owner_match = tombstone.owner == owner;
    exact += node_match && owner_match;
    node_only += node_match && !owner_match;
    owner_only += owner_match && !node_match;
  }
  if (exact != 0 && (node_only != 0 || owner_only != 0))
    return TombstoneOrientation::ExactPlusPartial;
  if (node_only != 0 && owner_only != 0)
    return TombstoneOrientation::SplitPartial;
  if (node_only > 1 || owner_only > 1)
    return TombstoneOrientation::AmbiguousPartial;
  if (node_only == 1) return TombstoneOrientation::NodeOnly;
  if (owner_only == 1) return TombstoneOrientation::OwnerOnly;
  if (exact != 0) return TombstoneOrientation::ExactOnly;
  return TombstoneOrientation::Neither;
}

TombstoneOrientation Ingress::ClassifyTombstoneOrientation(
    PrivateNodeToken node, PrivateOwnerToken owner) const noexcept {
  std::array<PrivatePairView, kTombstoneCapacity> views{};
  for (std::size_t i = 0; i < tombstone_size_; ++i)
    views[i] = {tombstones_[i].node, tombstones_[i].owner};
  return viewport_registry_membership_v59::ClassifyTombstoneOrientation(
      std::span<const PrivatePairView>(views.data(), tombstone_size_), node,
      owner);
}

namespace {
using viewport_registry_generation_tuple_v67::EqualityMask;
using viewport_registry_generation_tuple_v67::ProducerTupleStatus;
using viewport_registry_generation_tuple_v67::CollectorTupleStatus;
using viewport_registry_generation_tuple_v67::ZeroMask;

bool IsPartial(TombstoneOrientation value) noexcept {
  return value == TombstoneOrientation::NodeOnly ||
         value == TombstoneOrientation::OwnerOnly ||
         value == TombstoneOrientation::ExactPlusPartial ||
         value == TombstoneOrientation::SplitPartial ||
         value == TombstoneOrientation::AmbiguousPartial;
}

template <std::size_t N>
std::uint64_t Sum(const std::array<std::uint64_t, N> &values) noexcept {
  std::uint64_t result = 0;
  for (const auto value : values) result += value;
  return result;
}

template <std::size_t N>
bool CheckedSum(const std::array<std::uint64_t, N> &values,
                std::uint64_t &result) noexcept {
  result = 0;
  for (const auto value : values) {
    if (value > std::numeric_limits<std::uint64_t>::max() - result)
      return false;
    result += value;
  }
  return true;
}

bool CheckedEqualSum(std::uint64_t expected, std::uint64_t left,
                     std::uint64_t right) noexcept {
  return right <= std::numeric_limits<std::uint64_t>::max() - left &&
      expected == left + right;
}

bool ProducerStatusIndex(ProducerTupleStatus status,
                         std::size_t &index) noexcept {
  const auto value = static_cast<std::size_t>(status);
  if (value >= static_cast<std::size_t>(ProducerTupleStatus::Count))
    return false;
  index = value;
  return true;
}

bool CollectorStatusIndex(CollectorTupleStatus status,
                          std::size_t &index) noexcept {
  const auto value = static_cast<std::size_t>(status);
  if (value >= static_cast<std::size_t>(CollectorTupleStatus::Count))
    return false;
  index = value;
  return true;
}
}  // namespace

bool EvaluateGenerationTupleStatusEquations(
    const GenerationTupleCensusCounters &census, std::uint64_t admitted,
    std::uint64_t removed) noexcept {
  std::uint64_t insertion_statuses = 0;
  std::uint64_t removal_producer_statuses = 0;
  std::uint64_t removal_collector_statuses = 0;
  if (!CheckedSum(census.insertion_producer_statuses, insertion_statuses) ||
      !CheckedSum(census.removal_producer_statuses,
                  removal_producer_statuses) ||
      !CheckedSum(census.removal_collector_statuses,
                  removal_collector_statuses))
    return false;
  return CheckedEqualSum(admitted, insertion_statuses,
                         census.insertion_producer_status_invalid) &&
      CheckedEqualSum(removed, removal_producer_statuses,
                      census.removal_producer_status_invalid) &&
      CheckedEqualSum(
          census.removal_producer_statuses[
              static_cast<std::size_t>(ProducerTupleStatus::Complete)],
          removal_collector_statuses,
          census.removal_collector_status_invalid) &&
      census.insertion_complete == census.insertion_producer_statuses[
          static_cast<std::size_t>(ProducerTupleStatus::Complete)] &&
      CheckedEqualSum(admitted, census.insertion_complete,
                      census.insertion_incomplete) &&
      census.removal_complete == census.removal_collector_statuses[
          static_cast<std::size_t>(CollectorTupleStatus::Complete)] &&
      CheckedEqualSum(removed, census.removal_complete,
                      census.removal_incomplete);
}

std::size_t Ingress::FindTombstone(PrivateNodeToken node,
                                   PrivateOwnerToken owner) const noexcept {
  for (std::size_t i = 0; i < tombstone_size_; ++i)
    if (tombstones_[i].node == node && tombstones_[i].owner == owner) return i;
  return tombstone_size_;
}

void Ingress::Publish(EventKind kind, std::uint64_t generation,
                      bool correlated) noexcept {
  if (event_size_ == kEventCapacity) {
    ++counters_.event_capacity_loss;
    return;
  }
  events_[(event_head_ + event_size_) % kEventCapacity] = {
      .kind = kind, .event_sequence = next_event_sequence_++,
      .generation = generation, .correlated = correlated};
  ++event_size_;
  ++counters_.events_published;
  ++counters_.events_pending;
}

void Ingress::Refresh() noexcept {
  counters_.active = active_size_;
  counters_.events_pending = event_size_;
  counters_.closed = closed_;
  const bool lifetime = counters_.admitted ==
      counters_.removed + counters_.terminal_censored + counters_.active;
  const bool insertion_partition = counters_.submitted_insertions ==
      counters_.admitted + counters_.rejected_insertions;
  const bool removal_partition = counters_.submitted_removals ==
      counters_.removed + counters_.rejected_removals;
  const bool insertion_rejection_partition = counters_.rejected_insertions ==
      counters_.insertion_rejected_closed +
          counters_.insertion_rejected_incomplete +
          counters_.insertion_rejected_producer +
          counters_.insertion_rejected_collision +
          counters_.insertion_rejected_reuse +
          counters_.insertion_rejected_active_capacity +
          counters_.insertion_rejected_event_capacity;
  const bool removal_rejection_partition = counters_.rejected_removals ==
      counters_.removal_rejected_closed +
          counters_.removal_rejected_incomplete +
          counters_.removal_rejected_producer +
          counters_.removal_rejected_unmatched +
          counters_.removal_rejected_collision +
          counters_.removal_rejected_batch_capacity +
          counters_.removal_rejected_tombstone_capacity +
          counters_.removal_rejected_event_capacity;
  const bool event_partition = counters_.events_published ==
      counters_.events_drained + counters_.events_pending;
  const bool publication = counters_.events_published ==
      counters_.admitted + counters_.removed + counters_.terminal_censored;
  const bool restart_policy = counters_.admitted ==
      counters_.first_use_admitted + counters_.exact_pair_reuse_admitted +
          counters_.allocator_owner_restart_admitted;
  counters_.equations = lifetime && insertion_partition && removal_partition &&
                        insertion_rejection_partition &&
                        removal_rejection_partition && event_partition &&
                        publication && restart_policy;
  counters_.clean = counters_.equations && counters_.collisions == 0 &&
      counters_.incomplete == 0 && counters_.unmatched_removals == 0 &&
      counters_.active_capacity_loss == 0 &&
      counters_.tombstone_capacity_loss == 0 &&
      counters_.event_capacity_loss == 0 && counters_.rejected_closed == 0;
  counters_.clean = counters_.clean && counters_.reuse == 0 &&
      counters_.insertion_producer_mismatches == 0 &&
      counters_.removal_producer_mismatches == 0 &&
      counters_.wrong_owner_drains == 0;
}

void Ingress::RefreshRelationCensus() noexcept {
  std::uint64_t unresolved = 0;
  std::uint64_t orientations = 0;
  for (std::size_t i = 0; i < rejected_entry_size_; ++i)
    unresolved += !rejected_entries_[i].consumed;
  for (const auto count : relation_census_.orientations)
    orientations += count;
  relation_census_.unresolved_rejected_entries = unresolved;
  relation_census_.closed = closed_;
  relation_census_.equations =
      orientations == relation_census_.singleton_partial_rejections &&
      relation_census_.rejected_entries_retained ==
          relation_census_.unique_exact_triple_correlations + unresolved &&
      relation_census_.rejected_entries_retained +
              relation_census_.rejected_entry_capacity_loss ==
          relation_census_.singleton_partial_rejections;
  relation_census_.clean = relation_census_.equations &&
      relation_census_.rejected_entry_capacity_loss == 0 &&
      relation_census_.insertion_relation_invalid == 0 &&
      relation_census_.removal_relation_invalid == 0 &&
      relation_census_.ambiguous_exact_triple_correlations == 0;
}

void Ingress::RefreshGenerationTupleCensus() noexcept {
  auto &census = generation_tuple_census_;
  census.closed = closed_;
  const auto insertion_masks = Sum(census.insertion_zero_masks);
  const auto removal_equality_masks = Sum(census.removal_equality_masks);
  const auto removal_zero_masks = Sum(census.removal_zero_masks);
  const auto restart_masks =
      Sum(census.allocator_owner_restart_equality_masks);
  census.status_equations = EvaluateGenerationTupleStatusEquations(
      census, counters_.admitted, counters_.removed);
  census.status_valid = census.status_equations &&
      census.insertion_producer_status_invalid == 0 &&
      census.removal_producer_status_invalid == 0 &&
      census.removal_collector_status_invalid == 0;
  census.equations =
      counters_.admitted ==
          census.insertion_complete + census.insertion_incomplete &&
      insertion_masks == census.insertion_complete &&
      counters_.removed == removal_equality_masks + census.removal_incomplete &&
      removal_equality_masks == census.removal_complete &&
      removal_zero_masks == census.removal_complete &&
      counters_.allocator_owner_restart_admitted ==
          restart_masks + census.allocator_owner_restart_incomplete;
  census.clean = census.equations && census.closed && active_size_ == 0 &&
      census.insertion_incomplete == 0 && census.removal_incomplete == 0 &&
      census.allocator_owner_restart_incomplete == 0 &&
      removal_equality_masks == census.removal_equality_masks[7];
}

BatchAdmission Ingress::AdmitInsertions(
    std::span<const InsertionInput> batch) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.insertion_batches;
  counters_.submitted_insertions += batch.size();
  if (closed_) {
    counters_.rejected_closed += batch.size();
    counters_.rejected_insertions += batch.size();
    counters_.insertion_rejected_closed += batch.size();
    Refresh();
    return {.status = AdmissionStatus::Closed};
  }
  if (batch.size() > kActiveCapacity) {
    counters_.active_capacity_loss += batch.size();
    counters_.rejected_insertions += batch.size();
    counters_.insertion_rejected_active_capacity += batch.size();
    Refresh();
    return {.status = AdmissionStatus::CapacityLoss};
  }
  for (std::size_t i = 0; i < batch.size(); ++i) {
    if (!batch[i].complete || batch[i].node == 0 || batch[i].owner == 0) {
      ++counters_.incomplete;
      counters_.rejected_insertions += batch.size();
      counters_.insertion_rejected_incomplete += batch.size();
      Refresh();
      return {.status = AdmissionStatus::Invalid};
    }
    if (batch[i].producer != expected_producer_) {
      ++counters_.insertion_producer_mismatches;
      counters_.rejected_insertions += batch.size();
      counters_.insertion_rejected_producer += batch.size();
      Refresh();
      return {.status = AdmissionStatus::Invalid};
    }
  }
  for (const auto &input : batch) {
    if (NodeOrOwnerActive(input.node, input.owner)) {
      ++counters_.collisions;
      counters_.rejected_insertions += batch.size();
      counters_.insertion_rejected_collision += batch.size();
      Refresh();
      return {.status = AdmissionStatus::Collision};
    }
  }
  // Tombstone aliases take precedence over within-batch aliases: the entire
  // transaction is rejected as historical partial reuse even when another
  // member is an otherwise-valid exact restart.
  for (const auto &input : batch) {
    const auto orientation = ClassifyTombstoneOrientation(input.node, input.owner);
    const bool allocator_restart_admitted =
        batch.size() == 1 &&
        orientation == TombstoneOrientation::OwnerOnly &&
        input.allocator_owner_restart_authorized;
    const bool invalid_allocator_authorization =
        input.allocator_owner_restart_authorized &&
        !allocator_restart_admitted;
    if ((IsPartial(orientation) && !allocator_restart_admitted) ||
        invalid_allocator_authorization) {
      ++counters_.reuse;
      counters_.rejected_insertions += batch.size();
      counters_.insertion_rejected_reuse += batch.size();
      if (batch.size() == 1 && IsPartial(orientation)) {
        ++relation_census_.singleton_partial_rejections;
        ++relation_census_.orientations[static_cast<std::size_t>(orientation)];
        if (!input.relation_usable || input.relation_token == 0)
          ++relation_census_.insertion_relation_invalid;
        if (rejected_entry_size_ < rejected_entries_.size()) {
          rejected_entries_[rejected_entry_size_++] = {
              input.node, input.owner, input.relation_token, orientation,
              input.relation_usable && input.relation_token != 0, false};
          ++relation_census_.rejected_entries_retained;
        } else {
          ++relation_census_.rejected_entry_capacity_loss;
        }
        RefreshRelationCensus();
      }
      Refresh();
      return {.status = AdmissionStatus::Reuse};
    }
  }
  for (std::size_t i = 0; i < batch.size(); ++i) {
    for (std::size_t j = 0; j < i; ++j) {
      if (batch[j].node == batch[i].node || batch[j].owner == batch[i].owner) {
        ++counters_.collisions;
        counters_.rejected_insertions += batch.size();
        counters_.insertion_rejected_collision += batch.size();
        Refresh();
        return {.status = AdmissionStatus::Collision};
      }
    }
  }
  if (batch.size() > kActiveCapacity - active_size_ ||
      batch.size() > kEventCapacity - event_size_) {
    if (batch.size() > kActiveCapacity - active_size_)
      counters_.active_capacity_loss += batch.size();
    if (batch.size() > kEventCapacity - event_size_)
      counters_.event_capacity_loss += batch.size();
    counters_.rejected_insertions += batch.size();
    if (batch.size() > kActiveCapacity - active_size_)
      counters_.insertion_rejected_active_capacity += batch.size();
    else
      counters_.insertion_rejected_event_capacity += batch.size();
    Refresh();
    return {.status = AdmissionStatus::CapacityLoss};
  }
  const auto first = next_event_sequence_;
  for (const auto &input : batch) {
    const auto generation = next_generation_++;
    const auto orientation =
        ClassifyTombstoneOrientation(input.node, input.owner);
    const Pair *restart_tombstone = nullptr;
    if (orientation == TombstoneOrientation::OwnerOnly &&
        input.allocator_owner_restart_authorized) {
      for (std::size_t i = 0; i < tombstone_size_; ++i) {
        if (tombstones_[i].owner == input.owner &&
            tombstones_[i].node != input.node) {
          restart_tombstone = &tombstones_[i];
          break;
        }
      }
    }
    if (orientation == TombstoneOrientation::ExactOnly)
      ++counters_.exact_pair_reuse_admitted;
    else if (orientation == TombstoneOrientation::OwnerOnly &&
             input.allocator_owner_restart_authorized)
      ++counters_.allocator_owner_restart_admitted;
    else
      ++counters_.first_use_admitted;
    std::size_t producer_status_index = 0;
    if (ProducerStatusIndex(input.tuple_status, producer_status_index))
      ++generation_tuple_census_
            .insertion_producer_statuses[producer_status_index];
    else
      ++generation_tuple_census_.insertion_producer_status_invalid;
    if (input.tuple_status == ProducerTupleStatus::Complete) {
      ++generation_tuple_census_.insertion_complete;
      ++generation_tuple_census_
            .insertion_zero_masks[ZeroMask(input.generation_tuple)];
    } else {
      ++generation_tuple_census_.insertion_incomplete;
    }
    if (restart_tombstone != nullptr) {
      if (input.tuple_status == ProducerTupleStatus::Complete &&
          restart_tombstone->tuple_status == ProducerTupleStatus::Complete) {
        ++generation_tuple_census_.allocator_owner_restart_equality_masks[
            EqualityMask(restart_tombstone->generation_tuple,
                         input.generation_tuple)];
      } else {
        ++generation_tuple_census_.allocator_owner_restart_incomplete;
      }
    }
    active_[active_size_++] = {input.node, input.owner, generation,
                               input.generation_tuple, input.tuple_status};
    ++counters_.admitted;
    Publish(EventKind::Began, generation, true);
  }
  Refresh();
  RefreshGenerationTupleCensus();
  return {.status = AdmissionStatus::Accepted, .count = batch.size(),
          .first_event_sequence = batch.empty() ? 0 : first};
}

BatchAdmission Ingress::AdmitRemovals(
    std::span<const CollectorRemovalInput> batch) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.removal_batches;
  counters_.submitted_removals += batch.size();
  if (closed_) {
    counters_.rejected_closed += batch.size();
    counters_.rejected_removals += batch.size();
    counters_.removal_rejected_closed += batch.size();
    Refresh();
    return {.status = AdmissionStatus::Closed};
  }
  if (batch.size() > kActiveCapacity) {
    counters_.unmatched_removals += batch.size();
    counters_.rejected_removals += batch.size();
    counters_.removal_rejected_batch_capacity += batch.size();
    Refresh();
    return {.status = AdmissionStatus::CapacityLoss};
  }
  std::array<std::size_t, kActiveCapacity> indices{};
  for (std::size_t i = 0; i < batch.size(); ++i) {
    if (!batch[i].envelope_complete || batch[i].node == 0 || batch[i].owner == 0) {
      ++counters_.incomplete;
      counters_.rejected_removals += batch.size();
      counters_.removal_rejected_incomplete += batch.size();
      Refresh();
      return {.status = AdmissionStatus::Invalid};
    }
    if (batch[i].producer != expected_producer_) {
      ++counters_.removal_producer_mismatches;
      counters_.rejected_removals += batch.size();
      counters_.removal_rejected_producer += batch.size();
      Refresh();
      return {.status = AdmissionStatus::Invalid};
    }
    indices[i] = FindActive(batch[i].node, batch[i].owner);
    if (indices[i] == active_size_) {
      ++counters_.unmatched_removals;
      counters_.rejected_removals += batch.size();
      counters_.removal_rejected_unmatched += batch.size();
      if (batch.size() == 1) {
        ++relation_census_.unmatched_singletons;
        if (!batch[i].relation_complete || batch[i].relation_token == 0) {
          ++relation_census_.removal_relation_invalid;
        } else {
          std::size_t exact_count = 0;
          std::size_t exact_index = rejected_entry_size_;
          std::size_t key_only = 0;
          for (std::size_t j = 0; j < rejected_entry_size_; ++j) {
            const auto &entry = rejected_entries_[j];
            if (entry.consumed || !entry.relation_usable) continue;
            const bool relation = entry.relation_token == batch[i].relation_token;
            const bool triple = relation && entry.node == batch[i].node &&
                                entry.owner == batch[i].owner;
            if (triple) {
              ++exact_count;
              exact_index = j;
            } else if (relation) {
              ++key_only;
            }
          }
          relation_census_.key_only_matches += key_only;
          if (exact_count == 1) {
            rejected_entries_[exact_index].consumed = true;
            ++relation_census_.unique_exact_triple_correlations;
          } else if (exact_count > 1) {
            ++relation_census_.ambiguous_exact_triple_correlations;
          }
        }
        RefreshRelationCensus();
      }
      Refresh();
      return {.status = AdmissionStatus::UnknownRemoval};
    }
    for (std::size_t j = 0; j < i; ++j) {
      if (indices[j] == indices[i]) {
        ++counters_.collisions;
        counters_.rejected_removals += batch.size();
        counters_.removal_rejected_collision += batch.size();
        Refresh();
        return {.status = AdmissionStatus::Collision};
      }
    }
  }
  std::size_t new_tombstones = 0;
  for (const auto &input : batch)
    if (FindTombstone(input.node, input.owner) == tombstone_size_)
      ++new_tombstones;
  if (new_tombstones > kTombstoneCapacity - tombstone_size_ ||
      batch.size() > kEventCapacity - event_size_) {
    if (new_tombstones > kTombstoneCapacity - tombstone_size_)
      counters_.tombstone_capacity_loss += batch.size();
    if (batch.size() > kEventCapacity - event_size_)
      counters_.event_capacity_loss += batch.size();
    counters_.rejected_removals += batch.size();
    if (new_tombstones > kTombstoneCapacity - tombstone_size_)
      counters_.removal_rejected_tombstone_capacity += batch.size();
    else
      counters_.removal_rejected_event_capacity += batch.size();
    Refresh();
    return {.status = AdmissionStatus::CapacityLoss};
  }
  const auto first = next_event_sequence_;
  // Re-find after each erase so the transaction remains exact despite compaction.
  for (const auto &input : batch) {
    const auto index = FindActive(input.node, input.owner);
    const auto pair = active_[index];
    if (FindTombstone(pair.node, pair.owner) == tombstone_size_)
      tombstones_[tombstone_size_++] = pair;
    active_[index] = active_[active_size_ - 1];
    active_[--active_size_] = {};
    ++counters_.removed;
    std::size_t producer_status_index = 0;
    if (ProducerStatusIndex(pair.tuple_status, producer_status_index))
      ++generation_tuple_census_
            .removal_producer_statuses[producer_status_index];
    else
      ++generation_tuple_census_.removal_producer_status_invalid;
    if (pair.tuple_status == ProducerTupleStatus::Complete) {
      std::size_t collector_status_index = 0;
      if (CollectorStatusIndex(input.tuple_status, collector_status_index))
        ++generation_tuple_census_
              .removal_collector_statuses[collector_status_index];
      else
        ++generation_tuple_census_.removal_collector_status_invalid;
    }
    if (pair.tuple_status == ProducerTupleStatus::Complete &&
        input.tuple_status == CollectorTupleStatus::Complete) {
      ++generation_tuple_census_.removal_complete;
      ++generation_tuple_census_.removal_equality_masks[
          EqualityMask(pair.generation_tuple, input.generation_tuple)];
      ++generation_tuple_census_
            .removal_zero_masks[ZeroMask(input.generation_tuple)];
    } else {
      ++generation_tuple_census_.removal_incomplete;
    }
    Publish(EventKind::Removed, pair.generation, true);
  }
  Refresh();
  RefreshGenerationTupleCensus();
  return {.status = AdmissionStatus::Accepted, .count = batch.size(),
          .first_event_sequence = batch.empty() ? 0 : first};
}

void Ingress::Close() noexcept {
  std::lock_guard lock(mutex_);
  if (closed_) return;
  closed_ = true;
  RefreshRelationCensus();
  if (active_size_ > kEventCapacity - event_size_) {
    counters_.event_capacity_loss += active_size_;
    Refresh();
    RefreshGenerationTupleCensus();
    return;
  }
  for (std::size_t i = 0; i < active_size_; ++i) {
    ++counters_.terminal_censored;
    Publish(EventKind::TerminalCensored, active_[i].generation, true);
    active_[i] = {};
  }
  active_size_ = 0;
  Refresh();
  RefreshGenerationTupleCensus();
}

DrainResult Ingress::Drain(BoundaryOwnerToken owner,
                           std::span<PublicEvent> output) noexcept {
  std::lock_guard lock(mutex_);
  if (owner != boundary_owner_) {
    ++counters_.wrong_owner_drains;
    Refresh();
    return {.status = DrainStatus::WrongBoundaryOwner};
  }
  const auto count = std::min(output.size(), event_size_);
  for (std::size_t i = 0; i < count; ++i) {
    output[i] = events_[(event_head_ + i) % kEventCapacity];
    events_[(event_head_ + i) % kEventCapacity] = {};
  }
  event_head_ = (event_head_ + count) % kEventCapacity;
  event_size_ -= count;
  counters_.events_drained += count;
  Refresh();
  return {.status = DrainStatus::Drained, .count = count};
}

Counters Ingress::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}

RelationCensusCounters Ingress::SnapshotRelationCensus() const noexcept {
  std::lock_guard lock(mutex_);
  return relation_census_;
}

GenerationTupleCensusCounters
Ingress::SnapshotGenerationTupleCensus() const noexcept {
  std::lock_guard lock(mutex_);
  return generation_tuple_census_;
}

bool Ingress::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}

}  // namespace thps8::viewport_registry_membership_v59
