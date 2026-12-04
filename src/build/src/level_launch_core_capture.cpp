#include "level_launch_core_capture.h"

namespace thps8::level_launch_core {

class CaptureAccountingScope {
 public:
  explicit CaptureAccountingScope(CaptureCounters *counters) noexcept
      : counters_(counters) {
    if (counters_ == nullptr)
      return;
    counters_->entries_.fetch_add(1, std::memory_order_relaxed);
    counters_->original_calls_.fetch_add(1, std::memory_order_relaxed);
    counters_->inflight_.fetch_add(1, std::memory_order_relaxed);
  }
  CaptureAccountingScope(const CaptureAccountingScope &) = delete;
  CaptureAccountingScope &operator=(const CaptureAccountingScope &) = delete;
  ~CaptureAccountingScope() {
    if (counters_ == nullptr || returned_)
      return;
    counters_->faults_.fetch_add(1, std::memory_order_relaxed);
    counters_->inflight_.fetch_sub(1, std::memory_order_relaxed);
  }
  void Returned() noexcept {
    returned_ = true;
    if (counters_ == nullptr)
      return;
    counters_->returns_.fetch_add(1, std::memory_order_relaxed);
    counters_->inflight_.fetch_sub(1, std::memory_order_relaxed);
  }

 private:
  CaptureCounters *counters_ = nullptr;
  bool returned_ = false;
};

void CaptureAroundOriginal(const CaptureOps &ops, void *guest_context,
                           std::uint8_t *base, std::uint32_t caller_lr,
                           BoundaryOwnerToken producer) {
  CaptureAccountingScope accounting(ops.counters);
  const Observation observation{.caller = ClassifyCaller(caller_lr)};
  ops.original(ops.original_context, guest_context, base);
  accounting.Returned();
  if (ops.observe == nullptr)
    return;
  try {
    ops.observe(ops.observation_context, observation, producer);
  } catch (...) {
    if (ops.counters != nullptr)
      ops.counters->RecordSinkFault();
  }
}

CaptureCounterSnapshot CaptureCounters::SnapshotCounters() const noexcept {
  return {.entries = entries_.load(std::memory_order_relaxed),
          .original_calls = original_calls_.load(std::memory_order_relaxed),
          .returns = returns_.load(std::memory_order_relaxed),
          .faults = faults_.load(std::memory_order_relaxed),
          .inflight = inflight_.load(std::memory_order_relaxed),
          .sink_faults = sink_faults_.load(std::memory_order_relaxed)};
}

void CaptureCounters::RecordSinkFault() noexcept {
  sink_faults_.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace thps8::level_launch_core
