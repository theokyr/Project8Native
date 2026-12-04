#include "restart_level_v57_request.h"

#include <cassert>

namespace thps8::restart_level_v57 {
namespace {
void Refresh(IngressCounters &c, std::size_t pending) noexcept {
  c.pending = pending;
  c.admission_integrity = c.submitted == c.accepted + c.full + c.rejected_closed;
  c.retention_integrity = c.accepted == c.drained + pending;
}
void Refresh(PrebindCounters &c, std::size_t pending) noexcept {
  c.pending = pending;
  c.admission_integrity = c.observed == c.retained + c.full + c.rejected_closed;
  c.retention_integrity = c.retained == c.replayed + c.replay_failures + c.shutdown_discards + pending;
}
struct Inflight {
  std::uint64_t &counter;
  explicit Inflight(std::uint64_t &value) : counter(value) { ++counter; }
  ~Inflight() { --counter; }
};
} // namespace

Scope Capture::OpenQualifiedScope(void *context, std::uint8_t *base,
                                  ProducerToken producer) noexcept {
  ++counters_.scopes_requested;
  if (depth_ == frames_.size() || correlation_overflow_depth_ != 0 ||
      correlation_depth_ == correlation_.size()) {
    ++counters_.scopes_rejected_capacity;
    return {};
  }
  const auto identity = next_identity_++;
  frames_[depth_++] = {.guest_context = context, .base = base,
                       .producer = producer, .identity = identity};
  correlation_[correlation_depth_++] = {CorrelationKind::Qualified, identity};
  ++counters_.scopes_admitted;
  return Scope(this, identity);
}
void Capture::ObserveConsumer(void *context, std::uint8_t *base,
                              std::uint32_t lr) noexcept {
  ++counters_.consumer_calls;
  if (lr != kConsumerCallerLr) {
    ++counters_.consumer_unrelated_lr_ignored;
    return;
  }
  if (correlation_overflow_depth_ != 0) {
    ++counters_.consumer_calls_suppressed;
    return;
  }
  if (correlation_depth_ == 0) {
    ++counters_.consumer_outside_scope_ignored;
    return;
  }
  const CorrelationEntry &top = correlation_[correlation_depth_ - 1];
  if (top.kind == CorrelationKind::Barrier) {
    ++counters_.consumer_calls_suppressed;
    return;
  }
  if (depth_ == 0 || frames_[depth_ - 1].identity != top.identity) {
    ++counters_.consumer_outside_scope_ignored;
    return;
  }
  Frame &frame = frames_[depth_ - 1];
  if (frame.guest_context != context || frame.base != base) {
    ++counters_.consumer_foreign_ignored;
    return;
  }
  ++counters_.consumer_observed;
  if (++frame.consumer_count > 1) {
    frame.poisoned = true;
    ++counters_.duplicate_faults;
  }
}
bool Capture::CloseNormal(std::uint64_t identity, void *sink_context,
                          ObservationSink sink) noexcept {
  if (depth_ == 0 || frames_[depth_ - 1].identity != identity ||
      correlation_depth_ == 0 ||
      correlation_[correlation_depth_ - 1].kind !=
          CorrelationKind::Qualified ||
      correlation_[correlation_depth_ - 1].identity != identity)
    return false;
  correlation_[--correlation_depth_] = {};
  Frame frame = frames_[--depth_];
  frames_[depth_] = {};
  ++counters_.scopes_closed_normal;
  const Observation observation{
      frame.consumer_count != 0 ? ConsumerShape::Observed
                                : ConsumerShape::NotObserved,
      frame.poisoned};
  if (sink != nullptr && sink(sink_context, observation, frame.producer)) {
    ++counters_.records_published;
    return true;
  }
  ++counters_.records_rejected;
  return false;
}
void Capture::CloseFault(std::uint64_t identity) noexcept {
  if (depth_ == 0 || frames_[depth_ - 1].identity != identity ||
      correlation_depth_ == 0 ||
      correlation_[correlation_depth_ - 1].kind !=
          CorrelationKind::Qualified ||
      correlation_[correlation_depth_ - 1].identity != identity)
    return;
  correlation_[--correlation_depth_] = {};
  frames_[--depth_] = {};
  ++counters_.scopes_discarded_fault;
}
Capture::BarrierKind Capture::PushBarrier() noexcept {
  if (correlation_overflow_depth_ != 0 ||
      correlation_depth_ == correlation_.size()) {
    ++correlation_overflow_depth_;
    ++counters_.correlation_overflow_entered;
    counters_.correlation_overflow_depth = correlation_overflow_depth_;
    if (correlation_overflow_depth_ > counters_.correlation_overflow_peak)
      counters_.correlation_overflow_peak = correlation_overflow_depth_;
    return BarrierKind::Overflow;
  }
  correlation_[correlation_depth_++] = {CorrelationKind::Barrier, 0};
  ++counters_.correlation_barriers_entered;
  return BarrierKind::Stored;
}
void Capture::PopBarrier(BarrierKind kind) noexcept {
  if (kind == BarrierKind::Overflow) {
    if (correlation_overflow_depth_ != 0) {
      --correlation_overflow_depth_;
      ++counters_.correlation_overflow_exited;
      counters_.correlation_overflow_depth = correlation_overflow_depth_;
    }
    return;
  }
  if (correlation_depth_ == 0 ||
      correlation_[correlation_depth_ - 1].kind !=
          CorrelationKind::Barrier)
    return;
  assert(correlation_depth_ != 0);
  assert(correlation_[correlation_depth_ - 1].kind ==
         CorrelationKind::Barrier);
  correlation_[--correlation_depth_] = {};
  ++counters_.correlation_barriers_exited;
}
Scope::Scope(Scope &&other) noexcept : capture_(other.capture_), identity_(other.identity_) { other.capture_ = nullptr; }
Scope::~Scope() { CloseFault(); }
bool Scope::CloseNormal(void *context, ObservationSink sink) noexcept {
  if (!capture_ || capture_->depth_ == 0 || capture_->frames_[capture_->depth_ - 1].identity != identity_) return false;
  Capture *capture = capture_; const auto identity = identity_; capture_ = nullptr;
  return capture->CloseNormal(identity, context, sink);
}
void Scope::CloseFault() noexcept {
  if (!capture_ || capture_->depth_ == 0 || capture_->frames_[capture_->depth_ - 1].identity != identity_) return;
  Capture *capture = capture_; const auto identity = identity_; capture_ = nullptr; capture->CloseFault(identity);
}

void CallConsumerOriginal(Capture &capture, void *original_context,
                          OriginalCall original, void *context,
                          std::uint8_t *base, std::uint32_t lr) {
  assert(original != nullptr);
  ++capture.counters_.consumer_original_attempts;
  {
    Inflight inflight(capture.counters_.consumer_original_inflight);
    try { original(original_context, context, base); }
    catch (...) { ++capture.counters_.consumer_original_faults; throw; }
  }
  ++capture.counters_.consumer_original_returns;
  capture.ObserveConsumer(context, base, lr);
}
void CaptureOuterOriginal(Capture &capture, void *original_context,
                          OriginalCall original, void *context,
                          std::uint8_t *base, std::uint32_t lr,
                          ProducerToken producer, void *sink_context,
                          ObservationSink sink) {
  assert(original != nullptr);
  ++capture.counters_.outer_calls;
  const auto call_with_barrier = [&] {
    const auto barrier = capture.PushBarrier();
    ++capture.counters_.outer_original_attempts;
    {
      Inflight inflight(capture.counters_.outer_original_inflight);
      try { original(original_context, context, base); }
      catch (...) {
        ++capture.counters_.outer_original_faults;
        capture.PopBarrier(barrier);
        throw;
      }
    }
    ++capture.counters_.outer_original_returns;
    capture.PopBarrier(barrier);
  };
  if (lr != kRestartLevelCallerLr) {
    ++capture.counters_.outer_unqualified;
    call_with_barrier();
    return;
  }
  ++capture.counters_.outer_qualified;
  auto scope = capture.OpenQualifiedScope(context, base, producer);
  if (!scope) {
    call_with_barrier();
    return;
  }
  ++capture.counters_.outer_original_attempts;
  {
    Inflight inflight(capture.counters_.outer_original_inflight);
    try { original(original_context, context, base); }
    catch (...) { ++capture.counters_.outer_original_faults; scope.CloseFault(); throw; }
  }
  ++capture.counters_.outer_original_returns;
  if (scope) (void)scope.CloseNormal(sink_context, sink);
}

Admission Ingress::Submit(Observation observation, ProducerToken producer) noexcept {
  std::lock_guard lock(mutex_); ++counters_.submitted;
  if (closed_) { ++counters_.rejected_closed; Refresh(counters_, size_); return {AdmissionStatus::Closed, 0}; }
  if (size_ == queue_.size()) { ++counters_.full; Refresh(counters_, size_); return {AdmissionStatus::Full, 0}; }
  const auto sequence = next_sequence_++;
  queue_[(head_ + size_) % queue_.size()] = {observation, producer, sequence};
  ++size_; ++counters_.accepted; Refresh(counters_, size_);
  return {AdmissionStatus::Accepted, sequence};
}
std::size_t Ingress::Drain(ProducerToken owner, std::span<Evidence> output) noexcept {
  std::lock_guard lock(mutex_);
  if (owner != owner_) { ++counters_.wrong_owner_drains; Refresh(counters_, size_); return 0; }
  const auto count = output.size() < size_ ? output.size() : size_;
  for (std::size_t i = 0; i < count; ++i) {
    const Entry &entry = queue_[head_];
    const bool match = entry.producer == owner_;
    const bool usable = match && !entry.observation.poisoned;
    output[i] = {entry.observation, entry.sequence, match, usable};
    if (!match) ++counters_.producer_mismatches;
    if (entry.observation.poisoned) ++counters_.poisoned;
    if (!usable) ++counters_.unusable;
    head_ = (head_ + 1) % queue_.size();
  }
  size_ -= count; counters_.drained += count; Refresh(counters_, size_); return count;
}
void Ingress::Close() noexcept { std::lock_guard lock(mutex_); closed_ = true; counters_.closed = true; Refresh(counters_, size_); }
bool Ingress::Closed() const noexcept { std::lock_guard lock(mutex_); return closed_; }
IngressCounters Ingress::SnapshotCounters() const noexcept { std::lock_guard lock(mutex_); return counters_; }

PrebindStatus PrebindFifo::Buffer(Observation observation, ProducerToken producer) noexcept {
  std::lock_guard lock(mutex_); ++counters_.observed;
  if (closed_) { ++counters_.rejected_closed; Refresh(counters_, size_); return PrebindStatus::Closed; }
  if (size_ == queue_.size()) { ++counters_.full; Refresh(counters_, size_); return PrebindStatus::Full; }
  queue_[size_++] = {observation, producer}; ++counters_.retained; Refresh(counters_, size_); return PrebindStatus::Buffered;
}
void PrebindFifo::BindAndReplay(Ingress &ingress) noexcept {
  std::lock_guard lock(mutex_); if (closed_) return;
  for (std::size_t i = 0; i < size_; ++i)
    ingress.Submit(queue_[i].observation, queue_[i].producer).status == AdmissionStatus::Accepted ? ++counters_.replayed : ++counters_.replay_failures;
  size_ = 0; closed_ = true; counters_.bound = true; counters_.closed = true; Refresh(counters_, size_);
}
void PrebindFifo::Close() noexcept {
  std::lock_guard lock(mutex_); if (closed_) return; closed_ = true; counters_.closed = true;
  counters_.shutdown_discards += size_; size_ = 0; Refresh(counters_, size_);
}
bool PrebindFifo::Bound() const noexcept { std::lock_guard lock(mutex_); return counters_.bound; }
bool PrebindFifo::Closed() const noexcept { std::lock_guard lock(mutex_); return closed_; }
PrebindCounters PrebindFifo::SnapshotCounters() const noexcept { std::lock_guard lock(mutex_); return counters_; }
} // namespace thps8::restart_level_v57
