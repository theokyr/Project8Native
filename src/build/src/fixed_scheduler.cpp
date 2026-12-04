#include "fixed_scheduler.h"

#include <algorithm>
#include <limits>

namespace thps8::scheduler {
namespace {

constexpr Tick kTickMax = std::numeric_limits<Tick>::max();
constexpr Nanoseconds kNanosecondsMax =
    std::numeric_limits<Nanoseconds>::max();

template <typename T>
T SaturatingAdd(T left, T right, bool* saturated = nullptr) noexcept {
  if (right > std::numeric_limits<T>::max() - left) {
    if (saturated != nullptr) {
      *saturated = true;
    }
    return std::numeric_limits<T>::max();
  }
  return left + right;
}

Tick SaturatingSubtract(Tick greater, Tick lesser) noexcept {
  return greater >= lesser ? greater - lesser : 0;
}

Nanoseconds TickOffset(Tick tick, bool* saturated) noexcept {
  const Tick whole_seconds = tick / kSimulationTicksPerSecond;
  const Tick remainder = tick % kSimulationTicksPerSecond;
  if (whole_seconds > kNanosecondsMax / kNanosecondsPerSecond) {
    *saturated = true;
    return kNanosecondsMax;
  }

  const Nanoseconds whole = whole_seconds * kNanosecondsPerSecond;
  const Nanoseconds fraction =
      (remainder * kNanosecondsPerSecond) / kSimulationTicksPerSecond;
  return SaturatingAdd(whole, fraction, saturated);
}

}  // namespace

FixedScheduler::FixedScheduler(Nanoseconds epoch_ns, WorkPolicy policy) noexcept
    : policy_(policy) {
  // A zero-sized batch would turn retained debt into a permanent deadlock.
  // Normalize it to the smallest cooperative unit; this still changes only
  // the decision surface and never advances simulation by itself.
  policy_.max_ticks_per_batch = std::max<Tick>(1, policy_.max_ticks_per_batch);
  state_.epoch_ns = epoch_ns;
  state_.observed_now_ns = epoch_ns;
  state_.effective_now_ns = epoch_ns;
  RefreshDecision();
}

SchedulerSnapshot FixedScheduler::ObserveHostTime(Nanoseconds now_ns) noexcept {
  state_.observations = SaturatingAdd(state_.observations, Tick{1},
                                      &state_.arithmetic_saturated);
  state_.observed_now_ns = now_ns;
  state_.clock_went_backward = now_ns < state_.effective_now_ns;
  if (state_.clock_went_backward) {
    state_.backward_observations = SaturatingAdd(
        state_.backward_observations, Tick{1}, &state_.arithmetic_saturated);
  } else {
    state_.effective_now_ns = now_ns;
  }

  bool target_saturated = false;
  const Tick observed_target = TargetFor(state_.effective_now_ns,
                                         &target_saturated);
  state_.arithmetic_saturated |= target_saturated;
  const Tick previous_target = state_.target_tick;
  state_.target_tick = std::max(previous_target, observed_target);

  const Tick newly_due = state_.target_tick - previous_target;
  state_.forward_tick_accrual = SaturatingAdd(
      state_.forward_tick_accrual, newly_due, &state_.arithmetic_saturated);
  if (newly_due > 1) {
    state_.stall_observations = SaturatingAdd(
        state_.stall_observations, Tick{1}, &state_.arithmetic_saturated);
    state_.stall_ticks_accrued = SaturatingAdd(
        state_.stall_ticks_accrued, newly_due - 1,
        &state_.arithmetic_saturated);
  }

  RefreshDecision();
  return state_;
}

CommitStatus FixedScheduler::CommitExecuted(Tick ticks) noexcept {
  if (ticks > last_offered_ticks_) {
    return CommitStatus::ExceedsOfferedWork;
  }

  const Tick debt_before = state_.debt_ticks;
  state_.executed_tick =
      SaturatingAdd(state_.executed_tick, ticks, &state_.arithmetic_saturated);
  state_.executed_ticks_total = SaturatingAdd(
      state_.executed_ticks_total, ticks, &state_.arithmetic_saturated);
  if (debt_before > 1) {
    state_.catch_up_ticks_executed = SaturatingAdd(
        state_.catch_up_ticks_executed, ticks, &state_.arithmetic_saturated);
    if (ticks != 0) {
      state_.catch_up_batches_completed = SaturatingAdd(
          state_.catch_up_batches_completed, Tick{1},
          &state_.arithmetic_saturated);
    }
  }

  const bool yielded = ticks != 0 &&
                       state_.executed_tick < state_.target_tick &&
                       policy_.yield_between_catch_up_batches;
  if (yielded) {
    state_.yields_requested = SaturatingAdd(
        state_.yields_requested, Tick{1}, &state_.arithmetic_saturated);
  }

  RefreshDecision();
  return CommitStatus::Accepted;
}

SchedulerSnapshot FixedScheduler::Snapshot() const noexcept { return state_; }

Nanoseconds FixedScheduler::DeadlineFor(Tick tick) const noexcept {
  bool saturated = false;
  const Nanoseconds offset = TickOffset(tick, &saturated);
  return SaturatingAdd(state_.epoch_ns, offset, &saturated);
}

Tick FixedScheduler::TargetFor(Nanoseconds effective_now_ns,
                               bool* saturated) const noexcept {
  if (effective_now_ns < state_.epoch_ns) {
    return 0;
  }

  const Nanoseconds elapsed = effective_now_ns - state_.epoch_ns;
  const Tick whole_seconds = elapsed / kNanosecondsPerSecond;
  const Nanoseconds remainder = elapsed % kNanosecondsPerSecond;

  Tick target = 0;
  if (whole_seconds > kTickMax / kSimulationTicksPerSecond) {
    *saturated = true;
    target = kTickMax;
  } else {
    target = whole_seconds * kSimulationTicksPerSecond;
  }

  // Invert floor(n * 1e9 / 60) <= elapsed without floating point. The
  // remainder multiplication is bounded by 60 * 1e9 and cannot overflow.
  const Tick fractional_ticks =
      ((remainder + 1) * kSimulationTicksPerSecond - 1) /
      kNanosecondsPerSecond;
  return SaturatingAdd(target, fractional_ticks, saturated);
}

void FixedScheduler::RefreshDecision() noexcept {
  state_.debt_ticks =
      SaturatingSubtract(state_.target_tick, state_.executed_tick);
  state_.peak_debt_ticks = std::max(state_.peak_debt_ticks, state_.debt_ticks);
  state_.offered_ticks = std::min(state_.debt_ticks,
                                  policy_.max_ticks_per_batch);
  last_offered_ticks_ = state_.offered_ticks;
  state_.publish_render_allowed = state_.debt_ticks == 0;
  state_.yield_after_offered_work =
      policy_.yield_between_catch_up_batches &&
      state_.offered_ticks != 0 && state_.debt_ticks > state_.offered_ticks;

  bool deadline_saturated = false;
  const Nanoseconds offset = TickOffset(
      state_.executed_tick == kTickMax ? kTickMax : state_.executed_tick + 1,
      &deadline_saturated);
  state_.next_deadline_ns =
      SaturatingAdd(state_.epoch_ns, offset, &deadline_saturated);
  state_.arithmetic_saturated |= deadline_saturated;
}

}  // namespace thps8::scheduler
