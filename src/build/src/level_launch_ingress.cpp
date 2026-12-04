#include "level_launch_ingress.h"

#include <algorithm>

namespace thps8::level_launch {

bool Ingress::StructuralMatch(const Observation &observation) noexcept {
  return observation.manager_class == ManagerClass::Usable &&
         observation.manager_global_state == ReadState::Stable &&
         observation.manager_matches_global &&
         observation.pre_level_id_state == ReadState::Stable &&
         observation.pre_level_id_matches &&
         observation.post_level_id_state == ReadState::Stable &&
         observation.post_level_id_matches &&
         observation.post_launch_flag_state == ReadState::Stable &&
         observation.post_launch_flag_matches;
}

Admission Ingress::Submit(Observation observation,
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

  const bool caller_match = observation.caller == CallerClass::LaunchLevel;
  const bool structural_match = StructuralMatch(observation);
  if (!caller_match)
    ++counters_.unknown_callers;
  switch (observation.manager_class) {
  case ManagerClass::Null:
    ++counters_.null_managers;
    break;
  case ManagerClass::Misaligned:
    ++counters_.misaligned_managers;
    break;
  case ManagerClass::AddressOverflow:
    ++counters_.overflowing_managers;
    break;
  case ManagerClass::Usable:
    break;
  }
  if (observation.manager_global_state == ReadState::Unavailable) {
    ++counters_.unavailable_manager_globals;
  } else if (observation.manager_global_state == ReadState::Torn) {
    ++counters_.torn_manager_globals;
  } else if (!observation.manager_matches_global) {
    ++counters_.manager_mismatches;
  }
  if (observation.pre_level_id_state == ReadState::Unavailable) {
    ++counters_.unavailable_pre_level_ids;
  } else if (observation.pre_level_id_state == ReadState::Torn) {
    ++counters_.torn_pre_level_ids;
  } else if (!observation.pre_level_id_matches) {
    ++counters_.pre_level_id_mismatches;
  }
  if (observation.post_level_id_state == ReadState::Unavailable) {
    ++counters_.unavailable_post_level_ids;
  } else if (observation.post_level_id_state == ReadState::Torn) {
    ++counters_.torn_post_level_ids;
  } else if (!observation.post_level_id_matches) {
    ++counters_.post_level_id_mismatches;
  }
  if (observation.post_launch_flag_state == ReadState::Unavailable) {
    ++counters_.unavailable_post_launch_flags;
  } else if (observation.post_launch_flag_state == ReadState::Torn) {
    ++counters_.torn_post_launch_flags;
  } else if (!observation.post_launch_flag_matches) {
    ++counters_.post_launch_flag_mismatches;
  }

  const auto sequence = next_sequence_++;
  const auto tail = (head_ + size_) % kCapacity;
  queue_[tail] = {
      .evidence = {.observation = observation,
                   .sequence = sequence,
                   .usable = false,
                   .producer_owner_match = false,
                   .caller_match = caller_match,
                   .structural_match = structural_match},
      .producer = producer,
  };
  ++size_;
  ++counters_.accepted;
  return {AdmissionStatus::Accepted, sequence};
}

void Ingress::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
}

DrainResult Ingress::Drain(BoundaryOwnerToken owner,
                           std::span<Evidence> destination) noexcept {
  std::lock_guard lock(mutex_);
  if (owner == 0 || boundary_owner_ == 0 || owner != boundary_owner_) {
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
    destination[index].usable = owner_match && queued.evidence.caller_match &&
                                queued.evidence.structural_match;
    if (!owner_match)
      ++counters_.producer_owner_mismatches;
    head_ = (head_ + 1) % kCapacity;
  }
  size_ -= count;
  counters_.drained += count;
  return {DrainStatus::Drained, count};
}

Counters Ingress::SnapshotCounters() const noexcept {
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

} // namespace thps8::level_launch
