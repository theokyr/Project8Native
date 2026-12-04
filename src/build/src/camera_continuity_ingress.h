#pragma once
#include "camera_collector_capture.h"
#include "camera_lifecycle_composition.h"
#include "camera_registry_producer_capture.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>

namespace thps8::camera_continuity {
using BoundaryOwner = std::uintptr_t;
enum class EvidenceReason : std::uint8_t {
  ContinuityAvailable,
  StructuralInvalid,
  ProducerOwnerMismatch,
  ContinuityUnavailable,
  PriorDisagreement,
  TableCapacityExhausted,
  UncorrelatedPhysicalRemoval,
  PhysicalAfterInvalidLogicalRetire,
};
enum class EvidenceKind : std::uint8_t {
  Lifecycle,
  CollectorSweep,
  PhysicalRemoval,
};
enum class AssignmentDisposition : std::uint8_t {
  NotAssignment,
  Available,
  ProducerOwnerMismatch,
  StructuralInvalid,
  MissingEntry,
  LogicalRetirePending,
  InvalidLogicalRetire,
  InvalidEntry,
  PriorDisagreement,
};
enum class MissingOwnerTemporal : std::uint8_t {
  FirstUnseen,
  RepeatUnseen,
  PriorRoleH,
  InvalidatedUnavailable,
  Count,
};
struct Evidence {
  EvidenceKind kind = EvidenceKind::Lifecycle;
  camera_lifecycle::Observation observation{};
  camera_collector::SweepObservation collector_sweep{};
  camera_collector::RemovalObservation physical_removal{};
  std::uint64_t sequence = 0;
  std::uint64_t provisional_generation = 0;
  bool continuity_valid = false;
  EvidenceReason reason = EvidenceReason::ContinuityUnavailable;
  AssignmentDisposition assignment_disposition =
      AssignmentDisposition::NotAssignment;
};
enum class AdmitStatus : std::uint8_t { Accepted, Full, Closed };
struct Admission {
  AdmitStatus status = AdmitStatus::Full;
  std::uint64_t sequence = 0;
};
struct CheckedSlot {
  bool valid = false;
  std::uint32_t value = 0;
};
struct PrivateOwnerCohortCounters {
  static constexpr std::size_t kCallerRoleCount = 4;
  static constexpr std::size_t kTemporalCount =
      static_cast<std::size_t>(MissingOwnerTemporal::Count);
  std::array<std::array<std::uint64_t, kTemporalCount>, kCallerRoleCount>
      missing_assignments_by_caller_and_temporal{};
  std::uint64_t missing_assignment_observations = 0;
  std::uint64_t distinct_missing_owners = 0;
  std::array<std::uint64_t, kCallerRoleCount>
      distinct_missing_owners_by_caller{};
  std::uint64_t distinct_role_h_owners = 0;
  std::uint64_t terminal_intersection = 0;
  std::array<std::uint64_t, kCallerRoleCount>
      terminal_intersection_by_caller{};
  std::uint64_t owner_set_overflows = 0;
  std::uint64_t invalidations = 0;
  std::uint64_t temporal_classification_unavailable = 0;
  bool complete = true;
};
enum class RegistryProducerDisposition : std::uint8_t {
  Available,
  ProducerMismatch,
  UnknownCaller,
  DescriptorMissing,
  OwnerUnreadable,
  OwnerNull,
  CensusUnavailable,
  Count,
};
enum class ConfigCandidateLossCause : std::uint8_t {
  StandaloneRoleH,
  StandaloneRoleJ,
  OtherStandalone,
  LogicalRetire,
  AssignmentNonzeroPre,
  PhysicalRemoval,
  BulkInvalidation,
  OverflowOrOther,
  Count,
};
enum class ConfigCandidateLossWitness : std::uint8_t {
  ExactRoleSpecificShape,
  StructuralInvalid,
  ProducerMismatch,
  AuthoritativePhysicalRemoval,
  NonAuthoritativePhysicalRemoval,
  Bulk,
  Count,
};
struct RegistryProducerCorrelationCounters {
  static constexpr std::size_t kRegistryCallerCount = 5;
  static constexpr std::size_t kAssignmentCallerCount = 4;
  static constexpr std::size_t kDispositionCount =
      static_cast<std::size_t>(RegistryProducerDisposition::Count);
  std::array<std::array<std::uint64_t, kDispositionCount>,
             kRegistryCallerCount>
      registry_observations_by_caller_and_disposition{};
  std::uint64_t registry_observations = 0;
  std::array<std::uint64_t, kRegistryCallerCount>
      distinct_registry_owners_by_caller{};
  std::array<std::uint64_t, kAssignmentCallerCount>
      distinct_missing_owners_by_assignment_caller{};
  std::array<std::array<std::uint64_t, kAssignmentCallerCount>,
             kRegistryCallerCount>
      terminal_intersection_by_registry_and_assignment_caller{};
  std::uint64_t owner_set_overflows = 0;
  std::uint64_t invalidations = 0;
  std::uint64_t unavailable = 0;
  bool complete = true;
};
struct PrebindBufferCounters {
  std::uint64_t observed = 0, retained = 0, drained = 0, lost = 0,
                pending = 0, overflow = 0;
  bool integrity = true;
};
struct ConfigBootstrapCounters {
  static constexpr std::size_t kLossCauseCount =
      static_cast<std::size_t>(ConfigCandidateLossCause::Count);
  static constexpr std::size_t kAssignmentCallerCount = 4;
  static constexpr std::size_t kLossWitnessCount =
      static_cast<std::size_t>(ConfigCandidateLossWitness::Count);
  std::uint64_t candidates_observed = 0, candidates_eligible = 0,
                candidates_rejected = 0, candidates_retained = 0,
                candidates_pending = 0,
                candidates_consumed = 0, candidate_duplicates = 0,
                candidate_role_j_preservations = 0,
                bootstrap_admissions = 0,
                bootstrap_assignment_available = 0,
                candidate_invalidations = 0, candidate_losses = 0,
                candidate_overflows = 0, candidates_unmatched = 0,
                config_generations = 0,
                logical_retire_closures = 0,
                physical_removal_closures = 0,
                terminal_config_losses = 0,
                terminal_censored_at_close = 0,
                active_removal_losses = 0,
                canonical_supersessions = 0,
                canonical_bootstrap_collisions = 0,
                closed_rejections = 0,
                lost_candidate_correlations = 0,
                lost_candidate_cohort_overflows = 0,
                lost_candidate_invalidations = 0,
                lost_candidate_unsequenced = 0,
                lost_candidate_owner_reuse_ambiguities = 0,
                lost_candidate_unresolved_terminal = 0,
                loss_to_assignment_distance_min = 0,
                loss_to_assignment_distance_max = 0,
                loss_to_assignment_distance_sum = 0;
  std::array<std::uint64_t, kLossCauseCount> loss_by_cause{};
  std::array<std::array<std::uint64_t, kLossWitnessCount>, kLossCauseCount>
      loss_by_cause_and_witness{};
  std::array<std::array<std::uint64_t, kAssignmentCallerCount>,
             kLossCauseCount>
      lost_candidate_correlations_by_cause_and_assignment_caller{};
  bool complete = true;
  bool lost_candidate_correlation_complete = true;
  bool ingress_closed = false;
};
struct Counters {
  std::uint64_t accepted = 0, dropped = 0, closed = 0, wrong_owner = 0,
                drained = 0, generation_begins = 0, retirements = 0,
                address_restarts = 0, producer_owner_mismatches = 0,
                prior_disagreements = 0, continuity_losses = 0,
                structural_invalid = 0, table_full = 0, epoch_resets = 0,
                unbound_owner_rejections = 0,
                batch_accepted = 0, batch_dropped = 0, batch_closed = 0,
                records_accepted = 0, records_lost = 0,
                complete_sweeps = 0, incomplete_sweeps = 0,
                completed_removals = 0, withheld_removals = 0,
                uncorrelated_removals = 0,
                removals_after_invalid_logical_retire = 0,
                collector_producer_mismatches = 0;
  PrivateOwnerCohortCounters private_owner_cohorts{};
  RegistryProducerCorrelationCounters registry_producer_correlation{};
  PrebindBufferCounters prebind_buffer{};
  ConfigBootstrapCounters config_bootstrap{};
};

class Ingress {
public:
  static constexpr std::size_t kCapacity = 128, kContinuityCapacity = 64;
  static constexpr std::size_t kRegistryCorrelationCapacity = 64;
  static constexpr std::size_t kConfigCandidateCapacity = 64;
  static constexpr std::size_t kLostConfigCandidateCapacity = 64;
  explicit Ingress(BoundaryOwner owner) : owner_(owner) {}
  Admission Submit(camera_lifecycle::Observation observation,
                   std::uint32_t private_owner, CheckedSlot private_pre,
                   CheckedSlot private_post, std::uint32_t private_requested,
                   BoundaryOwner producer) noexcept;
  Admission SubmitCollectorBatch(
      camera_collector::SweepObservation sweep,
      std::span<const camera_collector::PrivateRemovalEnvelope> removals,
      BoundaryOwner producer) noexcept;
  void SubmitRegistryProducer(
      camera_registry_producer::Observation observation,
      std::uint32_t private_owner, BoundaryOwner producer) noexcept;
  std::size_t Drain(BoundaryOwner owner, std::span<Evidence> out) noexcept;
  void Close() noexcept;
  void InvalidatePrebindRegistryCorrelation() noexcept;
  std::size_t Pending() const noexcept;
  Counters SnapshotCounters() const noexcept;

private:
  static constexpr std::size_t kOwnerCohortCapacity = 256;
  enum class EntryPhase : std::uint8_t {
    Active,
    LogicalRetirePending,
    InvalidLogicalRetire,
    Invalid,
  };
  enum class EntryOrigin : std::uint8_t { CanonicalCreate, ConfigBootstrap };
  struct Entry {
    bool used = false;
    std::uint32_t owner = 0, slot = 0;
    std::uint64_t generation = 0;
    EntryPhase phase = EntryPhase::Invalid;
    EntryOrigin origin = EntryOrigin::CanonicalCreate;
    bool terminal_loss_recorded = false;
  };
  struct OwnerCohortEntry {
    std::uint32_t owner = 0;
    std::uint8_t missing_caller_mask = 0;
    bool role_h_seen = false;
    bool intersection_seen = false;
  };
  struct RegistryCorrelationEntry {
    std::uint32_t owner = 0;
    std::uint8_t missing_caller_mask = 0;
    std::uint8_t registry_caller_mask = 0;
  };
  struct ConfigCandidate {
    bool used = false;
    std::uint32_t owner = 0;
  };
  struct LostConfigCandidate {
    bool used = false;
    bool correlated = false;
    std::uint32_t owner = 0;
    ConfigCandidateLossCause cause =
        ConfigCandidateLossCause::OverflowOrOther;
    ConfigCandidateLossWitness witness = ConfigCandidateLossWitness::Bulk;
    std::uint64_t loss_sequence = 0;
  };
  mutable std::mutex mutex_;
  std::array<Evidence, kCapacity> queue_{};
  std::array<Entry, kContinuityCapacity> table_{};
  std::array<OwnerCohortEntry, kOwnerCohortCapacity> owner_cohort_{};
  std::size_t owner_cohort_size_ = 0;
  std::array<RegistryCorrelationEntry, kRegistryCorrelationCapacity>
      registry_correlation_cohort_{};
  std::size_t registry_correlation_cohort_size_ = 0;
  std::array<ConfigCandidate, kConfigCandidateCapacity> config_candidates_{};
  std::array<LostConfigCandidate, kLostConfigCandidateCapacity>
      lost_config_candidates_{};
  std::size_t head_ = 0, size_ = 0;
  std::uint64_t next_sequence_ = 1, next_generation_ = 1;
  BoundaryOwner owner_ = 0;
  bool closed_ = false;
  Counters counters_{};
  void ResetEpoch() noexcept;
  void InvalidatePrivateOwnerCensus() noexcept;
  void InvalidateRegistryProducerCorrelation() noexcept;
  void InvalidateConfigBootstrap() noexcept;
  bool ConsumeConfigCandidate(
      std::uint32_t owner, bool loss,
      ConfigCandidateLossCause cause =
          ConfigCandidateLossCause::OverflowOrOther,
      ConfigCandidateLossWitness witness = ConfigCandidateLossWitness::Bulk,
      std::uint64_t loss_sequence = 0) noexcept;
  void RecordConfigCandidateLoss(std::uint32_t owner,
                                 ConfigCandidateLossCause cause,
                                 ConfigCandidateLossWitness witness,
                                 std::uint64_t loss_sequence) noexcept;
  void InvalidateLostConfigCandidateCorrelation() noexcept;
  void RejectLostConfigCandidateOwnerReuse(std::uint32_t owner) noexcept;
  void CorrelateLostConfigCandidate(std::uint32_t owner,
                                    camera_lifecycle::CallerRole caller,
                                    std::uint64_t assignment_sequence) noexcept;
  void MarkConfigEntryLost(Entry &entry) noexcept;
};
} // namespace thps8::camera_continuity
