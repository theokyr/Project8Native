#include "retail_ui_gpu_sample_budget.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <thread>

namespace {
using thps8::retail_ui::GpuSampleBudget;
void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "retail_ui_gpu_sample_budget_test: " << message << '\n';
    std::exit(1);
  }
}
void Empty(GpuSampleBudget& budget, uint32_t family) {
  const auto item = budget.Take(family);
  Check(!item.observation && !item.sample, "rejection clears both fields");
}
void Expect(GpuSampleBudget& budget, uint32_t family, uint32_t observation,
            uint32_t ordinal) {
  const auto item = budget.Take(family);
  Check(item.observation == observation, "exact armed observation");
  Check(item.sample == (ordinal - 1) * 2 + family + 1, "unique odd/even family ID");
}
void InvalidAndStaleArms() {
  GpuSampleBudget budget;
  for (uint32_t invalid : {0u, 25u, std::numeric_limits<uint32_t>::max()}) {
    budget.Arm(invalid);
    Empty(budget, 0);
    Empty(budget, 1);
  }
  budget.Arm(3);
  Expect(budget, 0, 3, 1);
  Expect(budget, 1, 3, 1);
  for (uint32_t stale : {0u, 1u, 2u, 3u, 25u,
                         std::numeric_limits<uint32_t>::max()}) budget.Arm(stale);
  Empty(budget, 2);
  Empty(budget, std::numeric_limits<uint32_t>::max());
  for (uint32_t family = 0; family < 2; ++family) {
    for (uint32_t n = 2; n <= 4; ++n) Expect(budget, family, 3, n);
    Empty(budget, family);
  }
  budget.Arm(3);
  Empty(budget, 0);
  Empty(budget, 1);
  budget.Arm(4);
  for (uint32_t family = 0; family < 2; ++family)
    for (uint32_t n = 5; n <= 8; ++n) Expect(budget, family, 4, n);
}
void ReplacementAndReservedCapacity() {
  GpuSampleBudget budget;
  budget.Arm(1);
  Expect(budget, 0, 1, 1);
  budget.Arm(5);
  budget.Arm(4);
  for (uint32_t n = 2; n <= 5; ++n) Expect(budget, 0, 5, n);
  for (uint32_t n = 0; n < 256; ++n) Empty(budget, 0);
  for (uint32_t n = 1; n <= 4; ++n) Expect(budget, 1, 5, n);
  Empty(budget, 1);
  budget.Arm(24);
  for (uint32_t n = 6; n <= 9; ++n) Expect(budget, 0, 24, n);
  for (uint32_t n = 5; n <= 8; ++n) Expect(budget, 1, 24, n);
  budget.Arm(25);
  budget.Arm(24);
  Empty(budget, 0);
  Empty(budget, 1);
}
void IndependentLifetimeCaps() {
  GpuSampleBudget budget;
  std::array<uint32_t, 2> totals{};
  std::array<bool, 129> seen{};
  for (uint32_t observation = 1; observation <= 24; ++observation) {
    budget.Arm(observation);
    for (uint32_t family = 0; family < 2; ++family) {
      // Exhaust family0 eight arms before family1; capacity cannot be stolen.
      if (family == 1 && observation <= 8) continue;
      for (uint32_t n = 0; n < 4; ++n) {
        const auto item = budget.Take(family);
        if (totals[family] == 64) {
          Check(!item.sample && !item.observation, "family lifetime cap persists");
        } else {
          ++totals[family];
          Check(item.observation == observation, "current observation retained");
          Check(item.sample == (totals[family] - 1) * 2 + family + 1,
                "family lifetime counter retained");
          Check(item.sample <= 128 && !seen[item.sample], "unique ID within global cap");
          seen[item.sample] = true;
        }
      }
      Empty(budget, family);
    }
  }
  Check(totals[0] == 64 && totals[1] == 64, "both families retain 64 lifetime slots");
  for (uint32_t sample = 1; sample <= 128; ++sample)
    Check(seen[sample], "two-family capacity covers all 128 IDs");
}
void ConcurrentTakes() {
  constexpr size_t kThreads = 8, kAttempts = 32;
  GpuSampleBudget budget;
  std::array<bool, 129> seen{};
  for (uint32_t observation = 1; observation <= 24; ++observation) {
    budget.Arm(observation);
    std::array<std::array<GpuSampleBudget::Admission, kAttempts>, kThreads> output{};
    std::array<std::thread, kThreads> workers;
    std::atomic<size_t> ready{0};
    std::atomic<bool> start{false};
    for (size_t thread = 0; thread < kThreads; ++thread) {
      workers[thread] = std::thread([&, thread] {
        ready.fetch_add(1, std::memory_order_release);
        while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        budget.Arm(observation);  // Concurrent duplicates cannot refill quota.
        for (auto& item : output[thread]) item = budget.Take(uint32_t(thread % 2));
      });
    }
    while (ready.load(std::memory_order_acquire) != kThreads) std::this_thread::yield();
    start.store(true, std::memory_order_release);
    for (auto& worker : workers) worker.join();
    std::array<uint32_t, 2> accepted{};
    for (size_t thread = 0; thread < kThreads; ++thread) {
      for (const auto item : output[thread]) {
        if (!item.sample) {
          Check(!item.observation, "concurrent rejection clears observation");
          continue;
        }
        Check(item.observation == observation, "concurrent observation exact");
        Check(item.sample <= 128 && !seen[item.sample], "concurrent IDs unique");
        Check((item.sample - 1) % 2 == thread % 2, "ID belongs to requesting family");
        seen[item.sample] = true;
        ++accepted[thread % 2];
      }
    }
    const uint32_t expected = observation <= 16 ? 4 : 0;
    Check(accepted[0] == expected && accepted[1] == expected,
          "each concurrent family obeys both limits independently");
    Empty(budget, 0);
    Empty(budget, 1);
  }
  for (uint32_t sample = 1; sample <= 128; ++sample)
    Check(seen[sample], "concurrent full capacity without gaps");
}

void PendingObservationDoesNotConsume() {
  GpuSampleBudget budget;
  const auto& read_only = budget;
  Check(!read_only.PendingObservation(0) && !read_only.PendingObservation(1),
        "unarmed peek empty");
  budget.Arm(0);
  budget.Arm(25);
  Check(!read_only.PendingObservation(0), "invalid arm cannot enable peek");
  for (uint32_t observation = 1; observation <= 24; ++observation) {
    budget.Arm(observation);
    budget.Arm(observation - 1);
    budget.Arm(observation);
    Check(!read_only.PendingObservation(2) &&
          !read_only.PendingObservation(std::numeric_limits<uint32_t>::max()),
          "invalid family peek empty");
    for (uint32_t family = 0; family < 2; ++family) {
      const uint32_t expected = observation <= 16 ? observation : 0;
      for (uint32_t peek = 0; peek < 128; ++peek)
        Check(read_only.PendingObservation(family) == expected,
              "repeated peek preserves observation and global quota");
      for (uint32_t n = 0; n < 4; ++n) {
        Check(read_only.PendingObservation(family) == expected,
              "peek observes remaining family quota");
        if (expected) Expect(budget, family, observation, (observation - 1) * 4 + n + 1);
        else Empty(budget, family);
      }
      Check(!read_only.PendingObservation(family), "peek empty after arm/lifetime cap");
    }
  }
}
}  // namespace

int main() {
  InvalidAndStaleArms();
  ReplacementAndReservedCapacity();
  IndependentLifetimeCaps();
  ConcurrentTakes();
  PendingObservationDoesNotConsume();
  return 0;
}
