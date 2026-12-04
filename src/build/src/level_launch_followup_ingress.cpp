#include "level_launch_followup_ingress.h"

#include <algorithm>

namespace thps8::level_launch_followup {

bool Ingress::StructuralMatch(const Observation &observation) noexcept {
  return observation.pre.manager_class == ManagerClass::Usable &&
         observation.post.manager_class == ManagerClass::Usable &&
         observation.manager_relation == ManagerRelation::Same &&
         observation.pre.manager_global_state == ReadState::Stable &&
         observation.post.manager_global_state == ReadState::Stable &&
         observation.pre.launch_flag_state == ReadState::Stable &&
         observation.post.launch_flag_state == ReadState::Stable &&
         observation.pre.TokensCorrelate() &&
         observation.post.TokensCorrelate() &&
         observation.pre.request_token != 0 &&
         observation.pre.request_token == observation.post.request_token &&
         observation.pre.launch_flag_byte <= 1 &&
         observation.post.launch_flag_byte <= 1;
}

void Ingress::RefreshIntegrity() noexcept {
  const bool submitted_equation =
      counters_.submitted ==
      counters_.accepted + counters_.dropped + counters_.rejected_closed;
  const bool retained_equation =
      counters_.accepted == counters_.drained + counters_.pending;
  counters_.integrity = submitted_equation && retained_equation &&
                        counters_.dropped == 0 &&
                        counters_.rejected_closed == 0;
}

Admission Ingress::Submit(Observation observation,
                          BoundaryOwnerToken producer) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.submitted;
  if (closed_) {
    ++counters_.rejected_closed;
    RefreshIntegrity();
    return {.status = AdmissionStatus::Closed};
  }
  if (size_ == kCapacity) {
    ++counters_.dropped;
    RefreshIntegrity();
    return {.status = AdmissionStatus::QueueFull};
  }

  const auto sequence = next_sequence_++;
  const bool operation_match = observation.operation == Operation::LaunchGame;
  const bool structural_match = StructuralMatch(observation);
  if (!operation_match)
    ++counters_.operation_mismatches;
  if (!structural_match)
    ++counters_.structural_mismatches;

  auto &entry = queue_[(head_ + size_) % kCapacity];
  entry = {.evidence = {.observation = observation,
                        .sequence = sequence,
                        .usable = false,
                        .producer_owner_match = false,
                        .operation_match = operation_match,
                        .structural_match = structural_match},
           .producer = producer};
  ++size_;
  ++counters_.accepted;
  ++counters_.pending;
  RefreshIntegrity();
  return {.status = AdmissionStatus::Accepted, .sequence = sequence};
}

void Ingress::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
  RefreshIntegrity();
}

DrainResult Ingress::Drain(BoundaryOwnerToken owner,
                           std::span<Evidence> destination) noexcept {
  std::lock_guard lock(mutex_);
  if (owner != boundary_owner_) {
    ++counters_.wrong_owner_drains;
    return {.status = DrainStatus::WrongBoundaryOwner};
  }

  const auto count = std::min(size_, destination.size());
  for (std::size_t index = 0; index < count; ++index) {
    auto &queued = queue_[(head_ + index) % kCapacity];
    auto evidence = queued.evidence;
    evidence.producer_owner_match = queued.producer == boundary_owner_;
    evidence.usable = evidence.producer_owner_match &&
                      evidence.operation_match && evidence.structural_match;
    if (!evidence.producer_owner_match)
      ++counters_.producer_owner_mismatches;
    destination[index] = evidence;
    queued = {};
  }
  head_ = (head_ + count) % kCapacity;
  size_ -= count;
  counters_.drained += count;
  counters_.pending -= count;
  RefreshIntegrity();
  return {.status = DrainStatus::Drained, .count = count};
}

IngressCounters Ingress::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}

std::size_t Ingress::Pending() const noexcept {
  std::lock_guard lock(mutex_);
  return size_;
}

bool Ingress::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}

}  // namespace thps8::level_launch_followup
