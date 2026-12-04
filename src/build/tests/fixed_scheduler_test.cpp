#include "fixed_scheduler.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

namespace {

using thps8::scheduler::CommitStatus;
using thps8::scheduler::FixedScheduler;
using thps8::scheduler::Nanoseconds;
using thps8::scheduler::SchedulerSnapshot;
using thps8::scheduler::Tick;
using thps8::scheduler::WorkPolicy;

void Check(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "fixed_scheduler_test: " << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

void Drain(FixedScheduler& scheduler) {
  while (scheduler.Snapshot().debt_ticks != 0) {
    const SchedulerSnapshot before = scheduler.Snapshot();
    Check(before.offered_ticks != 0, "positive debt must offer bounded work");
    Check(scheduler.CommitExecuted(before.offered_ticks) ==
              CommitStatus::Accepted,
          "offered work commits");
  }
}

void TestExactRationalDeadlinesAndLongRunDrift() {
  constexpr Nanoseconds epoch = 123'456'789;
  FixedScheduler scheduler(epoch);
  Check(scheduler.DeadlineFor(0) == epoch, "tick zero is the epoch");
  Check(scheduler.DeadlineFor(1) == epoch + 16'666'666,
        "first deadline uses rational floor");
  Check(scheduler.DeadlineFor(2) == epoch + 33'333'333,
        "second deadline carries the rational remainder");
  Check(scheduler.DeadlineFor(60) == epoch + 1'000'000'000,
        "sixty ticks are exactly one second");

  constexpr Tick distant_tick = 60ULL * 60 * 24 * 365 * 10 + 37;
  const Nanoseconds distant = scheduler.DeadlineFor(distant_tick);
  Check(distant - epoch ==
            (distant_tick / 60) * 1'000'000'000ULL +
                ((distant_tick % 60) * 1'000'000'000ULL) / 60,
        "ten-year deadline has no accumulated drift");
  Check(scheduler.ObserveHostTime(distant - 1).target_tick == distant_tick - 1,
        "nanosecond before a deadline does not run early");
  Check(scheduler.ObserveHostTime(distant).target_tick == distant_tick,
        "deadline makes exactly its tick eligible");
}

void TestHitchDebtIsRetainedAndAccounted() {
  FixedScheduler scheduler(0, WorkPolicy{.max_ticks_per_batch = 4});
  const SchedulerSnapshot hitch = scheduler.ObserveHostTime(250'000'000);
  Check(hitch.target_tick == 15 && hitch.debt_ticks == 15,
        "250 ms hitch accrues all fifteen ticks");
  Check(hitch.offered_ticks == 4 && !hitch.publish_render_allowed,
        "batch cap suppresses render but does not cap debt");
  Check(hitch.stall_observations == 1 && hitch.stall_ticks_accrued == 14,
        "stall accrual is explicit");

  Check(scheduler.CommitExecuted(3) == CommitStatus::Accepted,
        "partial batch completion is accepted");
  Check(scheduler.Snapshot().debt_ticks == 12,
        "unexecuted offered work remains debt");
  Check(scheduler.CommitExecuted(5) == CommitStatus::ExceedsOfferedWork,
        "caller cannot claim more work than offered");
  Check(scheduler.Snapshot().debt_ticks == 12,
        "rejected commit changes no debt");
  Drain(scheduler);
  const SchedulerSnapshot drained = scheduler.Snapshot();
  Check(drained.executed_tick == 15 && drained.debt_ticks == 0,
        "all hitch ticks execute without discard");
  Check(drained.publish_render_allowed,
        "render resumes only when debt reaches zero");
  Check(drained.catch_up_ticks_executed == 15 &&
            drained.catch_up_batches_completed == 4 &&
            drained.yields_requested == 3,
        "catch-up batches and yields are deterministic");
}

void TestRequiredStallSizes() {
  for (const Nanoseconds stall_ms : {50ULL, 100ULL, 250ULL, 1'000ULL}) {
    FixedScheduler scheduler(7, WorkPolicy{.max_ticks_per_batch = 3});
    const SchedulerSnapshot observed =
        scheduler.ObserveHostTime(7 + stall_ms * 1'000'000ULL);
    const Tick ceiling = (stall_ms * 60 + 999) / 1'000;
    Check(observed.debt_ticks <= ceiling + 1,
          "required hitch debt obeys ceil(stall*60)+1 bound");
    Check(observed.debt_ticks >= ceiling - 1,
          "required hitch debt is retained rather than clamped");
    Drain(scheduler);
    Check(scheduler.Snapshot().executed_tick == observed.target_tick,
          "required hitch drains every eligible tick");
  }
}

void TestBackwardAndForwardHostObservations() {
  FixedScheduler scheduler(1'000);
  SchedulerSnapshot state = scheduler.ObserveHostTime(1'000'001'000);
  Check(state.target_tick == 60, "forward second accrues sixty ticks");
  Check(scheduler.CommitExecuted(4) == CommitStatus::Accepted,
        "initial batch executes");

  state = scheduler.ObserveHostTime(500'001'000);
  Check(state.clock_went_backward && state.backward_observations == 1,
        "backward host observation is explicit");
  Check(state.target_tick == 60 && state.debt_ticks == 56,
        "backward host observation cannot forgive debt");

  state = scheduler.ObserveHostTime(2'000'001'000);
  Check(!state.clock_went_backward && state.target_tick == 120,
        "later forward observation resumes rational accrual");
  Check(state.debt_ticks == 116 && state.peak_debt_ticks == 116,
        "forward jump preserves old and new debt");
}

std::vector<Tick> RunWithPresentationRate(Tick presentation_hz) {
  FixedScheduler scheduler(42, WorkPolicy{.max_ticks_per_batch = 5});
  std::vector<Tick> executed_at_sample;
  for (Tick sample = 0; sample <= presentation_hz * 2; ++sample) {
    const Nanoseconds sample_time =
        (sample / presentation_hz) * 1'000'000'000ULL +
        ((sample % presentation_hz) * 1'000'000'000ULL) /
            presentation_hz;
    (void)scheduler.ObserveHostTime(42 + sample_time);
    Drain(scheduler);
    executed_at_sample.push_back(scheduler.Snapshot().executed_tick);
  }
  return executed_at_sample;
}

void TestCapsAndPresentationAreIndependent() {
  // Different presentation sample rates see different intermediate samples,
  // but all reach the same authoritative tick at the same two-second boundary.
  for (const Tick rate : {10ULL, 20ULL, 30ULL, 60ULL, 120ULL, 240ULL}) {
    const std::vector<Tick> samples = RunWithPresentationRate(rate);
    Check(samples.back() == 120,
          "presentation rate cannot alter two seconds of simulation");
  }

  FixedScheduler small_batches(0, WorkPolicy{.max_ticks_per_batch = 1});
  FixedScheduler large_batches(0, WorkPolicy{.max_ticks_per_batch = 64});
  (void)small_batches.ObserveHostTime(1'000'000'000);
  (void)large_batches.ObserveHostTime(1'000'000'000);
  Drain(small_batches);
  Drain(large_batches);
  Check(small_batches.Snapshot().executed_tick ==
            large_batches.Snapshot().executed_tick,
        "work cap changes decisions, never final simulation state");
  Check(small_batches.Snapshot().yields_requested >
            large_batches.Snapshot().yields_requested,
        "smaller work cap reports more cooperative yields");
}

void TestDeterministicSnapshotsAndSaturation() {
  FixedScheduler left(99, WorkPolicy{.max_ticks_per_batch = 7});
  FixedScheduler right(99, WorkPolicy{.max_ticks_per_batch = 7});
  for (const Nanoseconds now : {99ULL, 16'666'765ULL, 80'000'099ULL,
                                79'000'099ULL, 500'000'099ULL}) {
    Check(left.ObserveHostTime(now) == right.ObserveHostTime(now),
          "identical observations produce identical trace snapshots");
    const Tick work = left.Snapshot().offered_ticks;
    Check(left.CommitExecuted(work) == right.CommitExecuted(work),
          "identical commits have identical status");
    Check(left.Snapshot() == right.Snapshot(),
          "identical commits produce identical trace snapshots");
  }

  constexpr Nanoseconds maximum = std::numeric_limits<Nanoseconds>::max();
  FixedScheduler saturated_deadline(maximum - 10);
  Check(saturated_deadline.DeadlineFor(1) == maximum,
        "epoch addition saturates instead of wrapping");
  SchedulerSnapshot state = saturated_deadline.ObserveHostTime(maximum);
  Check(state.arithmetic_saturated,
        "saturated next deadline is visible in snapshot diagnostics");
  Check(state.target_tick == 0,
        "sub-deadline time at maximum epoch does not invent a tick");

  FixedScheduler huge_tick(0);
  Check(huge_tick.DeadlineFor(std::numeric_limits<Tick>::max()) == maximum,
        "unrepresentable distant deadline saturates");
}

}  // namespace

int main() {
  TestExactRationalDeadlinesAndLongRunDrift();
  TestHitchDebtIsRetainedAndAccounted();
  TestRequiredStallSizes();
  TestBackwardAndForwardHostObservations();
  TestCapsAndPresentationAreIndependent();
  TestDeterministicSnapshotsAndSaturation();
  return EXIT_SUCCESS;
}
