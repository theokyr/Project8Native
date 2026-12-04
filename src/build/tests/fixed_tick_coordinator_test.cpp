#include "fixed_tick_coordinator.h"
#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
using namespace thps8::scheduler;
void Check(bool value, const char* why) {
  if (!value) { std::cerr << "fixed_tick_coordinator: " << why << '\n'; std::exit(1); }
}
void CompletionOwnership() {
  FixedTickCoordinator c(7, 100);
  Check(c.Begin(9, 1'000'000'100, false).status == BeginStatus::WrongOwner, "wrong owner");
  Check(c.Snapshot().scheduler.target_tick == 0, "wrong owner cannot observe time");
  auto begin = c.Begin(7, 16'666'766, true);
  Check(begin.status == BeginStatus::Ready && begin.ticket.iteration == 1 &&
        begin.ticket.gameplay_paused, "pause still offers due natural iteration");
  Check(!begin.render_publication_allowed, "in flight cannot publish");
  Check(c.Begin(7, 2'000'000'000, false).status == BeginStatus::Busy, "no reentry");
  Check(c.Snapshot().scheduler.target_tick == 1, "busy begin cannot alter offer/time");
  Check(c.Complete(9, begin.ticket, Completion::Executed) == TransitionStatus::WrongOwner,
        "wrong completer cannot commit");
  auto wrong = begin.ticket;
  ++wrong.serial;
  Check(c.Complete(7, wrong, Completion::Executed) == TransitionStatus::Invalid, "exact ticket");
  Check(c.Complete(7, begin.ticket, Completion::Executed) == TransitionStatus::Accepted,
        "commit actual completed iteration");
  Check(c.Complete(7, begin.ticket, Completion::Executed) == TransitionStatus::Invalid,
        "completion exactly once");
  Check(c.Snapshot().scheduler.executed_tick == 1 && c.Snapshot().render_publication_allowed,
        "successful completion drains debt");
}
void RetainedDebtAndYield() {
  FixedTickCoordinator c(1, 0);
  for (Tick iteration = 1; iteration <= 60; ++iteration) {
    auto begin = c.Begin(1, 1'000'000'000, false);
    Check(begin.status == BeginStatus::Ready && begin.ticket.iteration == iteration,
          "one ticket per retained iteration");
    Check(!begin.render_publication_allowed, "no render while debt/in flight");
    Check(c.Complete(1, begin.ticket, Completion::Executed) == TransitionStatus::Accepted,
          "retained work committed");
    const auto done = c.Snapshot();
    Check(done.scheduler.debt_ticks == 60 - iteration, "no debt discarded");
    Check(done.yield_requested == (iteration % 4 == 0 && iteration != 60),
          "yield only between bounded catch-up batches");
    Check(done.render_publication_allowed == (iteration == 60), "publish only after zero debt");
  }
  const auto wait = c.Begin(1, 1'000'000'000, false);
  Check(wait.status == BeginStatus::Wait && wait.next_host_deadline_ns == 1'016'666'666,
        "next rational deadline returned, never slept");
  (void)c.Begin(1, 0, false);
  Check(c.Snapshot().scheduler.backward_observations == 1, "backward clock diagnosed");
}
void FailureSemantics() {
  FixedTickCoordinator c(1, 0);
  auto begin = c.Begin(1, 20'000'000, false);
  Check(c.Complete(1, begin.ticket, Completion::NotExecuted) == TransitionStatus::Accepted,
        "proven no execution may cancel");
  Check(c.Snapshot().scheduler.debt_ticks == 1, "cancel retains debt");
  auto retry = c.Begin(1, 20'000'000, false);
  Check(retry.ticket.iteration == 1 && retry.ticket.serial != begin.ticket.serial,
        "retry new ticket same unexecuted ordinal");
  Check(c.Complete(1, retry.ticket, Completion::Indeterminate) == TransitionStatus::Faulted,
        "uncertain partial execution poisons coordinator");
  Check(c.Begin(1, 1'000'000'000, false).status == BeginStatus::Faulted &&
        c.Snapshot().scheduler.executed_tick == 0 && !c.Snapshot().render_publication_allowed,
        "no unsafe retry or false completed tick");
  FixedTickCoordinator invalid(0, 0);
  Check(invalid.Snapshot().status == BeginStatus::Faulted, "zero owner invalid");
}
void ExplicitSuspensionRetainsPriorDebt() {
  FixedTickCoordinator c(1, 0);
  Check(c.ConfirmSuspension(1, 100'000'000, 0) == TransitionStatus::Invalid,
        "no transition proof means no suspension");
  Check(c.ConfirmSuspension(1, 100'000'000, 17) == TransitionStatus::Accepted,
        "confirmed stop accrues pre-stop debt");
  Check(c.Snapshot().scheduler.debt_ticks == 6, "prior six iterations remain due");
  Check(c.Begin(1, 8'000'000'000, true).status == BeginStatus::Suspended,
        "suspended does not execute/accrue");
  Check(c.Resume(1, 8'000'000'000, 18) == TransitionStatus::Invalid, "matching transition");
  Check(c.Resume(1, 8'000'000'000, 17) == TransitionStatus::Accepted, "resume exact transition");
  Check(c.Snapshot().scheduler.debt_ticks == 6, "resume neither forgives nor invents debt");
  auto begin = c.Begin(1, 8'000'000'000, true);
  Check(begin.status == BeginStatus::Ready && begin.ticket.gameplay_paused,
        "gameplay pause distinct from coordinator suspension");
  Check(c.ConfirmSuspension(1, 8'000'000'000, 19) == TransitionStatus::Busy,
        "cannot suspend an in-flight iteration");
  Check(c.Complete(1, begin.ticket, Completion::Executed) == TransitionStatus::Accepted,
        "complete after resumed debt");
  (void)c.Begin(1, 8'100'000'000, false);
  Check(c.Snapshot().scheduler.target_tick == 12, "resumed host time accrues normally");
}
void SaturatedDeadlinesFaultClosed() {
  constexpr auto maximum = std::numeric_limits<Nanoseconds>::max();
  FixedTickCoordinator near_end(1, maximum - 10);
  Check(near_end.Snapshot().status == BeginStatus::Faulted &&
        !near_end.Snapshot().render_publication_allowed,
        "unrepresentable first deadline immediately faults");
  Check(near_end.Begin(1, maximum, false).status == BeginStatus::Faulted,
        "no infinite wait with zero offered work on saturation");
  FixedTickCoordinator suspended(1, 0);
  Check(suspended.ConfirmSuspension(1, 0, 19) == TransitionStatus::Accepted,
        "begin valid suspension");
  Check(suspended.Resume(1, maximum, 19) == TransitionStatus::Faulted,
        "translated host deadline overflow faults on resume");
  Check(suspended.Begin(1, maximum, false).status == BeginStatus::Faulted &&
        !suspended.Snapshot().render_publication_allowed,
        "overflow cannot advertise a future execution or publication");
}
}  // namespace
int main() {
  CompletionOwnership();
  RetainedDebtAndYield();
  FailureSemantics();
  ExplicitSuspensionRetainsPriorDebt();
  SaturatedDeadlinesFaultClosed();
}
