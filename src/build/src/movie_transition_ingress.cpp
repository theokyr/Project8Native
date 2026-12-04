#include "movie_transition_ingress.h"

#include <algorithm>

namespace thps8::movie {

bool MovieTransitionIngress::AllRequiredReadsValid(
    const MovieUpdaterObservation& observation) noexcept {
  return observation.global_gate_valid && observation.enabled_valid &&
         observation.playing_latch_valid && observation.primary_present_valid &&
         (!observation.primary_present ||
          observation.primary_plus_64_word_valid) &&
         observation.secondary_present_valid;
}

bool MovieTransitionIngress::IsUsable(
    const MovieUpdaterObservation& observation) noexcept {
  return observation.caller != MovieCallerClass::Unknown &&
         AllRequiredReadsValid(observation);
}

Admission MovieTransitionIngress::Submit(
    MovieUpdaterObservation observation,
    BoundaryOwnerToken producer_owner) noexcept {
  std::lock_guard lock(mutex_);
  if (closed_) {
    rejected_closed_.fetch_add(1, std::memory_order_relaxed);
    return {AdmissionStatus::Closed, 0};
  }
  if (size_ == kCapacity) {
    dropped_.fetch_add(1, std::memory_order_relaxed);
    return {AdmissionStatus::QueueFull, 0};
  }

  const auto sequence = next_sequence_++;
  const auto tail = (head_ + size_) % kCapacity;
  queue_[tail] = {
      .evidence = {.observation = observation,
                   .sequence = sequence,
                   .usable = false,
                   .producer_owner_match = false},
      .producer_owner = producer_owner,
  };
  ++size_;
  accepted_.fetch_add(1, std::memory_order_relaxed);
  return {AdmissionStatus::Accepted, sequence};
}

void MovieTransitionIngress::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
}

DrainResult MovieTransitionIngress::Drain(
    BoundaryOwnerToken owner,
    std::span<MovieTransitionEvidence> destination) noexcept {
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
    auto& queued = queue_[head_];
    const bool owner_match = queued.producer_owner != 0 &&
                             queued.producer_owner == owner;
    destination[index] = queued.evidence;
    destination[index].producer_owner_match = owner_match;
    destination[index].usable =
        owner_match && IsUsable(destination[index].observation);
    if (!owner_match) {
      producer_owner_mismatches_.fetch_add(1, std::memory_order_relaxed);
    }
    head_ = (head_ + 1) % kCapacity;
  }
  size_ -= count;
  drained_.fetch_add(count, std::memory_order_relaxed);
  return {DrainStatus::Drained, count};
}

MovieIngressCounters MovieTransitionIngress::Counters() const noexcept {
  std::lock_guard lock(mutex_);
  return {
      .accepted = accepted_.load(std::memory_order_relaxed),
      .dropped = dropped_.load(std::memory_order_relaxed),
      .rejected_closed = rejected_closed_.load(std::memory_order_relaxed),
      .wrong_owner_drains =
          wrong_owner_drains_.load(std::memory_order_relaxed),
      .producer_owner_mismatches =
          producer_owner_mismatches_.load(std::memory_order_relaxed),
      .drained = drained_.load(std::memory_order_relaxed),
  };
}

std::size_t MovieTransitionIngress::Pending() const noexcept {
  std::lock_guard lock(mutex_);
  return size_;
}

bool MovieTransitionIngress::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}

}  // namespace thps8::movie
