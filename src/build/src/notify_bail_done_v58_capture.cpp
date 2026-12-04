#include "notify_bail_done_v58_capture.h"

#include <cassert>

namespace thps8::notify_bail_done_v58 {
namespace {
void Refresh(IngressCounters &counters, std::size_t pending) noexcept {
  counters.pending = pending;
  counters.admission_integrity =
      counters.submitted ==
      counters.accepted + counters.full + counters.rejected_closed;
  counters.retention_integrity =
      counters.accepted == counters.drained + pending;
}
void Refresh(PrebindCounters &counters, std::size_t pending) noexcept {
  counters.pending = pending;
  counters.admission_integrity =
      counters.observed ==
      counters.retained + counters.full + counters.rejected_closed;
  counters.retention_integrity =
      counters.retained == counters.replayed + counters.replay_failures +
                               counters.shutdown_discards + pending;
}
struct Inflight final {
  std::uint64_t &counter;
  explicit Inflight(std::uint64_t &value) : counter(value) { ++counter; }
  ~Inflight() { --counter; }
};
} // namespace

std::uint64_t CaptureAroundOriginal(const CaptureOps &ops, void *guest_context,
                                    std::uint8_t *base, std::uint64_t lr,
                                    std::uint64_t input_r3,
                                    std::uint64_t script_r4,
                                    ProducerToken producer,
                                    CaptureCounters &counters) {
  // The linked wrapper must establish this before capture. No diagnostic path
  // may skip or replace the retail call.
  assert(ops.original != nullptr);
  ++counters.calls;
  const CallerClass caller = ClassifyCaller(lr);
  const InputR3Class input = ClassifyInputR3(input_r3);
  const ScriptClass script = ClassifyScript(script_r4);
  caller == CallerClass::ExpectedDirect ? ++counters.expected_direct
                                        : ++counters.other_callers;
  input == InputR3Class::Zero ? ++counters.input_r3_zero
                              : ++counters.input_r3_nonzero;
  script == ScriptClass::Zero ? ++counters.script_zero
                              : ++counters.script_nonzero;

  ++counters.original_attempts;
  std::uint64_t result = 0;
  {
    Inflight inflight(counters.original_inflight);
    try {
      result = ops.original(ops.original_context, guest_context, base);
    } catch (...) {
      ++counters.original_faults;
      throw;
    }
  }
  ++counters.original_returns;
  const ReturnClass result_class = ClassifyReturn(result);
  result_class == ReturnClass::ExactOne ? ++counters.return_exact_one
                                        : ++counters.return_other;

  const Observation observation{.caller = caller,
                                .input_r3 = input,
                                .script = script,
                                .normal_return = result_class};
  try {
    if (ops.observe != nullptr &&
        ops.observe(ops.observation_context, observation, producer)) {
      ++counters.records_published;
      return result;
    }
    ++counters.records_rejected;
  } catch (...) {
    ++counters.sink_faults;
    ++counters.records_rejected;
  }
  return result;
}

Admission Ingress::Submit(Observation observation,
                          ProducerToken producer) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.submitted;
  if (closed_) {
    ++counters_.rejected_closed;
    Refresh(counters_, size_);
    return {AdmissionStatus::Closed, 0};
  }
  if (size_ == queue_.size()) {
    ++counters_.full;
    Refresh(counters_, size_);
    return {AdmissionStatus::Full, 0};
  }
  const std::uint64_t sequence = next_sequence_++;
  queue_[(head_ + size_) % queue_.size()] = {
      .observation = observation, .producer = producer, .sequence = sequence};
  ++size_;
  ++counters_.accepted;
  Refresh(counters_, size_);
  return {AdmissionStatus::Accepted, sequence};
}

std::size_t Ingress::Drain(ProducerToken owner,
                           std::span<Evidence> output) noexcept {
  std::lock_guard lock(mutex_);
  if (owner != owner_) {
    ++counters_.wrong_owner_drains;
    Refresh(counters_, size_);
    return 0;
  }
  const std::size_t count = output.size() < size_ ? output.size() : size_;
  for (std::size_t i = 0; i < count; ++i) {
    const Entry &entry = queue_[head_];
    const bool producer_match = entry.producer == owner_;
    // Caller is deliberately neutral: script-table indirect reachability is
    // legitimate and remains open. A matching producer plus the statically
    // justified exact-one return shape is sufficient for this census record.
    const bool usable = producer_match && entry.observation.normal_return ==
                                              ReturnClass::ExactOne;
    output[i] = {.observation = entry.observation,
                 .sequence = entry.sequence,
                 .producer_match = producer_match,
                 .usable = usable};
    if (!producer_match)
      ++counters_.producer_mismatches;
    if (!usable)
      ++counters_.unusable;
    queue_[head_] = {};
    head_ = (head_ + 1) % queue_.size();
  }
  size_ -= count;
  counters_.drained += count;
  Refresh(counters_, size_);
  return count;
}

void Ingress::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
  counters_.closed = true;
  Refresh(counters_, size_);
}
bool Ingress::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}
IngressCounters Ingress::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}

PrebindStatus PrebindFifo::Buffer(Observation observation,
                                  ProducerToken producer) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.observed;
  if (closed_) {
    ++counters_.rejected_closed;
    Refresh(counters_, size_);
    return PrebindStatus::Closed;
  }
  if (size_ == queue_.size()) {
    ++counters_.full;
    Refresh(counters_, size_);
    return PrebindStatus::Full;
  }
  queue_[size_++] = {.observation = observation, .producer = producer};
  ++counters_.retained;
  Refresh(counters_, size_);
  return PrebindStatus::Buffered;
}

void PrebindFifo::BindAndReplay(Ingress &ingress) noexcept {
  std::lock_guard lock(mutex_);
  if (closed_)
    return;
  for (std::size_t i = 0; i < size_; ++i) {
    if (ingress.Submit(queue_[i].observation, queue_[i].producer).status ==
        AdmissionStatus::Accepted)
      ++counters_.replayed;
    else
      ++counters_.replay_failures;
    queue_[i] = {};
  }
  size_ = 0;
  closed_ = true;
  counters_.bound = true;
  counters_.closed = true;
  Refresh(counters_, size_);
}

void PrebindFifo::Close() noexcept {
  std::lock_guard lock(mutex_);
  if (closed_)
    return;
  closed_ = true;
  counters_.closed = true;
  counters_.shutdown_discards += size_;
  for (std::size_t i = 0; i < size_; ++i)
    queue_[i] = {};
  size_ = 0;
  Refresh(counters_, size_);
}
bool PrebindFifo::Bound() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_.bound;
}
bool PrebindFifo::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}
PrebindCounters PrebindFifo::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}

} // namespace thps8::notify_bail_done_v58
