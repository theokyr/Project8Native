#include "camera_assignment_ingress.h"

#include <algorithm>

namespace thps8::camera_assignment {

bool AssignmentIngress::IsStructurallyUsable(
    const Observation &observation) noexcept {
  return observation.caller != CallerClass::Unknown &&
         observation.kind != CandidateKind::Unavailable &&
         observation.pre_read_valid && observation.post_read_valid &&
         observation.retail_postcondition_match;
}

Admission AssignmentIngress::Submit(Observation observation,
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

  if (observation.caller == CallerClass::Unknown)
    ++counters_.unknown_callers;
  if (observation.kind == CandidateKind::Unavailable) {
    ++counters_.unavailable_intervals;
  }
  if (!observation.pre_read_valid)
    ++counters_.invalid_pre_reads;
  if (!observation.post_read_valid)
    ++counters_.invalid_post_reads;
  if (observation.post_read_valid && !observation.retail_postcondition_match) {
    ++counters_.retail_postcondition_mismatches;
  }

  const auto sequence = next_sequence_++;
  const auto tail = (head_ + size_) % kCapacity;
  queue_[tail] = {
      .evidence = {.observation = observation,
                   .sequence = sequence,
                   .usable = false,
                   .producer_owner_match = false},
      .producer = producer,
  };
  ++size_;
  ++counters_.accepted;
  return {AdmissionStatus::Accepted, sequence};
}

void AssignmentIngress::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
}

DrainResult AssignmentIngress::Drain(BoundaryOwnerToken owner,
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
    destination[index].usable =
        owner_match && IsStructurallyUsable(queued.evidence.observation);
    if (!owner_match)
      ++counters_.producer_owner_mismatches;
    head_ = (head_ + 1) % kCapacity;
  }
  size_ -= count;
  counters_.drained += count;
  return {DrainStatus::Drained, count};
}

Counters AssignmentIngress::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}

std::size_t AssignmentIngress::Pending() const noexcept {
  std::lock_guard lock(mutex_);
  return size_;
}

bool AssignmentIngress::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}

} // namespace thps8::camera_assignment
