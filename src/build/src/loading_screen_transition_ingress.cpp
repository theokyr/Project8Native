#include "loading_screen_transition_ingress.h"

#include <algorithm>

namespace thps8::loading_screen {

bool TransitionIngress::CallerOperationMatches(
    const Observation &observation) noexcept {
  return observation.caller != CallerClass::Unknown &&
         observation.operation != Operation::Unknown &&
         ExpectedOperation(observation.caller) == observation.operation;
}

bool TransitionIngress::PostconditionMatches(
    const Observation &observation) noexcept {
  if (!observation.active_valid)
    return false;
  switch (observation.operation) {
  case Operation::Show:
    return observation.active_byte == 1;
  case Operation::Hide:
    return observation.active_byte == 0;
  case Operation::Unknown:
    return false;
  }
  return false;
}

Admission TransitionIngress::Submit(Observation observation,
                                    BoundaryOwnerToken producer) noexcept {
  std::lock_guard lock(mutex_);
  if (closed_) {
    ++counters_.rejected_closed;
    return {AdmissionStatus::Closed, 0};
  }
  if (size_ == kCapacity) {
    ++counters_.dropped;
    return {AdmissionStatus::QueueFull, 0};
  }

  const bool caller_operation_match = CallerOperationMatches(observation);
  const bool postcondition_match = PostconditionMatches(observation);
  if (observation.caller == CallerClass::Unknown)
    ++counters_.unknown_callers;
  if (!caller_operation_match)
    ++counters_.caller_operation_mismatches;
  if (!observation.active_valid)
    ++counters_.invalid_active_reads;
  if (observation.active_valid && !postcondition_match) {
    ++counters_.postcondition_mismatches;
  }

  const auto sequence = next_sequence_++;
  const auto tail = (head_ + size_) % kCapacity;
  queue_[tail] = {
      .evidence = {.observation = observation,
                   .sequence = sequence,
                   .usable = false,
                   .producer_owner_match = false,
                   .caller_operation_match = caller_operation_match,
                   .postcondition_match = postcondition_match},
      .producer = producer,
  };
  ++size_;
  ++counters_.accepted;
  return {AdmissionStatus::Accepted, sequence};
}

void TransitionIngress::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
}

DrainResult TransitionIngress::Drain(BoundaryOwnerToken owner,
                                     std::span<Evidence> destination) noexcept {
  std::lock_guard lock(mutex_);
  if (owner == 0 || boundary_owner_ == 0 || boundary_owner_ != owner) {
    ++counters_.wrong_owner_drains;
    return {DrainStatus::WrongBoundaryOwner, 0};
  }

  const auto count = std::min(destination.size(), size_);
  for (std::size_t index = 0; index < count; ++index) {
    auto &queued = queue_[head_];
    const bool owner_match =
        queued.producer != 0 && queued.producer == boundary_owner_;
    destination[index] = queued.evidence;
    destination[index].producer_owner_match = owner_match;
    destination[index].usable = owner_match &&
                                queued.evidence.caller_operation_match &&
                                queued.evidence.postcondition_match;
    if (!owner_match)
      ++counters_.producer_owner_mismatches;
    head_ = (head_ + 1) % kCapacity;
  }
  size_ -= count;
  counters_.drained += count;
  return {DrainStatus::Drained, count};
}

Counters TransitionIngress::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}

std::size_t TransitionIngress::Pending() const noexcept {
  std::lock_guard lock(mutex_);
  return size_;
}

bool TransitionIngress::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}

} // namespace thps8::loading_screen
