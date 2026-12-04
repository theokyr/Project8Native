#include "fixed_tick_coordinator.h"
#include <algorithm>
#include <limits>

namespace thps8::scheduler {
FixedTickCoordinator::FixedTickCoordinator(CoordinatorOwner owner, Nanoseconds epoch_ns,
                                           WorkPolicy policy) noexcept
    : owner_(owner), scheduler_(epoch_ns, policy), policy_(policy), last_host_ns_(epoch_ns) {
  policy_.max_ticks_per_batch = std::max<Tick>(1, policy_.max_ticks_per_batch);
  faulted_ = owner == 0 || ArithmeticInvalid();
}
bool FixedTickCoordinator::ValidOwner(CoordinatorOwner owner) const noexcept {
  return owner && owner == owner_;
}
bool FixedTickCoordinator::ArithmeticInvalid() const noexcept {
  const auto state = scheduler_.Snapshot();
  return state.arithmetic_saturated ||
      excluded_ns_ > std::numeric_limits<Nanoseconds>::max() - state.next_deadline_ns;
}
Nanoseconds FixedTickCoordinator::EligibleTime(Nanoseconds host_ns) noexcept {
  last_host_ns_ = std::max(last_host_ns_, host_ns);
  return host_ns >= excluded_ns_ ? host_ns - excluded_ns_ : 0;
}
CoordinatorDecision FixedTickCoordinator::Snapshot() const noexcept {
  CoordinatorDecision result;
  result.scheduler = scheduler_.Snapshot();
  result.ticket = active_;
  const bool invalid = faulted_ || ArithmeticInvalid();
  result.status = invalid ? BeginStatus::Faulted : suspended_ ? BeginStatus::Suspended :
      active_.serial ? BeginStatus::Busy : BeginStatus::Wait;
  const auto deadline = result.scheduler.next_deadline_ns;
  result.next_host_deadline_ns = excluded_ns_ > std::numeric_limits<Nanoseconds>::max() - deadline
      ? std::numeric_limits<Nanoseconds>::max() : deadline + excluded_ns_;
  result.render_publication_allowed = !invalid && !suspended_ && !active_.serial &&
                                     result.scheduler.publish_render_allowed;
  result.yield_requested = yield_requested_;
  return result;
}
CoordinatorDecision FixedTickCoordinator::Begin(CoordinatorOwner owner, Nanoseconds host_ns,
                                               bool gameplay_paused) noexcept {
  auto result = Snapshot();
  if (!ValidOwner(owner)) { result.status = BeginStatus::WrongOwner; return result; }
  if (faulted_ || suspended_ || active_.serial) return result;
  yield_requested_ = false;
  const auto state = scheduler_.ObserveHostTime(EligibleTime(host_ns));
  if (next_serial_ == std::numeric_limits<std::uint64_t>::max() || ArithmeticInvalid()) {
    faulted_ = true;
    return Snapshot();
  }
  if (!state.offered_ticks) { batch_completed_ = 0; return Snapshot(); }
  active_ = {next_serial_++, state.executed_tick + 1, gameplay_paused};
  result = Snapshot();
  result.status = BeginStatus::Ready;
  return result;
}
TransitionStatus FixedTickCoordinator::Complete(CoordinatorOwner owner, TickTicket ticket,
                                                Completion completion) noexcept {
  if (!ValidOwner(owner)) return TransitionStatus::WrongOwner;
  if (faulted_) return TransitionStatus::Faulted;
  if (!active_.serial || ticket != active_) return TransitionStatus::Invalid;
  active_ = {};
  if (completion == Completion::Indeterminate) {
    // Unknown partial execution cannot safely be retried or counted as done.
    faulted_ = true;
    return TransitionStatus::Faulted;
  }
  if (completion == Completion::NotExecuted) return TransitionStatus::Accepted;
  if (completion != Completion::Executed ||
      scheduler_.CommitExecuted(1) != CommitStatus::Accepted) {
    faulted_ = true;
    return TransitionStatus::Faulted;
  }
  if (ArithmeticInvalid()) {
    faulted_ = true;
    return TransitionStatus::Faulted;
  }
  ++batch_completed_;
  if (!scheduler_.Snapshot().debt_ticks) batch_completed_ = 0;
  else if (batch_completed_ >= policy_.max_ticks_per_batch) {
    yield_requested_ = policy_.yield_between_catch_up_batches;
    batch_completed_ = 0;
  }
  return TransitionStatus::Accepted;
}
TransitionStatus FixedTickCoordinator::CompleteAt(CoordinatorOwner owner, TickTicket ticket,
    Completion completion, Nanoseconds host_ns) noexcept {
  // Validate before observation: a stale completion must not alter the current
  // reservation, suspension high-water mark, batch accounting, or due work.
  if (!ValidOwner(owner)) return TransitionStatus::WrongOwner;
  if (faulted_) return TransitionStatus::Faulted;
  if (!active_.serial || ticket != active_) return TransitionStatus::Invalid;
  if (completion == Completion::Executed || completion == Completion::NotExecuted)
    (void)scheduler_.ObserveHostTime(EligibleTime(host_ns));
  const auto status = Complete(owner, ticket, completion);
  // Executed already checks arithmetic after committing its one proven tick.
  // A cancellation also needs the check after a new time observation.
  if (status == TransitionStatus::Accepted && ArithmeticInvalid()) {
    faulted_ = true;
    return TransitionStatus::Faulted;
  }
  return status;
}
PublicationDecision FixedTickCoordinator::ObserveForPublication(CoordinatorOwner owner,
                                                                Nanoseconds host_ns) noexcept {
  const auto cached = Snapshot();
  PublicationDecision result;
  result.scheduler = cached.scheduler;
  result.next_host_deadline_ns = cached.next_host_deadline_ns;
  if (!ValidOwner(owner)) { result.status = PublicationStatus::WrongOwner; return result; }
  if (cached.status == BeginStatus::Faulted) return result;
  if (suspended_) { result.status = PublicationStatus::Suspended; return result; }
  if (active_.serial) { result.status = PublicationStatus::Busy; return result; }

  (void)scheduler_.ObserveHostTime(EligibleTime(host_ns));
  result.host_time_observed = true;
  result.observed_host_ns = host_ns;
  if (ArithmeticInvalid()) faulted_ = true;
  const auto observed = Snapshot();
  result.scheduler = observed.scheduler;
  result.next_host_deadline_ns = observed.next_host_deadline_ns;
  result.status = faulted_ ? PublicationStatus::Faulted :
      result.scheduler.debt_ticks ? PublicationStatus::Debt : PublicationStatus::Allowed;
  return result;
}
TransitionStatus FixedTickCoordinator::ConfirmSuspension(CoordinatorOwner owner,
    Nanoseconds host_ns, std::uint64_t transition_identity) noexcept {
  if (!ValidOwner(owner)) return TransitionStatus::WrongOwner;
  if (faulted_) return TransitionStatus::Faulted;
  if (active_.serial) return TransitionStatus::Busy;
  if (!transition_identity || suspended_) return TransitionStatus::Invalid;
  (void)scheduler_.ObserveHostTime(EligibleTime(host_ns));
  if (ArithmeticInvalid()) {
    faulted_ = true;
    return TransitionStatus::Faulted;
  }
  suspended_at_ns_ = last_host_ns_;
  suspension_identity_ = transition_identity;
  suspended_ = true;
  return TransitionStatus::Accepted;
}
TransitionStatus FixedTickCoordinator::Resume(CoordinatorOwner owner, Nanoseconds host_ns,
                                              std::uint64_t transition_identity) noexcept {
  if (!ValidOwner(owner)) return TransitionStatus::WrongOwner;
  if (faulted_) return TransitionStatus::Faulted;
  if (!suspended_ || !transition_identity || transition_identity != suspension_identity_)
    return TransitionStatus::Invalid;
  last_host_ns_ = std::max(last_host_ns_, host_ns);
  excluded_ns_ += last_host_ns_ - suspended_at_ns_;
  suspended_ = false;
  suspension_identity_ = 0;
  (void)scheduler_.ObserveHostTime(last_host_ns_ - excluded_ns_);
  if (ArithmeticInvalid()) {
    faulted_ = true;
    return TransitionStatus::Faulted;
  }
  return TransitionStatus::Accepted;
}
}  // namespace thps8::scheduler
