#include "fixed_tick_coordinator.h"
#include <cstdlib>
#include <iostream>

namespace {
using namespace thps8::scheduler;
constexpr CoordinatorOwner kOwner = 29;
void Check(bool value, const char* message) {
  if (!value) {
    std::cerr << "fixed_iteration_yield_regression: " << message << '\n';
    std::exit(1);
  }
}
constexpr Nanoseconds Deadline(Tick tick) {
  return tick * 1'000'000'000ULL / 60;
}

// Mirrors the old and new runtime admission/completion order, with a synthetic
// natural iteration taking exactly one period. Neither model executes guests.
void ContinuousOneTickLag() {
  FixedTickCoordinator cached(kOwner, 0), fresh(kOwner, 0);
  unsigned cached_yields = 0, fresh_yields = 0;
  for (Tick tick = 1; tick <= 24; ++tick) {
    const auto start = Deadline(tick), finish = Deadline(tick + 1);
    const auto old_ticket = cached.Begin(kOwner, start, false);
    const auto admission = fresh.ObserveForPublication(kOwner, start);
    Check(admission.status == PublicationStatus::Debt &&
          !fresh.Snapshot().ticket.serial,
          "new runtime observes due work without reserving it");
    const auto new_ticket = fresh.Begin(kOwner, start, false);
    Check(old_ticket.status == BeginStatus::Ready &&
          new_ticket.status == BeginStatus::Ready &&
          old_ticket.ticket.iteration == tick && new_ticket.ticket.iteration == tick &&
          old_ticket.scheduler.debt_ticks == 1 && new_ticket.scheduler.debt_ticks == 1,
          "both paths admit the identical one due natural iteration");
    Check(cached.Complete(kOwner, old_ticket.ticket, Completion::Executed) ==
          TransitionStatus::Accepted &&
          fresh.CompleteAt(kOwner, new_ticket.ticket, Completion::Executed, finish) ==
          TransitionStatus::Accepted, "both paths complete exactly one actual iteration");
    const auto old_done = cached.Snapshot(), new_done = fresh.Snapshot();
    Check(old_done.scheduler.executed_tick == tick && new_done.scheduler.executed_tick == tick,
          "fresh observations add no extra execution credit");
    Check(old_done.scheduler.debt_ticks == 0 && new_done.scheduler.debt_ticks == 1,
          "old completion temporarily loses sight of debt created by its own work");
    cached_yields += old_done.yield_requested;
    fresh_yields += new_done.yield_requested;
    Check(!old_done.yield_requested && new_done.yield_requested == (tick % 4 == 0),
          "fresh completion yields every four continuously overdue completions");
    const auto publication = fresh.ObserveForPublication(kOwner, finish);
    Check(publication.status == PublicationStatus::Debt &&
          fresh.Snapshot().yield_requested == new_done.yield_requested,
          "idle observation cannot acknowledge the pending cooperative yield");
  }
  Check(cached_yields == 0 && fresh_yields == 6,
        "regression distinguishes cached batch starvation from fresh accounting");
}

void OnTimeWorkStillWaitsWithoutAdmission() {
  FixedTickCoordinator c(kOwner, 0);
  const auto first = c.Begin(kOwner, Deadline(1), false);
  Check(c.CompleteAt(kOwner, first.ticket, Completion::Executed, Deadline(1) + 1) ==
        TransitionStatus::Accepted, "short natural iteration completes before next deadline");
  for (Nanoseconds sample : {Deadline(1) + 1, Deadline(2) - 1}) {
    const auto idle = c.ObserveForPublication(kOwner, sample);
    Check(idle.status == PublicationStatus::Allowed &&
          idle.next_host_deadline_ns == Deadline(2) &&
          idle.scheduler.executed_tick == 1 && !c.Snapshot().ticket.serial &&
          !c.Snapshot().yield_requested,
          "idle runtime can wait without reserving or crediting work");
  }
  Check(c.ObserveForPublication(kOwner, Deadline(2)).status == PublicationStatus::Debt,
        "only the next exact rational deadline ends the idle wait");
  const auto next = c.Begin(kOwner, Deadline(2), false);
  Check(next.status == BeginStatus::Ready && next.ticket.iteration == 2,
        "next ticket is still explicit and sequential");
}
}  // namespace

int main() {
  ContinuousOneTickLag();
  OnTimeWorkStillWaitsWithoutAdmission();
  std::cout << "fixed_iteration_yield_regression: PASS\n";
}
