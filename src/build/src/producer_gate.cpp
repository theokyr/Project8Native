#include "producer_gate.h"

#include <utility>

namespace thps8::hooks {

ProducerGate::Lease::~Lease() { Reset(); }

ProducerGate::Lease::Lease(Lease&& other) noexcept
    : gate_(std::exchange(other.gate_, nullptr)) {}

ProducerGate::Lease& ProducerGate::Lease::operator=(Lease&& other) noexcept {
  if (this != &other) {
    Reset();
    gate_ = std::exchange(other.gate_, nullptr);
  }
  return *this;
}

void ProducerGate::Lease::Reset() noexcept {
  if (auto* gate = std::exchange(gate_, nullptr)) gate->Release();
}

ProducerGate::Lease ProducerGate::TryAcquire() noexcept {
  auto observed = state_.load(std::memory_order_acquire);
  while ((observed & kSealed) == 0) {
    if ((observed & kCountMask) == kCountMask) return {};
    if (state_.compare_exchange_weak(observed, observed + 1,
                                     std::memory_order_acq_rel,
                                     std::memory_order_acquire)) {
      return Lease(this);
    }
  }
  return {};
}

void ProducerGate::SealAndWait() noexcept {
  const auto previous = state_.fetch_or(kSealed, std::memory_order_acq_rel);
  if ((previous & kCountMask) == 0) return;
  std::unique_lock lock(wait_mutex_);
  wait_cv_.wait(lock, [this] {
    return (state_.load(std::memory_order_acquire) & kCountMask) == 0;
  });
}

bool ProducerGate::Sealed() const noexcept {
  return (state_.load(std::memory_order_acquire) & kSealed) != 0;
}

void ProducerGate::Release() noexcept {
  const auto previous = state_.fetch_sub(1, std::memory_order_acq_rel);
  if ((previous & kSealed) != 0 && (previous & kCountMask) == 1) {
    std::lock_guard lock(wait_mutex_);
    wait_cv_.notify_all();
  }
}

}  // namespace thps8::hooks
