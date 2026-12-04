#include "fixed_tick_coordinator.h"

#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
using namespace thps8::scheduler;
void Check(bool value, const char* reason) {
  if (!value) {
    std::cerr << "fixed_tick_coordinator_edge: " << reason << '\n';
    std::exit(1);
  }
}

void ExactTicketAndPause() {
  FixedTickCoordinator c(9, 0);
  auto first = c.Begin(9, 100'000'000, true);
  Check(first.status == BeginStatus::Ready, "paused work remains due");
  for (int field = 0; field < 3; ++field) {
    auto forged = first.ticket;
    if (field == 0) ++forged.serial;
    if (field == 1) ++forged.iteration;
    if (field == 2) forged.gameplay_paused = false;
    Check(c.Complete(9, forged, Completion::Executed) == TransitionStatus::Invalid,
          "every ticket field participates in identity");
    Check(c.Snapshot().ticket == first.ticket && c.Snapshot().scheduler.executed_tick == 0,
          "forged completion does not consume legitimate reservation");
  }
  Check(c.Complete(9, first.ticket, Completion::NotExecuted) == TransitionStatus::Accepted,
        "unexecuted paused reservation cancels");
  auto retry = c.Begin(9, 100'000'000, false);
  Check(retry.ticket.iteration == first.ticket.iteration &&
        retry.ticket.serial != first.ticket.serial && !retry.ticket.gameplay_paused,
        "retry uses fresh serial and current pause observation without losing ordinal");
  Check(c.Complete(9, first.ticket, Completion::Executed) == TransitionStatus::Invalid,
        "cancelled ticket cannot complete a retry");
  Check(c.Snapshot().ticket == retry.ticket, "stale completion leaves retry active");
  Check(c.Complete(9, retry.ticket, Completion::Executed) == TransitionStatus::Accepted,
        "retry completes once");
  for (Tick iteration = 2; iteration <= 6; ++iteration) {
    const auto next = c.Begin(9, 100'000'000, iteration % 2 == 0);
    Check(next.status == BeginStatus::Ready && next.ticket.iteration == iteration &&
          next.ticket.gameplay_paused == (iteration % 2 == 0),
          "alternating pause observations neither skip nor duplicate iterations");
    Check(c.Complete(9, retry.ticket, Completion::Executed) == TransitionStatus::Invalid,
          "already committed ticket cannot consume later work");
    Check(c.Complete(9, next.ticket, Completion::Executed) == TransitionStatus::Accepted,
          "paused and unpaused iterations each count once");
  }
  Check(c.Snapshot().scheduler.executed_ticks_total == 6 &&
        c.Snapshot().scheduler.debt_ticks == 0, "exact debt drained across pause changes");
}

void SuspensionAndBackwardTime() {
  FixedTickCoordinator c(9, 0);
  Check(c.ConfirmSuspension(9, 100'000'000, 11) == TransitionStatus::Accepted,
        "first suspension admitted");
  const auto stopped = c.Snapshot().scheduler;
  Check(c.Resume(8, 9'000'000'000, 11) == TransitionStatus::WrongOwner &&
        c.Resume(9, 9'000'000'000, 12) == TransitionStatus::Invalid,
        "invalid resume cannot advance hidden host clock");
  Check(c.ConfirmSuspension(9, 9'000'000'000, 12) == TransitionStatus::Invalid,
        "nested suspension rejected");
  Check(c.Snapshot().scheduler == stopped, "invalid transitions preserve scheduler");
  Check(c.Resume(9, 1'100'000'000, 11) == TransitionStatus::Accepted,
        "exact one-second stop excluded");
  Check(c.Resume(9, 9'000'000'000, 11) == TransitionStatus::Invalid,
        "duplicate resume cannot exclude more time");
  auto begin = c.Begin(9, 1'000'000'000, false);
  Check(begin.status == BeginStatus::Ready && begin.scheduler.target_tick == 6 &&
        begin.scheduler.clock_went_backward,
        "backward host observation cannot forgive pre-stop debt");
  Check(c.Complete(9, begin.ticket, Completion::NotExecuted) == TransitionStatus::Accepted,
        "cancel only reserved work");
  Check(c.ConfirmSuspension(9, 900'000'000, 22) == TransitionStatus::Accepted,
        "backward suspension starts at monotonic observed high-water mark");
  Check(c.Resume(9, 950'000'000, 22) == TransitionStatus::Accepted,
        "backward resume excludes no negative interval");
  begin = c.Begin(9, 1'200'000'000, true);
  Check(begin.scheduler.target_tick == 12 && begin.scheduler.debt_ticks == 12,
        "two-tenths eligible time retains all twelve iterations");
}

void YieldAndFaultBoundaries() {
  for (bool yield : {false, true}) {
    FixedTickCoordinator c(9, 0, {0, yield});
    auto begin = c.Begin(9, 100'000'000, false);
    Check(c.Complete(9, begin.ticket, Completion::NotExecuted) == TransitionStatus::Accepted &&
          !c.Snapshot().yield_requested, "cancellation does not count a completed batch");
    begin = c.Begin(9, 100'000'000, false);
    Check(c.Complete(9, begin.ticket, Completion::Executed) == TransitionStatus::Accepted &&
          c.Snapshot().yield_requested == yield,
          "zero batch size normalizes to one with configured yielding");
    begin = c.Begin(9, 100'000'000, false);
    Check(c.Complete(9, begin.ticket, Completion::Indeterminate) == TransitionStatus::Faulted,
          "uncertain execution faults rather than retrying");
    const auto fault = c.Snapshot();
    Check(c.ConfirmSuspension(9, 200'000'000, 44) == TransitionStatus::Faulted &&
          c.Resume(9, 300'000'000, 44) == TransitionStatus::Faulted &&
          c.Complete(9, begin.ticket, Completion::Executed) == TransitionStatus::Faulted,
          "suspension and late completion cannot revive fault");
    Check(c.Begin(9, std::numeric_limits<Nanoseconds>::max(), false).status == BeginStatus::Faulted,
          "faulted begin cannot revive execution");
    Check(c.Snapshot().scheduler == fault.scheduler && !c.Snapshot().render_publication_allowed,
          "faulted operations cannot change time, debt or publication eligibility");
  }
}
}  // namespace

int main() {
  ExactTicketAndPause();
  SuspensionAndBackwardTime();
  YieldAndFaultBoundaries();
}
