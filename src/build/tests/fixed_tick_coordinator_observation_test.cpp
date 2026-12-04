#include "fixed_tick_coordinator.h"
#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
using namespace thps8::scheduler;
constexpr CoordinatorOwner kOwner = 17;
constexpr Nanoseconds kMaximum = std::numeric_limits<Nanoseconds>::max();
void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "fixed_tick_coordinator_observation: " << message << '\n';
    std::exit(1);
  }
}
void CompletionStallAccruesBeforeCommit() {
  for (const Nanoseconds host : {50'000'000ULL, 100'000'000ULL,
                                 250'000'000ULL, 1'000'000'000ULL}) {
    FixedTickCoordinator c(kOwner, 0);
    auto first = c.Begin(kOwner, 16'666'666, false);
    const Tick target = host * 60 / 1'000'000'000;
    Check(first.status == BeginStatus::Ready && first.ticket.iteration == 1,
          "reserve one first iteration");
    Check(c.CompleteAt(kOwner, first.ticket, Completion::Executed, host) ==
          TransitionStatus::Accepted, "completed iteration accepts current host sample");
    auto s = c.Snapshot();
    Check(s.scheduler.executed_tick == 1 && s.scheduler.target_tick == target &&
          s.scheduler.debt_ticks == target - 1 && !s.render_publication_allowed,
          "time spent executing accrues debt before publication eligibility");
    Check(s.scheduler.executed_ticks_total == 1,
          "observing a completion never credits newly due work");
    for (Tick tick = 2; tick <= target; ++tick) {
      const auto b = c.Begin(kOwner, host, tick % 2 == 0);
      Check(b.status == BeginStatus::Ready && b.ticket.iteration == tick,
            "every retained iteration is separately reserved");
      Check(c.CompleteAt(kOwner, b.ticket, Completion::Executed, host) ==
            TransitionStatus::Accepted, "catch-up iteration completes once");
      s = c.Snapshot();
      Check(s.scheduler.debt_ticks == target - tick,
            "completion-time refresh does not cap or forgive debt");
      Check(s.yield_requested == (tick % 4 == 0 && tick != target),
            "stall observed before first commit preserves four-completion yield batches");
    }
    const auto p = c.ObserveForPublication(kOwner, host);
    Check(p.status == PublicationStatus::Allowed && p.host_time_observed &&
          p.scheduler.executed_tick == target && !c.Snapshot().ticket.serial,
          "fresh drained-debt observation offers no execution ticket");
  }
}
void CachedSnapshotIsNotFreshPublicationAuthority() {
  FixedTickCoordinator c(kOwner, 0);
  auto b = c.Begin(kOwner, 16'666'666, false);
  Check(c.Complete(kOwner, b.ticket, Completion::Executed) == TransitionStatus::Accepted,
        "legacy completion remains available");
  Check(c.Snapshot().render_publication_allowed && c.Snapshot().scheduler.target_tick == 1,
        "legacy snapshot is explicitly cached rather than secretly reading host time");
  const auto p = c.ObserveForPublication(kOwner, 250'000'000);
  Check(p.status == PublicationStatus::Debt && p.scheduler.target_tick == 15 &&
        p.scheduler.executed_tick == 1 && p.scheduler.debt_ticks == 14,
        "publication observation rejects stale zero-debt snapshot");
  Check(p.observed_host_ns == 250'000'000 && p.host_time_observed &&
        !c.Snapshot().ticket.serial, "publication observation reserves nothing");
  b = c.Begin(kOwner, 250'000'000, false);
  Check(b.status == BeginStatus::Ready && b.ticket.iteration == 2,
        "debt still needs explicit iteration admission");
}
void RationalBoundaryAndBackwardPublicationObservation() {
  constexpr Nanoseconds epoch = 73;
  FixedTickCoordinator c(kOwner, epoch);
  Check(c.ObserveForPublication(kOwner, epoch + 16'666'665).status ==
        PublicationStatus::Allowed, "nanosecond before first deadline remains idle");
  auto p = c.ObserveForPublication(kOwner, epoch + 16'666'666);
  Check(p.status == PublicationStatus::Debt && p.scheduler.target_tick == 1,
        "rational floor deadline becomes due exactly");
  const auto b = c.Begin(kOwner, epoch + 16'666'666, false);
  const auto active = c.Snapshot();
  p = c.ObserveForPublication(kOwner, kMaximum);
  Check(p.status == PublicationStatus::Busy && !p.host_time_observed &&
        p.observed_host_ns == 0 && c.Snapshot().scheduler == active.scheduler &&
        c.Snapshot().ticket == b.ticket, "busy publication request cannot accrue time or consume ticket");
  Check(c.CompleteAt(kOwner, b.ticket, Completion::Executed, epoch + 16'666'667) ==
        TransitionStatus::Accepted, "one nanosecond after first deadline still one tick");
  p = c.ObserveForPublication(kOwner, epoch);
  Check(p.status == PublicationStatus::Allowed && p.host_time_observed &&
        p.observed_host_ns == epoch && p.scheduler.clock_went_backward &&
        p.scheduler.effective_now_ns == epoch + 16'666'667 &&
        p.next_host_deadline_ns == epoch + 33'333'333,
        "backward sample is explicit and clamped without resetting rational epoch");
  p = c.ObserveForPublication(kOwner, epoch + 33'333'332);
  Check(p.status == PublicationStatus::Allowed, "second floor deadline minus one");
  p = c.ObserveForPublication(kOwner, epoch + 33'333'333);
  Check(p.status == PublicationStatus::Debt && p.scheduler.target_tick == 2,
        "second floor deadline retains fractional carry");
}
void RejectedCompletionCannotMoveClock() {
  FixedTickCoordinator c(kOwner, 0);
  const auto b = c.Begin(kOwner, 100'000'000, true);
  const auto initial = c.Snapshot();
  Check(c.CompleteAt(kOwner + 1, b.ticket, Completion::Executed, kMaximum) ==
        TransitionStatus::WrongOwner, "wrong owner cannot observe completion time");
  for (unsigned field = 0; field < 3; ++field) {
    auto forged = b.ticket;
    if (field == 0) ++forged.serial;
    if (field == 1) ++forged.iteration;
    if (field == 2) forged.gameplay_paused = false;
    Check(c.CompleteAt(kOwner, forged, Completion::Executed, kMaximum) ==
          TransitionStatus::Invalid, "every forged ticket field rejects before clock observation");
    Check(c.Snapshot().scheduler == initial.scheduler && c.Snapshot().ticket == b.ticket,
          "rejected ticket preserves active reservation and all scheduler counters");
  }
  Check(c.CompleteAt(kOwner, b.ticket, Completion::NotExecuted, 100'000'000) ==
        TransitionStatus::Accepted, "prove no execution before suspension");
  Check(c.ConfirmSuspension(kOwner, 100'000'000, 91) == TransitionStatus::Accepted &&
        c.Resume(kOwner, 200'000'000, 91) == TransitionStatus::Accepted,
        "rejected far-future samples did not poison suspension high-water clock");
  const auto p = c.ObserveForPublication(kOwner, 200'000'000);
  Check(p.scheduler.target_tick == 6 && p.next_host_deadline_ns == 116'666'666,
        "only actual one-hundred-millisecond suspension interval excluded");
}
void CancelAccruesTimeButRetainsOrdinalAndPauseIsNotSuspension() {
  FixedTickCoordinator c(kOwner, 0);
  const auto b = c.Begin(kOwner, 16'666'666, true);
  Check(c.CompleteAt(kOwner, b.ticket, Completion::NotExecuted, 250'000'000) ==
        TransitionStatus::Accepted, "known cancellation accounts elapsed eligible time");
  Check(c.Snapshot().scheduler.target_tick == 15 &&
        c.Snapshot().scheduler.executed_tick == 0 && !c.Snapshot().yield_requested,
        "paused cancelled work neither excludes time nor counts a catch-up completion");
  const auto retry = c.Begin(kOwner, 250'000'000, false);
  Check(retry.ticket.iteration == 1 && retry.ticket.serial != b.ticket.serial,
        "cancellation retries ordinal with fresh transaction serial");
  const auto before = c.Snapshot();
  Check(c.CompleteAt(kOwner, b.ticket, Completion::Executed, kMaximum) == TransitionStatus::Invalid &&
        c.Snapshot().scheduler == before.scheduler && c.Snapshot().ticket == retry.ticket,
        "cancelled ticket cannot advance a new reservation's host clock");
  Check(c.CompleteAt(kOwner, retry.ticket, Completion::Executed, 100'000'000) ==
        TransitionStatus::Accepted, "backward completion still credits exact actual work");
  Check(c.Snapshot().scheduler.clock_went_backward && c.Snapshot().scheduler.debt_ticks == 14,
        "backward completion cannot erase accumulated debt");
}
void SuspensionPublicationAndDeadlineTranslation() {
  FixedTickCoordinator c(kOwner, 0);
  Check(c.ConfirmSuspension(kOwner, 100'000'000, 8) == TransitionStatus::Accepted,
        "explicit recovered stop admitted");
  const auto stopped = c.Snapshot();
  Check(c.ObserveForPublication(kOwner, kMaximum).status == PublicationStatus::Suspended &&
        !c.ObserveForPublication(kOwner, kMaximum).host_time_observed,
        "suspended publication neither advances host clock nor resumes work");
  Check(c.ObserveForPublication(kOwner + 1, kMaximum).status == PublicationStatus::WrongOwner &&
        c.Snapshot().scheduler == stopped.scheduler, "wrong owner and suspended checks are nonmutating");
  Check(c.Resume(kOwner, 1'100'000'000, 8) == TransitionStatus::Accepted,
        "only confirmed suspension interval excluded");
  auto p = c.ObserveForPublication(kOwner, 1'100'000'000);
  Check(p.status == PublicationStatus::Debt && p.scheduler.target_tick == 6 &&
        p.next_host_deadline_ns == 1'016'666'666, "old debt survives translated deadline");
  for (Tick i = 1; i <= 6; ++i) {
    const auto b = c.Begin(kOwner, 1'100'000'000, true);
    Check(c.CompleteAt(kOwner, b.ticket, Completion::Executed, 1'100'000'000) ==
          TransitionStatus::Accepted, "paused observation still executes one natural ordinal");
  }
  p = c.ObserveForPublication(kOwner, 1'116'666'665);
  Check(p.status == PublicationStatus::Allowed && p.next_host_deadline_ns == 1'116'666'666,
        "post-resume rational deadline uses exact excluded interval");
  p = c.ObserveForPublication(kOwner, 1'116'666'666);
  Check(p.status == PublicationStatus::Debt && p.scheduler.target_tick == 7,
        "first resumed deadline becomes due at exact translated nanosecond");
}
void UnknownCompletionAndOverflowFaultClosed() {
  for (const Completion completion : {Completion::Indeterminate, static_cast<Completion>(255)}) {
    FixedTickCoordinator c(kOwner, 0);
    const auto b = c.Begin(kOwner, 16'666'666, false);
    const auto before = c.Snapshot().scheduler;
    Check(c.CompleteAt(kOwner, b.ticket, completion, kMaximum) == TransitionStatus::Faulted &&
          c.Snapshot().scheduler == before && !c.Snapshot().ticket.serial,
          "unknown execution faults without observing time or awarding work");
    const auto p = c.ObserveForPublication(kOwner, kMaximum);
    Check(p.status == PublicationStatus::Faulted && !p.host_time_observed &&
          p.scheduler == before, "faulted publication check cannot revive or move clock");
  }
  FixedTickCoordinator c(kOwner, kMaximum - 20'000'000);
  const auto b = c.Begin(kOwner, kMaximum, false);
  Check(b.status == BeginStatus::Ready, "last representable first tick admitted");
  Check(c.CompleteAt(kOwner, b.ticket, Completion::Executed, kMaximum) == TransitionStatus::Faulted,
        "unrepresentable next deadline faults after actual one tick completion");
  Check(c.Snapshot().scheduler.executed_tick == 1 && !c.Snapshot().render_publication_allowed &&
        c.ObserveForPublication(kOwner, kMaximum).status == PublicationStatus::Faulted,
        "overflow does not erase proven work or publish false readiness");
}
void PublicationPollingIsNotExecutionOrYieldAcknowledgement() {
  FixedTickCoordinator c(kOwner, 0, {1, true});
  const auto b = c.Begin(kOwner, 100'000'000, false);
  Check(c.CompleteAt(kOwner, b.ticket, Completion::Executed, 100'000'000) ==
        TransitionStatus::Accepted && c.Snapshot().yield_requested, "one-tick batch requests cooperative yield");
  for (unsigned i = 0; i != 20; ++i) {
    const auto p = c.ObserveForPublication(kOwner, 100'000'000);
    Check(p.status == PublicationStatus::Debt && p.scheduler.executed_tick == 1 &&
          p.scheduler.debt_ticks == 5 && c.Snapshot().yield_requested &&
          !c.Snapshot().ticket.serial, "publication polling neither drains debt nor acknowledges a yield");
  }
}
} // namespace
int main() {
  CompletionStallAccruesBeforeCommit();
  CachedSnapshotIsNotFreshPublicationAuthority();
  RationalBoundaryAndBackwardPublicationObservation();
  RejectedCompletionCannotMoveClock();
  CancelAccruesTimeButRetainsOrdinalAndPauseIsNotSuspension();
  SuspensionPublicationAndDeadlineTranslation();
  UnknownCompletionAndOverflowFaultClosed();
  PublicationPollingIsNotExecutionOrYieldAcknowledgement();
  std::cout << "fixed_tick_coordinator_observation: PASS\n";
}
