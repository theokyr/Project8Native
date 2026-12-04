#include "guest_command_queue.h"
#include <algorithm>
#include <exception>
#include <utility>
namespace thps8::guest {
GuestCommandQueue::GuestCommandQueue(GuestCommandQueueConfig c)
    : capacity_(c.capacity), current_revision_(c.current_revision),
      supported_targets_(std::move(c.supported_targets)) {}
bool GuestCommandQueue::Supports(CommandTarget t) const noexcept {
  return std::find(supported_targets_.begin(), supported_targets_.end(), t) !=
         supported_targets_.end();
}
OwnerBindStatus GuestCommandQueue::BindOwner(GuestOwnerToken owner) noexcept {
  std::lock_guard l(mutex_);
  ++counters_.bind_attempts;
  if (!owner) {
    ++counters_.bind_zero;
    return OwnerBindStatus::ZeroOwner;
  }
  if (!owner_) {
    owner_ = owner;
    ++counters_.bind_successes;
    return OwnerBindStatus::Bound;
  }
  if (owner_ == owner) {
    ++counters_.bind_repeats;
    return OwnerBindStatus::AlreadyBound;
  }
  ++counters_.bind_conflicts;
  return OwnerBindStatus::ConflictingOwner;
}
Admission GuestCommandQueue::Enqueue(CommandSubmission s) {
  std::lock_guard l(mutex_);
  ++counters_.admission_attempts;
  if (sealed_) {
    ++counters_.rejected_shutdown;
    return {AdmissionStatus::ShuttingDown};
  }
  if (!Supports(s.target)) {
    ++counters_.rejected_target;
    return {AdmissionStatus::UnsupportedTarget};
  }
  if (s.revision != current_revision_) {
    ++counters_.rejected_revision;
    return {AdmissionStatus::StaleRevision};
  }
  if (!capacity_ || outstanding_ >= capacity_) {
    ++counters_.rejected_full;
    return {AdmissionStatus::QueueFull};
  }
  auto id = next_id_++, seq = next_sequence_++;
  ingress_.push_back({id, s.revision, s.target, seq, s.deadline,
                      std::move(s.cancellation), std::move(s.command)});
  ++outstanding_;
  ++counters_.admitted;
  return {AdmissionStatus::Accepted, id, seq};
}
void GuestCommandQueue::CompleteLocked(const QueuedCommand &c,
                                       CompletionStatus s, ExecutionMode m,
                                       std::string d, CommandResult r) {
  completions_.push_back(
      {c.id, c.revision, c.enqueue_sequence, s, m, std::move(d), std::move(r)});
  --outstanding_;
  ++counters_.completed;
  switch (s) {
  case CompletionStatus::Success:
    ++counters_.completed_success;
    break;
  case CompletionStatus::Rejected:
    ++counters_.completed_rejected;
    break;
  case CompletionStatus::Cancelled:
    ++counters_.completed_cancelled;
    break;
  case CompletionStatus::Expired:
    ++counters_.completed_expired;
    break;
  case CompletionStatus::GuestUnavailable:
    ++counters_.completed_unavailable;
    break;
  case CompletionStatus::WrongThread:
    ++counters_.completed_wrong_thread;
    break;
  case CompletionStatus::GuestFault:
    ++counters_.completed_guest_fault;
    break;
  }
  switch (m) {
  case ExecutionMode::None:
    ++counters_.completed_mode_none;
    break;
  case ExecutionMode::GuestCallFrame:
    ++counters_.completed_mode_guest_call_frame;
    break;
  case ExecutionMode::HostDiagnostic:
    ++counters_.completed_mode_host_diagnostic;
    break;
  }
}
DrainResult GuestCommandQueue::Drain(CommandTarget target,
                                     GuestOwnerToken owner,
                                     const GuestExecutionFrame &frame,
                                     GuestCommandExecutor &executor,
                                     CommandClock::time_point now) {
  std::size_t cohort_size = 0;
  {
    std::lock_guard l(mutex_);
    ++counters_.drain_attempts;
    if (sealed_) {
      ++counters_.drain_sealed;
      return {DrainStatus::Sealed, 0};
    }
    if (!owner_) {
      ++counters_.drain_unbound;
      return {DrainStatus::UnboundOwner, 0};
    }
    if (!owner) {
      ++counters_.drain_zero;
      return {DrainStatus::ZeroOwner, 0};
    }
    if (owner != owner_ || target.thread != GuestThread::MainXThread ||
        target.phase != GuestPhase::MainPostRetailBoundary) {
      ++counters_.drain_wrong_owner;
      return {DrainStatus::WrongOwner, 0};
    }
    if (!frame.Complete()) {
      ++counters_.drain_missing_frame;
      return {DrainStatus::MissingExecutionFrame, 0};
    }
    ++counters_.drain_successes;
    // Snapshot this admission cohort. Concurrent producers remain ordered but
    // are deliberately deferred to the next owner boundary. Keeping the cohort
    // queue-owned also lets terminal cancellation retire any not-yet-executing
    // tail without calling the executor.
    while (!ingress_.empty()) {
      owner_pending_.push_back(std::move(ingress_.front()));
      ingress_.pop_front();
    }
    cohort_size = owner_pending_.size();
  }
  std::size_t n = 0;
  while (n < cohort_size) {
    QueuedCommand c;
    {
      std::lock_guard l(mutex_);
      // CancelAllForShutdown may have retired the unexecuted cohort tail.
      if (owner_pending_.empty())
        break;
      c = std::move(owner_pending_.front());
      owner_pending_.pop_front();
    }
    CompletionStatus s = CompletionStatus::Success;
    ExecutionMode m = ExecutionMode::None;
    std::string d;
    CommandResult r;
    if (c.target != target)
      s = CompletionStatus::WrongThread;
    else if (c.cancellation && c.cancellation->IsCancelled())
      s = CompletionStatus::Cancelled;
    else if (now >= c.deadline)
      s = CompletionStatus::Expired;
    else if (!executor.GuestAvailable(frame))
      s = CompletionStatus::GuestUnavailable;
    else
      try {
        {
          std::lock_guard l(mutex_);
          ++counters_.executor_attempts;
        }
        auto e = executor.Execute(c.command, frame);
        {
          std::lock_guard l(mutex_);
          ++counters_.executor_returns;
        }
        s = e.status;
        m = e.execution_mode;
        d = std::move(e.detail);
        r = std::move(e.result);
        if (s != CompletionStatus::Success && s != CompletionStatus::Rejected &&
            s != CompletionStatus::GuestUnavailable) {
          s = CompletionStatus::Rejected;
          m = ExecutionMode::None;
          d = "executor returned a queue-owned completion status";
          r = {};
        } else if (s == CompletionStatus::Success) {
          const bool valid_query =
              std::holds_alternative<QueryPredicate>(c.command) &&
              m == ExecutionMode::GuestCallFrame &&
              std::holds_alternative<PredicateResult>(r);
          const bool valid_diagnostic =
              std::holds_alternative<DiagnosticCommand>(c.command) &&
              m == ExecutionMode::HostDiagnostic &&
              std::holds_alternative<DiagnosticResult>(r);
          const bool valid_package =
              std::holds_alternative<LoadPackageCommand>(c.command) &&
              m == ExecutionMode::GuestCallFrame &&
              std::holds_alternative<thp8_seed_guest::Receipt>(r) &&
              std::get<thp8_seed_guest::Receipt>(r).Success() &&
              std::get<thp8_seed_guest::Receipt>(r).ConservationValid();
          if (!valid_query && !valid_diagnostic && !valid_package) {
            s = CompletionStatus::Rejected;
            m = ExecutionMode::None;
            d = "execution mode or result does not match command kind";
            r = {};
          }
        }
      } catch (const std::exception &e) {
        {
          std::lock_guard l(mutex_);
          ++counters_.executor_faults;
        }
        s = CompletionStatus::GuestFault;
        m = ExecutionMode::None;
        d = e.what();
      } catch (...) {
        {
          std::lock_guard l(mutex_);
          ++counters_.executor_faults;
        }
        s = CompletionStatus::GuestFault;
        m = ExecutionMode::None;
        d = "unknown guest fault";
      }
    {
      std::lock_guard l(mutex_);
      CompleteLocked(c, s, m, std::move(d), std::move(r));
    }
    ++n;
  }
  return {DrainStatus::Drained, n};
}
std::vector<CommandCompletion> GuestCommandQueue::TakeCompletions() {
  std::lock_guard l(mutex_);
  std::vector<CommandCompletion> r;
  r.reserve(completions_.size());
  while (!completions_.empty()) {
    r.push_back(std::move(completions_.front()));
    completions_.pop_front();
  }
  return r;
}
std::size_t GuestCommandQueue::CancelAllForShutdown() noexcept {
  std::lock_guard l(mutex_);
  sealed_ = true;
  const auto n = owner_pending_.size() + ingress_.size();
  while (!owner_pending_.empty()) {
    CompleteLocked(owner_pending_.front(), CompletionStatus::Cancelled,
                   ExecutionMode::None, "queue sealed for shutdown");
    owner_pending_.pop_front();
  }
  while (!ingress_.empty()) {
    CompleteLocked(ingress_.front(), CompletionStatus::Cancelled,
                   ExecutionMode::None, "queue sealed for shutdown");
    ingress_.pop_front();
  }
  return n;
}
std::size_t GuestCommandQueue::Outstanding() const noexcept {
  std::lock_guard l(mutex_);
  return outstanding_;
}
CommandRevision GuestCommandQueue::CurrentRevision() const noexcept {
  return current_revision_;
}
QueueSnapshot GuestCommandQueue::Snapshot() const noexcept {
  std::lock_guard l(mutex_);
  return {counters_, outstanding_, completions_.size(), owner_ != 0, sealed_};
}
} // namespace thps8::guest
