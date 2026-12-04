#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace thps8::state {

using Generation = std::uint64_t;

enum class TitlePhase : std::uint8_t {
  Unknown,
  Frontend,
  Gameplay,
  PauseOrModal,
  Loading,
  Movie,
  InEngineCinematic,
  Replay,
  ShuttingDown,
};

// Domains have independent generations so consumers can invalidate only the
// state they actually retain. Values are stable trace-format identifiers.
enum class StateDomain : std::uint8_t {
  Phase,
  Frontend,
  Gameplay,
  PauseModal,
  Loading,
  Movie,
  InEngineCinematic,
  LevelZone,
  Skater,
  Camera,
  Replay,
  NailTheTrick,
  BailRagdoll,
  GoalTutorial,
  SaveLoad,
  ProfileSignIn,
  ParticleEmitter,
  UiTree,
  Renderer,
  Shutdown,
  Count,
};

inline constexpr std::size_t kStateDomainCount =
    static_cast<std::size_t>(StateDomain::Count);

enum class SchedulerSuspensionReason : std::uint8_t {
  OsSuspend,
  DebuggerStop,
  Loading,
  DeviceRecovery,
};

// This is the complete reset taxonomy selected by the production plan. Do not
// merge it with scheduler suspension: discarding interpolation history and
// rebasing simulation deadlines are independent decisions.
enum class HistoryResetReason : std::uint8_t {
  Spawn,
  Despawn,
  IdentityReuse,
  Warp,
  Teleport,
  Respawn,
  CameraIdentityCut,
  CameraShotCut,
  CameraProjectionCut,
  HierarchyParentChange,
  SkeletonTopologyChange,
  AnimationHardReset,
  EmitterPoolReset,
  UiTreeReplacement,
  ReplaySeek,
  ReplayReset,
  PauseTransition,
  // Conservative withdrawal when a semantic source becomes untrustworthy.
  // This does not assert that any title transition occurred.
  SourceInvalidated,
  LevelGeneration,
  LoadGeneration,
  RendererRecovery,
  Shutdown,
  Count,
};

inline constexpr std::array<HistoryResetReason, 22> kHistoryResetReasons = {
    HistoryResetReason::Spawn,
    HistoryResetReason::Despawn,
    HistoryResetReason::IdentityReuse,
    HistoryResetReason::Warp,
    HistoryResetReason::Teleport,
    HistoryResetReason::Respawn,
    HistoryResetReason::CameraIdentityCut,
    HistoryResetReason::CameraShotCut,
    HistoryResetReason::CameraProjectionCut,
    HistoryResetReason::HierarchyParentChange,
    HistoryResetReason::SkeletonTopologyChange,
    HistoryResetReason::AnimationHardReset,
    HistoryResetReason::EmitterPoolReset,
    HistoryResetReason::UiTreeReplacement,
    HistoryResetReason::ReplaySeek,
    HistoryResetReason::ReplayReset,
    HistoryResetReason::PauseTransition,
    HistoryResetReason::SourceInvalidated,
    HistoryResetReason::LevelGeneration,
    HistoryResetReason::LoadGeneration,
    HistoryResetReason::RendererRecovery,
    HistoryResetReason::Shutdown,
};

enum class ShutdownState : std::uint8_t { Running, Stopping, Stopped };

struct DomainIdentity {
  // A recovered, lifetime-bounded identity. Guest pointers must be translated
  // to this value by the bridge and must never be published directly.
  std::uint64_t value = 0;

  friend bool operator==(const DomainIdentity&, const DomainIdentity&) = default;
};

struct DomainSnapshot {
  Generation generation = 0;
  std::optional<DomainIdentity> identity;
};

struct TitleStateSnapshot {
  Generation snapshot_generation = 0;
  Generation history_generation = 0;
  TitlePhase phase = TitlePhase::Unknown;
  bool scheduler_suspended = false;
  std::optional<SchedulerSuspensionReason> suspension_reason;
  ShutdownState shutdown = ShutdownState::Running;
  std::array<DomainSnapshot, kStateDomainCount> domains{};
};

using Snapshot = std::shared_ptr<const TitleStateSnapshot>;

struct PhaseObservation {
  TitlePhase phase = TitlePhase::Unknown;
};

struct IdentityObservation {
  StateDomain domain = StateDomain::Phase;
  std::optional<DomainIdentity> identity;
};

struct SchedulerSuspensionObservation {
  bool suspended = false;
  std::optional<SchedulerSuspensionReason> reason;
};

struct HistoryResetObservation {
  HistoryResetReason reason = HistoryResetReason::Spawn;
};

struct ShutdownObservation {
  ShutdownState state = ShutdownState::Stopping;
};

// Ordinary pose/FOV/camera motion is intentionally a state publication, not a
// history reset. Producers use this marker when the detailed payload lives in
// another immutable snapshot family.
struct ContinuousStateObservation {
  StateDomain domain = StateDomain::Gameplay;
};

using Observation =
    std::variant<PhaseObservation, IdentityObservation,
                 SchedulerSuspensionObservation, HistoryResetObservation,
                 ShutdownObservation, ContinuousStateObservation>;

enum class EventKind : std::uint8_t {
  SnapshotPublished,
  PhaseChanged,
  IdentityChanged,
  SchedulerSuspended,
  SchedulerResumed,
  HistoryReset,
  ShutdownStarted,
  ShutdownCompleted,
  InvalidObservation,
  Count,
};

enum class DiagnosticCode : std::uint8_t {
  None,
  WrongWriter,
  InvalidPhase,
  InvalidDomain,
  ZeroIdentity,
  SuspensionReasonMissing,
  InvalidSuspensionReason,
  ResumeReasonPresent,
  InvalidHistoryResetReason,
  InvalidShutdownTransition,
  ObservationAfterShutdown,
  Count,
};

struct StateEvent {
  Generation event_generation = 0;
  Generation snapshot_generation_before = 0;
  Generation snapshot_generation_after = 0;
  Generation history_generation = 0;
  EventKind kind = EventKind::SnapshotPublished;
  std::optional<StateDomain> domain;
  std::optional<HistoryResetReason> history_reset_reason;
  std::optional<SchedulerSuspensionReason> suspension_reason;
  DiagnosticCode diagnostic = DiagnosticCode::None;
  std::string detail;
};

struct EventCursor {
  // The next event generation requested. Zero means "start at the oldest event
  // still retained" and is useful only for a newly attached consumer.
  Generation next = 0;
};

struct TraceGap {
  Generation requested = 0;
  Generation oldest_available = 0;
  Generation next_after_resync = 0;
  Snapshot resync_snapshot;
};

struct TraceRead {
  EventCursor cursor;
  std::vector<StateEvent> events;
  std::optional<TraceGap> gap;
};

// One immutable consumer view captured at a single spine synchronization
// point. The trace may be paginated, but it can never describe state newer
// than snapshot. On overflow, TraceGap::resync_snapshot is this same snapshot.
struct ConsumerRead {
  Snapshot snapshot;
  TraceRead trace;
};

struct ReduceResult {
  bool accepted = false;
  bool state_changed = false;
  Snapshot snapshot;
  DiagnosticCode diagnostic = DiagnosticCode::None;
  std::string detail;
};

}  // namespace thps8::state
