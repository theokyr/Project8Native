#include "frontend_readiness_witness_ingress.h"

namespace thps8::frontend_readiness {

AdmissionResult WitnessIngress::Submit(WitnessEvidence evidence,
                                       ProducerToken producer) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.submissions;
  if (closed_) {
    ++counters_.rejected_closed;
    return {AdmissionStatus::Closed, 0};
  }
  if (pending_.has_value()) {
    ++counters_.full_losses;
    return {AdmissionStatus::Full, 0};
  }
  const auto sequence = next_sequence_++;
  pending_ = PendingWitness{evidence, producer, sequence};
  ++counters_.accepted;
  return {AdmissionStatus::Accepted, sequence};
}

DrainResult WitnessIngress::Drain(BoundaryOwnerToken owner) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.drain_calls;
  if (owner == 0 || boundary_owner_ == 0 || owner != boundary_owner_) {
    ++counters_.wrong_owner_drains;
    return {DrainStatus::WrongBoundaryOwner, std::nullopt};
  }
  if (!pending_.has_value()) {
    ++counters_.empty_drains;
    return {DrainStatus::Empty, std::nullopt};
  }

  ProducerClass producer_class = ProducerClass::ZeroOwner;
  if (pending_->producer == 0) {
    ++counters_.producer_zero;
  } else if (pending_->producer == owner) {
    producer_class = ProducerClass::SameOwner;
    ++counters_.producer_same;
  } else {
    producer_class = ProducerClass::OtherOwner;
    ++counters_.producer_other;
  }

  DrainedWitness witness{pending_->evidence, pending_->sequence,
                         producer_class};
  pending_.reset();
  ++counters_.drained;
  return {DrainStatus::Drained, witness};
}

void WitnessIngress::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
}

bool WitnessIngress::CloseAndCancelForShutdown() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
  if (!pending_.has_value())
    return false;
  pending_.reset();
  ++counters_.shutdown_censored;
  return true;
}

bool WitnessIngress::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}

bool WitnessIngress::Pending() const noexcept {
  std::lock_guard lock(mutex_);
  return pending_.has_value();
}

IngressCounters WitnessIngress::Counters() const noexcept {
  std::lock_guard lock(mutex_);
  auto result = counters_;
  result.pending = pending_.has_value() ? 1u : 0u;
  result.transport_losses = result.full_losses + result.rejected_closed;
  result.losses = result.transport_losses + result.shutdown_censored;
  result.submission_partition_valid =
      result.submissions == result.accepted + result.transport_losses;
  result.retention_balance_valid =
      result.accepted ==
      result.drained + result.pending + result.shutdown_censored;
  result.producer_partition_valid =
      result.drained ==
      result.producer_same + result.producer_other + result.producer_zero;
  return result;
}

} // namespace thps8::frontend_readiness
