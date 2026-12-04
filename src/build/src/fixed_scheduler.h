#pragma once

#include <cstdint>

namespace thps8::scheduler {

using Nanoseconds = std::uint64_t;
using Tick = std::uint64_t;

inline constexpr Nanoseconds kNanosecondsPerSecond = 1'000'000'000ULL;
inline constexpr Tick kSimulationTicksPerSecond = 60;

struct WorkPolicy {
  // This bounds one coordinator decision, not the debt. The caller yields
  // between decisions and returns for another decision until debt is zero.
  Tick max_ticks_per_batch = 4;
  bool yield_between_catch_up_batches = true;
};

enum class CommitStatus : std::uint8_t {
  Accepted,
  ExceedsOfferedWork,
};

struct SchedulerSnapshot {
  Nanoseconds epoch_ns = 0;
  Nanoseconds observed_now_ns = 0;
  Nanoseconds effective_now_ns = 0;
  Tick target_tick = 0;
  Tick executed_tick = 0;
  Tick debt_ticks = 0;
  Tick offered_ticks = 0;
  Nanoseconds next_deadline_ns = 0;

  Tick observations = 0;
  Tick backward_observations = 0;
  Tick forward_tick_accrual = 0;
  Tick stall_observations = 0;
  Tick stall_ticks_accrued = 0;
  Tick executed_ticks_total = 0;
  Tick catch_up_ticks_executed = 0;
  Tick catch_up_batches_completed = 0;
  Tick yields_requested = 0;
  Tick peak_debt_ticks = 0;

  bool clock_went_backward = false;
  bool arithmetic_saturated = false;
  bool publish_render_allowed = true;
  bool yield_after_offered_work = false;

  friend bool operator==(const SchedulerSnapshot&,
                         const SchedulerSnapshot&) = default;
};

// SDK-independent shadow of the fixed-rate coordinator. It owns no thread,
// sleeps, guest calls, render publication, or presentation policy. Those are
// deliberately expressed as decisions for a later recovered integration.
class FixedScheduler {
 public:
  explicit FixedScheduler(Nanoseconds epoch_ns,
                          WorkPolicy policy = {}) noexcept;

  // ObserveHostTime accrues work from the exact rational deadline sequence.
  // A backward observation is diagnosed and clamped to the prior effective
  // observation; it can never reduce target_tick or forgive existing debt.
  [[nodiscard]] SchedulerSnapshot ObserveHostTime(Nanoseconds now_ns) noexcept;

  // Commit only work that the preceding decision offered. Partial completion
  // is valid and retains the unexecuted remainder as debt.
  [[nodiscard]] CommitStatus CommitExecuted(Tick ticks) noexcept;

  [[nodiscard]] SchedulerSnapshot Snapshot() const noexcept;

  // deadline(n) = epoch + floor(n * 1e9 / 60), with saturating public output.
  [[nodiscard]] Nanoseconds DeadlineFor(Tick tick) const noexcept;

 private:
  [[nodiscard]] Tick TargetFor(Nanoseconds effective_now_ns,
                               bool* saturated) const noexcept;
  void RefreshDecision() noexcept;

  WorkPolicy policy_;
  SchedulerSnapshot state_;
  Tick last_offered_ticks_ = 0;
};

}  // namespace thps8::scheduler
