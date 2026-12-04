#include "skater_lifetime_ingress.h"

#include <algorithm>

namespace thps8::skater {

bool SkaterLifetimeIngress::HasCapacity() const noexcept {
  return size_ + (has_pending_rekey_ ? 1u : 0u) < kCapacity;
}

bool SkaterLifetimeIngress::StructurallyCorroborated(
    const RegistryObservation& observation) noexcept {
  return observation.caller != RegistryCallerClass::Unknown &&
         observation.manager_global_valid &&
         observation.manager_matches_global && observation.object_present &&
         observation.post_key_valid && observation.post_links_valid;
}

void SkaterLifetimeIngress::MarkObservationCounters(
    const RegistryObservation& observation) noexcept {
  if (observation.manager_global_valid &&
      !observation.manager_matches_global) {
    ++counters_.manager_mismatches;
  }
  if ((observation.caller == RegistryCallerClass::RekeyInsert ||
       observation.caller == RegistryCallerClass::FinalAttach) &&
      observation.post_key_valid &&
      !observation.requested_key_matches_post) {
    ++counters_.key_mismatches;
  }
}

Admission SkaterLifetimeIngress::Enqueue(
    RegistryObservation observation, PrivateRegistryEnvelope envelope,
    CandidateKind kind, bool key_changed, std::uint64_t sequence) noexcept {
  // A pending remove already owns one logical capacity slot. Materializing it
  // passes its reserved sequence and therefore does not need fresh capacity.
  if (sequence == 0 && !HasCapacity()) {
    ++counters_.dropped;
    return {};
  }
  if (sequence == 0) sequence = next_sequence_++;
  const auto tail = (head_ + size_) % kCapacity;
  queue_[tail] = {
      .evidence = {.observation = observation,
                   .sequence = sequence,
                   .kind = kind,
                   .usable = false,
                   .producer_owner_match = false,
                   .key_changed = key_changed},
      .producer = envelope.producer,
  };
  ++size_;
  return {AdmissionStatus::Accepted, sequence};
}

void SkaterLifetimeIngress::OrphanPending() noexcept {
  if (!has_pending_rekey_) return;
  ++counters_.rekey_orphans;
  ++counters_.incomplete_rekeys;
  auto result = Enqueue(pending_rekey_.observation,
                        pending_rekey_.envelope,
                        CandidateKind::IncompleteRekey, false,
                        pending_rekey_.sequence);
  (void)result;
  has_pending_rekey_ = false;
  pending_rekey_ = {};
}

Admission SkaterLifetimeIngress::Submit(
    RegistryObservation observation,
    PrivateRegistryEnvelope envelope) noexcept {
  std::lock_guard lock(mutex_);
  if (closed_) {
    ++counters_.rejected_closed;
    return {AdmissionStatus::Closed, 0};
  }

  MarkObservationCounters(observation);
  if (observation.caller == RegistryCallerClass::Unknown) {
    ++counters_.unknown_callers;
    ++counters_.structural_failures;
  }

  const bool register_shape =
      observation.manager_global_valid &&
      observation.manager_matches_global && observation.object_present &&
      observation.post_key_valid && observation.requested_key_matches_post &&
      observation.post_links_valid &&
      observation.link_shape == LinkShape::Attached;
  const bool unregister_shape =
      observation.manager_global_valid &&
      observation.manager_matches_global && observation.object_present &&
      observation.post_key_valid && observation.post_links_valid &&
      observation.link_shape == LinkShape::Detached;
  if ((observation.caller == RegistryCallerClass::RekeyInsert ||
       observation.caller == RegistryCallerClass::FinalAttach) &&
      !register_shape) {
    ++counters_.structural_failures;
  }
  if ((observation.caller == RegistryCallerClass::RekeyRemove ||
       observation.caller == RegistryCallerClass::FinalDetach) &&
      !unregister_shape) {
    ++counters_.structural_failures;
  }

  if (has_pending_rekey_) {
    const bool pair = observation.caller == RegistryCallerClass::RekeyInsert &&
                      pending_rekey_.envelope.producer != 0 &&
                      pending_rekey_.envelope.producer == envelope.producer &&
                      pending_rekey_.envelope.object != 0 &&
                      pending_rekey_.envelope.object == envelope.object &&
                      pending_rekey_.envelope.key_valid &&
                      envelope.key_valid && register_shape;
    if (pair) {
      const bool key_changed = pending_rekey_.envelope.key != envelope.key;
      const auto sequence = pending_rekey_.sequence;
      has_pending_rekey_ = false;
      pending_rekey_ = {};
      ++counters_.completed_rekeys;
      ++counters_.accepted;
      return Enqueue(observation, envelope, CandidateKind::CandidateRekey,
                     key_changed, sequence);
    }

    // The immediately adjacent operation did not complete the pair, or the
    // pair could not be retained. Preserve the remove as incomplete before
    // considering the current operation independently.
    OrphanPending();
  }

  if (observation.caller == RegistryCallerClass::RekeyRemove) {
    const bool can_arm = unregister_shape && envelope.producer != 0 &&
                         envelope.object != 0 && envelope.key_valid;
    if (!can_arm) {
      const auto admission = Enqueue(observation, envelope,
                                     CandidateKind::Raw, false);
      if (admission.status == AdmissionStatus::Accepted) ++counters_.accepted;
      return admission;
    }
    if (!HasCapacity()) {
      ++counters_.dropped;
      ++counters_.rekey_orphans;
      ++counters_.incomplete_rekeys;
      return {};
    }
    const auto sequence = next_sequence_++;
    pending_rekey_ = {.observation = observation,
                      .envelope = envelope,
                      .sequence = sequence};
    has_pending_rekey_ = true;
    ++counters_.accepted;
    return {AdmissionStatus::Accepted, sequence};
  }

  CandidateKind kind = CandidateKind::Raw;
  if (observation.caller == RegistryCallerClass::FinalAttach &&
      register_shape) {
    kind = CandidateKind::CandidateBegin;
  } else if (observation.caller == RegistryCallerClass::FinalDetach &&
             unregister_shape) {
    kind = CandidateKind::CandidateEnd;
  }

  const auto admission = Enqueue(observation, envelope, kind, false);
  if (admission.status == AdmissionStatus::Accepted) ++counters_.accepted;
  return admission;
}

void SkaterLifetimeIngress::Close() noexcept {
  std::lock_guard lock(mutex_);
  if (closed_) return;
  OrphanPending();
  closed_ = true;
}

DrainResult SkaterLifetimeIngress::Drain(
    BoundaryOwnerToken owner,
    std::span<RegistryEvidence> destination) noexcept {
  std::lock_guard lock(mutex_);
  if (owner == 0) {
    ++counters_.wrong_owner_drains;
    return {DrainStatus::WrongBoundaryOwner, 0};
  }
  if (boundary_owner_ == 0 || boundary_owner_ != owner) {
    ++counters_.wrong_owner_drains;
    return {DrainStatus::WrongBoundaryOwner, 0};
  }
  if (destination.empty()) {
    return {DrainStatus::Drained, 0};
  }

  const auto count = std::min(destination.size(), size_);
  for (std::size_t index = 0; index < count; ++index) {
    auto& queued = queue_[head_];
    const bool owner_match = queued.producer != 0 && queued.producer == owner;
    destination[index] = queued.evidence;
    destination[index].producer_owner_match = owner_match;
    destination[index].usable =
        owner_match && queued.evidence.kind != CandidateKind::Raw &&
        queued.evidence.kind != CandidateKind::IncompleteRekey &&
        StructurallyCorroborated(queued.evidence.observation);
    if (!owner_match) ++counters_.producer_owner_mismatches;
    head_ = (head_ + 1) % kCapacity;
  }
  size_ -= count;
  counters_.drained += count;
  return {DrainStatus::Drained, count};
}

RegistryIngressCounters SkaterLifetimeIngress::Counters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}

std::size_t SkaterLifetimeIngress::Pending() const noexcept {
  std::lock_guard lock(mutex_);
  return size_ + (has_pending_rekey_ ? 1u : 0u);
}

bool SkaterLifetimeIngress::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}

}  // namespace thps8::skater
