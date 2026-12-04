#include "level_launch_v55_branch_transport.h"

namespace thps8::level_launch_v55_branch {

Admission Ingress::Submit(Observation observation,
                          ProducerToken producer) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.submitted;
  if (closed_) {
    ++counters_.rejected_closed;
    return {AdmissionStatus::Closed, 0};
  }
  if (size_ == queue_.size()) {
    ++counters_.full;
    return {AdmissionStatus::Full, 0};
  }
  const std::uint64_t sequence = next_sequence_++;
  queue_[(head_ + size_) % queue_.size()] = {observation, producer, sequence};
  ++size_;
  ++counters_.accepted;
  counters_.pending = size_;
  counters_.integrity = counters_.accepted == counters_.drained + size_;
  return {AdmissionStatus::Accepted, sequence};
}

std::size_t Ingress::Drain(ProducerToken owner,
                           std::span<Evidence> output) noexcept {
  std::lock_guard lock(mutex_);
  if (owner != owner_) {
    ++counters_.wrong_owner_drains;
    return 0;
  }
  const std::size_t count = output.size() < size_ ? output.size() : size_;
  for (std::size_t i = 0; i < count; ++i) {
    const Entry &entry = queue_[head_];
    const bool producer_match = entry.producer == owner_;
    const bool complete =
        entry.observation.early.reach == Reach::Returned &&
        (entry.observation.path == Path::EarlyOnly
             ? entry.observation.post.reach == Reach::NotReached
             : entry.observation.post.reach == Reach::Returned);
    output[i] = {.observation = entry.observation,
                 .sequence = entry.sequence,
                 .producer_match = producer_match,
                 .usable =
                     producer_match && complete && !entry.observation.poisoned};
    if (!producer_match)
      ++counters_.producer_mismatches;
    if (entry.observation.poisoned)
      ++counters_.poisoned;
    head_ = (head_ + 1) % queue_.size();
  }
  size_ -= count;
  counters_.drained += count;
  counters_.pending = size_;
  counters_.integrity = counters_.accepted == counters_.drained + size_;
  return count;
}

void Ingress::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
}

IngressCounters Ingress::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}

PrebindStatus PrebindFifo::Buffer(Observation observation,
                                  ProducerToken producer) noexcept {
  ++counters_.observed;
  if (closed_) {
    ++counters_.rejected_closed;
    return PrebindStatus::Closed;
  }
  if (size_ == queue_.size()) {
    ++counters_.full;
    return PrebindStatus::Full;
  }
  queue_[size_++] = {observation, producer};
  ++counters_.retained;
  counters_.pending = size_;
  counters_.integrity = counters_.observed == counters_.retained +
                                                  counters_.full +
                                                  counters_.rejected_closed;
  return PrebindStatus::Buffered;
}

void PrebindFifo::BindAndReplay(Ingress &ingress) noexcept {
  if (closed_)
    return;
  for (std::size_t i = 0; i < size_; ++i) {
    if (ingress.Submit(queue_[i].observation, queue_[i].producer).status ==
        AdmissionStatus::Accepted)
      ++counters_.replayed;
    else
      ++counters_.replay_failures;
  }
  size_ = 0;
  closed_ = true;
  counters_.pending = 0;
  counters_.integrity =
      counters_.retained == counters_.replayed + counters_.replay_failures;
}

void PrebindFifo::Close() noexcept {
  if (closed_)
    return;
  closed_ = true;
  counters_.replay_failures += size_;
  size_ = 0;
  counters_.pending = 0;
  counters_.integrity =
      counters_.retained == counters_.replayed + counters_.replay_failures;
}

PrebindCounters PrebindFifo::SnapshotCounters() const noexcept {
  return counters_;
}

} // namespace thps8::level_launch_v55_branch
