#pragma once

#include <atomic>
#include <cstdint>

namespace thps8::retail_ui {

// Scalar-only policy, shared by every eligible draw callback. Arm sequences
// identify temporal sampling windows, never widget or command ownership.
class GpuSampleBudget {
 public:
  struct Admission {
    uint32_t observation = 0;
    uint32_t sample = 0;
  };

  // Atomic snapshot only, not a reservation: concurrent arms/takes may change
  // admission before Take. Used to avoid queries when no quota remains.
  uint32_t PendingObservation(uint32_t family) const noexcept {
    if (family >= 2) return 0;
    const auto state = state_.load(std::memory_order_relaxed);
    const auto remaining = uint32_t((state >> (16 + family * 4)) & 0xf);
    const auto total = uint32_t((state >> (family * 8)) & 0xff);
    return remaining && total < 64 ? uint32_t(state >> 24) : 0;
  }

  void Arm(uint32_t sequence) noexcept {
    if (!sequence || sequence > 24) return;
    auto old = state_.load(std::memory_order_relaxed);
    while (uint32_t(old >> 24) < sequence) {
      const auto next = (uint64_t(sequence) << 24) | (uint64_t{4} << 16) |
                        (uint64_t{4} << 20) | (old & 0xffff);
      if (state_.compare_exchange_weak(old, next, std::memory_order_relaxed)) return;
    }
  }

  // One atomic transition consumes both limits, including concurrent Arm/Take
  // calls. Each shader family reserves four slots per arm and 64 lifetime
  // slots, so frequent draws cannot starve the other family. IDs interleave
  // odd/even by family: globally unique in [1,128], not necessarily consecutive.
  Admission Take(uint32_t family) noexcept {
    if (family >= 2) return {};
    const uint32_t total_shift = family * 8;
    const uint32_t remaining_shift = 16 + family * 4;
    auto old = state_.load(std::memory_order_relaxed);
    for (;;) {
      const auto remaining = uint32_t((old >> remaining_shift) & 0xf);
      const auto total = uint32_t((old >> total_shift) & 0xff);
      if (!remaining || total >= 64) return {};
      const auto next = old - (uint64_t{1} << remaining_shift) +
                        (uint64_t{1} << total_shift);
      if (state_.compare_exchange_weak(old, next,
                                       std::memory_order_relaxed))
        return {uint32_t(old >> 24), total * 2 + family + 1};
    }
  }

 private:
  // [55:24] observation, [23:20]/[19:16] family1/0 remaining arm quotas,
  // [15:8]/[7:0] family1/0 lifetime totals.
  // A consumed arm retains its observation so duplicate arms cannot refill it.
  std::atomic<uint64_t> state_{0};
};

}  // namespace thps8::retail_ui
