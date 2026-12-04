#pragma once
#include "guest_command_types.h"
#include <cstddef>
#include <deque>
#include <mutex>
#include <vector>
namespace thps8::guest {
class GuestCommandExecutor {
public:
  virtual ~GuestCommandExecutor() = default;
  [[nodiscard]] virtual bool
  GuestAvailable(const GuestExecutionFrame &) const noexcept = 0;
  [[nodiscard]] virtual ExecutionResult
  Execute(const GuestCommand &, const GuestExecutionFrame &) = 0;
};
struct GuestCommandQueueConfig {
  std::size_t capacity = 256;
  CommandRevision current_revision = 1;
  std::vector<CommandTarget> supported_targets = {
      {GuestPhase::MainPostRetailBoundary, GuestThread::MainXThread}};
};
struct QueueCounters {
  std::uint64_t admission_attempts = 0, admitted = 0, rejected_full = 0,
                rejected_shutdown = 0, rejected_target = 0,
                rejected_revision = 0, rejected_guest_unavailable = 0;
  std::uint64_t bind_attempts = 0, bind_successes = 0, bind_repeats = 0,
                bind_zero = 0, bind_conflicts = 0;
  std::uint64_t drain_attempts = 0, drain_successes = 0, drain_unbound = 0,
                drain_zero = 0, drain_wrong_owner = 0, drain_missing_frame = 0,
                drain_sealed = 0;
  std::uint64_t executor_attempts = 0, executor_returns = 0,
                executor_faults = 0;
  std::uint64_t completed = 0, completed_success = 0, completed_rejected = 0,
                completed_cancelled = 0, completed_expired = 0,
                completed_unavailable = 0, completed_wrong_thread = 0,
                completed_guest_fault = 0;
  std::uint64_t completed_mode_none = 0, completed_mode_guest_call_frame = 0,
                completed_mode_host_diagnostic = 0;
};
struct QueueSnapshot {
  QueueCounters counters;
  std::size_t outstanding = 0, completions_pending = 0;
  bool owner_bound = false, sealed = false;
};
// Bounded MPSC queue authorized by a logical guest-owner token, never host
// thread identity.
class GuestCommandQueue {
public:
  explicit GuestCommandQueue(GuestCommandQueueConfig config = {});
  GuestCommandQueue(const GuestCommandQueue &) = delete;
  GuestCommandQueue &operator=(const GuestCommandQueue &) = delete;
  [[nodiscard]] OwnerBindStatus BindOwner(GuestOwnerToken) noexcept;
  [[nodiscard]] Admission Enqueue(CommandSubmission);
  [[nodiscard]] DrainResult
  Drain(CommandTarget, GuestOwnerToken, const GuestExecutionFrame &,
        GuestCommandExecutor &,
        CommandClock::time_point now = CommandClock::now());
  [[nodiscard]] std::vector<CommandCompletion> TakeCompletions();
  // The lifecycle owner must first quiesce active Drain calls. After that gate
  // closes, this synchronously seals admission and cancels every queued command
  // in FIFO order without invoking executor or guest code. If called while a
  // Drain is already executing, that one call cannot be revoked, but its queued
  // tail is sealed and will not execute.
  [[nodiscard]] std::size_t CancelAllForShutdown() noexcept;
  [[nodiscard]] std::size_t Outstanding() const noexcept;
  [[nodiscard]] CommandRevision CurrentRevision() const noexcept;
  [[nodiscard]] QueueSnapshot Snapshot() const noexcept;

private:
  [[nodiscard]] bool Supports(CommandTarget) const noexcept;
  void CompleteLocked(const QueuedCommand &, CompletionStatus,
                      ExecutionMode = ExecutionMode::None,
                      std::string detail = {}, CommandResult result = {});
  const std::size_t capacity_;
  const CommandRevision current_revision_;
  const std::vector<CommandTarget> supported_targets_;
  mutable std::mutex mutex_;
  std::deque<QueuedCommand> ingress_;
  std::deque<QueuedCommand> owner_pending_;
  std::deque<CommandCompletion> completions_;
  CommandId next_id_ = 1;
  EnqueueSequence next_sequence_ = 1;
  GuestOwnerToken owner_ = 0;
  std::size_t outstanding_ = 0;
  bool sealed_ = false;
  QueueCounters counters_;
};
} // namespace thps8::guest
