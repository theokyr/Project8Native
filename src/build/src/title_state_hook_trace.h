#pragma once

#include "pause_transition_ingress.h"
#include "movie_transition_ingress.h"
#include "skater_lifetime_ingress.h"
#include "loading_screen_transition_ingress.h"
#include "loading_screen_prebind_fifo.h"
#include "loading_screen_boundary_normalizer.h"
#include "level_launch_capture.h"
#include "level_launch_ingress.h"
#include "level_launch_prebind_fifo.h"
#include "level_launch_followup_capture.h"
#include "level_launch_followup_ingress.h"
#include "level_launch_followup_prebind_fifo.h"
#include "level_launch_core_capture.h"
#include "level_launch_core_ingress.h"
#include "level_launch_core_prebind_fifo.h"
#include "camera_assignment_ingress.h"
#include "camera_continuity_ingress.h"
#include "main_handoff_capture.h"
#include "main_tail_task_visit_capture.h"
#include "title_state_source.h"
#include "guest_command_queue.h"
#include "frontend_readiness_witness_capture.h"
#include "frontend_readiness_witness_ingress.h"
#include "level_launch_v55_branch_transport.h"
#include "manager_slot_transfer_v56.h"
#include "restart_level_v57_request.h"
#include "dispatch_window_v73_probe.h"
#include "notify_bail_done_v58_capture.h"
#include "viewport_registry_membership_v59.h"
#include "viewport_registry_membership_ingress_v59.h"
#include "viewport_registry_membership_prebind_v59.h"
#include "allocator_reuse_sidecar_v63.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace thps8::hooks::trace {

inline constexpr unsigned kHookTraceVersion = 60;

struct ViewportRegistryMembershipV59BridgeCounters {
  std::uint64_t observations = 0;
  std::uint64_t usable_insertions = 0;
  std::uint64_t unusable_observations = 0;
  std::uint64_t prebind_attempts = 0;
  std::uint64_t direct_ingress_attempts = 0;
  std::uint64_t transport_accepts = 0;
  std::uint64_t transport_rejections = 0;
  std::uint64_t collector_batches = 0;
  std::uint64_t collector_candidates = 0;
  std::uint64_t producer_relation_usable = 0;
  std::uint64_t producer_relation_unusable = 0;
  std::uint64_t collector_relation_complete = 0;
  std::uint64_t collector_relation_incomplete = 0;
  std::uint64_t unbound_nonempty_collector_batches = 0;
};

struct AllocatorReuseV63BridgeCounters {
  std::uint64_t producer_calls = 0, producer_complete = 0,
      producer_null_results = 0, producer_foreign = 0,
      producer_missing_scope = 0, producer_nested = 0,
      producer_duplicate = 0, producer_overflow = 0, producer_order = 0,
      producer_original_threw = 0, producer_scopes = 0,
      producer_scope_rejected = 0, producer_v59_unusable = 0,
      producer_allocation_mismatch = 0, collector_candidates = 0,
      collector_complete = 0;
  std::array<std::uint64_t, 10> collector_status{};
};

enum class LevelLaunchRecordProvenance : std::uint8_t {
  BoundaryOwnerDrain,
  TerminalOwnerDrain,
};

struct FrontendWitnessPrebindCounters {
  std::uint64_t observed = 0;
  std::uint64_t retained = 0;
  std::uint64_t replayed = 0;
  std::uint64_t overflow = 0;
  std::uint64_t shutdown_censored = 0;
  std::uint64_t pending = 0;
  bool observation_partition_valid = false;
  bool retention_balance_valid = false;
};

// Closed, pointer-free vocabulary for the portion of shutdown which can be
// proven before terminal serialization. Later sink, SDK, OnShutdown, and
// process-lifetime outcomes deliberately do not enter this artifact.
enum class ShutdownLifecycleStage : std::uint8_t {
  RequestObserved,
  UiQueueAttempted,
  UiQueueRejected,
  UiQueueAccepted,
  UiCallbackClaimed,
  PublicationRequested,
  ShutdownClaimWon,
  ProducerGateSealed,
  TerminalIngressDrained,
  IngressesClosed,
  GuestQueueDrained,
  ShutdownStateClosed,
  PublicationClaimWon,
  GuestOwnerExitObserved,
  TerminalSnapshotReady,
};

enum class ShutdownLifecycleActor : std::uint8_t {
  RuntimeWatcher,
  UiThread,
  GuestExitCallback,
  HooksShutdown,
  TerminalPublisher,
};

enum class ShutdownOwnerRelation : std::uint8_t {
  NotApplicable,
  BoundaryOwner,
  AuxiliaryGuest,
  ZeroIdentity,
};

struct ShutdownLifecycleObservation {
  ShutdownLifecycleStage stage = ShutdownLifecycleStage::RequestObserved;
  ShutdownLifecycleActor actor = ShutdownLifecycleActor::RuntimeWatcher;
  ShutdownOwnerRelation owner_relation = ShutdownOwnerRelation::NotApplicable;
};

enum class DispatcherWrapperLrClass : std::uint8_t {
  ExpectedCollector,
  KnownDirect,
  Other,
};

struct DispatcherWrapperSnapshot {
  std::uint64_t entries = 0;
  std::uint64_t returns = 0;
  std::uint64_t expected_collector_entries = 0;
  std::uint64_t known_direct_entries = 0;
  std::uint64_t other_entries = 0;
};

struct TraceIdentity {
  std::string build_id;
  std::string media_id;
  std::string evidence_id;
};

enum class ThreadNameClass : std::uint8_t {
  Unavailable,
  MainXThread,
  Other,
};

// Raw identities are observation keys only. The recorder maps them to
// monotonically assigned, run-local ordinals and never serializes them.
struct ThreadObservation {
  std::uint64_t guest_identity = 0;
  std::uint64_t host_identity = 0;
  bool thread_state_bound = false;
  bool xthread_bound = false;
  bool is_guest_thread = false;
  bool is_main_thread = false;
  ThreadNameClass name_class = ThreadNameClass::Unavailable;
};

enum class CompletionStatus : std::uint8_t {
  Success,
  Rejected,
  Cancelled,
  Expired,
  GuestUnavailable,
  WrongThread,
  GuestFault,
};

// Mirrors the closed, pointer-free reason vocabulary produced by
// frontend_state_reader. None is retained so adapters can map the reader enum
// exhaustively, but is not a valid unavailable observation.
enum class FrontendUnavailableReason : std::uint8_t {
  None,
  ReadFailure,
  ReadBudgetExhausted,
  NullPointer,
  MisalignedPointer,
  AddressOverflow,
  TornSnapshot,
  InvalidHashBits,
  LookupMiss,
  CycleDetected,
  EntryBudgetExhausted,
};

enum class PauseUnavailableReason : std::uint8_t {
  None,
  ReadFailure,
  ReadBudgetExhausted,
  TornSnapshot,
};

// Closed explanations for the offline-pause source decision made at one
// proven frame boundary. These are semantic diagnostic labels and contain no
// guest identity, address, or writer capability.
enum class PhaseProjectionReason : std::uint8_t {
  PauseGameAsserted,
  UnPauseGameWithdrawn,
  StableRunningWithdrawn,
  StablePausedHeld,
  ReadUnavailable,
  WrongBoundaryOwner,
  IngressLoss,
  MultipleSetterRecords,
  UnusableSetterRecord,
  UnknownOrInternalCaller,
  OwnerThreadMismatch,
  ValueDisagreement,
  FrontendAsserted,
  StableNotFrontendWithdrawn,
  StableFrontendHeld,
  FrontendUnavailableInvalidated,
  FrontendUnavailableInactive,
  LoadingAsserted,
  LoadingWithdrawn,
  StableLoadingHeld,
  StableNotLoadingHeld,
  LoadingEvidenceInvalidated,
  LoadingInactive,
};

// Transitional source compatibility for the pause-owned hook adapter. New
// source-aware call sites should use PhaseProjectionReason directly.
using PauseProjectionReason = PhaseProjectionReason;

struct PhaseClaimObservation {
  state::SourceId source = state::SourceId::OfflinePauseTransition;
  std::uint64_t source_sequence = 0;
  PhaseProjectionReason reason = PhaseProjectionReason::ReadUnavailable;
  bool asserted = false;
  bool claim_submitted = false;
  bool claim_accepted = false;
  bool claim_state_changed = false;
  bool transaction_committed = false;
  state::ClaimDiagnostic claim_diagnostic = state::ClaimDiagnostic::None;
  state::PhaseResolution resolution = state::PhaseResolution::NoClaims;
  bool reset_requested = false;
  std::optional<state::HistoryResetReason> reset_reason;
  bool reset_reduce_accepted = false;
  bool reset_reduce_changed = false;
  bool phase_reduce_accepted = false;
  bool phase_reduce_changed = false;
  std::uint64_t generation_before = 0;
  std::uint64_t generation_after = 0;
};

struct CompletionObservation {
  std::uint64_t command_identity = 0;
  CompletionStatus status = CompletionStatus::Rejected;
  std::optional<bool> predicate_result;
  guest::ExecutionMode execution_mode = guest::ExecutionMode::None;
};

struct RecorderConfig {
  // A cadence record is emitted after this many boundary observations.
  std::size_t cadence_window_boundaries = 120;
  // Observation records beyond this bound are summarized as dropped. Header
  // and terminal summaries are not charged against the bound.
  std::size_t max_observation_records = 256;
  // Sparse level-launch evidence has a dedicated budget so later launch
  // records cannot be starved by high-frequency shared trace traffic.
  std::size_t max_level_launch_records = 64;
  // LaunchGame follow-up evidence has an independent sparse-record pool. It
  // cannot consume or be starved by either the shared or LaunchLevel pools.
  std::size_t max_level_launch_followup_records = 64;
  // Shared level-launch-core caller evidence has an independent sparse pool;
  // it is never combined with either outer launch stream.
  std::size_t max_level_launch_core_records = 64;
  // V55 predicate-shape transactions have an independent sparse pool. They
  // are never correlated with or charged to any other launch stream.
  std::size_t max_level_launch_predicate_shape_records = 64;
  // V56 manager-slot transfer observations have an independent bounded pool.
  std::size_t max_manager_slot_transfer_records = 64;
  // V57 RestartLevel/consumer correlation observations are isolated from all
  // earlier launch streams and retain only a closed consumer-shape class.
  std::size_t max_restart_level_v57_records = 64;
  std::size_t max_dispatch_window_v73_records = 64;
  // V58 NotifyBailDone observations have a dedicated pointer-free record pool.
  std::size_t max_notify_bail_done_v58_records = 64;
  // V59 capture observations and lifetime events have independent pools: a
  // burst of insertion diagnostics cannot starve the removal proof.
  std::size_t max_viewport_registry_v59_observation_records = 64;
  std::size_t max_viewport_registry_v59_event_records = 192;
  // Ordinary camera assignment/standalone-clear traffic has its own exact,
  // pointer-free span budget so it cannot consume the shared record budget.
  std::size_t max_camera_lifecycle_spans = 64;
  // Create/retire and anomalous composition records cannot be starved by
  // ordinary assignment/clear traffic or by unrelated trace records.
  std::size_t max_camera_lifecycle_critical_records = 128;
  // Clean collector sweeps are independently aggregated; malformed sweeps
  // and every physical-removal observation use a separate critical budget.
  std::size_t max_camera_collector_clean_shapes = 64;
  std::size_t max_camera_collector_critical_records = 128;
  // Main-XThread handoff spans have a dedicated bounded representation so a
  // hot coordinator cannot consume the general observation budget.
  std::size_t max_main_handoff_runs = 64;
  std::size_t max_main_handoff_critical_records = 128;
  std::size_t max_main_tail_task_visit_runs = 64;
  std::size_t max_main_tail_task_visit_critical_records = 128;
};

struct BoundaryTicket {
  std::uint64_t ordinal = 0;
};

// SDK-independent diagnostic recorder. Callers obtain thread identity and
// lifecycle facts from the runtime, then pass only typed observations here.
// All times are monotonic offsets chosen by the caller, never wall-clock time.
class HookTraceRecorder final {
 public:
  explicit HookTraceRecorder(TraceIdentity identity,
                             RecorderConfig config = {});
  ~HookTraceRecorder();

  HookTraceRecorder(const HookTraceRecorder&) = delete;
  HookTraceRecorder& operator=(const HookTraceRecorder&) = delete;

  [[nodiscard]] BoundaryTicket BeginBoundary(const ThreadObservation& thread,
                                             std::uint64_t monotonic_us);
  void OriginalReturned(BoundaryTicket boundary);
  void PredicateObserved(BoundaryTicket boundary, bool value,
                         std::uint64_t snapshot_generation_before,
                         std::uint64_t snapshot_generation_after);
  // Records an unavailable frontend-reader outcome without retaining guest
  // pointers or caller-provided text. Consecutive identical reasons are
  // counted but represented by one edge record.
  void FrontendUnavailableObserved(BoundaryTicket boundary,
                                   FrontendUnavailableReason reason);
  // The canonical pause byte remains a TraceRequired candidate. These records
  // expose its raw stable value for fixture correlation without projecting a
  // semantic title phase.
  void PauseObserved(BoundaryTicket boundary, bool value);
  void PauseUnavailableObserved(BoundaryTicket boundary,
                                PauseUnavailableReason reason);
  void PauseSetterObserved(BoundaryTicket boundary,
                           const pause::PauseTransitionEvidence& evidence);
  void PauseIngressCountersObserved(BoundaryTicket boundary,
                                    pause::PauseIngressCounters counters);
  void PauseIngressWrongOwnerObserved(BoundaryTicket boundary,
                                      pause::PauseIngressCounters counters);
  // Lifecycle snapshots are allowed outside a boundary. They expose only
  // aggregate counters and never the private owner token.
  void PauseIngressLifecycleSnapshot(
      pause::PauseIngressCounters counters) noexcept;
  // Diagnostic-only movie-updater evidence. Values are serialized only as
  // nullable zero/nonzero classes; no guest word, pointer, LR, inferred movie
  // state, or title phase is retained.
  void MovieUpdaterObserved(BoundaryTicket boundary,
                            const movie::MovieTransitionEvidence& evidence);
  void MovieIngressCountersObserved(BoundaryTicket boundary,
                                    movie::MovieIngressCounters counters);
  void MovieIngressWrongOwnerObserved(BoundaryTicket boundary,
                                      movie::MovieIngressCounters counters);
  void MovieIngressLifecycleSnapshot(
      movie::MovieIngressCounters counters) noexcept;
  // Diagnostic-only, pointer-free registry evidence. Private object, key,
  // producer, node, address, and LR identities never enter this API.
  void SkaterRegistryObserved(BoundaryTicket boundary,
                              const skater::RegistryEvidence& evidence);
  void SkaterIngressCountersObserved(
      BoundaryTicket boundary, skater::RegistryIngressCounters counters);
  void SkaterIngressWrongOwnerObserved(
      BoundaryTicket boundary, skater::RegistryIngressCounters counters);
  void SkaterIngressLifecycleSnapshot(
      skater::RegistryIngressCounters counters) noexcept;
  void LoadingScreenObserved(
      BoundaryTicket boundary, const loading_screen::Evidence& evidence);
  void LoadingScreenIngressCountersObserved(
      BoundaryTicket boundary, loading_screen::Counters counters,
      loading_screen::PrebindCounters prebind_counters);
  void LoadingScreenIngressWrongOwnerObserved(
      BoundaryTicket boundary, loading_screen::Counters counters,
      loading_screen::PrebindCounters prebind_counters);
  void LoadingScreenIngressLifecycleSnapshot(
      loading_screen::Counters counters,
      loading_screen::PrebindCounters prebind_counters) noexcept;
  // Pointer-free result of reducing the complete owner-boundary batch. Raw
  // loading-screen evidence remains independently recorded above.
  void LoadingScreenNormalizationObserved(
      BoundaryTicket boundary,
      const loading_screen::BoundaryNormalization& normalization);
  // First terminal snapshot wins. This is the closed reducer lifecycle and
  // exact cumulative accounting, never its private owner or guest inputs.
  void LoadingScreenNormalizerTerminalSnapshot(
      loading_screen::NormalizerCounters counters, bool has_state,
      bool active, std::uint64_t expected_sequence, bool closed) noexcept;
  // Raw, diagnostic-only evidence from the retail level-launch wrapper. The
  // opaque level checksum is retained, but no manager/owner address, guest
  // pointer, phase, residency, or lifetime claim enters the trace.
  void LevelLaunchBatchObserved(
      LevelLaunchRecordProvenance provenance,
      std::span<const level_launch::Evidence> evidence,
      level_launch::Counters counters,
      level_launch::PrebindCounters prebind_counters) noexcept;
  // First terminal snapshot wins so later lifecycle calls cannot repair or
  // corrupt the serialized proof.
  void LevelLaunchTerminalSnapshot(
      bool ingress_bound, bool ingress_closed, std::size_t pending,
      level_launch::CaptureCounterSnapshot capture,
      level_launch::Counters ingress,
      level_launch::PrebindCounters prebind) noexcept;
  void LevelLaunchFollowupBatchObserved(
      LevelLaunchRecordProvenance provenance,
      std::span<const level_launch_followup::Evidence> evidence,
      level_launch_followup::IngressCounters counters,
      level_launch_followup::PrebindCounters prebind_counters) noexcept;
  void LevelLaunchFollowupTerminalObserved(
      bool ingress_bound, bool ingress_closed, std::size_t pending,
      level_launch_followup::CaptureCounterSnapshot capture,
      level_launch_followup::IngressCounters ingress,
      level_launch_followup::PrebindCounters prebind) noexcept;
  void LevelLaunchCoreBatchObserved(
      LevelLaunchRecordProvenance provenance,
      std::span<const level_launch_core::Evidence> evidence,
      level_launch_core::IngressCounters counters,
      level_launch_core::PrebindCounters prebind_counters) noexcept;
  void LevelLaunchCoreTerminalObserved(
      bool ingress_bound, bool ingress_closed, std::size_t pending,
      level_launch_core::CaptureCounterSnapshot capture,
      level_launch_core::IngressCounters ingress,
      level_launch_core::PrebindCounters prebind) noexcept;
  void LevelLaunchPredicateShapeBatchObserved(
      std::span<const level_launch_v55_branch::Evidence> evidence,
      level_launch_v55_branch::IngressCounters ingress,
      level_launch_v55_branch::PrebindCounters prebind) noexcept;
  void LevelLaunchPredicateShapeTerminalObserved(
      bool ingress_bound, bool ingress_closed, std::size_t capture_active_depth,
      level_launch_v55_branch::CaptureCounters capture,
      level_launch_v55_branch::IngressCounters ingress,
      level_launch_v55_branch::PrebindCounters prebind) noexcept;
  void ManagerSlotTransferBatchObserved(
      std::span<const manager_slot_transfer_v56::Evidence> evidence,
      manager_slot_transfer_v56::IngressCounters ingress,
      manager_slot_transfer_v56::PrebindCounters prebind) noexcept;
  void ManagerSlotTransferTerminalObserved(
      bool ingress_bound, manager_slot_transfer_v56::CaptureCounters capture,
      manager_slot_transfer_v56::IngressCounters ingress,
      manager_slot_transfer_v56::PrebindCounters prebind) noexcept;
  void RestartLevelV57BatchObserved(
      std::span<const restart_level_v57::Evidence> evidence,
      restart_level_v57::IngressCounters ingress,
      restart_level_v57::PrebindCounters prebind) noexcept;
  // First terminal snapshot wins. active_depth is captured separately because
  // private scope identities and guest pointers must never cross this API.
  void RestartLevelV57TerminalObserved(
      bool ingress_bound, std::size_t active_depth,
      restart_level_v57::CaptureCounters capture,
      restart_level_v57::IngressCounters ingress,
      restart_level_v57::PrebindCounters prebind) noexcept;
  void DispatchWindowV73BatchObserved(
      std::span<const dispatch_window_v73::Evidence>,
      dispatch_window_v73::IngressCounters,
      dispatch_window_v73::PrebindCounters) noexcept;
  void DispatchWindowV73TerminalObserved(
      bool ingress_bound, std::size_t active_depth,
      dispatch_window_v73::CaptureCounters,
      dispatch_window_v73::IngressCounters,
      dispatch_window_v73::PrebindCounters) noexcept;
  void NotifyBailDoneV58BatchObserved(
      std::span<const notify_bail_done_v58::Evidence> evidence,
      notify_bail_done_v58::IngressCounters ingress,
      notify_bail_done_v58::PrebindCounters prebind) noexcept;
  // First terminal snapshot wins. No private producer identity or guest value
  // crosses this API.
  void NotifyBailDoneV58TerminalObserved(
      bool ingress_bound, notify_bail_done_v58::CaptureCounters capture,
      notify_bail_done_v58::IngressCounters ingress,
      notify_bail_done_v58::PrebindCounters prebind) noexcept;
  void ViewportRegistryMembershipV59ObservationObserved(
      viewport_registry_membership_v59::Observation observation) noexcept;
  void ViewportRegistryMembershipV59EventsObserved(
      std::span<const viewport_registry_membership_v59::PublicEvent> events,
      viewport_registry_membership_v59::Counters ingress,
      viewport_registry_membership_v59::PrebindCounters prebind) noexcept;
  // First terminal snapshot wins. Private nodes, owners, producers, pointers,
  // and guest register values never cross this API.
  void ViewportRegistryMembershipV59TerminalObserved(
      bool ingress_bound, ViewportRegistryMembershipV59BridgeCounters bridge,
      viewport_registry_membership_v59::Counters ingress,
      viewport_registry_membership_v59::PrebindCounters prebind,
      viewport_registry_membership_v59::RelationCensusCounters relation_census = {},
      viewport_registry_membership_v59::GenerationTupleCensusCounters
          generation_tuple_census = {}) noexcept;
  void AllocatorReuseV63TerminalObserved(
      bool bound, AllocatorReuseV63BridgeCounters bridge,
      allocator_reuse_sidecar_v63::Counters sidecar) noexcept;
  void CameraAssignmentObserved(
      BoundaryTicket boundary, const camera_assignment::Evidence& evidence);
  void CameraAssignmentIngressCountersObserved(
      BoundaryTicket boundary, camera_assignment::Counters counters,
      std::uint64_t unbound_owner_rejections,
      std::uint64_t correlation_losses);
  void CameraAssignmentIngressWrongOwnerObserved(
      BoundaryTicket boundary, camera_assignment::Counters counters,
      std::uint64_t unbound_owner_rejections,
      std::uint64_t correlation_losses);
  void CameraAssignmentIngressLifecycleSnapshot(
      camera_assignment::Counters counters,
      std::uint64_t unbound_owner_rejections,
      std::uint64_t correlation_losses) noexcept;
  // Diagnostic-only viewport/camera continuity evidence. The public evidence
  // contains no guest identity, address, LR, slot value, or derived token.
  void CameraLifecycleObserved(
      BoundaryTicket boundary, const camera_continuity::Evidence& evidence);
  // Collector evidence is a separate diagnostic vocabulary. It never projects
  // a title phase or serializes the private registry/object/node identities.
  void CameraCollectorObserved(
      BoundaryTicket boundary, const camera_continuity::Evidence& evidence);
  // Records a final, already-drained ingress batch without inventing a title
  // hook boundary. The whole batch is admitted under one recorder lock and
  // carries explicit terminal-drain provenance in serialized records.
  void CameraContinuityTerminalBatchObserved(
      std::span<const camera_continuity::Evidence> evidence);
  void CameraLifecycleIngressCountersObserved(
      BoundaryTicket boundary, camera_continuity::Counters counters,
      std::size_t pending, std::uint64_t correlation_losses);
  void CameraLifecycleIngressLifecycleSnapshot(
      camera_continuity::Counters counters, std::size_t pending,
      std::uint64_t correlation_losses) noexcept;
  // Latches the first explicitly closed ingress snapshot for a distinct,
  // idempotent terminal record. Live snapshots cannot become terminal proof.
  void CameraLifecycleIngressTerminalSnapshot(
      camera_continuity::Counters counters, std::size_t pending,
      std::uint64_t correlation_losses) noexcept;
  // Run-wide, pointer-free accounting for the dispatcher destructor wrapper.
  // Repeated calls overwrite the coherent per-owner snapshot.
  void DispatcherWrapperLifecycleSnapshot(
      DispatcherWrapperSnapshot snapshot) noexcept;
  // Pointer-free evidence for the E0B8 -> DF50 handoff. Boundary-drained
  // evidence contributes ordering proof; terminal batches are explicitly
  // censored and never acquire a synthetic boundary.
  void MainHandoffObserved(
      BoundaryTicket boundary, const main_handoff::Evidence& evidence);
  void MainHandoffIngressCountersObserved(
      BoundaryTicket boundary, main_handoff::Counters counters);
  void MainHandoffTerminalBatchObserved(
      std::span<const main_handoff::Evidence> evidence);
  void MainHandoffIngressLifecycleSnapshot(
      main_handoff::Counters counters) noexcept;
  // Latches the first closed snapshot and seals the handoff trace. Subsequent
  // observations and snapshots are byte-identical no-ops.
  void MainHandoffIngressTerminalSnapshot(
      main_handoff::Counters counters,
      main_handoff::CaptureCounters capture_delta) noexcept;
  void MainTailTaskVisitObserved(
      BoundaryTicket boundary,
      const main_tail_task_visit::Evidence& evidence);
  void MainTailTaskVisitIngressCountersObserved(
      BoundaryTicket boundary,
      main_tail_task_visit::IngressCounters counters);
  void MainTailTaskVisitTerminalBatchObserved(
      std::span<const main_tail_task_visit::Evidence> evidence);
  void MainTailTaskVisitIngressLifecycleSnapshot(
      main_tail_task_visit::IngressCounters counters) noexcept;
  void MainTailTaskVisitIngressTerminalSnapshot(
      main_tail_task_visit::IngressCounters counters,
      main_tail_task_visit::Counters capture_delta) noexcept;
  // Records the sole pointer-free witness delivered on a real owner boundary.
  // Sequence and producer relation are closed classes; the private producer,
  // guest LR, receiver, state address, base and thread token never enter trace.
  void FrontendWitnessObserved(
      BoundaryTicket boundary,
      const frontend_readiness::DrainedWitness &witness);
  // Capture is owned by the hooks evidence epoch. The coherent terminal
  // snapshot therefore needs no global subtraction or raw capture identity.
  void FrontendWitnessTerminalSnapshot(
      frontend_readiness::CaptureSnapshot capture,
      bool ingress_bound, frontend_readiness::IngressCounters ingress,
      FrontendWitnessPrebindCounters prebind) noexcept;
  void PhaseClaimObserved(BoundaryTicket boundary,
                          const PhaseClaimObservation& observation);
  void CommandAdmitted(BoundaryTicket boundary,
                       std::uint64_t command_identity,
                       std::uint64_t enqueue_sequence,
                       std::size_t outstanding);
  void GuestQueueOwnerBindObserved(BoundaryTicket boundary,
                                   guest::OwnerBindStatus status,
                                   guest::QueueSnapshot snapshot);
  void GuestQueueAdmissionObserved(BoundaryTicket boundary,
                                   guest::AdmissionStatus status,
                                   guest::QueueSnapshot snapshot);
  void QueueObserved(
      BoundaryTicket boundary, std::size_t drained, std::size_t outstanding,
      std::span<const CompletionObservation> completions = {});
  void QueueObserved(
      BoundaryTicket boundary, guest::DrainResult drain,
      guest::QueueSnapshot snapshot,
      std::span<const CompletionObservation> completions = {});
  // Coherent queue snapshots are copied by value. The private owner token,
  // command payloads, execution-frame addresses, and host thread IDs never
  // enter the recorder.
  void GuestQueueLifecycleSnapshot(guest::QueueSnapshot snapshot) noexcept;
  // First terminal snapshot wins and seals the queue evidence. The explicit
  // cancellation count makes shutdown disposition independently auditable.
  void GuestQueueTerminalSnapshot(guest::QueueSnapshot snapshot,
                                  std::size_t shutdown_cancellations) noexcept;
  void EndBoundary(BoundaryTicket boundary);

  void BeginShutdown(std::size_t outstanding);
  void GuestThreadExited(const ThreadObservation& thread,
                         std::size_t outstanding);
  // Behavior-neutral shutdown census. Invalid enum values and impossible DAG
  // transitions are counted without affecting title control flow.
  void ShutdownLifecycleObserved(
      const ShutdownLifecycleObservation& observation) noexcept;

  // Deterministic JSON Lines. Calling this function does not mutate recorder
  // state, so identical observations serialize byte-for-byte identically.
  [[nodiscard]] std::string Serialize() const;

 private:
  void CameraLifecycleObservedLocked(
      std::uint64_t boundary, std::uint64_t terminal_batch,
      const camera_continuity::Evidence& evidence);
  void CameraCollectorObservedLocked(
      std::uint64_t boundary, std::uint64_t terminal_batch,
      const camera_continuity::Evidence& evidence);
  void MainHandoffObservedLocked(
      std::uint64_t boundary, bool terminal,
      const main_handoff::Evidence& evidence);
  void MainTailTaskVisitObservedLocked(
      std::uint64_t boundary, bool terminal,
      const main_tail_task_visit::Evidence& evidence);
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace thps8::hooks::trace
