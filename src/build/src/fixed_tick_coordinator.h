#pragma once

#include "fixed_scheduler.h"
#include <cstdint>

namespace thps8::scheduler {

using CoordinatorOwner = std::uintptr_t;
enum class BeginStatus : std::uint8_t { Ready, Wait, WrongOwner, Busy, Suspended, Faulted };
enum class Completion : std::uint8_t { Executed, NotExecuted, Indeterminate };
enum class TransitionStatus : std::uint8_t { Accepted, WrongOwner, Invalid, Busy, Faulted };
enum class PublicationStatus : std::uint8_t { Allowed, Debt, WrongOwner, Busy, Suspended, Faulted };
struct TickTicket {
  std::uint64_t serial = 0;
  // Coordinator ordinal of an observed main iteration, not proof that all
  // enclosed guest tasks execute once or use a fixed simulation delta.
  Tick iteration = 0;
  bool gameplay_paused = false;
  friend bool operator==(const TickTicket&, const TickTicket&) = default;
};
struct CoordinatorDecision {
  BeginStatus status = BeginStatus::Wait;
  TickTicket ticket{};
  SchedulerSnapshot scheduler{};
  Nanoseconds next_host_deadline_ns = 0;
  bool render_publication_allowed = false;
  bool yield_requested = false;
};
struct PublicationDecision {
  PublicationStatus status = PublicationStatus::Faulted;
  SchedulerSnapshot scheduler{};
  Nanoseconds next_host_deadline_ns = 0;
  // Meaningful only when host_time_observed is true. A backward sample remains
  // visible here, while scheduler.effective_now_ns retains its high-water mark.
  Nanoseconds observed_host_ns = 0;
  bool host_time_observed = false;
};

// Single-owner, externally serialized execution transaction. Begin reserves
// one due iteration; the caller executes its recovered phase exactly once and
// reports completion. This class neither invokes guest code nor proves that a
// natural retail iteration is simulation-only. It cannot suppress a render
// already performed inside that iteration: render_publication_allowed is an
// admission contract for a separately recovered publication boundary.
class FixedTickCoordinator {
 public:
  FixedTickCoordinator(CoordinatorOwner owner, Nanoseconds epoch_ns,
                       WorkPolicy policy = {}) noexcept;
  [[nodiscard]] CoordinatorDecision Begin(CoordinatorOwner owner, Nanoseconds host_ns,
                                           bool gameplay_paused) noexcept;
  [[nodiscard]] TransitionStatus Complete(CoordinatorOwner owner, TickTicket ticket,
                                          Completion completion) noexcept;
  // Optional completion-time observation for a separately owned future caller.
  // Executed/NotExecuted accrue elapsed eligible time before counting/cancelling
  // the exact active ticket. Invalid/stale tickets cannot move either clock.
  // Indeterminate (including invalid enum values) faults without observing time.
  // Existing Complete deliberately retains its cached-time behavior.
  [[nodiscard]] TransitionStatus CompleteAt(CoordinatorOwner owner, TickTicket ticket,
      Completion completion, Nanoseconds host_ns) noexcept;

  // Pure observation, NOT a publication token or a guest render operation.
  // Samples time only while owner-valid, idle, unsuspended and unfaulted; debt
  // may grow, but no iteration is reserved/completed and no debt is forgiven.
  // Allowed holds at this externally serialized observation only. A delayed
  // or differently owned publication must recheck; this does not establish
  // the retail task/render handshake or suppress rendering inside an iteration.
  [[nodiscard]] PublicationDecision ObserveForPublication(CoordinatorOwner owner,
                                                           Nanoseconds host_ns) noexcept;

  // Cached observation only: neither host time nor execution progress is read.
  // In particular render_publication_allowed is not fresh publication authority.
  [[nodiscard]] CoordinatorDecision Snapshot() const noexcept;

  // The nonzero transition identity must come from recovered proof that
  // simulation stopped. Pause, load, focus loss and device loss alone are NOT
  // permission. Only the confirmed interval is removed; prior debt survives.
  [[nodiscard]] TransitionStatus ConfirmSuspension(CoordinatorOwner owner,
      Nanoseconds host_ns, std::uint64_t transition_identity) noexcept;
  [[nodiscard]] TransitionStatus Resume(CoordinatorOwner owner, Nanoseconds host_ns,
                                       std::uint64_t transition_identity) noexcept;

 private:
  bool ValidOwner(CoordinatorOwner owner) const noexcept;
  bool ArithmeticInvalid() const noexcept;
  Nanoseconds EligibleTime(Nanoseconds host_ns) noexcept;
  CoordinatorOwner owner_;
  FixedScheduler scheduler_;
  WorkPolicy policy_;
  Nanoseconds last_host_ns_, excluded_ns_ = 0, suspended_at_ns_ = 0;
  std::uint64_t next_serial_ = 1, suspension_identity_ = 0;
  Tick batch_completed_ = 0;
  TickTicket active_{};
  bool suspended_ = false, faulted_ = false, yield_requested_ = false;
};

}  // namespace thps8::scheduler
