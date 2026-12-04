#include "pause_transition_ingress.h"

#include <algorithm>

namespace thps8::pause {

bool PauseTransitionIngress::IsMismatch(
    const PauseSetterObservation& observation) noexcept {
  return observation.requested_low_byte != observation.global_byte ||
         observation.requested_low_byte != observation.owner_plus_18_byte;
}

bool PauseTransitionIngress::IsUsable(
    const PauseSetterObservation& observation) noexcept {
  return observation.caller != PauseCallerClass::Unknown &&
         observation.guest_owner_thread && !IsMismatch(observation);
}

Admission PauseTransitionIngress::Submit(
    PauseSetterObservation observation) noexcept {
  std::lock_guard lock(mutex_);
  if (closed_) {
    rejected_closed_.fetch_add(1, std::memory_order_relaxed);
    return {AdmissionStatus::Closed, 0};
  }
  if (IsMismatch(observation)) {
    // Mismatches are an exact setter-observation total even when the bounded
    // detail queue is full; the dropped counter accounts for missing detail.
    mismatches_.fetch_add(1, std::memory_order_relaxed);
  }
  if (size_ == kCapacity) {
    dropped_.fetch_add(1, std::memory_order_relaxed);
    return {};
  }

  const auto sequence = next_sequence_++;
  const auto tail = (head_ + size_) % kCapacity;
  queue_[tail] = PauseTransitionEvidence{
      .observation = observation,
      .sequence = sequence,
      .usable = IsUsable(observation),
  };
  ++size_;
  accepted_.fetch_add(1, std::memory_order_relaxed);
  return {AdmissionStatus::Accepted, sequence};
}

void PauseTransitionIngress::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
}

DrainResult PauseTransitionIngress::Drain(
    BoundaryOwnerToken owner,
    std::span<PauseTransitionEvidence> destination) noexcept {
  std::lock_guard lock(mutex_);
  if (owner == 0) {
    wrong_owner_drains_.fetch_add(1, std::memory_order_relaxed);
    return {DrainStatus::WrongBoundaryOwner, 0};
  }
  if (!boundary_owner_bound_) {
    boundary_owner_ = owner;
    boundary_owner_bound_ = true;
  } else if (boundary_owner_ != owner) {
    wrong_owner_drains_.fetch_add(1, std::memory_order_relaxed);
    return {DrainStatus::WrongBoundaryOwner, 0};
  }

  const auto count = std::min(destination.size(), size_);
  for (std::size_t index = 0; index < count; ++index) {
    destination[index] = queue_[head_];
    head_ = (head_ + 1) % kCapacity;
  }
  size_ -= count;
  drained_.fetch_add(count, std::memory_order_relaxed);
  return {DrainStatus::Drained, count};
}

PauseIngressCounters PauseTransitionIngress::Counters() const noexcept {
  // Submit and Drain update their counters while holding this same mutex.
  // Taking it here makes lifecycle/terminal snapshots mutually coherent
  // rather than a potentially mixed set of independently relaxed loads.
  std::lock_guard lock(mutex_);
  return {
      .accepted = accepted_.load(std::memory_order_relaxed),
      .dropped = dropped_.load(std::memory_order_relaxed),
      .mismatches = mismatches_.load(std::memory_order_relaxed),
      .drained = drained_.load(std::memory_order_relaxed),
      .wrong_owner_drains =
          wrong_owner_drains_.load(std::memory_order_relaxed),
      .rejected_closed = rejected_closed_.load(std::memory_order_relaxed),
  };
}

std::size_t PauseTransitionIngress::Pending() const noexcept {
  std::lock_guard lock(mutex_);
  return size_;
}

}  // namespace thps8::pause
