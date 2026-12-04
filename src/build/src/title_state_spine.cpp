#include "title_state_spine.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace thps8::state {
namespace {

std::size_t DomainIndex(StateDomain domain) {
  return static_cast<std::size_t>(domain);
}

bool IsDomainValid(StateDomain domain) {
  return DomainIndex(domain) < kStateDomainCount;
}

bool IsPhaseValid(TitlePhase phase) {
  return static_cast<unsigned>(phase) <=
         static_cast<unsigned>(TitlePhase::ShuttingDown);
}

bool IsSuspensionReasonValid(SchedulerSuspensionReason reason) {
  return static_cast<unsigned>(reason) <=
         static_cast<unsigned>(SchedulerSuspensionReason::DeviceRecovery);
}

bool IsHistoryResetReasonValid(HistoryResetReason reason) {
  return std::find(kHistoryResetReasons.begin(), kHistoryResetReasons.end(),
                   reason) != kHistoryResetReasons.end();
}

Generation NextGeneration(Generation generation) {
  return generation == std::numeric_limits<Generation>::max()
             ? generation
             : generation + 1;
}

StateDomain ResetDomain(HistoryResetReason reason) {
  switch (reason) {
    case HistoryResetReason::CameraIdentityCut:
    case HistoryResetReason::CameraShotCut:
    case HistoryResetReason::CameraProjectionCut:
      return StateDomain::Camera;
    case HistoryResetReason::EmitterPoolReset:
      return StateDomain::ParticleEmitter;
    case HistoryResetReason::UiTreeReplacement:
      return StateDomain::UiTree;
    case HistoryResetReason::ReplaySeek:
    case HistoryResetReason::ReplayReset:
      return StateDomain::Replay;
    case HistoryResetReason::PauseTransition:
    case HistoryResetReason::SourceInvalidated:
      return StateDomain::PauseModal;
    case HistoryResetReason::LevelGeneration:
    case HistoryResetReason::LoadGeneration:
      return StateDomain::LevelZone;
    case HistoryResetReason::RendererRecovery:
      return StateDomain::Renderer;
    case HistoryResetReason::Shutdown:
      return StateDomain::Shutdown;
    case HistoryResetReason::Spawn:
    case HistoryResetReason::Despawn:
    case HistoryResetReason::IdentityReuse:
    case HistoryResetReason::Warp:
    case HistoryResetReason::Teleport:
    case HistoryResetReason::Respawn:
    case HistoryResetReason::HierarchyParentChange:
    case HistoryResetReason::SkeletonTopologyChange:
    case HistoryResetReason::AnimationHardReset:
      return StateDomain::Skater;
    case HistoryResetReason::Count:
      break;
  }
  return StateDomain::Gameplay;
}

}  // namespace

TitleStateSpine::TitleStateSpine(WriterToken writer_token,
                                 std::size_t event_capacity)
    : event_capacity_(std::max<std::size_t>(1, event_capacity)),
      writer_token_(writer_token),
      published_(std::make_shared<const TitleStateSnapshot>(state_)) {
  if (!writer_token_.valid()) {
    throw std::invalid_argument("title-state writer token must be nonzero");
  }
}

ReduceResult TitleStateSpine::Invalid(DiagnosticCode code, std::string detail,
                                      bool publish) {
  if (publish) {
    Publish(EventKind::InvalidObservation, std::nullopt, std::nullopt,
            std::nullopt, code, detail, false);
  }
  return {.accepted = false,
          .state_changed = false,
          .snapshot = published_,
          .diagnostic = code,
          .detail = std::move(detail)};
}

void TitleStateSpine::AdvanceDomain(StateDomain domain) {
  auto& generation = state_.domains[DomainIndex(domain)].generation;
  if (generation != std::numeric_limits<Generation>::max()) {
    ++generation;
  }
}

void TitleStateSpine::ApplyHistoryReset(HistoryResetReason reason) {
  if (state_.history_generation != std::numeric_limits<Generation>::max()) {
    ++state_.history_generation;
  }
  const auto domain = ResetDomain(reason);
  AdvanceDomain(domain);
  Publish(EventKind::HistoryReset, domain, reason);
}

void TitleStateSpine::Publish(EventKind kind,
                              std::optional<StateDomain> domain,
                              std::optional<HistoryResetReason> reset,
                              std::optional<SchedulerSuspensionReason> suspension,
                              DiagnosticCode diagnostic, std::string detail,
                              bool changes_snapshot,
                              std::optional<Generation>
                                  explicit_snapshot_before) {
  const Generation before =
      explicit_snapshot_before.value_or(state_.snapshot_generation);
  const Generation after = changes_snapshot
                               ? NextGeneration(state_.snapshot_generation)
                               : state_.snapshot_generation;
  StateEvent event{.event_generation = next_event_generation_++,
                   .snapshot_generation_before = before,
                   .snapshot_generation_after = after,
                   .history_generation = state_.history_generation,
                   .kind = kind,
                   .domain = domain,
                   .history_reset_reason = reset,
                   .suspension_reason = suspension,
                   .diagnostic = diagnostic,
                   .detail = std::move(detail)};
  if (events_.size() == event_capacity_) {
    events_.pop_front();
  }
  events_.push_back(std::move(event));
}

void TitleStateSpine::PublishSnapshot() {
  const Generation before = state_.snapshot_generation;
  state_.snapshot_generation = NextGeneration(before);
  published_ = std::make_shared<const TitleStateSnapshot>(state_);
  Publish(EventKind::SnapshotPublished, std::nullopt, std::nullopt,
          std::nullopt, DiagnosticCode::None, {}, false, before);
}

ReduceResult TitleStateSpine::Reduce(const Observation& observation,
                                     WriterToken writer_token) {
  if (!writer_token.valid() || !writer_token_.valid() ||
      writer_token != writer_token_) {
    std::lock_guard lock(mutex_);
    return Invalid(DiagnosticCode::WrongWriter,
                   "observation did not carry the guest writer token", false);
  }

  std::lock_guard lock(mutex_);
  return ReduceLocked(observation);
}

ReduceResult TitleStateSpine::ReduceLocked(const Observation& observation) {
  if (state_.shutdown == ShutdownState::Stopped) {
    return Invalid(DiagnosticCode::ObservationAfterShutdown,
                   "observation arrived after shutdown completed", false);
  }
  if (state_.shutdown == ShutdownState::Stopping &&
      !std::holds_alternative<ShutdownObservation>(observation)) {
    return Invalid(DiagnosticCode::InvalidShutdownTransition,
                   "only shutdown completion is accepted after teardown begins",
                   true);
  }

  bool changed = false;
  DiagnosticCode invalid = DiagnosticCode::None;
  std::string detail;

  std::visit(
      [&](const auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, PhaseObservation>) {
          if (!IsPhaseValid(value.phase)) {
            invalid = DiagnosticCode::InvalidPhase;
            detail = "phase observation used an unknown enum value";
            return;
          }
          if (state_.shutdown != ShutdownState::Running) {
            invalid = DiagnosticCode::InvalidShutdownTransition;
            detail = "phase change arrived while shutdown was in progress";
            return;
          }
          if (state_.phase != value.phase) {
            state_.phase = value.phase;
            AdvanceDomain(StateDomain::Phase);
            Publish(EventKind::PhaseChanged, StateDomain::Phase);
            changed = true;
          }
        } else if constexpr (std::is_same_v<T, IdentityObservation>) {
          if (!IsDomainValid(value.domain) || value.domain == StateDomain::Phase) {
            invalid = DiagnosticCode::InvalidDomain;
            detail = "identity observation used an invalid domain";
            return;
          }
          if (value.identity && value.identity->value == 0) {
            invalid = DiagnosticCode::ZeroIdentity;
            detail = "zero is reserved for an absent recovered identity";
            return;
          }
          auto& current = state_.domains[DomainIndex(value.domain)].identity;
          if (current != value.identity) {
            current = value.identity;
            AdvanceDomain(value.domain);
            Publish(EventKind::IdentityChanged, value.domain);
            changed = true;
          }
        } else if constexpr (
            std::is_same_v<T, SchedulerSuspensionObservation>) {
          if (value.suspended && !value.reason) {
            invalid = DiagnosticCode::SuspensionReasonMissing;
            detail = "scheduler suspension requires an explicit reason";
            return;
          }
          if (value.reason && !IsSuspensionReasonValid(*value.reason)) {
            invalid = DiagnosticCode::InvalidSuspensionReason;
            detail = "scheduler observation used an unknown reason";
            return;
          }
          if (!value.suspended && value.reason) {
            invalid = DiagnosticCode::ResumeReasonPresent;
            detail = "scheduler resume must not carry a suspension reason";
            return;
          }
          if (state_.scheduler_suspended != value.suspended ||
              state_.suspension_reason != value.reason) {
            state_.scheduler_suspended = value.suspended;
            state_.suspension_reason = value.reason;
            Publish(value.suspended ? EventKind::SchedulerSuspended
                                    : EventKind::SchedulerResumed,
                    std::nullopt, std::nullopt, value.reason);
            changed = true;
          }
        } else if constexpr (std::is_same_v<T, HistoryResetObservation>) {
          if (!IsHistoryResetReasonValid(value.reason)) {
            invalid = DiagnosticCode::InvalidHistoryResetReason;
            detail = "history reset used an unknown reason";
            return;
          }
          ApplyHistoryReset(value.reason);
          changed = true;
        } else if constexpr (std::is_same_v<T, ContinuousStateObservation>) {
          if (!IsDomainValid(value.domain)) {
            invalid = DiagnosticCode::InvalidDomain;
            detail = "continuous observation used an invalid domain";
            return;
          }
          AdvanceDomain(value.domain);
          changed = true;
        } else if constexpr (std::is_same_v<T, ShutdownObservation>) {
          if (value.state == ShutdownState::Stopping &&
              state_.shutdown == ShutdownState::Running) {
            // The reset precedes the stopping snapshot, ensuring every consumer
            // drops retained state before teardown begins.
            ApplyHistoryReset(HistoryResetReason::Shutdown);
            state_.shutdown = ShutdownState::Stopping;
            state_.phase = TitlePhase::ShuttingDown;
            AdvanceDomain(StateDomain::Phase);
            Publish(EventKind::ShutdownStarted, StateDomain::Shutdown);
            changed = true;
          } else if (value.state == ShutdownState::Stopped &&
                     state_.shutdown == ShutdownState::Stopping) {
            state_.shutdown = ShutdownState::Stopped;
            AdvanceDomain(StateDomain::Shutdown);
            Publish(EventKind::ShutdownCompleted, StateDomain::Shutdown);
            changed = true;
          } else {
            invalid = DiagnosticCode::InvalidShutdownTransition;
            detail = "shutdown must transition Running -> Stopping -> Stopped";
          }
        }
      },
      observation);

  if (invalid != DiagnosticCode::None) {
    return Invalid(invalid, std::move(detail), true);
  }
  if (changed) {
    PublishSnapshot();
  }
  return {.accepted = true,
          .state_changed = changed,
          .snapshot = published_,
          .diagnostic = DiagnosticCode::None,
          .detail = {}};
}

TitleStateSpine::BatchReduceResult TitleStateSpine::ReduceBatch(
    std::span<const Observation> observations, WriterToken writer_token) {
  std::lock_guard lock(mutex_);
  BatchReduceResult batch;
  batch.snapshot = published_;
  if (!writer_token.valid() || writer_token != writer_token_) {
    batch.diagnostic = DiagnosticCode::WrongWriter;
    batch.detail = "observation batch did not carry the guest writer token";
    return batch;
  }

  const auto state_before = state_;
  const auto published_before = published_;
  const auto events_before = events_;
  const auto next_event_generation_before = next_event_generation_;
  batch.reductions.reserve(observations.size());
  bool changed = false;
  for (std::size_t index = 0; index < observations.size(); ++index) {
    auto result = ReduceLocked(observations[index]);
    batch.reductions.push_back(result);
    if (!result.accepted) {
      state_ = state_before;
      published_ = published_before;
      events_ = events_before;
      next_event_generation_ = next_event_generation_before;
      batch.failed_index = index;
      batch.diagnostic = result.diagnostic;
      batch.detail = result.detail;
      batch.snapshot = published_;
      batch.reductions.clear();
      return batch;
    }
    changed = changed || result.state_changed;
  }
  batch.accepted = true;
  batch.state_changed = changed;
  batch.failed_index = observations.size();
  batch.snapshot = published_;
  return batch;
}

Snapshot TitleStateSpine::Current() const {
  std::lock_guard lock(mutex_);
  return published_;
}

TraceRead TitleStateSpine::Read(EventCursor cursor,
                                std::size_t max_events) const {
  std::lock_guard lock(mutex_);
  return ReadLocked(cursor, max_events);
}

ConsumerRead TitleStateSpine::ReadConsumer(EventCursor cursor,
                                           std::size_t max_events) const {
  std::lock_guard lock(mutex_);
  ConsumerRead result{.snapshot = published_,
                      .trace = ReadLocked(cursor, max_events)};
  // ReadLocked uses the same published_ object when it reports an overflow.
  // Keep this assignment explicit so the coherence contract remains true if
  // the trace implementation is later refactored independently.
  if (result.trace.gap) {
    result.trace.gap->resync_snapshot = result.snapshot;
  }
  return result;
}

TraceRead TitleStateSpine::ReadLocked(EventCursor cursor,
                                      std::size_t max_events) const {
  TraceRead result;
  if (events_.empty()) {
    result.cursor.next = cursor.next == 0 ? next_event_generation_ : cursor.next;
    return result;
  }

  const Generation oldest = events_.front().event_generation;
  if (max_events == 0) {
    result.cursor.next = cursor.next == 0 ? oldest : cursor.next;
    return result;
  }

  const Generation requested = cursor.next == 0 ? oldest : cursor.next;
  if (requested < oldest) {
    result.gap = TraceGap{.requested = requested,
                         .oldest_available = oldest,
                         .next_after_resync = next_event_generation_,
                         .resync_snapshot = published_};
    result.cursor.next = next_event_generation_;
    return result;
  }

  for (const auto& event : events_) {
    if (event.event_generation < requested) {
      continue;
    }
    if (result.events.size() == max_events) {
      break;
    }
    result.events.push_back(event);
  }
  result.cursor.next = result.events.empty()
                           ? std::max(requested, next_event_generation_)
                           : result.events.back().event_generation + 1;
  return result;
}

EventCursor TitleStateSpine::TailCursor() const {
  std::lock_guard lock(mutex_);
  return {.next = next_event_generation_};
}

}  // namespace thps8::state
