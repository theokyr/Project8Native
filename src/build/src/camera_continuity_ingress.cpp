#include "camera_continuity_ingress.h"
#include <algorithm>
namespace thps8::camera_continuity {
namespace {
bool StructurallyValid(const camera_lifecycle::Observation &o, CheckedSlot pre,
                       CheckedSlot post, std::uint32_t requested,
                       std::uint32_t owner) noexcept {
  using camera_lifecycle::OuterKind;
  const bool known_caller =
      o.caller == camera_lifecycle::CallerRole::RoleA ||
      o.caller == camera_lifecycle::CallerRole::RoleB ||
      o.caller == camera_lifecycle::CallerRole::RoleC;
  if (o.status != camera_lifecycle::CompositionStatus::Complete ||
      !known_caller ||
      o.owner_present != (owner != 0) || owner == 0 ||
      (post.valid && o.post_zero != (post.value == 0)))
    return false;
  if (o.kind == OuterKind::Create)
    return !o.nested_clear_seen &&
           o.clear_role == camera_lifecycle::ClearRole::Unknown && post.valid &&
           post.value == 0 && o.post_read_valid && o.post_zero &&
           o.postcondition_match;
  if (o.kind == OuterKind::Assignment)
    return o.nested_clear_seen &&
           o.clear_role == camera_lifecycle::ClearRole::RoleD && pre.valid &&
           post.valid && post.value == requested && o.pre_read_valid &&
           o.post_read_valid && o.postcondition_match;
  if (o.kind != OuterKind::LogicalRetire)
    return false;
  return o.nested_clear_seen &&
         o.clear_role == camera_lifecycle::ClearRole::RoleE && pre.valid &&
         post.valid && post.value == 0 && o.pre_read_valid &&
         o.post_read_valid && o.post_zero && o.postcondition_match;
}

bool IsCoherentCollectorPreClear(const camera_lifecycle::Observation &o,
                                 CheckedSlot pre, CheckedSlot post,
                                 std::uint32_t owner,
                                 bool producer_mismatch) noexcept {
  using camera_lifecycle::CallerRole;
  using camera_lifecycle::ClearRole;
  using camera_lifecycle::CompositionStatus;
  using camera_lifecycle::OuterKind;
  return !producer_mismatch && owner != 0 && o.owner_present &&
         o.kind == OuterKind::StandaloneClear &&
         o.caller == CallerRole::Unknown && o.clear_role == ClearRole::RoleJ &&
         o.status == CompositionStatus::OrphanClear && !o.nested_clear_seen &&
         pre.valid && post.valid && o.pre_read_valid && o.post_read_valid &&
         o.post_zero == (post.value == 0) &&
         o.postcondition_match == o.post_zero;
}

bool IsCoherentRoleHStandaloneClear(const camera_lifecycle::Observation &o,
                                    CheckedSlot pre, CheckedSlot post,
                                    std::uint32_t owner,
                                    bool producer_mismatch) noexcept {
  using camera_lifecycle::CallerRole;
  using camera_lifecycle::ClearRole;
  using camera_lifecycle::CompositionStatus;
  using camera_lifecycle::OuterKind;
  return !producer_mismatch && owner != 0 && o.owner_present &&
         o.kind == OuterKind::StandaloneClear &&
         o.caller == CallerRole::Unknown && o.clear_role == ClearRole::RoleH &&
         o.status == CompositionStatus::OrphanClear && !o.nested_clear_seen &&
         pre.valid && post.valid && o.pre_read_valid && o.post_read_valid &&
         post.value == 0 && o.post_zero && o.postcondition_match;
}

constexpr std::size_t CallerIndex(camera_lifecycle::CallerRole caller) noexcept {
  using camera_lifecycle::CallerRole;
  switch (caller) {
    case CallerRole::RoleA: return 0;
    case CallerRole::RoleB: return 1;
    case CallerRole::RoleC: return 2;
    case CallerRole::Unknown: return 3;
  }
  return 3;
}

constexpr std::size_t
RegistryCallerIndex(camera_registry_producer::Caller caller) noexcept {
  using camera_registry_producer::Caller;
  switch (caller) {
    case Caller::CanonicalCreate: return 0;
    case Caller::SetupPrimary: return 1;
    case Caller::SetupSecondary: return 2;
    case Caller::Config: return 3;
    case Caller::Unknown: return 4;
  }
  return 4;
}

bool IsKnownRegistryCaller(camera_registry_producer::Caller caller) noexcept {
  using camera_registry_producer::Caller;
  return caller == Caller::CanonicalCreate || caller == Caller::SetupPrimary ||
         caller == Caller::SetupSecondary || caller == Caller::Config;
}
} // namespace
void Ingress::InvalidatePrivateOwnerCensus() noexcept {
  owner_cohort_ = {};
  owner_cohort_size_ = 0;
  if (counters_.private_owner_cohorts.complete)
    ++counters_.private_owner_cohorts.invalidations;
  counters_.private_owner_cohorts.complete = false;
}
void Ingress::InvalidateRegistryProducerCorrelation() noexcept {
  registry_correlation_cohort_ = {};
  registry_correlation_cohort_size_ = 0;
  auto &correlation = counters_.registry_producer_correlation;
  if (correlation.complete)
    ++correlation.invalidations;
  correlation.complete = false;
}
void Ingress::InvalidateLostConfigCandidateCorrelation() noexcept {
  lost_config_candidates_ = {};
  auto &bootstrap = counters_.config_bootstrap;
  if (bootstrap.lost_candidate_correlation_complete)
    ++bootstrap.lost_candidate_invalidations;
  bootstrap.lost_candidate_correlation_complete = false;
}
void Ingress::RejectLostConfigCandidateOwnerReuse(std::uint32_t owner) noexcept {
  auto &bootstrap = counters_.config_bootstrap;
  if (!bootstrap.lost_candidate_correlation_complete)
    return;
  const bool owner_reused = std::any_of(
      lost_config_candidates_.begin(), lost_config_candidates_.end(),
      [owner](const LostConfigCandidate &candidate) {
        return candidate.used && candidate.owner == owner;
      });
  if (!owner_reused)
    return;
  ++bootstrap.lost_candidate_owner_reuse_ambiguities;
  InvalidateLostConfigCandidateCorrelation();
}
void Ingress::RecordConfigCandidateLoss(
    std::uint32_t owner, ConfigCandidateLossCause cause,
    ConfigCandidateLossWitness witness,
    std::uint64_t loss_sequence) noexcept {
  auto &bootstrap = counters_.config_bootstrap;
  ++bootstrap.candidate_losses;
  ++bootstrap.loss_by_cause[static_cast<std::size_t>(cause)];
  ++bootstrap.loss_by_cause_and_witness[static_cast<std::size_t>(cause)]
                                        [static_cast<std::size_t>(witness)];
  if (loss_sequence == 0)
    ++bootstrap.lost_candidate_unsequenced;
  if (!bootstrap.lost_candidate_correlation_complete)
    return;
  const auto free = std::find_if(
      lost_config_candidates_.begin(), lost_config_candidates_.end(),
      [](const LostConfigCandidate &candidate) { return !candidate.used; });
  if (free == lost_config_candidates_.end()) {
    ++bootstrap.lost_candidate_cohort_overflows;
    InvalidateLostConfigCandidateCorrelation();
    return;
  }
  *free = {.used = true,
           .correlated = false,
           .owner = owner,
           .cause = cause,
           .witness = witness,
           .loss_sequence = loss_sequence};
}
void Ingress::CorrelateLostConfigCandidate(
    std::uint32_t owner, camera_lifecycle::CallerRole caller,
    std::uint64_t assignment_sequence) noexcept {
  auto &bootstrap = counters_.config_bootstrap;
  if (!bootstrap.lost_candidate_correlation_complete)
    return;
  LostConfigCandidate *first = nullptr;
  for (auto &candidate : lost_config_candidates_) {
    if (!candidate.used || candidate.correlated || candidate.owner != owner ||
        candidate.loss_sequence == 0 ||
        candidate.loss_sequence >= assignment_sequence)
      continue;
    if (first == nullptr || candidate.loss_sequence < first->loss_sequence)
      first = &candidate;
  }
  if (first == nullptr)
    return;
  first->correlated = true;
  const auto cause = static_cast<std::size_t>(first->cause);
  const auto assignment_caller = CallerIndex(caller);
  ++bootstrap.lost_candidate_correlations;
  ++bootstrap.lost_candidate_correlations_by_cause_and_assignment_caller
      [cause][assignment_caller];
  const auto distance = assignment_sequence - first->loss_sequence;
  if (bootstrap.lost_candidate_correlations == 1 ||
      distance < bootstrap.loss_to_assignment_distance_min)
    bootstrap.loss_to_assignment_distance_min = distance;
  bootstrap.loss_to_assignment_distance_max =
      std::max(bootstrap.loss_to_assignment_distance_max, distance);
  bootstrap.loss_to_assignment_distance_sum += distance;
}
bool Ingress::ConsumeConfigCandidate(std::uint32_t owner, bool loss,
                                     ConfigCandidateLossCause cause,
                                     ConfigCandidateLossWitness witness,
                                     std::uint64_t loss_sequence) noexcept {
  if (owner == 0)
    return false;
  for (auto &candidate : config_candidates_) {
    if (candidate.used && candidate.owner == owner) {
      candidate = {};
      auto &bootstrap = counters_.config_bootstrap;
      if (bootstrap.candidates_pending != 0)
        --bootstrap.candidates_pending;
      if (loss)
        RecordConfigCandidateLoss(owner, cause, witness, loss_sequence);
      return true;
    }
  }
  return false;
}
void Ingress::InvalidateConfigBootstrap() noexcept {
  auto &bootstrap = counters_.config_bootstrap;
  for (const auto &candidate : config_candidates_) {
    if (candidate.used) {
      RecordConfigCandidateLoss(candidate.owner,
                                ConfigCandidateLossCause::BulkInvalidation,
                                ConfigCandidateLossWitness::Bulk,
                                0);
    }
  }
  config_candidates_ = {};
  bootstrap.candidates_pending = 0;
  if (bootstrap.complete)
    ++bootstrap.candidate_invalidations;
  bootstrap.complete = false;
}
void Ingress::MarkConfigEntryLost(Entry &entry) noexcept {
  if (entry.origin != EntryOrigin::ConfigBootstrap ||
      entry.terminal_loss_recorded)
    return;
  entry.terminal_loss_recorded = true;
  ++counters_.config_bootstrap.terminal_config_losses;
  InvalidateConfigBootstrap();
}
void Ingress::ResetEpoch() noexcept {
  table_ = {};
  InvalidateLostConfigCandidateCorrelation();
  InvalidatePrivateOwnerCensus();
  InvalidateRegistryProducerCorrelation();
  InvalidateConfigBootstrap();
  ++counters_.epoch_resets;
}
Admission Ingress::Submit(camera_lifecycle::Observation o, std::uint32_t owner,
                          CheckedSlot pre, CheckedSlot post,
                          std::uint32_t requested,
                          BoundaryOwner producer) noexcept {
  std::lock_guard lock(mutex_);
  if (closed_) {
    ++counters_.closed;
    return {AdmitStatus::Closed, 0};
  }
  if (size_ == kCapacity) {
    ++counters_.dropped;
    ++counters_.continuity_losses;
    ResetEpoch();
    return {AdmitStatus::Full, 0};
  }
  Entry *entry = nullptr, *free = nullptr;
  for (auto &candidate : table_) {
    if (candidate.used && candidate.owner == owner)
      entry = &candidate;
    if (!candidate.used && free == nullptr)
      free = &candidate;
  }
  const bool structural = StructurallyValid(o, pre, post, requested, owner);
  const bool producer_mismatch = producer == 0 || producer != owner_;
  if (!structural)
    ++counters_.structural_invalid;
  if (producer_mismatch)
    ++counters_.producer_owner_mismatches;
  const bool invalid = !structural || producer_mismatch;
  if (o.kind == camera_lifecycle::OuterKind::Create && !invalid)
    RejectLostConfigCandidateOwnerReuse(owner);
  if (o.kind == camera_lifecycle::OuterKind::Assignment && structural &&
      !producer_mismatch)
    CorrelateLostConfigCandidate(owner, o.caller, next_sequence_);
  if (o.kind == camera_lifecycle::OuterKind::LogicalRetire) {
    const auto witness = producer_mismatch
                             ? ConfigCandidateLossWitness::ProducerMismatch
                             : (structural
                                    ? ConfigCandidateLossWitness::ExactRoleSpecificShape
                                    : ConfigCandidateLossWitness::StructuralInvalid);
    ConsumeConfigCandidate(owner, true,
                           ConfigCandidateLossCause::LogicalRetire,
                           witness,
                           next_sequence_);
  } else if (o.kind == camera_lifecycle::OuterKind::StandaloneClear) {
    auto cause = ConfigCandidateLossCause::OtherStandalone;
    if (o.clear_role == camera_lifecycle::ClearRole::RoleH)
      cause = ConfigCandidateLossCause::StandaloneRoleH;
    else if (o.clear_role == camera_lifecycle::ClearRole::RoleJ)
      cause = ConfigCandidateLossCause::StandaloneRoleJ;
    const bool exact_role_shape =
        (o.clear_role == camera_lifecycle::ClearRole::RoleH &&
         IsCoherentRoleHStandaloneClear(o, pre, post, owner,
                                        producer_mismatch)) ||
        (o.clear_role == camera_lifecycle::ClearRole::RoleJ &&
         IsCoherentCollectorPreClear(o, pre, post, owner,
                                     producer_mismatch));
    const auto witness = producer_mismatch
                             ? ConfigCandidateLossWitness::ProducerMismatch
                             : (exact_role_shape
                                    ? ConfigCandidateLossWitness::ExactRoleSpecificShape
                                    : ConfigCandidateLossWitness::StructuralInvalid);
    const bool matching_candidate_pending = std::any_of(
        config_candidates_.begin(), config_candidates_.end(),
        [owner](const ConfigCandidate &candidate) {
          return candidate.used && candidate.owner == owner;
        });
    const bool preserve_config_candidate =
        o.clear_role == camera_lifecycle::ClearRole::RoleJ &&
        exact_role_shape && matching_candidate_pending;
    if (preserve_config_candidate) {
      ++counters_.config_bootstrap.candidate_role_j_preservations;
    } else {
      ConsumeConfigCandidate(owner, true, cause, witness, next_sequence_);
    }
  }

  // A valid assignment may establish continuity from an exact, earlier
  // Config producer observation.  The candidate is private, bounded, and
  // consumed under this same mutex, so no synthetic public evidence or
  // resurrection window is introduced.
  bool config_bootstrap_admitted = false;
  if (o.kind == camera_lifecycle::OuterKind::Assignment && structural &&
      !producer_mismatch && entry == nullptr &&
      counters_.config_bootstrap.complete) {
    bool has_candidate = false;
    for (const auto &candidate : config_candidates_) {
      if (candidate.used && candidate.owner == owner) {
        has_candidate = true;
        break;
      }
    }
    if (has_candidate) {
      if (pre.value != 0) {
        ConsumeConfigCandidate(
            owner, true, ConfigCandidateLossCause::AssignmentNonzeroPre,
            ConfigCandidateLossWitness::ExactRoleSpecificShape,
            next_sequence_);
        InvalidateConfigBootstrap();
      } else if (free == nullptr) {
        InvalidateConfigBootstrap();
      } else {
        ConsumeConfigCandidate(owner, false);
        ++counters_.config_bootstrap.candidates_consumed;
        *free = {true, owner, 0, next_generation_++, EntryPhase::Active,
                 EntryOrigin::ConfigBootstrap};
        entry = free;
        config_bootstrap_admitted = true;
        ++counters_.generation_begins;
        ++counters_.config_bootstrap.bootstrap_admissions;
        ++counters_.config_bootstrap.config_generations;
      }
    }
  }
  AssignmentDisposition assignment_disposition =
      AssignmentDisposition::NotAssignment;
  if (o.kind == camera_lifecycle::OuterKind::Assignment) {
    if (producer_mismatch)
      assignment_disposition = AssignmentDisposition::ProducerOwnerMismatch;
    else if (!structural)
      assignment_disposition = AssignmentDisposition::StructuralInvalid;
    else if (entry == nullptr)
      assignment_disposition = AssignmentDisposition::MissingEntry;
    else if (entry->phase == EntryPhase::LogicalRetirePending)
      assignment_disposition = AssignmentDisposition::LogicalRetirePending;
    else if (entry->phase == EntryPhase::InvalidLogicalRetire)
      assignment_disposition = AssignmentDisposition::InvalidLogicalRetire;
    else if (entry->phase == EntryPhase::Invalid)
      assignment_disposition = AssignmentDisposition::InvalidEntry;
    else if (entry->slot != pre.value)
      assignment_disposition = AssignmentDisposition::PriorDisagreement;
    else
      assignment_disposition = AssignmentDisposition::Available;
  }
  if (config_bootstrap_admitted &&
      assignment_disposition == AssignmentDisposition::Available)
    ++counters_.config_bootstrap.bootstrap_assignment_available;

  auto &cohorts = counters_.private_owner_cohorts;
  OwnerCohortEntry *cohort_entry = nullptr;
  if (cohorts.complete) {
    const auto found = std::find_if(
        owner_cohort_.begin(), owner_cohort_.begin() + owner_cohort_size_,
        [owner](const OwnerCohortEntry &candidate) {
          return candidate.owner == owner;
        });
    if (found != owner_cohort_.begin() + owner_cohort_size_)
      cohort_entry = &*found;
  }
  const auto ensure_cohort_entry = [&]() noexcept -> OwnerCohortEntry * {
    if (cohort_entry != nullptr || !cohorts.complete)
      return cohort_entry;
    if (owner_cohort_size_ == owner_cohort_.size()) {
      ++cohorts.owner_set_overflows;
      InvalidatePrivateOwnerCensus();
      return nullptr;
    }
    cohort_entry = &owner_cohort_[owner_cohort_size_++];
    cohort_entry->owner = owner;
    return cohort_entry;
  };

  // Diagnostic precedence is independent of reducer mutation. Any RoleH-
  // shaped observation must first satisfy the exact checked/public zero-post
  // contract; malformed or wrong-producer candidates invalidate the census.
  // MissingEntry is then prior_role_h, repeat_unseen for this caller, or
  // first_unseen for this caller. Once invalidated, every later MissingEntry
  // is explicitly unavailable, preserving the public accounting equation.
  const bool role_h_shaped =
      o.clear_role == camera_lifecycle::ClearRole::RoleH;
  if (role_h_shaped) {
    if (!IsCoherentRoleHStandaloneClear(o, pre, post, owner,
                                        producer_mismatch)) {
      InvalidatePrivateOwnerCensus();
      cohort_entry = nullptr;
    } else if (cohorts.complete) {
      cohort_entry = ensure_cohort_entry();
      if (cohort_entry != nullptr && !cohort_entry->role_h_seen) {
        cohort_entry->role_h_seen = true;
        ++cohorts.distinct_role_h_owners;
        if (cohort_entry->missing_caller_mask != 0) {
          cohort_entry->intersection_seen = true;
          ++cohorts.terminal_intersection;
        }
        for (std::size_t caller = 0;
             caller < PrivateOwnerCohortCounters::kCallerRoleCount; ++caller) {
          if ((cohort_entry->missing_caller_mask & (1u << caller)) != 0) {
            ++cohorts.terminal_intersection_by_caller[caller];
          }
        }
      }
    }
  }
  if (assignment_disposition == AssignmentDisposition::MissingEntry) {
    ++cohorts.missing_assignment_observations;
    const auto caller = CallerIndex(o.caller);
    MissingOwnerTemporal temporal = MissingOwnerTemporal::InvalidatedUnavailable;
    if (!cohorts.complete) {
      ++cohorts.temporal_classification_unavailable;
    } else {
      cohort_entry = ensure_cohort_entry();
      if (cohort_entry == nullptr) {
        ++cohorts.temporal_classification_unavailable;
      } else {
        const auto caller_bit = static_cast<std::uint8_t>(1u << caller);
        const bool prior_missing =
            (cohort_entry->missing_caller_mask & caller_bit) != 0;
        if (cohort_entry->role_h_seen)
          temporal = MissingOwnerTemporal::PriorRoleH;
        else if (prior_missing)
          temporal = MissingOwnerTemporal::RepeatUnseen;
        else
          temporal = MissingOwnerTemporal::FirstUnseen;
        if (!prior_missing) {
          if (cohort_entry->missing_caller_mask == 0)
            ++cohorts.distinct_missing_owners;
          cohort_entry->missing_caller_mask |= caller_bit;
          ++cohorts.distinct_missing_owners_by_caller[caller];
          if (cohort_entry->role_h_seen) {
            if (!cohort_entry->intersection_seen) {
              cohort_entry->intersection_seen = true;
              ++cohorts.terminal_intersection;
            }
            ++cohorts.terminal_intersection_by_caller[caller];
          }
        }
      }
    }
    ++cohorts.missing_assignments_by_caller_and_temporal
        [caller][static_cast<std::size_t>(temporal)];

    auto &correlation = counters_.registry_producer_correlation;
    if (!correlation.complete) {
      ++correlation.unavailable;
    } else {
      RegistryCorrelationEntry *correlation_entry = nullptr;
      const auto found = std::find_if(
          registry_correlation_cohort_.begin(),
          registry_correlation_cohort_.begin() +
              registry_correlation_cohort_size_,
          [owner](const RegistryCorrelationEntry &candidate) {
            return candidate.owner == owner;
          });
      if (found != registry_correlation_cohort_.begin() +
                       registry_correlation_cohort_size_) {
        correlation_entry = &*found;
      } else if (registry_correlation_cohort_size_ ==
                 registry_correlation_cohort_.size()) {
        ++correlation.owner_set_overflows;
        InvalidateRegistryProducerCorrelation();
        ++correlation.unavailable;
      } else {
        correlation_entry =
            &registry_correlation_cohort_[registry_correlation_cohort_size_++];
        correlation_entry->owner = owner;
      }
      if (correlation_entry != nullptr) {
        const auto assignment_bit =
            static_cast<std::uint8_t>(1u << caller);
        if ((correlation_entry->missing_caller_mask & assignment_bit) == 0) {
          correlation_entry->missing_caller_mask |= assignment_bit;
          ++correlation.distinct_missing_owners_by_assignment_caller[caller];
          for (std::size_t registry_caller = 0;
               registry_caller <
               RegistryProducerCorrelationCounters::kRegistryCallerCount;
               ++registry_caller) {
            if ((correlation_entry->registry_caller_mask &
                 (1u << registry_caller)) != 0) {
              ++correlation
                    .terminal_intersection_by_registry_and_assignment_caller
                        [registry_caller][caller];
            }
          }
        }
      }
    }
  }
  EvidenceReason reason = EvidenceReason::ContinuityAvailable;
  if (producer_mismatch)
    reason = EvidenceReason::ProducerOwnerMismatch;
  else if (!structural)
    reason = EvidenceReason::StructuralInvalid;
  const bool collector_pre_clear =
      IsCoherentCollectorPreClear(o, pre, post, owner, producer_mismatch);
  if (invalid) {
    ++counters_.continuity_losses;
    if (collector_pre_clear && entry) {
      if (entry->slot != pre.value) {
        entry->phase = EntryPhase::Invalid;
        MarkConfigEntryLost(*entry);
        ++counters_.prior_disagreements;
      } else if (entry->phase == EntryPhase::LogicalRetirePending &&
                 post.value != 0) {
        entry->phase = EntryPhase::Invalid;
        MarkConfigEntryLost(*entry);
      } else
        entry->slot = post.value;
    } else if (owner == 0)
      ResetEpoch();
    else if (entry) {
      entry->phase = o.kind == camera_lifecycle::OuterKind::LogicalRetire
                         ? EntryPhase::InvalidLogicalRetire
                         : EntryPhase::Invalid;
      MarkConfigEntryLost(*entry);
    }
  }
  bool valid = !invalid;
  std::uint64_t generation = entry ? entry->generation : 0;
  if (o.kind == camera_lifecycle::OuterKind::Create && valid) {
    if (ConsumeConfigCandidate(owner, false))
      ++counters_.config_bootstrap.canonical_supersessions;
    if (entry) {
      if (entry->origin == EntryOrigin::ConfigBootstrap) {
        ++counters_.config_bootstrap.canonical_bootstrap_collisions;
        MarkConfigEntryLost(*entry);
      }
      ++counters_.address_restarts;
      entry->phase = EntryPhase::Invalid;
    } else
      entry = free;
    if (entry == nullptr) {
      valid = false;
      reason = EvidenceReason::TableCapacityExhausted;
      ++counters_.table_full;
      ++counters_.continuity_losses;
      ResetEpoch();
    } else {
      *entry = {true, owner, post.value, next_generation_++,
                EntryPhase::Active, EntryOrigin::CanonicalCreate};
      generation = entry->generation;
      ++counters_.generation_begins;
    }
  } else if (!valid || !entry || entry->phase != EntryPhase::Active) {
    if (valid && entry) {
      entry->phase = EntryPhase::Invalid;
      MarkConfigEntryLost(*entry);
    }
    if (valid)
      ++counters_.continuity_losses;
    valid = false;
    if (reason == EvidenceReason::ContinuityAvailable)
      reason = EvidenceReason::ContinuityUnavailable;
  } else if (entry->slot != pre.value) {
    valid = false;
    reason = EvidenceReason::PriorDisagreement;
    entry->phase = EntryPhase::Invalid;
    MarkConfigEntryLost(*entry);
    ++counters_.prior_disagreements;
    ++counters_.continuity_losses;
  } else if (o.kind == camera_lifecycle::OuterKind::LogicalRetire) {
    generation = entry->generation;
    entry->slot = post.value;
    entry->phase = EntryPhase::LogicalRetirePending;
    if (entry->origin == EntryOrigin::ConfigBootstrap)
      ++counters_.config_bootstrap.logical_retire_closures;
  } else {
    entry->slot = post.value;
  }
  const auto sequence = next_sequence_++;
  queue_[(head_ + size_) % kCapacity] = {.kind = EvidenceKind::Lifecycle,
                                         .observation = o,
                                         .sequence = sequence,
                                         .provisional_generation =
                                             valid ? generation : 0,
                                         .continuity_valid = valid,
                                         .reason = reason,
                                         .assignment_disposition =
                                             assignment_disposition};
  ++size_;
  ++counters_.accepted;
  return {AdmitStatus::Accepted, sequence};
}
void Ingress::SubmitRegistryProducer(
    camera_registry_producer::Observation observation,
    std::uint32_t owner, BoundaryOwner producer) noexcept {
  std::lock_guard lock(mutex_);
  auto &correlation = counters_.registry_producer_correlation;
  ++correlation.registry_observations;
  const auto caller = RegistryCallerIndex(observation.caller);

  if (closed_) {
    if (observation.caller == camera_registry_producer::Caller::Config) {
      auto &bootstrap = counters_.config_bootstrap;
      ++bootstrap.candidates_observed;
      ++bootstrap.candidates_rejected;
      ++bootstrap.closed_rejections;
      InvalidateConfigBootstrap();
    }
    ++correlation.unavailable;
    ++correlation.registry_observations_by_caller_and_disposition
        [caller][static_cast<std::size_t>(
                     RegistryProducerDisposition::CensusUnavailable)];
    return;
  }

  RegistryProducerDisposition disposition =
      RegistryProducerDisposition::Available;
  if (producer == 0 || producer != owner_)
    disposition = RegistryProducerDisposition::ProducerMismatch;
  else if (!IsKnownRegistryCaller(observation.caller))
    disposition = RegistryProducerDisposition::UnknownCaller;
  else if (!observation.descriptor_present)
    disposition = RegistryProducerDisposition::DescriptorMissing;
  else if (!observation.post_read_valid)
    disposition = RegistryProducerDisposition::OwnerUnreadable;
  else if (!observation.owner_present || owner == 0)
    disposition = RegistryProducerDisposition::OwnerNull;
  else if (!correlation.complete)
    disposition = RegistryProducerDisposition::CensusUnavailable;

  if (disposition != RegistryProducerDisposition::Available) {
    if (observation.caller == camera_registry_producer::Caller::Config) {
      ++counters_.config_bootstrap.candidates_observed;
      ++counters_.config_bootstrap.candidates_rejected;
      InvalidateConfigBootstrap();
    }
    if (disposition == RegistryProducerDisposition::CensusUnavailable) {
      ++correlation.unavailable;
    } else {
      InvalidateRegistryProducerCorrelation();
    }
    ++correlation.registry_observations_by_caller_and_disposition
        [caller][static_cast<std::size_t>(disposition)];
    return;
  }

  if (observation.caller == camera_registry_producer::Caller::Config) {
    auto &bootstrap = counters_.config_bootstrap;
    ++bootstrap.candidates_observed;
    if (!observation.slot_read_valid || !observation.slot_zero ||
        !bootstrap.complete) {
      ++bootstrap.candidates_rejected;
    } else {
      ++bootstrap.candidates_eligible;
      const auto duplicate = std::find_if(
          config_candidates_.begin(), config_candidates_.end(),
          [owner](const ConfigCandidate &candidate) {
            return candidate.used && candidate.owner == owner;
          });
      if (duplicate != config_candidates_.end()) {
        ++bootstrap.candidate_duplicates;
      } else {
        const auto free_candidate = std::find_if(
            config_candidates_.begin(), config_candidates_.end(),
            [](const ConfigCandidate &candidate) { return !candidate.used; });
        if (free_candidate == config_candidates_.end()) {
          ++bootstrap.candidate_overflows;
          ++bootstrap.candidates_retained;
          RecordConfigCandidateLoss(
              owner, ConfigCandidateLossCause::OverflowOrOther,
              ConfigCandidateLossWitness::Bulk,
              0);
          InvalidateConfigBootstrap();
        } else {
          RejectLostConfigCandidateOwnerReuse(owner);
          *free_candidate = {true, owner};
          ++bootstrap.candidates_retained;
          ++bootstrap.candidates_pending;
        }
      }
    }
  } else if (observation.caller ==
             camera_registry_producer::Caller::CanonicalCreate) {
    RejectLostConfigCandidateOwnerReuse(owner);
    if (ConsumeConfigCandidate(owner, false))
      ++counters_.config_bootstrap.canonical_supersessions;
  }

  RegistryCorrelationEntry *entry = nullptr;
  const auto found = std::find_if(
      registry_correlation_cohort_.begin(),
      registry_correlation_cohort_.begin() +
          registry_correlation_cohort_size_,
      [owner](const RegistryCorrelationEntry &candidate) {
        return candidate.owner == owner;
      });
  if (found != registry_correlation_cohort_.begin() +
                   registry_correlation_cohort_size_) {
    entry = &*found;
  } else if (registry_correlation_cohort_size_ ==
             registry_correlation_cohort_.size()) {
    ++correlation.owner_set_overflows;
    InvalidateRegistryProducerCorrelation();
    ++correlation.unavailable;
    disposition = RegistryProducerDisposition::CensusUnavailable;
  } else {
    entry = &registry_correlation_cohort_[registry_correlation_cohort_size_++];
    entry->owner = owner;
  }

  if (entry != nullptr) {
    const auto registry_bit = static_cast<std::uint8_t>(1u << caller);
    if ((entry->registry_caller_mask & registry_bit) == 0) {
      entry->registry_caller_mask |= registry_bit;
      ++correlation.distinct_registry_owners_by_caller[caller];
      for (std::size_t assignment_caller = 0;
           assignment_caller <
           RegistryProducerCorrelationCounters::kAssignmentCallerCount;
           ++assignment_caller) {
        if ((entry->missing_caller_mask & (1u << assignment_caller)) != 0) {
          ++correlation
                .terminal_intersection_by_registry_and_assignment_caller
                    [caller][assignment_caller];
        }
      }
    }
  }
  ++correlation.registry_observations_by_caller_and_disposition
      [caller][static_cast<std::size_t>(disposition)];
}
Admission Ingress::SubmitCollectorBatch(
    camera_collector::SweepObservation sweep,
    std::span<const camera_collector::PrivateRemovalEnvelope> removals,
    BoundaryOwner producer) noexcept {
  std::lock_guard lock(mutex_);
  const std::size_t record_count = 1 + removals.size();
  if (closed_) {
    ++counters_.batch_closed;
    counters_.records_lost += record_count;
    return {AdmitStatus::Closed, 0};
  }
  if (record_count > kCapacity - size_) {
    ++counters_.batch_dropped;
    counters_.records_lost += record_count;
    ++counters_.continuity_losses;
    ResetEpoch();
    return {AdmitStatus::Full, 0};
  }

  const bool producer_mismatch = producer == 0 || producer != owner_;
  if (producer_mismatch)
    ++counters_.collector_producer_mismatches;
  if (sweep.complete)
    ++counters_.complete_sweeps;
  else
    ++counters_.incomplete_sweeps;

  const auto first_sequence = next_sequence_;
  const bool sweep_valid = sweep.complete && !producer_mismatch;
  queue_[(head_ + size_) % kCapacity] = {
      .kind = EvidenceKind::CollectorSweep,
      .collector_sweep = sweep,
      .sequence = next_sequence_++,
      .continuity_valid = sweep_valid,
      .reason = producer_mismatch
                    ? EvidenceReason::ProducerOwnerMismatch
                    : (sweep.complete ? EvidenceReason::ContinuityAvailable
                                      : EvidenceReason::StructuralInvalid)};
  ++size_;

  for (const auto &envelope : removals) {
    Entry *entry = nullptr;
    for (auto &candidate : table_) {
      if (candidate.used && candidate.owner == envelope.private_owner) {
        entry = &candidate;
        break;
      }
    }

    bool continuity_valid = false;
    std::uint64_t generation = entry ? entry->generation : 0;
    EvidenceReason reason = EvidenceReason::StructuralInvalid;
    const bool authoritative =
        sweep.complete &&
        envelope.observation.status ==
            camera_collector::RemovalStatus::Complete &&
            !producer_mismatch;
    ConsumeConfigCandidate(envelope.private_owner, true,
                           ConfigCandidateLossCause::PhysicalRemoval,
                           authoritative
                               ? ConfigCandidateLossWitness::
                                     AuthoritativePhysicalRemoval
                               : ConfigCandidateLossWitness::
                                     NonAuthoritativePhysicalRemoval,
                           next_sequence_);
    if (!authoritative) {
      ++counters_.withheld_removals;
      reason = producer_mismatch ? EvidenceReason::ProducerOwnerMismatch
                                 : EvidenceReason::StructuralInvalid;
    } else if (entry == nullptr) {
      ++counters_.uncorrelated_removals;
      reason = EvidenceReason::UncorrelatedPhysicalRemoval;
    } else if (entry->phase == EntryPhase::Active) {
      ++counters_.uncorrelated_removals;
      reason = EvidenceReason::UncorrelatedPhysicalRemoval;
      if (entry->origin == EntryOrigin::ConfigBootstrap) {
        entry->used = false;
        ++counters_.continuity_losses;
        ++counters_.config_bootstrap.active_removal_losses;
        MarkConfigEntryLost(*entry);
      }
    } else if (entry->phase == EntryPhase::InvalidLogicalRetire) {
      ++counters_.removals_after_invalid_logical_retire;
      reason = EvidenceReason::PhysicalAfterInvalidLogicalRetire;
      entry->used = false;
    } else if (entry->phase == EntryPhase::Invalid) {
      ++counters_.uncorrelated_removals;
      reason = EvidenceReason::UncorrelatedPhysicalRemoval;
      entry->used = false;
    } else {
      ++counters_.completed_removals;
      ++counters_.retirements;
      continuity_valid = true;
      reason = EvidenceReason::ContinuityAvailable;
      entry->used = false;
      if (entry->origin == EntryOrigin::ConfigBootstrap &&
          !entry->terminal_loss_recorded)
        ++counters_.config_bootstrap.physical_removal_closures;
    }

    queue_[(head_ + size_) % kCapacity] = {
        .kind = EvidenceKind::PhysicalRemoval,
        .physical_removal = envelope.observation,
        .sequence = next_sequence_++,
        .provisional_generation = generation,
        .continuity_valid = continuity_valid,
        .reason = reason};
    ++size_;
  }
  ++counters_.batch_accepted;
  counters_.records_accepted += record_count;
  return {AdmitStatus::Accepted, first_sequence};
}
std::size_t Ingress::Drain(BoundaryOwner owner,
                           std::span<Evidence> out) noexcept {
  std::lock_guard lock(mutex_);
  if (owner == 0 || owner_ == 0 || owner != owner_) {
    ++counters_.wrong_owner;
    return 0;
  }
  const auto count = std::min(size_, out.size());
  for (std::size_t i = 0; i < count; ++i) {
    out[i] = queue_[head_];
    head_ = (head_ + 1) % kCapacity;
  }
  size_ -= count;
  counters_.drained += count;
  return count;
}
void Ingress::Close() noexcept {
  std::lock_guard lock(mutex_);
  auto &bootstrap = counters_.config_bootstrap;
  bootstrap.ingress_closed = true;
  if (closed_)
    return;
  for (const auto &entry : table_) {
    if (entry.used && entry.origin == EntryOrigin::ConfigBootstrap &&
        (entry.phase == EntryPhase::Active ||
         entry.phase == EntryPhase::LogicalRetirePending) &&
        !entry.terminal_loss_recorded)
      ++bootstrap.terminal_censored_at_close;
  }
  bootstrap.candidates_unmatched += bootstrap.candidates_pending;
  config_candidates_ = {};
  bootstrap.candidates_pending = 0;
  if (bootstrap.lost_candidate_correlation_complete) {
    bootstrap.lost_candidate_unresolved_terminal +=
        static_cast<std::uint64_t>(std::count_if(
            lost_config_candidates_.begin(), lost_config_candidates_.end(),
            [](const LostConfigCandidate &candidate) {
              return candidate.used && !candidate.correlated;
            }));
  }
  lost_config_candidates_ = {};
  closed_ = true;
}
void Ingress::InvalidatePrebindRegistryCorrelation() noexcept {
  std::lock_guard lock(mutex_);
  InvalidateRegistryProducerCorrelation();
  InvalidateConfigBootstrap();
  InvalidateLostConfigCandidateCorrelation();
}
std::size_t Ingress::Pending() const noexcept {
  std::lock_guard lock(mutex_);
  return size_;
}
Counters Ingress::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}
} // namespace thps8::camera_continuity
