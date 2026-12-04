#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>

#include "viewport_registry_generation_tuple_v67.h"

namespace thps8::viewport_registry_membership_v59 {

using PrivateNodeToken = std::uintptr_t;
using PrivateOwnerToken = std::uintptr_t;
using BoundaryOwnerToken = std::uint64_t;

struct InsertionInput {
  PrivateNodeToken node = 0;
  PrivateOwnerToken owner = 0;
  BoundaryOwnerToken producer = 0;
  bool complete = false;
  std::uint32_t relation_token = 0;
  bool relation_usable = false;
  // One-shot proof supplied by the allocator-lineage boundary for this input.
  // It can authorize only a singleton OwnerOnly tombstone restart.
  bool allocator_owner_restart_authorized = false;
  viewport_registry_generation_tuple_v67::OpaqueDescriptorTuple
      generation_tuple{};
  viewport_registry_generation_tuple_v67::ProducerTupleStatus tuple_status =
      viewport_registry_generation_tuple_v67::ProducerTupleStatus::NotObserved;
};

// Standalone representation of the complete collector envelope. Integration
// may translate the collector's native private envelope into this type.
struct CollectorRemovalInput {
  PrivateNodeToken node = 0;
  PrivateOwnerToken owner = 0;
  BoundaryOwnerToken producer = 0;
  bool envelope_complete = false;
  std::uint32_t relation_token = 0;
  bool relation_complete = false;
  viewport_registry_generation_tuple_v67::OpaqueDescriptorTuple
      generation_tuple{};
  viewport_registry_generation_tuple_v67::CollectorTupleStatus tuple_status =
      viewport_registry_generation_tuple_v67::CollectorTupleStatus::NotObserved;
};

struct GenerationTupleCensusCounters {
  static constexpr std::size_t kMaskCount = 8;
  static constexpr std::size_t kProducerStatusCount = 6;
  static constexpr std::size_t kCollectorStatusCount = 5;
  std::array<std::uint64_t, kMaskCount> insertion_zero_masks{};
  std::array<std::uint64_t, kMaskCount> removal_equality_masks{};
  std::array<std::uint64_t, kMaskCount> removal_zero_masks{};
  std::array<std::uint64_t, kMaskCount> allocator_owner_restart_equality_masks{};
  std::array<std::uint64_t, kProducerStatusCount>
      insertion_producer_statuses{};
  std::array<std::uint64_t, kProducerStatusCount>
      removal_producer_statuses{};
  std::array<std::uint64_t, kCollectorStatusCount>
      removal_collector_statuses{};
  std::uint64_t insertion_producer_status_invalid = 0;
  std::uint64_t removal_producer_status_invalid = 0;
  std::uint64_t removal_collector_status_invalid = 0;
  std::uint64_t insertion_complete = 0;
  std::uint64_t insertion_incomplete = 0;
  std::uint64_t removal_incomplete = 0;
  std::uint64_t removal_complete = 0;
  std::uint64_t allocator_owner_restart_incomplete = 0;
  bool closed = false;
  bool equations = true;
  bool clean = false;
  bool status_equations = true;
  bool status_valid = true;
};

[[nodiscard]] bool EvaluateGenerationTupleStatusEquations(
    const GenerationTupleCensusCounters &census, std::uint64_t admitted,
    std::uint64_t removed) noexcept;

enum class TombstoneOrientation : std::uint8_t {
  Neither, ExactOnly, NodeOnly, OwnerOnly, ExactPlusPartial, SplitPartial,
  AmbiguousPartial,
};
struct PrivatePairView {
  PrivateNodeToken node = 0;
  PrivateOwnerToken owner = 0;
};
[[nodiscard]] TombstoneOrientation ClassifyTombstoneOrientation(
    std::span<const PrivatePairView> tombstones, PrivateNodeToken node,
    PrivateOwnerToken owner) noexcept;

struct RelationCensusCounters {
  static constexpr std::size_t kOrientationCount = 7;
  std::array<std::uint64_t, kOrientationCount> orientations{};
  std::uint64_t singleton_partial_rejections = 0;
  std::uint64_t rejected_entries_retained = 0;
  std::uint64_t rejected_entry_capacity_loss = 0;
  std::uint64_t insertion_relation_invalid = 0;
  std::uint64_t unmatched_singletons = 0;
  std::uint64_t removal_relation_invalid = 0;
  std::uint64_t unique_exact_triple_correlations = 0;
  std::uint64_t ambiguous_exact_triple_correlations = 0;
  std::uint64_t key_only_matches = 0;
  std::uint64_t unresolved_rejected_entries = 0;
  bool closed = false;
  bool equations = true;
  bool clean = true;
};

enum class EventKind : std::uint8_t { Began, Removed, TerminalCensored };

// Deliberately contains no node or owner identity.
struct PublicEvent {
  EventKind kind = EventKind::Began;
  std::uint64_t event_sequence = 0;
  std::uint64_t generation = 0;
  bool correlated = false;
};

enum class AdmissionStatus : std::uint8_t {
  Accepted,
  Closed,
  Invalid,
  Collision,
  Reuse,
  UnknownRemoval,
  CapacityLoss,
};

struct BatchAdmission {
  AdmissionStatus status = AdmissionStatus::Invalid;
  std::size_t count = 0;
  std::uint64_t first_event_sequence = 0;
};

enum class DrainStatus : std::uint8_t { Drained, WrongBoundaryOwner };
struct DrainResult {
  DrainStatus status = DrainStatus::WrongBoundaryOwner;
  std::size_t count = 0;
};

struct Counters {
  std::uint64_t insertion_batches = 0;
  std::uint64_t removal_batches = 0;
  std::uint64_t submitted_insertions = 0;
  std::uint64_t submitted_removals = 0;
  std::uint64_t rejected_insertions = 0;
  std::uint64_t rejected_removals = 0;
  // Direction-specific, mutually exclusive rejection dispositions. These
  // partition the rejected totals without exposing private pair identity.
  std::uint64_t insertion_rejected_closed = 0;
  std::uint64_t insertion_rejected_incomplete = 0;
  std::uint64_t insertion_rejected_producer = 0;
  std::uint64_t insertion_rejected_collision = 0;
  std::uint64_t insertion_rejected_reuse = 0;
  std::uint64_t insertion_rejected_active_capacity = 0;
  std::uint64_t insertion_rejected_event_capacity = 0;
  std::uint64_t removal_rejected_closed = 0;
  std::uint64_t removal_rejected_incomplete = 0;
  std::uint64_t removal_rejected_producer = 0;
  std::uint64_t removal_rejected_unmatched = 0;
  std::uint64_t removal_rejected_collision = 0;
  std::uint64_t removal_rejected_batch_capacity = 0;
  std::uint64_t removal_rejected_tombstone_capacity = 0;
  std::uint64_t removal_rejected_event_capacity = 0;
  std::uint64_t admitted = 0;
  std::uint64_t first_use_admitted = 0;
  std::uint64_t exact_pair_reuse_admitted = 0;
  std::uint64_t allocator_owner_restart_admitted = 0;
  std::uint64_t removed = 0;
  std::uint64_t terminal_censored = 0;
  std::uint64_t active = 0;
  std::uint64_t events_published = 0;
  std::uint64_t events_drained = 0;
  std::uint64_t events_pending = 0;
  std::uint64_t reuse = 0;
  std::uint64_t collisions = 0;
  std::uint64_t incomplete = 0;
  std::uint64_t unmatched_removals = 0;
  std::uint64_t active_capacity_loss = 0;
  std::uint64_t tombstone_capacity_loss = 0;
  std::uint64_t event_capacity_loss = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t insertion_producer_mismatches = 0;
  std::uint64_t removal_producer_mismatches = 0;
  std::uint64_t wrong_owner_drains = 0;
  bool closed = false;
  bool equations = true;
  bool clean = true;
};

class Ingress {
 public:
  static constexpr std::size_t kActiveCapacity = 64;
  static constexpr std::size_t kTombstoneCapacity = 64;
  static constexpr std::size_t kEventCapacity = 192;
  static constexpr std::size_t kRejectedEntryCapacity = 64;

  Ingress(BoundaryOwnerToken boundary_owner,
          BoundaryOwnerToken expected_producer) noexcept
      : boundary_owner_(boundary_owner), expected_producer_(expected_producer) {}
  Ingress(const Ingress &) = delete;
  Ingress &operator=(const Ingress &) = delete;

  [[nodiscard]] BatchAdmission AdmitInsertions(
      std::span<const InsertionInput> batch) noexcept;
  [[nodiscard]] BatchAdmission AdmitRemovals(
      std::span<const CollectorRemovalInput> batch) noexcept;
  void Close() noexcept;
  [[nodiscard]] DrainResult Drain(BoundaryOwnerToken owner,
                                  std::span<PublicEvent> output) noexcept;
  [[nodiscard]] Counters SnapshotCounters() const noexcept;
  [[nodiscard]] RelationCensusCounters SnapshotRelationCensus() const noexcept;
  [[nodiscard]] GenerationTupleCensusCounters
  SnapshotGenerationTupleCensus() const noexcept;
  [[nodiscard]] bool Closed() const noexcept;

 private:
  struct Pair {
    PrivateNodeToken node = 0;
    PrivateOwnerToken owner = 0;
    std::uint64_t generation = 0;
    viewport_registry_generation_tuple_v67::OpaqueDescriptorTuple
        generation_tuple{};
    viewport_registry_generation_tuple_v67::ProducerTupleStatus tuple_status =
        viewport_registry_generation_tuple_v67::ProducerTupleStatus::NotObserved;
  };
  [[nodiscard]] std::size_t FindActive(PrivateNodeToken node,
                                       PrivateOwnerToken owner) const noexcept;
  [[nodiscard]] bool NodeOrOwnerActive(PrivateNodeToken node,
                                       PrivateOwnerToken owner) const noexcept;
  [[nodiscard]] TombstoneOrientation ClassifyTombstoneOrientation(
      PrivateNodeToken node, PrivateOwnerToken owner) const noexcept;
  [[nodiscard]] std::size_t FindTombstone(
      PrivateNodeToken node, PrivateOwnerToken owner) const noexcept;
  void Publish(EventKind kind, std::uint64_t generation,
               bool correlated) noexcept;
  void Refresh() noexcept;
  void RefreshRelationCensus() noexcept;
  void RefreshGenerationTupleCensus() noexcept;

  struct RejectedEntry {
    PrivateNodeToken node = 0;
    PrivateOwnerToken owner = 0;
    std::uint32_t relation_token = 0;
    TombstoneOrientation orientation = TombstoneOrientation::Neither;
    bool relation_usable = false;
    bool consumed = false;
  };

  mutable std::mutex mutex_;
  std::array<Pair, kActiveCapacity> active_{};
  std::size_t active_size_ = 0;
  std::array<Pair, kTombstoneCapacity> tombstones_{};
  std::size_t tombstone_size_ = 0;
  std::array<PublicEvent, kEventCapacity> events_{};
  std::size_t event_head_ = 0;
  std::size_t event_size_ = 0;
  std::uint64_t next_event_sequence_ = 1;
  std::uint64_t next_generation_ = 1;
  BoundaryOwnerToken boundary_owner_ = 0;
  BoundaryOwnerToken expected_producer_ = 0;
  bool closed_ = false;
  Counters counters_{};
  std::array<RejectedEntry, kRejectedEntryCapacity> rejected_entries_{};
  std::size_t rejected_entry_size_ = 0;
  RelationCensusCounters relation_census_{};
  GenerationTupleCensusCounters generation_tuple_census_{};
};

}  // namespace thps8::viewport_registry_membership_v59
