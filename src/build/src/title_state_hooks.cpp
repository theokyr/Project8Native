#include "title_state_hooks.h"

#include "frontend_state_reader.h"
#include "pause_state_reader.h"

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/stack.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/thread_state.h>
#include <rex/system/xthread.h>
#include <rex/thread.h>

#include <algorithm>
#include <cmath>
#include <array>
#include <chrono>
#include <cstring>
#include <iterator>
#include <limits>
#include <utility>

namespace thps8::hooks {
namespace {

std::atomic<TitleStateHooks *> g_wrapper_owner{nullptr};
std::atomic<::PPCFunc *> g_wrapper_original{nullptr};
// Owner publication and producer lease acquisition are one critical section.
// Destruction retires the pointer under the same mutex only after sealing and
// draining the gate, making a loaded owner impossible to outlive its lease.
std::mutex g_wrapper_owner_mutex;

constexpr guest::CommandTarget kBoundaryTarget{
                                               guest::GuestPhase::MainPostRetailBoundary,
                                               guest::GuestThread::MainXThread};

::PPCFunc *DispatcherGet(void *context, std::uint32_t address) {
  return static_cast<rex::runtime::FunctionDispatcher *>(context)->GetFunction(
      address);
}

bool DispatcherSet(void *context, std::uint32_t address, ::PPCFunc *function) {
  return static_cast<rex::runtime::FunctionDispatcher *>(context)->SetFunction(
      address, function);
}

FunctionTableOps::ExchangeResult
DispatcherCompareExchange(void *context, std::uint32_t address,
                          ::PPCFunc *expected, ::PPCFunc *desired) {
  using SdkResult = rex::runtime::FunctionExchangeResult;
  switch (static_cast<rex::runtime::FunctionDispatcher *>(context)
              ->CompareExchangeFunction(address, expected, desired)) {
  case SdkResult::kExchanged:
    return FunctionTableOps::ExchangeResult::Exchanged;
  case SdkResult::kMismatch:
    return FunctionTableOps::ExchangeResult::Mismatch;
  case SdkResult::kBackendFailure:
    return FunctionTableOps::ExchangeResult::Failed;
  }
  return FunctionTableOps::ExchangeResult::Failed;
}

trace::ThreadObservation CurrentThreadObservation() {
  trace::ThreadObservation result;
  if (auto *state = rex::runtime::ThreadState::Get()) {
    result.guest_identity = state->thread_id();
    result.thread_state_bound = true;
  }
  result.host_identity = rex::thread::current_thread_system_id();
  if (rex::system::XThread::IsInThread()) {
    auto *thread = rex::system::XThread::GetCurrentThread();
    result.xthread_bound = true;
    result.is_guest_thread = thread->is_guest_thread();
    result.is_main_thread = thread->main_thread();
    result.name_class = thread->main_thread()
                            ? trace::ThreadNameClass::MainXThread
                            : trace::ThreadNameClass::Other;
  }
  return result;
}

trace::FrontendUnavailableReason
TraceUnavailableReason(state::FrontendUnavailableReason reason) {
  using Source = state::FrontendUnavailableReason;
  using Target = trace::FrontendUnavailableReason;
  switch (reason) {
  // An unavailable reader result must carry a reason. Preserve diagnostic
  // execution if that invariant regresses; the recorder rejects None.
  case Source::None:
    return Target::ReadFailure;
  case Source::ReadFailure:
    return Target::ReadFailure;
  case Source::ReadBudgetExhausted:
    return Target::ReadBudgetExhausted;
  case Source::NullPointer:
    return Target::NullPointer;
  case Source::MisalignedPointer:
    return Target::MisalignedPointer;
  case Source::AddressOverflow:
    return Target::AddressOverflow;
  case Source::TornSnapshot:
    return Target::TornSnapshot;
  case Source::InvalidHashBits:
    return Target::InvalidHashBits;
  case Source::LookupMiss:
    return Target::LookupMiss;
  case Source::CycleDetected:
    return Target::CycleDetected;
  case Source::EntryBudgetExhausted:
    return Target::EntryBudgetExhausted;
  }
  return Target::ReadFailure;
}

trace::PauseUnavailableReason
TraceUnavailableReason(state::PauseUnavailableReason reason) {
  using Source = state::PauseUnavailableReason;
  using Target = trace::PauseUnavailableReason;
  switch (reason) {
  case Source::None:
    return Target::ReadFailure;
  case Source::ReadFailure:
    return Target::ReadFailure;
  case Source::ReadBudgetExhausted:
    return Target::ReadBudgetExhausted;
  case Source::TornSnapshot:
    return Target::TornSnapshot;
  }
  return Target::ReadFailure;
}

trace::ThreadObservation ExitedThreadObservation(rex::system::XThread *thread) {
  trace::ThreadObservation result;
  result.host_identity = rex::thread::current_thread_system_id();
  if (thread) {
    result.guest_identity = thread->thread_id();
    result.is_guest_thread = thread->is_guest_thread();
    result.is_main_thread = thread->main_thread();
    result.name_class = thread->main_thread()
                            ? trace::ThreadNameClass::MainXThread
                            : trace::ThreadNameClass::Other;
  }
  return result;
}

std::uint64_t MonotonicMicroseconds() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

void SaturatingFault(std::uint64_t &faults) noexcept {
  if (faults != std::numeric_limits<std::uint64_t>::max()) ++faults;
}
void AccumulateCheckedDelta(std::uint64_t &total, std::uint64_t before,
                            std::uint64_t after,
                            std::uint64_t &faults) noexcept {
  if (after < before) { SaturatingFault(faults); return; }
  const auto delta = after - before;
  if (delta > std::numeric_limits<std::uint64_t>::max() - total) {
    total = std::numeric_limits<std::uint64_t>::max();
    SaturatingFault(faults);
    return;
  }
  total += delta;
}

trace::CompletionStatus TraceStatus(guest::CompletionStatus status) {
  switch (status) {
  case guest::CompletionStatus::Success:
    return trace::CompletionStatus::Success;
  case guest::CompletionStatus::Rejected:
    return trace::CompletionStatus::Rejected;
  case guest::CompletionStatus::Cancelled:
    return trace::CompletionStatus::Cancelled;
  case guest::CompletionStatus::Expired:
    return trace::CompletionStatus::Expired;
  case guest::CompletionStatus::GuestUnavailable:
    return trace::CompletionStatus::GuestUnavailable;
  case guest::CompletionStatus::WrongThread:
    return trace::CompletionStatus::WrongThread;
  case guest::CompletionStatus::GuestFault:
    return trace::CompletionStatus::GuestFault;
  }
  return trace::CompletionStatus::Rejected;
}

camera_assignment::CallerClass LegacyAssignmentCaller(
    camera_lifecycle::CallerRole role) noexcept {
  using Role = camera_lifecycle::CallerRole;
  switch (role) {
  case Role::RoleA: return camera_assignment::CallerClass::PathA;
  case Role::RoleB: return camera_assignment::CallerClass::PathB;
  case Role::RoleC: return camera_assignment::CallerClass::PathC;
  case Role::Unknown: return camera_assignment::CallerClass::Unknown;
  }
  return camera_assignment::CallerClass::Unknown;
}

camera_assignment::CandidateKind LegacyAssignmentKind(
    camera_continuity::CheckedSlot pre,
    camera_continuity::CheckedSlot post,
    std::uint32_t requested) noexcept {
  using Kind = camera_assignment::CandidateKind;
  if (!pre.valid || !post.valid || post.value != requested)
    return Kind::Unavailable;
  if (pre.value == requested) return Kind::CandidateUnchanged;
  if (pre.value == 0) return Kind::CandidateAttach;
  if (requested == 0) return Kind::CandidateDetach;
  return Kind::CandidateReplace;
}

bool CallInFrontend(::PPCFunc *predicate, PPCContext &parent,
                    std::uint8_t *base) {
  rex::CallFrame frame(parent);
  rex::ppc::stack_guard guard(frame.ctx);
  std::array<std::uint8_t, 0x70> scratch{};
  (void)rex::ppc::stack_push(frame.ctx, base, scratch.data(), scratch.size());
  rex::ppc::ImportFunction<std::uint32_t(std::uint32_t, std::uint32_t)> call{
      *predicate};
  return call(frame, base, 0u, 0u) != 0;
}

} // namespace

FunctionTableOps
MakeFunctionTableOps(rex::runtime::FunctionDispatcher *dispatcher) noexcept {
  return dispatcher
             ? FunctionTableOps{dispatcher, &DispatcherGet, &DispatcherSet,
                                &DispatcherCompareExchange}
             : FunctionTableOps{};
}

struct TitleStateHooks::Core final : guest::GuestCommandExecutor {
  explicit Core(const std::optional<trace::TraceIdentity> &identity,
                state::WriterToken writer_token,
                GuestPredicateCall guest_predicate_call,
                void *guest_predicate_context,
                GuestPackageCall guest_package_call,
                void *guest_package_context)
      : spine(writer_token), guest_predicate_call(guest_predicate_call),
        guest_predicate_context(guest_predicate_context),
        guest_package_call(guest_package_call),
        guest_package_context(guest_package_context) {
    if (identity)
      trace_recorder.emplace(*identity);
  }

  state::TitleStateSpine spine;
  state::PhaseClaimProjector phase_projector;
  std::uint64_t pause_source_sequence = 0;
  bool pause_claim_active = false;
  std::optional<bool> pause_retry_asserted;
  trace::PauseProjectionReason pause_retry_reason =
      trace::PauseProjectionReason::ReadUnavailable;
  bool fail_next_pause_reduction_for_testing = false;
  std::uint64_t frontend_source_sequence = 0;
  bool frontend_claim_active = false;
  bool fail_next_frontend_reduction_for_testing = false;
  std::uint64_t loading_source_sequence = 0;
  bool loading_claim_active = false;
  bool loading_transport_dirty = false;
  std::optional<bool> loading_retry_asserted;
  trace::PhaseProjectionReason loading_retry_reason =
      trace::PhaseProjectionReason::LoadingInactive;
  bool fail_next_loading_reduction_for_testing = false;
  pause::PauseIngressCounters pause_counters{};
  guest::GuestCommandQueue queue{{256, 1, {kBoundaryTarget}}};
  GuestPredicateCall guest_predicate_call = nullptr;
  void *guest_predicate_context = nullptr;
  GuestPackageCall guest_package_call = nullptr;
  void *guest_package_context = nullptr;
  std::optional<trace::HookTraceRecorder> trace_recorder;
  bool trace_probe_admitted = false;
  std::optional<guest::CommandId> trace_probe_id;
  // Serializes the complete drain/cancel-to-harvest transaction with public
  // completion delivery. It is deliberately independent of core_mutex so a
  // guest call never runs while holding the public state lock.
  std::mutex completion_mutex;
  std::vector<guest::CommandCompletion> retained_completions;

  [[nodiscard]] bool GuestAvailable(
      const guest::GuestExecutionFrame &frame) const noexcept override {
    return frame.Complete();
  }

  [[nodiscard]] guest::ExecutionResult Execute(const guest::GuestCommand &cmd,
      const guest::GuestExecutionFrame &frame) override {
    if (const auto *query = std::get_if<guest::QueryPredicate>(&cmd)) {
      if (query->predicate != guest::Predicate::IsFrontend ||
          !guest_predicate_call || !frame.Complete()) {
        return {guest::CompletionStatus::GuestUnavailable,
                guest::ExecutionMode::None,
                "guest predicate adapter unavailable",
                {}};
      }
      const auto value =
          guest_predicate_call(guest_predicate_context, *query, frame);
      if (!value) {
        return {guest::CompletionStatus::GuestUnavailable,
                guest::ExecutionMode::None,
                "guest predicate call unavailable", {}};
      }
      return {guest::CompletionStatus::Success,
              guest::ExecutionMode::GuestCallFrame,
              {},
              guest::PredicateResult{*value}};
    }
    if (const auto *diagnostic = std::get_if<guest::DiagnosticCommand>(&cmd)) {
      if (diagnostic->opcode == guest::DiagnosticOpcode::CaptureStateTrace) {
        return {guest::CompletionStatus::Success,
                guest::ExecutionMode::HostDiagnostic,
                {},
                guest::DiagnosticResult{true}};
      }
    }
    if (const auto *load = std::get_if<guest::LoadPackageCommand>(&cmd)) {
      if (!guest_package_call || !frame.Complete()) {
        return {guest::CompletionStatus::GuestUnavailable,
                guest::ExecutionMode::None,
                "guest package adapter unavailable", {}};
      }
      const auto receipt =
          guest_package_call(guest_package_context, load->package, frame);
      if (!receipt) {
        return {guest::CompletionStatus::GuestUnavailable,
                guest::ExecutionMode::None,
                "guest package call unavailable", {}};
      }
      REXLOG_INFO(
          "thp8-seed: guest load outcome={} load_pak_calls={} load_qb_calls={} "
          "registration_script_calls={} settings_matches_before={} "
          "settings_matches_after={} about_matches_before={} "
          "about_matches_after={} preload_absent={} postload_verified={} panel_count={} "
          "conservation_valid={}",
          static_cast<unsigned>(receipt->outcome), receipt->load_pak_calls,
          receipt->load_qb_calls, receipt->registration_script_calls,
          receipt->settings_state_matches_before,
          receipt->settings_state_matches_after,
          receipt->about_state_matches_before, receipt->about_state_matches_after,
          receipt->preload_symbols_absent,
          receipt->postload_symbols_verified,
          receipt->verified_panel_count, receipt->ConservationValid());
      return {receipt->Success() ? guest::CompletionStatus::Success
                                 : guest::CompletionStatus::Rejected,
              guest::ExecutionMode::GuestCallFrame,
              {}, *receipt};
    }
    return {guest::CompletionStatus::Rejected,
            guest::ExecutionMode::None,
            "command is not supported at the recovered frame boundary",
            {}};
  }
};

TitleStateHooks::TitleStateHooks(
    FunctionTableOps table, PredicateCall predicate_call,
    void *predicate_context, std::optional<trace::TraceIdentity> trace_identity,
    TraceSink trace_sink, void *trace_sink_context, bool sample_predicate,
    state::PauseGuestReadCallback pause_read, void *pause_read_context,
    TerminalSinkReturnedObserver terminal_sink_returned_observer,
    void *terminal_sink_returned_context,
    state::GuestReadCallback frontend_read, void *frontend_read_context,
    GuestPredicateCall guest_predicate_call, void *guest_predicate_context,
    LevelLaunchTraceCallbacks level_launch_trace,
    LevelLaunchFollowupTraceCallbacks level_launch_followup_trace,
    LevelLaunchCoreTraceCallbacks level_launch_core_trace,
    GuestPackageCall guest_package_call, void *guest_package_context,
    SettingsMenuCallbacks settings_menu, GuestScriptCall guest_script_call,
    void *guest_script_context, GuestRumbleCall guest_rumble_call,
    void *guest_rumble_context, HostOutputGainCall host_output_gain_call,
    void *host_output_gain_context, GuestSubtitlesCall guest_subtitles_call,
    void *guest_subtitles_context,
    GuestTrickStringCall guest_trick_string_call,
    void *guest_trick_string_context,
    GuestBrightnessCall guest_brightness_call,
    void *guest_brightness_context)
    : table_(table), predicate_call_(predicate_call),
      predicate_context_(predicate_context),
      trace_identity_(std::move(trace_identity)), trace_sink_(trace_sink),
      trace_sink_context_(trace_sink_context),
      terminal_sink_returned_observer_(terminal_sink_returned_observer),
      terminal_sink_returned_context_(terminal_sink_returned_context),
      sample_predicate_(sample_predicate), pause_read_(pause_read),
      pause_read_context_(pause_read_context), frontend_read_(frontend_read),
      frontend_read_context_(frontend_read_context),
      guest_predicate_call_(guest_predicate_call),
      guest_predicate_context_(guest_predicate_context),
      guest_package_call_(guest_package_call),
      guest_package_context_(guest_package_context),
      settings_menu_(settings_menu), guest_script_call_(guest_script_call),
      guest_script_context_(guest_script_context),
      guest_rumble_call_(guest_rumble_call),
      guest_rumble_context_(guest_rumble_context),
      host_output_gain_call_(host_output_gain_call),
      host_output_gain_context_(host_output_gain_context),
      guest_subtitles_call_(guest_subtitles_call),
      guest_subtitles_context_(guest_subtitles_context),
      guest_trick_string_call_(guest_trick_string_call),
      guest_trick_string_context_(guest_trick_string_context),
      guest_brightness_call_(guest_brightness_call),
      guest_brightness_context_(guest_brightness_context),
      level_launch_trace_(level_launch_trace),
      level_launch_followup_trace_(level_launch_followup_trace),
      level_launch_core_trace_(level_launch_core_trace) {}

TitleStateHooks::~TitleStateHooks() {
  REXLOG_INFO("title-state shutdown lifecycle: hooks_destructor_entered");
  PublishShutdownTerminal();
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    TitleStateHooks *expected = this;
    if (g_wrapper_owner.load(std::memory_order_acquire) == expected) {
      // BeginShutdown has sealed the gate and joined every previously admitted
      // wrapper callback. Restore the dispatcher before retiring fallback
      // routing: a subsequent installation must observe retail, never capture
      // Wrapper as its "original" and recurse through stale global state.
      // Linked secondary slots must have been atomically disarmed explicitly
      // from OnShutdown while Runtime still owns the dispatcher. The owner and
      // retail fallback remain published until this later destructor so a
      // reader that acquired Wrapper immediately before restoration stays
      // safe. This destructor never dereferences the dispatcher in linked
      // mode; direct Install() retains its historical boundary restoration.
      bool dispatcher_restored = true;
      if (!linked_mode_ && table_.set && original_) {
        dispatcher_restored =
            table_.set(table_.context, kFrameBoundaryAddress, original_);
      }
      g_wrapper_owner.store(nullptr, std::memory_order_release);
      // If a dispatcher refuses restoration, retain only the retail fallback
      // so the still-installed Wrapper remains safe. Install() also recognizes
      // this recovery state and will not capture Wrapper recursively on a later
      // retry.
      if (dispatcher_restored) {
        g_wrapper_original.store(nullptr, std::memory_order_release);
      }
      installed_.store(false, std::memory_order_release);
    }
  }
  REXLOG_INFO("title-state shutdown lifecycle: hooks_destructor_returning");
}

InstallStatus TitleStateHooks::Install() {
  if (installed_.load(std::memory_order_acquire)) {
    return InstallStatus::AlreadyInstalled;
  }
  if (!table_.get || !table_.set)
    return InstallStatus::InvalidFunctionTable;

  // Resolve every dependency before changing the live function table.
  original_ = table_.get(table_.context, kFrameBoundaryAddress);
  if (!original_)
    return InstallStatus::BoundaryUnavailable;
  predicate_ = table_.get(table_.context, kInFrontendAddress);
  if (!predicate_)
    return InstallStatus::PredicateUnavailable;

  std::lock_guard owner_lock(g_wrapper_owner_mutex);
  TitleStateHooks *expected = nullptr;
  if (!g_wrapper_owner.compare_exchange_strong(expected, this,
                                               std::memory_order_acq_rel)) {
    return expected == this ? InstallStatus::AlreadyInstalled
                            : InstallStatus::WrapperSlotBusy;
  }
  if (original_ == &Wrapper) {
    original_ = g_wrapper_original.load(std::memory_order_acquire);
    if (!original_) {
      g_wrapper_owner.store(nullptr, std::memory_order_release);
      predicate_ = nullptr;
      return InstallStatus::BoundaryUnavailable;
    }
  }
  g_wrapper_original.store(original_, std::memory_order_release);

  const auto main_handoff_epoch = main_handoff::OpenCaptureEpoch();
  main_handoff_epoch_open_status_ = main_handoff_epoch.status;
  main_handoff_epoch_owned_ =
      main_handoff_epoch_open_status_ == main_handoff::EpochOpenStatus::Opened;
  main_handoff_capture_baseline_ = main_handoff_epoch.baseline;
  const auto main_tail_task_visit_epoch =
      main_tail_task_visit::OpenCaptureEpoch();
  main_tail_task_visit_epoch_open_status_ = main_tail_task_visit_epoch.status;
  main_tail_task_visit_epoch_owned_ =
      main_tail_task_visit_epoch_open_status_ ==
      main_tail_task_visit::EpochOpenStatus::Opened;
  main_tail_task_visit_capture_baseline_ =
      main_tail_task_visit_epoch.baseline;

  if (!table_.set(table_.context, kFrameBoundaryAddress, &Wrapper)) {
    if (main_handoff_epoch_owned_)
      main_handoff::SealCaptureEpoch();
    if (main_tail_task_visit_epoch_owned_)
      main_tail_task_visit::SealCaptureEpoch();
    g_wrapper_owner.store(nullptr, std::memory_order_release);
    g_wrapper_original.store(nullptr, std::memory_order_release);
    original_ = nullptr;
    predicate_ = nullptr;
    return InstallStatus::SetRefused;
  }
  installed_.store(true, std::memory_order_release);
  return InstallStatus::Installed;
}

InstallStatus TitleStateHooks::InstallLinkedOverride(
    ::PPCFunc *original, std::uint32_t indirect_address,
    ::PPCFunc *indirect_wrapper) {
  if (installed_.load(std::memory_order_acquire)) {
    return InstallStatus::AlreadyInstalled;
  }
  if (!original)
    return InstallStatus::LinkedOriginalUnavailable;
  const bool install_indirect = indirect_address != 0 || indirect_wrapper;
  if (install_indirect &&
      (!indirect_address || !indirect_wrapper || !table_.get ||
       !table_.compare_exchange))
    return InstallStatus::InvalidFunctionTable;

  // Resolve the retail indirect target before publishing any global routing or
  // mutating the dispatcher. Capturing our own wrapper would recurse.
  ::PPCFunc *indirect_original = nullptr;
  if (install_indirect) {
    indirect_original = table_.get(table_.context, indirect_address);
    if (!indirect_original)
      return InstallStatus::IndirectTargetUnavailable;
    if (indirect_original == indirect_wrapper)
      return InstallStatus::IndirectTargetAlreadyWrapper;
  }
  std::lock_guard owner_lock(g_wrapper_owner_mutex);
  // A failed legacy direct-slot restore leaves Wrapper installed and retains
  // its retail fallback with no owner. A linked owner must not overwrite or
  // later clear that recovery state; only another direct Install() can safely
  // recapture and restore the frame-boundary slot.
  if (!g_wrapper_owner.load(std::memory_order_acquire) &&
      g_wrapper_original.load(std::memory_order_acquire)) {
    return InstallStatus::DirectRecoveryPending;
  }
  // A linked override observes frontend state through the bounded stable
  // direct reader. It never attempts an unresolved nested guest call.
  original_ = original;
  linked_mode_ = true;
  TitleStateHooks *expected = nullptr;
  if (!g_wrapper_owner.compare_exchange_strong(expected, this,
                                               std::memory_order_acq_rel)) {
    original_ = nullptr;
    linked_mode_ = false;
    return expected == this ? InstallStatus::AlreadyInstalled
                            : InstallStatus::WrapperSlotBusy;
  }
  g_wrapper_original.store(original_, std::memory_order_release);
  const auto main_handoff_epoch = main_handoff::OpenCaptureEpoch();
  main_handoff_epoch_open_status_ = main_handoff_epoch.status;
  main_handoff_epoch_owned_ =
      main_handoff_epoch_open_status_ == main_handoff::EpochOpenStatus::Opened;
  main_handoff_capture_baseline_ = main_handoff_epoch.baseline;
  const auto main_tail_task_visit_epoch =
      main_tail_task_visit::OpenCaptureEpoch();
  main_tail_task_visit_epoch_open_status_ = main_tail_task_visit_epoch.status;
  main_tail_task_visit_epoch_owned_ =
      main_tail_task_visit_epoch_open_status_ ==
      main_tail_task_visit::EpochOpenStatus::Opened;
  main_tail_task_visit_capture_baseline_ =
      main_tail_task_visit_epoch.baseline;
  if (install_indirect) {
    const auto exchange = table_.compare_exchange(
        table_.context, indirect_address, indirect_original, indirect_wrapper);
    if (exchange != FunctionTableOps::ExchangeResult::Exchanged) {
      if (main_handoff_epoch_owned_)
        main_handoff::SealCaptureEpoch();
      if (main_tail_task_visit_epoch_owned_)
        main_tail_task_visit::SealCaptureEpoch();
      // Compare-exchange guarantees that mismatch/failure leaves the slot
      // untouched. Retire publication without attempting a destructive
      // rollback.
      g_wrapper_original.store(nullptr, std::memory_order_release);
      g_wrapper_owner.store(nullptr, std::memory_order_release);
      original_ = nullptr;
      linked_mode_ = false;
      return exchange == FunctionTableOps::ExchangeResult::Mismatch
                 ? InstallStatus::ExchangeMismatch
                 : InstallStatus::ExchangeFailed;
    }
  }
  if (install_indirect) {
    linked_indirect_address_ = indirect_address;
    linked_indirect_original_ = indirect_original;
    linked_indirect_wrapper_ = indirect_wrapper;
    linked_indirect_installed_ = true;
  }
  installed_.store(true, std::memory_order_release);
  return InstallStatus::Installed;
}

bool TitleStateHooks::RestoreLinkedDispatcherSlots() noexcept {
  BeginShutdown();
  std::lock_guard owner_lock(g_wrapper_owner_mutex);
  if (!linked_mode_ || !linked_indirect_installed_)
    return true;
  if (!table_.compare_exchange || !linked_indirect_original_)
    return false;
  const auto result = table_.compare_exchange(
      table_.context, linked_indirect_address_, linked_indirect_wrapper_,
      linked_indirect_original_);
  if (result == FunctionTableOps::ExchangeResult::Failed)
    return false;
  if (result == FunctionTableOps::ExchangeResult::Mismatch) {
    // A foreign owner replaced our wrapper. Never overwrite it and do not
    // retry: this instance no longer owns the slot.
    linked_indirect_installed_ = false;
    linked_indirect_original_ = nullptr;
    linked_indirect_wrapper_ = nullptr;
    linked_indirect_address_ = 0;
    return false;
  }
  linked_indirect_installed_ = false;
  linked_indirect_original_ = nullptr;
  linked_indirect_wrapper_ = nullptr;
  linked_indirect_address_ = 0;
  return true;
}

void TitleStateHooks::EnsureCore(state::WriterToken writer_token) {
  if (!writer_token.valid())
    return;
  std::lock_guard lock(core_mutex_);
  if (!core_) {
    core_ = std::make_unique<Core>(trace_identity_, writer_token,
                                   guest_predicate_call_,
                                   guest_predicate_context_,
                                   guest_package_call_,
                                   guest_package_context_);
    if (shutdown_state_.load(std::memory_order_acquire) !=
        ShutdownState::Running) {
      (void)core_->queue.CancelAllForShutdown();
    }
  }
}

void TitleStateHooks::ExecutePendingSeedAfterRetail(
    std::uint32_t return_address, std::uintptr_t entry_owner,
    std::uintptr_t return_owner, PPCContext &context,
    std::uint8_t *base) noexcept {
  constexpr std::uint32_t kUnconditionalStartupLoadPakReturn = 0x82091804u;
  if (return_address != kUnconditionalStartupLoadPakReturn ||
      entry_owner == 0 || return_owner != entry_owner) {
    return;
  }
  const auto retail_result = context;

  std::filesystem::path game_root;
  GuestPackageCall package_call = nullptr;
  void *package_context = nullptr;
  thp8_seed_guest::PackageId package =
      thp8_seed_guest::PackageId::RecompUiSeed;
  {
    std::lock_guard lock(core_mutex_);
    if (!seed_request_pending_ || seed_request_consumed_ ||
        shutdown_state_.load(std::memory_order_acquire) !=
            ShutdownState::Running) {
      return;
    }
    // Claim before preflight or guest execution. Every outcome is terminal and
    // therefore incapable of retrying a partially observed retail seam.
    seed_request_pending_ = false;
    seed_request_consumed_ = true;
    game_root = std::move(seed_request_game_root_);
    seed_request_game_root_.clear();
    package = seed_request_package_;
    package_call = guest_package_call_;
    package_context = guest_package_context_;
  }

  guest::CommandCompletion completion;
  completion.id = 1;
  completion.revision = 1;
  completion.enqueue_sequence = 1;
  completion.status = guest::CompletionStatus::GuestUnavailable;
  completion.detail = "seed preflight rejected at retail package boundary";
  const auto preflight = thps::thp8_seed::Preflight(
      thps::thp8_seed::Bundle::RecompUiSeed, game_root);
  if (preflight.accepted && package_call && base) {
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      const auto execution_package =
          package == thp8_seed_guest::PackageId::RecompUiSeed
              ? thp8_seed_guest::PackageId::RecompUiSeedLoadOnly
              : package;
      const auto receipt = package_call(package_context, execution_package,
                                        frame);
      if (receipt) {
        completion.status =
            receipt->Success() ? guest::CompletionStatus::Success
                               : guest::CompletionStatus::Rejected;
        completion.execution_mode = guest::ExecutionMode::GuestCallFrame;
        completion.detail.clear();
        completion.result = *receipt;
        REXLOG_INFO(
            "thp8-seed: guest load outcome={} load_pak_calls={} load_qb_calls={} "
            "registration_script_calls={} settings_matches_before={} "
            "settings_matches_after={} about_matches_before={} "
            "about_matches_after={} preload_absent={} postload_verified={} panel_count={} "
            "conservation_valid={}",
            static_cast<unsigned>(receipt->outcome), receipt->load_pak_calls,
            receipt->load_qb_calls, receipt->registration_script_calls,
            receipt->settings_state_matches_before,
            receipt->settings_state_matches_after,
            receipt->about_state_matches_before,
            receipt->about_state_matches_after,
            receipt->preload_symbols_absent,
            receipt->postload_symbols_verified,
            receipt->verified_panel_count, receipt->ConservationValid());
        if (package == thp8_seed_guest::PackageId::RecompUiSeed &&
            receipt->outcome ==
                thp8_seed_guest::Outcome::LoadedWithoutRegistration &&
            receipt->ConservationValid()) {
          std::lock_guard lock(core_mutex_);
          if (shutdown_state_.load(std::memory_order_acquire) ==
              ShutdownState::Running) {
            seed_registration_pending_ = true;
          }
        }
      } else {
        completion.detail = "guest package call unavailable";
      }
    } catch (...) {
      completion.status = guest::CompletionStatus::GuestFault;
      completion.detail = "guest package call faulted";
    }
  }
  if (!std::holds_alternative<thp8_seed_guest::Receipt>(completion.result)) {
    REXLOG_INFO("thp8-seed: immediate guest load status={} detail={}",
                static_cast<unsigned>(completion.status), completion.detail);
  }
  std::lock_guard completion_lock(seed_completion_mutex_);
  seed_completions_.push_back(std::move(completion));
  context = retail_result;
}

void TitleStateHooks::ExecutePendingSeedRegistration(
    frontend_readiness::WitnessEvidence evidence,
    frontend_readiness::ProducerToken producer, PPCContext &context,
    std::uint8_t *base) noexcept {
  using frontend_readiness::WitnessDisposition;
  if (evidence.disposition != WitnessDisposition::CapturedTrue ||
      !evidence.exact_candidate || !evidence.stable_owner_state ||
      !evidence.receiver_matches_state || !evidence.canonical_result ||
      !evidence.value || producer == 0 || !base ||
      !IsLatchedBoundaryOwner(producer)) {
    return;
  }

  GuestPackageCall package_call = nullptr;
  void *package_context = nullptr;
  {
    std::lock_guard lock(core_mutex_);
    if (!seed_registration_pending_ || seed_registration_consumed_ ||
        shutdown_state_.load(std::memory_order_acquire) !=
            ShutdownState::Running) {
      return;
    }
    seed_registration_pending_ = false;
    seed_registration_consumed_ = true;
    package_call = guest_package_call_;
    package_context = guest_package_context_;
  }

  const auto retail_result = context;
  guest::CommandCompletion completion;
  completion.id = 2;
  completion.revision = 1;
  completion.enqueue_sequence = 2;
  completion.status = guest::CompletionStatus::GuestUnavailable;
  completion.detail = "deferred seed registration unavailable";
  if (package_call) {
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      const auto receipt = package_call(
          package_context,
          thp8_seed_guest::PackageId::RecompUiSeedRegisterLoaded, frame);
      if (receipt) {
        const bool exact_success =
            receipt->package ==
                thp8_seed_guest::PackageId::RecompUiSeedRegisterLoaded &&
            receipt->outcome ==
                thp8_seed_guest::Outcome::RegisteredAndVerified &&
            receipt->Success() && receipt->ConservationValid();
        completion.status = exact_success ? guest::CompletionStatus::Success
                                          : guest::CompletionStatus::Rejected;
        completion.execution_mode = guest::ExecutionMode::GuestCallFrame;
        completion.detail.clear();
        completion.result = *receipt;
        REXLOG_INFO(
            "thp8-seed: deferred registration outcome={} "
            "registration_script_calls={} settings_matches_before={} "
            "settings_matches_after={} about_matches_before={} "
            "about_matches_after={} conservation_valid={}",
            static_cast<unsigned>(receipt->outcome),
            receipt->registration_script_calls,
            receipt->settings_state_matches_before,
            receipt->settings_state_matches_after,
            receipt->about_state_matches_before,
            receipt->about_state_matches_after, receipt->ConservationValid());
        if (exact_success) {
          std::lock_guard lock(core_mutex_);
          if (shutdown_state_.load(std::memory_order_acquire) ==
              ShutdownState::Running) {
            pause_options_extension_enabled_ = true;
          }
        }
      } else {
        completion.detail = "guest package call unavailable";
      }
    } catch (...) {
      completion.status = guest::CompletionStatus::GuestFault;
      completion.detail = "guest package call faulted";
    }
  }
  context = retail_result;
  std::lock_guard completion_lock(seed_completion_mutex_);
  seed_completions_.push_back(std::move(completion));
}

void TitleStateHooks::PublishTrackedUiTreeCreate(
    std::uint32_t script, std::uintptr_t owner) noexcept {
  const auto tracked = input::ResolveTrackedUiTreeCreate(script);
  if (!tracked)
    return;
  std::lock_guard lock(core_mutex_);
  if (!core_ || shutdown_state_.load(std::memory_order_acquire) !=
                    ShutdownState::Running)
    return;
  const auto current = core_->spine.Current();
  const auto& ui_tree = current->domains[static_cast<std::size_t>(
      state::StateDomain::UiTree)];
  const auto writer = state::WriterToken::FromOpaqueIdentity(owner);
  if (ui_tree.identity && ui_tree.identity->value == tracked->state_qbkey) {
    (void)core_->spine.Reduce(
        state::ContinuousStateObservation{state::StateDomain::UiTree}, writer);
    return;
  }
  (void)core_->spine.Reduce(
      state::IdentityObservation{
          state::StateDomain::UiTree,
          state::DomainIdentity{tracked->state_qbkey}},
      writer);
}

std::optional<UiTreeDestroyAdmissionToken>
TitleStateHooks::CaptureUiTreeDestroyForTesting(
    std::uint32_t script, std::uintptr_t entry_owner) const noexcept {
  const auto tracked = input::ResolveTrackedUiTreeDestroy(script);
  if (!tracked || tracked->state_qbkey == input::kPauseOptionsState ||
      entry_owner == 0 || !IsLatchedBoundaryOwner(entry_owner))
    return std::nullopt;
  std::lock_guard lock(core_mutex_);
  if (!core_ || shutdown_state_.load(std::memory_order_acquire) !=
                    ShutdownState::Running)
    return std::nullopt;
  const auto current = core_->spine.Current();
  const auto& ui_tree = current->domains[static_cast<std::size_t>(
      state::StateDomain::UiTree)];
  if (!ui_tree.identity || ui_tree.identity->value != tracked->state_qbkey)
    return std::nullopt;
  return UiTreeDestroyAdmissionToken{script, tracked->state_qbkey,
                                     ui_tree.generation};
}

void TitleStateHooks::PublishTrackedUiTreeDestroy(
    std::uint32_t script, std::uintptr_t owner,
    const UiTreeDestroyAdmissionToken &token) noexcept {
  const auto tracked = input::ResolveTrackedUiTreeDestroy(script);
  if (!tracked || token.destroy_script_qbkey_ != script ||
      token.expected_state_qbkey_ != tracked->state_qbkey)
    return;
  std::lock_guard lock(core_mutex_);
  if (!core_ || shutdown_state_.load(std::memory_order_acquire) !=
                    ShutdownState::Running)
    return;
  const auto current = core_->spine.Current();
  const auto& ui_tree = current->domains[static_cast<std::size_t>(
      state::StateDomain::UiTree)];
  if (!ui_tree.identity || ui_tree.identity->value != tracked->state_qbkey ||
      ui_tree.generation != token.ui_tree_generation_)
    return;
  (void)core_->spine.Reduce(
      state::IdentityObservation{state::StateDomain::UiTree, std::nullopt},
      state::WriterToken::FromOpaqueIdentity(owner));
}

void TitleStateHooks::ObservePauseOptionsCreate(
    std::uintptr_t entry_owner, std::uintptr_t return_owner,
    PPCContext &context, std::uint8_t *base) noexcept {
  if (entry_owner == 0 || return_owner != entry_owner || !base ||
      !IsLatchedBoundaryOwner(entry_owner)) {
    return;
  }
  PublishTrackedUiTreeCreate(kPauseOptionsCreateScript, entry_owner);

  GuestScriptCall script_call = nullptr;
  void *script_context = nullptr;
  {
    std::lock_guard lock(core_mutex_);
    if (!pause_options_extension_enabled_ ||
        shutdown_state_.load(std::memory_order_acquire) !=
            ShutdownState::Running) {
      return;
    }
    if (pause_options_instance_open_) {
      std::lock_guard menu_lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.pause_options_duplicate_creates;
      return;
    }
    // Claim this state instance before entering guest code. Nested RunScript
    // traffic and duplicate create observations cannot install a second row;
    // the matching stock destroy re-arms the next instance.
    pause_options_instance_open_ = true;
    script_call = guest_script_call_;
    script_context = guest_script_context_;
  }

  const auto retail_result = context;
  bool installed = false;
  {
    std::lock_guard lock(settings_menu_mutex_);
    ++settings_menu_snapshot_.pause_options_create_calls;
    ++settings_menu_snapshot_.row_install_calls;
  }
  if (script_call) {
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      installed = script_call(script_context, kAppendPauseOptionsEntryScript,
                              frame);
    } catch (...) {
      installed = false;
    }
  }
  context = retail_result;
  {
    std::lock_guard lock(settings_menu_mutex_);
    if (installed)
      ++settings_menu_snapshot_.row_install_successes;
    else
      ++settings_menu_snapshot_.row_install_failures;
  }
  REXLOG_INFO("thp8-settings-menu: pause-options row install success={}",
              installed);
}

TitleStateHooks::CurrentRunRestoreOutcome
TitleStateHooks::RestoreCurrentRunPreviews(
    const thps::SettingsMenuView &current, PPCContext &context,
    std::uint8_t *base) noexcept {
  CurrentRunRestoreOutcome outcome;
  outcome.rumble.required = current.rumble_baseline && current.rumble_preview &&
                            current.rumble_baseline != current.rumble_preview;
  outcome.output_gain.required =
      current.output_gain_baseline && current.output_gain_preview &&
      current.output_gain_baseline != current.output_gain_preview;
  outcome.subtitles.required =
      current.subtitles_baseline && current.subtitles_preview &&
      current.subtitles_baseline != current.subtitles_preview;
  outcome.trick_string.required =
      current.trick_string_baseline && current.trick_string_preview &&
      current.trick_string_baseline != current.trick_string_preview;
  outcome.brightness.required =
      current.brightness_baseline && current.brightness_preview &&
      (current.brightness_baseline != current.brightness_preview ||
       current.brightness_restore_required);

  if (outcome.rumble.required) {
    bool attempted = false;
    if (settings_menu_.rumble_restore_target && guest_rumble_call_) {
      try {
        outcome.rumble.target = settings_menu_.rumble_restore_target(
            settings_menu_.context, current.session_id,
            current.view_revision);
      } catch (...) {
        outcome.rumble.target.reset();
      }
      if (outcome.rumble.target) {
        attempted = true;
        const auto retail_result = context;
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          const auto observed =
              guest_rumble_call_(guest_rumble_context_,
                                 *outcome.rumble.target, frame);
          outcome.rumble.physical_confirmed =
              observed && *observed == *outcome.rumble.target;
        } catch (...) {
          outcome.rumble.physical_confirmed = false;
        }
        context = retail_result;
      }
    }
    std::lock_guard lock(settings_menu_mutex_);
    if (attempted)
      ++settings_menu_snapshot_.rumble_writes;
    if (outcome.rumble.physical_confirmed)
      ++settings_menu_snapshot_.rumble_verified_writes;
    else
      ++settings_menu_snapshot_.rumble_failures;
  }

  if (outcome.output_gain.required) {
    bool attempted = false;
    if (settings_menu_.output_gain_restore_target && host_output_gain_call_) {
      try {
        outcome.output_gain.target = settings_menu_.output_gain_restore_target(
            settings_menu_.context, current.session_id,
            current.view_revision);
      } catch (...) {
        outcome.output_gain.target.reset();
      }
      if (outcome.output_gain.target &&
          std::isfinite(*outcome.output_gain.target) &&
          *outcome.output_gain.target >= 0.0 &&
          *outcome.output_gain.target <= 1.0) {
        attempted = true;
        const auto retail_result = context;
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          const auto observed = host_output_gain_call_(
              host_output_gain_context_,
              static_cast<float>(*outcome.output_gain.target), frame);
          outcome.output_gain.physical_confirmed =
              observed && *observed ==
                  static_cast<float>(*outcome.output_gain.target);
        } catch (...) {
          outcome.output_gain.physical_confirmed = false;
        }
        context = retail_result;
      }
    }
    std::lock_guard lock(settings_menu_mutex_);
    if (attempted)
      ++settings_menu_snapshot_.output_gain_writes;
    if (outcome.output_gain.physical_confirmed)
      ++settings_menu_snapshot_.output_gain_verified_writes;
    else
      ++settings_menu_snapshot_.output_gain_failures;
  }
  if (outcome.subtitles.required) {
    bool attempted = false;
    if (settings_menu_.subtitles_restore_target && guest_subtitles_call_) {
      try {
        outcome.subtitles.target = settings_menu_.subtitles_restore_target(
            settings_menu_.context, current.session_id,
            current.view_revision);
      } catch (...) {
        outcome.subtitles.target.reset();
      }
      if (outcome.subtitles.target) {
        attempted = true;
        const auto retail_result = context;
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          const auto observed = guest_subtitles_call_(
              guest_subtitles_context_,
              {SubtitlesCallKind::RollbackExactBaseline,
               *outcome.subtitles.target, *outcome.subtitles.target},
              frame);
          outcome.subtitles.physical_confirmed =
              observed && *observed == *outcome.subtitles.target;
        } catch (...) {
          outcome.subtitles.physical_confirmed = false;
        }
        context = retail_result;
      }
    }
    std::lock_guard lock(settings_menu_mutex_);
    if (attempted)
      ++settings_menu_snapshot_.subtitles_writes;
    if (outcome.subtitles.physical_confirmed)
      ++settings_menu_snapshot_.subtitles_verified_writes;
    else
      ++settings_menu_snapshot_.subtitles_failures;
  }
  if (outcome.trick_string.required) {
    bool attempted = false;
    if (settings_menu_.trick_string_restore_target &&
        guest_trick_string_call_) {
      try {
        outcome.trick_string.target =
            settings_menu_.trick_string_restore_target(
                settings_menu_.context, current.session_id,
                current.view_revision);
      } catch (...) {
        outcome.trick_string.target.reset();
      }
      if (outcome.trick_string.target) {
        attempted = true;
        const auto retail_result = context;
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          const auto observed = guest_trick_string_call_(
              guest_trick_string_context_,
              {TrickStringCallKind::RollbackExactBaseline,
               *outcome.trick_string.target, *outcome.trick_string.target},
              frame);
          outcome.trick_string.physical_confirmed =
              observed && *observed == *outcome.trick_string.target;
        } catch (...) {
          outcome.trick_string.physical_confirmed = false;
        }
        context = retail_result;
      }
    }
    std::lock_guard lock(settings_menu_mutex_);
    if (attempted)
      ++settings_menu_snapshot_.trick_string_writes;
    if (outcome.trick_string.physical_confirmed)
      ++settings_menu_snapshot_.trick_string_verified_writes;
    else
      ++settings_menu_snapshot_.trick_string_failures;
  }
  if (outcome.brightness.required) {
    bool attempted = false;
    if (settings_menu_.brightness_restore_target && guest_brightness_call_) {
      try {
        outcome.brightness.target = settings_menu_.brightness_restore_target(
            settings_menu_.context, current.session_id,
            current.view_revision);
      } catch (...) {
        outcome.brightness.target.reset();
      }
      if (outcome.brightness.target) {
        attempted = true;
        const auto retail_result = context;
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          const auto observed = guest_brightness_call_(
              guest_brightness_context_,
              {BrightnessCallKind::RollbackExactBaseline,
               *outcome.brightness.target, *outcome.brightness.target},
              frame);
          outcome.brightness.physical_confirmed =
              observed.verified() &&
              *observed.observed == *outcome.brightness.target;
          outcome.brightness.mutation_restore_required =
              observed.status ==
              BrightnessCallStatus::MutationRestoreRequired;
          outcome.brightness.mutation_observed = observed.observed;
        } catch (...) {
          outcome.brightness.physical_confirmed = false;
        }
        context = retail_result;
      }
    }
    std::lock_guard lock(settings_menu_mutex_);
    if (attempted)
      ++settings_menu_snapshot_.brightness_writes;
    if (outcome.brightness.physical_confirmed)
      ++settings_menu_snapshot_.brightness_verified_writes;
    else
      ++settings_menu_snapshot_.brightness_failures;
  }
  return outcome;
}

thps::SettingsMenuView TitleStateHooks::ReconcileCurrentRunRestores(
    thps::SettingsMenuView current,
    CurrentRunRestoreOutcome &outcome) noexcept {
  if (outcome.brightness.mutation_restore_required &&
      settings_menu_.mark_brightness_restore_required) {
    try {
      const auto result = settings_menu_.mark_brightness_restore_required(
          settings_menu_.context, current.session_id, current.view_revision,
          outcome.brightness.mutation_observed);
      if (result.accepted && result.view) {
        current = *result.view;
        std::lock_guard lock(settings_menu_mutex_);
        settings_menu_snapshot_.view = current;
      }
    } catch (...) {
    }
  }
  const auto reconcile = [&](auto callback, auto &status,
                             std::uint64_t SettingsMenuBridgeSnapshot::*failures) {
    if (!status.physical_confirmed || !status.target)
      return;
    if (callback) {
      try {
        const auto result = callback(settings_menu_.context,
                                     current.session_id,
                                     current.view_revision, *status.target);
        if (result.accepted && result.view) {
          current = *result.view;
          status.reconciled = true;
          std::lock_guard lock(settings_menu_mutex_);
          settings_menu_snapshot_.view = current;
          return;
        }
      } catch (...) {
      }
    }
    std::lock_guard lock(settings_menu_mutex_);
    ++(settings_menu_snapshot_.*failures);
  };
  reconcile(settings_menu_.record_rumble, outcome.rumble,
            &SettingsMenuBridgeSnapshot::rumble_reconciliation_failures);
  reconcile(settings_menu_.record_output_gain, outcome.output_gain,
            &SettingsMenuBridgeSnapshot::output_gain_reconciliation_failures);
  reconcile(settings_menu_.record_subtitles, outcome.subtitles,
            &SettingsMenuBridgeSnapshot::subtitles_reconciliation_failures);
  reconcile(settings_menu_.record_trick_string, outcome.trick_string,
            &SettingsMenuBridgeSnapshot::trick_string_reconciliation_failures);
  reconcile(settings_menu_.record_brightness, outcome.brightness,
            &SettingsMenuBridgeSnapshot::brightness_reconciliation_failures);
  return current;
}

void TitleStateHooks::PresentCurrentRunRestoreFailures(
    const CurrentRunRestoreOutcome &outcome, PPCContext &context,
    std::uint8_t *base) noexcept {
  const auto present = [&](std::uint32_t script, bool failed,
                           std::uint64_t SettingsMenuBridgeSnapshot::*presentations,
                           std::uint64_t SettingsMenuBridgeSnapshot::*failures) {
    if (!failed)
      return;
    bool presented = false;
    const auto retail_result = context;
    if (guest_script_call_) {
      try {
        const guest::GuestExecutionFrame frame{
            &context, reinterpret_cast<std::uintptr_t>(base), true};
        presented = guest_script_call_(guest_script_context_, script, frame);
      } catch (...) {
        presented = false;
      }
    }
    context = retail_result;
    std::lock_guard lock(settings_menu_mutex_);
    ++(settings_menu_snapshot_.*presentations);
    if (!presented)
      ++(settings_menu_snapshot_.*failures);
  };
  present(kControlsMenuRumbleUnavailableScript, outcome.rumble.failed(),
          &SettingsMenuBridgeSnapshot::rumble_presentations,
          &SettingsMenuBridgeSnapshot::rumble_failures);
  present(kAudioMenuOutputGainUnavailableScript, outcome.output_gain.failed(),
          &SettingsMenuBridgeSnapshot::output_gain_presentations,
          &SettingsMenuBridgeSnapshot::output_gain_failures);
  present(kDisplayMenuSubtitlesUnavailableScript, outcome.subtitles.failed(),
          &SettingsMenuBridgeSnapshot::subtitles_presentations,
          &SettingsMenuBridgeSnapshot::subtitles_failures);
  present(kDisplayMenuTrickStringUnavailableScript,
          outcome.trick_string.failed(),
          &SettingsMenuBridgeSnapshot::trick_string_presentations,
          &SettingsMenuBridgeSnapshot::trick_string_failures);
  present(kDisplayMenuBrightnessUnavailableScript, outcome.brightness.failed(),
          &SettingsMenuBridgeSnapshot::brightness_presentations,
          &SettingsMenuBridgeSnapshot::brightness_failures);
}

bool TitleStateHooks::PresentOpenProfilesAvailability(
    bool available, PPCContext &context, std::uint8_t *base) noexcept {
  const auto retail_result = context;
  bool presented = false;
  if (guest_script_call_) {
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      presented = guest_script_call_(
          guest_script_context_,
          available ? kSettingsMenuProfilesAvailableScript
                    : kSettingsMenuProfilesUnavailableScript,
          frame);
    } catch (...) {
      presented = false;
    }
  }
  context = retail_result;
  std::lock_guard lock(settings_menu_mutex_);
  ++settings_menu_snapshot_.open_profiles_presentations;
  if (!presented)
    ++settings_menu_snapshot_.open_profiles_presentation_failures;
  return presented;
}

void TitleStateHooks::ObservePauseOptionsDestroy(
    std::uintptr_t entry_owner, std::uintptr_t return_owner,
    PPCContext &context, std::uint8_t *base) noexcept {
  if (entry_owner == 0 || return_owner != entry_owner || !base ||
      !IsLatchedBoundaryOwner(entry_owner))
    return;
  if (const auto tracked = input::ResolveTrackedUiTreeDestroy(
          kPauseOptionsDestroyScript)) {
    std::lock_guard lock(core_mutex_);
    if (core_ && shutdown_state_.load(std::memory_order_acquire) ==
                     ShutdownState::Running) {
      const auto current = core_->spine.Current();
      const auto& ui_tree = current->domains[static_cast<std::size_t>(
          state::StateDomain::UiTree)];
      if (ui_tree.identity &&
          ui_tree.identity->value == tracked->state_qbkey) {
        (void)core_->spine.Reduce(
            state::IdentityObservation{state::StateDomain::UiTree,
                                       std::nullopt},
            state::WriterToken::FromOpaqueIdentity(entry_owner));
      }
    }
  }
  {
    std::lock_guard lock(core_mutex_);
    if (!pause_options_instance_open_)
      return;
    pause_options_instance_open_ = false;
  }
  {
    std::lock_guard lock(settings_menu_mutex_);
    ++settings_menu_snapshot_.pause_options_destroy_calls;
  }
  std::optional<thps::SettingsMenuView> current;
  {
    std::lock_guard lock(settings_menu_mutex_);
    current = settings_menu_snapshot_.view;
  }
  auto restore = current
      ? RestoreCurrentRunPreviews(*current, context, base)
      : CurrentRunRestoreOutcome{};
  if (current)
    *current = ReconcileCurrentRunRestores(*current, restore);
  if (restore.rumble.failed() || restore.output_gain.failed() ||
      restore.subtitles.failed() || restore.trick_string.failed() ||
      restore.brightness.failed()) {
    REXLOG_WARN(
        "thp8-settings-menu: parent teardown retained preview recovery "
        "rumble_failed={} output_gain_failed={} subtitles_failed={} "
        "trick_string_failed={} brightness_failed={}",
        restore.rumble.failed(), restore.output_gain.failed(),
        restore.subtitles.failed(), restore.trick_string.failed(),
        restore.brightness.failed());
  }
  bool canceled = false;
  try {
    if (settings_menu_.cancel_all_previews)
      canceled = settings_menu_.cancel_all_previews(
          settings_menu_.context, restore.rumble.handled(),
          restore.output_gain.handled(), restore.subtitles.handled(),
          restore.trick_string.handled(), restore.brightness.handled(), false);
    else if (settings_menu_.cancel_previews)
      canceled = settings_menu_.cancel_previews(
          settings_menu_.context, restore.rumble.handled(),
          restore.output_gain.handled(), false);
    else if (settings_menu_.cancel_rumble)
      canceled = settings_menu_.cancel_rumble(
          settings_menu_.context, restore.rumble.handled(), false);
    else if (settings_menu_.cancel)
      canceled = settings_menu_.cancel(settings_menu_.context);
  } catch (...) {
    canceled = false;
  }
  std::lock_guard lock(settings_menu_mutex_);
  ++settings_menu_snapshot_.cancel_calls;
  if (canceled) {
    settings_menu_snapshot_.view.reset();
    settings_menu_snapshot_.profiles_page_active = false;
    suppress_next_settings_back_ = false;
  }
}

void TitleStateHooks::ObserveSettingsMenuScriptForTesting(
    std::uint32_t script, std::uintptr_t entry_owner,
    std::uintptr_t return_owner, PPCContext &context, std::uint8_t *base,
    bool recursive, bool semantic_input,
    std::optional<UiTreeDestroyAdmissionToken> destroy_token) noexcept {
  constexpr std::uint32_t kCycleWindowSizeScript = 0x6008670Eu;
  constexpr std::uint32_t kCycleMonitorScript = 0x75687C48u;
  constexpr std::uint32_t kCycleFullscreenScript = 0x512BDB2Au;
  constexpr std::uint32_t kCycleOutputFitScript = 0xA036290Cu;
  constexpr std::uint32_t kSettingsBackScript = 0x70492CA4u;
  constexpr std::uint32_t kCreateDirtyDialogScript = 0xDA00181Cu;
  constexpr std::uint32_t kApplyScript = 0x20095D99u;
  constexpr std::uint32_t kDiscardScript = 0xD6958A37u;
  constexpr std::uint32_t kContinueScript = 0x99621A2Fu;
  constexpr std::uint32_t kExitSettingsScript = 0xBE3D0F35u;
  const bool display_action = script == kDisplayMenuCreateScript ||
      script == kCycleWindowSizeScript || script == kCycleMonitorScript ||
      script == kCycleFullscreenScript || script == kCycleOutputFitScript;
  const bool graphics_create = script == kGraphicsMenuCreateScript;
  const bool controls_create = script == kControlsMenuCreateScript;
  const bool audio_create = script == kAudioMenuCreateScript;
  const bool profiles_create = script == kProfilesMenuCreateScript;
  const bool rumble_toggle = script == kControlsMenuToggleRumbleScript;
  const bool output_gain_action =
      script == kAudioMenuDecrementOutputGainScript ||
      script == kAudioMenuIncrementOutputGainScript;
  const bool subtitles_toggle =
      script == kDisplayMenuToggleSubtitlesScript;
  const bool trick_string_toggle =
      script == kDisplayMenuToggleTrickStringScript;
  const bool brightness_action =
      script == kDisplayMenuDecrementBrightnessScript ||
      script == kDisplayMenuIncrementBrightnessScript;
  const bool admitted_brightness_action = semantic_input && brightness_action;
  const bool open_profiles_action = script == kSettingsMenuOpenProfilesScript;
  const bool tracked_state_create = IsAuthoredSettingsStateCreateScript(script);
  const bool tracked_state_destroy =
      IsAuthoredSettingsStateDestroyScript(script);
  const bool host_action = script == kSettingsMenuCreateScript ||
      display_action || graphics_create || audio_create || controls_create ||
      profiles_create ||
      rumble_toggle || (semantic_input && output_gain_action) ||
      subtitles_toggle || trick_string_toggle || admitted_brightness_action ||
      open_profiles_action ||
      script == kSettingsMenuTogglePerformanceScript ||
      script == kSettingsBackScript ||
      script == kApplyScript || script == kDiscardScript ||
      script == kContinueScript || script == kRestartNowScript ||
      script == kRestartLaterScript || script == kRestartReviewScript ||
      script == kRestartReviewBackScript ||
      script == kApplyRecoveryContinueScript;
  if (!host_action && !tracked_state_create && !tracked_state_destroy &&
      script != kCreateDirtyDialogScript &&
      script != kExitSettingsScript) {
    return;
  }
  if (recursive) {
    std::lock_guard lock(settings_menu_mutex_);
    ++settings_menu_snapshot_.recursive_rejections;
    return;
  }
  if (entry_owner == 0 || return_owner != entry_owner || !base ||
      !IsLatchedBoundaryOwner(entry_owner) ||
      shutdown_state_.load(std::memory_order_acquire) !=
          ShutdownState::Running) {
    std::lock_guard lock(settings_menu_mutex_);
    ++settings_menu_snapshot_.owner_rejections;
    return;
  }
  if (tracked_state_create)
    PublishTrackedUiTreeCreate(script, entry_owner);
  else if (tracked_state_destroy && destroy_token)
    PublishTrackedUiTreeDestroy(script, entry_owner, *destroy_token);
  // Helper scripts, authored destroys and the tracked About create are
  // observed by the hot-path filter solely for recursion or lifecycle state.
  // They never originate a second host transition.
  if (!host_action)
    return;

  if (open_profiles_action) {
    std::optional<thps::SettingsMenuView> current;
    {
      std::lock_guard lock(settings_menu_mutex_);
      current = settings_menu_snapshot_.view;
      if (!current) {
        ++settings_menu_snapshot_.open_profiles_rejections;
        return;
      }
    }
    bool available = false;
    try {
      available = settings_menu_.open_profiles_available &&
          settings_menu_.open_profiles_available(settings_menu_.context);
    } catch (...) {
      available = false;
    }
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.open_profiles_calls;
    }
    if (!available) {
      {
        std::lock_guard lock(settings_menu_mutex_);
        ++settings_menu_snapshot_.open_profiles_rejections;
      }
      (void)PresentOpenProfilesAvailability(false, context, base);
      return;
    }

    auto restore = RestoreCurrentRunPreviews(*current, context, base);
    *current = ReconcileCurrentRunRestores(*current, restore);
    // Live previews have now either returned to their exact session baseline
    // or remain visibly dirty.  Neither outcome authorizes Open Profiles to
    // discard an unrelated persistent draft.  Reuse the ordinary dirty-choice
    // transaction and require the player to choose Apply or Discard before
    // trying the handoff again.
    if (current->dirty) {
      thps::SettingsMenuActionResult prompt;
      try {
        if (settings_menu_.request_back) {
          prompt = settings_menu_.request_back(
              settings_menu_.context, current->session_id,
              current->view_revision);
        }
      } catch (...) {
        prompt = {};
      }
      if (prompt.accepted &&
          prompt.status == thps::SettingsMenuActionStatus::Prompt &&
          prompt.view) {
        {
          std::lock_guard lock(settings_menu_mutex_);
          ++settings_menu_snapshot_.prompt_calls;
          ++settings_menu_snapshot_.open_profiles_rejections;
          settings_menu_snapshot_.view = prompt.view;
        }
        const auto retail_result = context;
        bool routed = false;
        if (guest_script_call_) {
          try {
            const guest::GuestExecutionFrame frame{
                &context, reinterpret_cast<std::uintptr_t>(base), true};
            routed = guest_script_call_(guest_script_context_,
                                        kCreateDirtyDialogScript, frame);
          } catch (...) {
            routed = false;
          }
        }
        context = retail_result;
        if (routed) {
          std::lock_guard lock(settings_menu_mutex_);
          ++settings_menu_snapshot_.guest_route_calls;
          return;
        }
        {
          std::lock_guard lock(settings_menu_mutex_);
          ++settings_menu_snapshot_.guest_route_failures;
        }
        try {
          if (settings_menu_.resolve_back) {
            auto recovery = settings_menu_.resolve_back(
                settings_menu_.context, prompt.view->session_id,
                prompt.view->view_revision,
                thps::settings_transaction::DirtyNavigationChoice::
                    ContinueEditing);
            if (recovery.accepted && recovery.view &&
                recovery.status == thps::SettingsMenuActionStatus::Stay) {
              std::lock_guard lock(settings_menu_mutex_);
              ++settings_menu_snapshot_.route_recoveries;
              settings_menu_snapshot_.view = std::move(recovery.view);
              return;
            }
          }
        } catch (...) {
        }
        std::lock_guard lock(settings_menu_mutex_);
        ++settings_menu_snapshot_.route_recovery_failures;
        return;
      }
      {
        std::lock_guard lock(settings_menu_mutex_);
        ++settings_menu_snapshot_.open_profiles_rejections;
      }
      PresentCurrentRunRestoreFailures(restore, context, base);
      (void)PresentOpenProfilesAvailability(false, context, base);
      return;
    }
    bool canceled = false;
    try {
      if (settings_menu_.cancel_all_previews) {
        canceled = settings_menu_.cancel_all_previews(
            settings_menu_.context, restore.rumble.handled(),
            restore.output_gain.handled(), restore.subtitles.handled(),
            restore.trick_string.handled(), restore.brightness.handled(),
            false);
      } else if (settings_menu_.cancel_previews) {
        canceled = settings_menu_.cancel_previews(
            settings_menu_.context, restore.rumble.handled(),
            restore.output_gain.handled(), false);
      } else if (settings_menu_.cancel_rumble) {
        canceled = settings_menu_.cancel_rumble(
            settings_menu_.context, restore.rumble.handled(), false);
      } else if (settings_menu_.cancel) {
        canceled = settings_menu_.cancel(settings_menu_.context);
      }
    } catch (...) {
      canceled = false;
    }
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.cancel_calls;
      if (canceled) {
        settings_menu_snapshot_.view.reset();
        settings_menu_snapshot_.profiles_page_active = false;
        suppress_next_settings_back_ = false;
      }
    }
    if (!canceled) {
      {
        std::lock_guard lock(settings_menu_mutex_);
        ++settings_menu_snapshot_.open_profiles_rejections;
      }
      PresentCurrentRunRestoreFailures(restore, context, base);
      (void)PresentOpenProfilesAvailability(false, context, base);
      return;
    }

    bool accepted = false;
    try {
      accepted = settings_menu_.open_profiles &&
          settings_menu_.open_profiles(settings_menu_.context);
    } catch (...) {
      accepted = false;
    }
    if (accepted) {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.open_profiles_accepts;
      return;
    }

    std::optional<thps::SettingsMenuView> recovery;
    try {
      if (settings_menu_.begin)
        recovery = settings_menu_.begin(settings_menu_.context);
    } catch (...) {
      recovery.reset();
    }
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.open_profiles_rejections;
      settings_menu_snapshot_.view = recovery;
      settings_menu_snapshot_.profiles_page_active = recovery.has_value();
    }
    (void)PresentOpenProfilesAvailability(false, context, base);
    return;
  }

  std::optional<thps::SettingsMenuView> next_view;
  std::optional<std::uint32_t> guest_route;
  bool rumble_unavailable = false;
  bool output_gain_unavailable = false;
  bool subtitles_unavailable = false;
  bool trick_string_unavailable = false;
  bool brightness_unavailable = false;
  if (script == kSettingsMenuCreateScript ||
      script == kDisplayMenuCreateScript || graphics_create || audio_create ||
      controls_create || profiles_create) {
    if (!settings_menu_.begin)
      return;
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.begin_calls;
    }
    try {
      next_view = settings_menu_.begin(settings_menu_.context);
    } catch (...) {
      return;
    }
    if (controls_create && next_view && guest_rumble_call_) {
      const auto retail_result = context;
      std::optional<bool> observed;
      try {
        const guest::GuestExecutionFrame frame{
            &context, reinterpret_cast<std::uintptr_t>(base), true};
        observed = guest_rumble_call_(guest_rumble_context_, std::nullopt,
                                      frame);
      } catch (...) {
        observed.reset();
      }
      context = retail_result;
      {
        std::lock_guard lock(settings_menu_mutex_);
        ++settings_menu_snapshot_.rumble_reads;
        if (!observed)
          ++settings_menu_snapshot_.rumble_failures;
      }
      rumble_unavailable = !observed;
      if (observed && settings_menu_.attach_rumble) {
        try {
          auto attached = settings_menu_.attach_rumble(
              settings_menu_.context, next_view->session_id,
              next_view->view_revision, *observed);
          if (attached.accepted && attached.view)
            next_view = std::move(attached.view);
        } catch (...) {
          observed.reset();
        }
      }
    }
    if (audio_create && next_view && host_output_gain_call_) {
      const auto retail_result = context;
      std::optional<float> observed;
      try {
        const guest::GuestExecutionFrame frame{
            &context, reinterpret_cast<std::uintptr_t>(base), true};
        observed = host_output_gain_call_(host_output_gain_context_,
                                          std::nullopt, frame);
      } catch (...) {
        observed.reset();
      }
      context = retail_result;
      if (observed && (!std::isfinite(*observed) || *observed < 0.0f ||
                       *observed > 1.0f))
        observed.reset();
      {
        std::lock_guard lock(settings_menu_mutex_);
        ++settings_menu_snapshot_.output_gain_reads;
        if (!observed)
          ++settings_menu_snapshot_.output_gain_failures;
      }
      output_gain_unavailable = !observed;
      if (observed && settings_menu_.attach_output_gain) {
        try {
          auto attached = settings_menu_.attach_output_gain(
              settings_menu_.context, next_view->session_id,
              next_view->view_revision, *observed);
          if (attached.accepted && attached.view)
            next_view = std::move(attached.view);
        } catch (...) {
          output_gain_unavailable = true;
        }
      }
    }
    if (script == kDisplayMenuCreateScript && next_view &&
        guest_trick_string_call_) {
      const auto retail_result = context;
      std::optional<bool> observed;
      try {
        const guest::GuestExecutionFrame frame{
            &context, reinterpret_cast<std::uintptr_t>(base), true};
        observed = guest_trick_string_call_(
            guest_trick_string_context_,
            {TrickStringCallKind::Read, std::nullopt, std::nullopt}, frame);
      } catch (...) {
        observed.reset();
      }
      context = retail_result;
      {
        std::lock_guard lock(settings_menu_mutex_);
        ++settings_menu_snapshot_.trick_string_reads;
        if (!observed)
          ++settings_menu_snapshot_.trick_string_failures;
      }
      trick_string_unavailable = !observed;
      if (observed && settings_menu_.attach_trick_string) {
        try {
          auto attached = settings_menu_.attach_trick_string(
              settings_menu_.context, next_view->session_id,
              next_view->view_revision, *observed);
          if (attached.accepted && attached.view) {
            next_view = std::move(attached.view);
          } else {
            trick_string_unavailable = true;
          }
        } catch (...) {
          trick_string_unavailable = true;
        }
      }
    }
    if (script == kDisplayMenuCreateScript && next_view &&
        guest_subtitles_call_) {
      const auto retail_result = context;
      std::optional<bool> observed;
      try {
        const guest::GuestExecutionFrame frame{
            &context, reinterpret_cast<std::uintptr_t>(base), true};
        observed = guest_subtitles_call_(
            guest_subtitles_context_, {SubtitlesCallKind::Read, std::nullopt},
            frame);
      } catch (...) {
        observed.reset();
      }
      context = retail_result;
      {
        std::lock_guard lock(settings_menu_mutex_);
        ++settings_menu_snapshot_.subtitles_reads;
        if (!observed)
          ++settings_menu_snapshot_.subtitles_failures;
      }
      subtitles_unavailable = !observed;
      if (observed && settings_menu_.attach_subtitles) {
        try {
          auto attached = settings_menu_.attach_subtitles(
              settings_menu_.context, next_view->session_id,
              next_view->view_revision, *observed);
          if (attached.accepted && attached.view)
            next_view = std::move(attached.view);
        } catch (...) {
          subtitles_unavailable = true;
        }
      }
    }
    if (script == kDisplayMenuCreateScript && next_view &&
        guest_brightness_call_) {
      const auto retail_result = context;
      GuestBrightnessResult call_result;
      try {
        const guest::GuestExecutionFrame frame{
            &context, reinterpret_cast<std::uintptr_t>(base), true};
        call_result = guest_brightness_call_(
            guest_brightness_context_,
            {BrightnessCallKind::Read, std::nullopt, std::nullopt}, frame);
      } catch (...) {
        call_result = {};
      }
      context = retail_result;
      auto observed = call_result.verified() ? call_result.observed
                                            : std::optional<int>{};
      if (observed && (*observed < 0 || *observed > 10))
        observed.reset();
      {
        std::lock_guard lock(settings_menu_mutex_);
        ++settings_menu_snapshot_.brightness_reads;
        if (!observed)
          ++settings_menu_snapshot_.brightness_failures;
      }
      brightness_unavailable = !observed;
      if (observed && settings_menu_.attach_brightness) {
        try {
          auto attached = settings_menu_.attach_brightness(
              settings_menu_.context, next_view->session_id,
              next_view->view_revision, *observed);
          if (attached.accepted && attached.view)
            next_view = std::move(attached.view);
          else
            brightness_unavailable = true;
        } catch (...) {
          brightness_unavailable = true;
        }
      }
    }
  } else if (script == kSettingsMenuTogglePerformanceScript ||
             script == kCycleWindowSizeScript ||
             script == kCycleMonitorScript ||
             script == kCycleFullscreenScript ||
             script == kCycleOutputFitScript || rumble_toggle ||
             output_gain_action || subtitles_toggle || trick_string_toggle ||
             admitted_brightness_action) {
    thps::SettingsMenuView current;
    {
      std::lock_guard lock(settings_menu_mutex_);
      if (script == kSettingsMenuTogglePerformanceScript)
        ++settings_menu_snapshot_.toggle_calls;
      else if (!rumble_toggle && !output_gain_action && !subtitles_toggle &&
               !trick_string_toggle && !brightness_action)
        ++settings_menu_snapshot_.display_cycle_calls;
      if (!settings_menu_snapshot_.view)
        return;
      current = *settings_menu_snapshot_.view;
    }
    try {
      thps::SettingsMenuActionResult result;
      if (admitted_brightness_action) {
        if (!current.brightness_preview ||
            !settings_menu_.record_brightness || !guest_brightness_call_)
          return;
        const int value = *current.brightness_preview;
        if (value < 0 || value > 10)
          return;
        const int desired = script == kDisplayMenuDecrementBrightnessScript
            ? (value > 0 ? value - 1 : 0)
            : (value < 10 ? value + 1 : 10);
        GuestBrightnessResult call_result;
        const auto retail_result = context;
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          call_result = guest_brightness_call_(
              guest_brightness_context_,
              {BrightnessCallKind::UserWrite, desired, std::nullopt}, frame);
        } catch (...) {
          call_result = {};
        }
        context = retail_result;
        const auto observed = call_result.observed;
        {
          std::lock_guard lock(settings_menu_mutex_);
          ++settings_menu_snapshot_.brightness_writes;
          if (call_result.verified() && *observed == desired)
            ++settings_menu_snapshot_.brightness_verified_writes;
          else
            ++settings_menu_snapshot_.brightness_failures;
        }
        if (!call_result.verified() || *observed != desired) {
          brightness_unavailable = true;
          if (call_result.status ==
                  BrightnessCallStatus::MutationRestoreRequired &&
              settings_menu_.mark_brightness_restore_required) {
            result = settings_menu_.mark_brightness_restore_required(
                settings_menu_.context, current.session_id,
                current.view_revision, observed);
            if (result.accepted && result.view)
              current = *result.view;
          }
        } else {
          result = settings_menu_.record_brightness(
              settings_menu_.context, current.session_id,
              current.view_revision, *observed);
        }
      } else if (trick_string_toggle) {
        if (!current.trick_string_preview ||
            !settings_menu_.record_trick_string || !guest_trick_string_call_)
          return;
        const bool desired = !*current.trick_string_preview;
        std::optional<bool> observed;
        const auto retail_result = context;
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          observed = guest_trick_string_call_(
              guest_trick_string_context_,
              {TrickStringCallKind::UserWrite, desired, std::nullopt}, frame);
        } catch (...) {
          observed.reset();
        }
        context = retail_result;
        {
          std::lock_guard lock(settings_menu_mutex_);
          ++settings_menu_snapshot_.trick_string_writes;
          if (observed && *observed == desired)
            ++settings_menu_snapshot_.trick_string_verified_writes;
          else
            ++settings_menu_snapshot_.trick_string_failures;
        }
        if (!observed || *observed != desired) {
          trick_string_unavailable = true;
        } else {
          result = settings_menu_.record_trick_string(
              settings_menu_.context, current.session_id,
              current.view_revision, *observed);
        }
      } else if (subtitles_toggle) {
        if (!current.subtitles_preview ||
            !settings_menu_.record_subtitles || !guest_subtitles_call_)
          return;
        const bool desired = !*current.subtitles_preview;
        std::optional<bool> observed;
        const auto retail_result = context;
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          observed = guest_subtitles_call_(
              guest_subtitles_context_,
              {SubtitlesCallKind::UserWrite, desired}, frame);
        } catch (...) {
          observed.reset();
        }
        context = retail_result;
        {
          std::lock_guard lock(settings_menu_mutex_);
          ++settings_menu_snapshot_.subtitles_writes;
          if (observed && *observed == desired)
            ++settings_menu_snapshot_.subtitles_verified_writes;
          else
            ++settings_menu_snapshot_.subtitles_failures;
        }
        if (!observed || *observed != desired) {
          subtitles_unavailable = true;
        } else {
          result = settings_menu_.record_subtitles(
              settings_menu_.context, current.session_id,
              current.view_revision, *observed);
        }
      } else if (output_gain_action) {
        if (!current.output_gain_preview || !settings_menu_.record_output_gain ||
            !host_output_gain_call_)
          return;
        const double value = *current.output_gain_preview;
        if (!std::isfinite(value) || value < 0.0 || value > 1.0)
          return;
        const float desired = script == kAudioMenuDecrementOutputGainScript
            ? (value > 0.5 ? 0.5f : 0.0f)
            : (value < 0.5 ? 0.5f : 1.0f);
        std::optional<float> observed;
        const auto retail_result = context;
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          observed = host_output_gain_call_(host_output_gain_context_, desired,
                                            frame);
        } catch (...) { observed.reset(); }
        context = retail_result;
        {
          std::lock_guard lock(settings_menu_mutex_);
          ++settings_menu_snapshot_.output_gain_writes;
          if (observed && *observed == desired)
            ++settings_menu_snapshot_.output_gain_verified_writes;
          else
            ++settings_menu_snapshot_.output_gain_failures;
        }
        if (!observed || *observed != desired) {
          output_gain_unavailable = true;
        } else {
          result = settings_menu_.record_output_gain(
              settings_menu_.context, current.session_id,
              current.view_revision, *observed);
        }
      } else if (rumble_toggle) {
        if (!current.rumble_preview || !settings_menu_.record_rumble ||
            !guest_rumble_call_)
          return;
        const bool desired = !*current.rumble_preview;
        std::optional<bool> observed;
        const auto retail_result = context;
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          observed = guest_rumble_call_(guest_rumble_context_, desired, frame);
        } catch (...) {
          observed.reset();
        }
        context = retail_result;
        {
          std::lock_guard lock(settings_menu_mutex_);
          ++settings_menu_snapshot_.rumble_writes;
          if (observed && *observed == desired)
            ++settings_menu_snapshot_.rumble_verified_writes;
          else
            ++settings_menu_snapshot_.rumble_failures;
        }
        if (!observed || *observed != desired) {
          rumble_unavailable = true;
        } else {
          result = settings_menu_.record_rumble(
              settings_menu_.context, current.session_id,
              current.view_revision, *observed);
        }
      } else if (script == kSettingsMenuTogglePerformanceScript) {
        if (!settings_menu_.toggle)
          return;
        result = settings_menu_.toggle(settings_menu_.context,
            current.session_id, current.view_revision);
      } else if (script == kCycleWindowSizeScript) {
        if (!settings_menu_.cycle_window_size)
          return;
        result = settings_menu_.cycle_window_size(settings_menu_.context,
            current.session_id, current.view_revision);
      } else if (script == kCycleMonitorScript) {
        if (!settings_menu_.cycle_monitor)
          return;
        result = settings_menu_.cycle_monitor(settings_menu_.context,
            current.session_id, current.view_revision);
      } else if (script == kCycleFullscreenScript) {
        if (!settings_menu_.cycle_fullscreen)
          return;
        result = settings_menu_.cycle_fullscreen(settings_menu_.context,
            current.session_id, current.view_revision);
      } else if (script == kCycleOutputFitScript) {
        if (!settings_menu_.cycle_output_fit)
          return;
        result = settings_menu_.cycle_output_fit(settings_menu_.context,
            current.session_id, current.view_revision);
      } else {
        return;
      }
      if ((rumble_toggle && rumble_unavailable) ||
          (output_gain_action && output_gain_unavailable) ||
          (subtitles_toggle && subtitles_unavailable) ||
          (trick_string_toggle && trick_string_unavailable) ||
          (brightness_action && brightness_unavailable)) {
        next_view = current;
      } else {
        if (!result.accepted || !result.view)
          return;
        next_view = std::move(result.view);
      }
      std::lock_guard lock(settings_menu_mutex_);
      if (script == kSettingsMenuTogglePerformanceScript)
        ++settings_menu_snapshot_.toggle_accepts;
      else if (!rumble_toggle && !output_gain_action && !subtitles_toggle &&
               !trick_string_toggle && !brightness_action)
        ++settings_menu_snapshot_.display_cycle_accepts;
    } catch (...) {
      return;
    }
  } else {
    thps::SettingsMenuView current;
    {
      std::lock_guard lock(settings_menu_mutex_);
      if (!settings_menu_snapshot_.view)
        return;
      if (script == kSettingsBackScript && suppress_next_settings_back_) {
        suppress_next_settings_back_ = false;
        ++settings_menu_snapshot_.propagated_back_suppressions;
        return;
      }
      current = *settings_menu_snapshot_.view;
      if (script == kSettingsBackScript)
        ++settings_menu_snapshot_.back_calls;
      else
        ++settings_menu_snapshot_.resolve_calls;
    }
    thps::SettingsMenuActionResult result;
    try {
      if (script == kSettingsBackScript) {
        if (!settings_menu_.request_back)
          return;
        result = settings_menu_.request_back(
            settings_menu_.context, current.session_id,
            current.view_revision);
      } else if (script == kApplyScript || script == kDiscardScript ||
                 script == kContinueScript) {
        if (!settings_menu_.resolve_back &&
            !settings_menu_.resolve_back_rumble &&
            !settings_menu_.resolve_back_previews &&
            !settings_menu_.resolve_back_all_previews)
          return;
        const auto choice = script == kApplyScript
            ? thps::settings_transaction::DirtyNavigationChoice::Apply
            : script == kDiscardScript
                  ? thps::settings_transaction::DirtyNavigationChoice::Discard
                  : thps::settings_transaction::DirtyNavigationChoice::ContinueEditing;
        auto restore = choice ==
                thps::settings_transaction::DirtyNavigationChoice::Discard
            ? RestoreCurrentRunPreviews(current, context, base)
            : CurrentRunRestoreOutcome{};
        if (choice ==
            thps::settings_transaction::DirtyNavigationChoice::Discard)
          current = ReconcileCurrentRunRestores(current, restore);
        if (settings_menu_.resolve_back_all_previews) {
          result = settings_menu_.resolve_back_all_previews(
              settings_menu_.context, current.session_id,
              current.view_revision, choice, restore.rumble.handled(),
              restore.output_gain.handled(), restore.subtitles.handled(),
              restore.trick_string.handled(), restore.brightness.handled());
        } else if (settings_menu_.resolve_back_previews) {
          result = settings_menu_.resolve_back_previews(
              settings_menu_.context, current.session_id,
              current.view_revision, choice, restore.rumble.handled(),
              restore.output_gain.handled());
        } else if (settings_menu_.resolve_back_rumble) {
          result = settings_menu_.resolve_back_rumble(
              settings_menu_.context, current.session_id,
              current.view_revision, choice, restore.rumble.handled());
        } else {
          result = settings_menu_.resolve_back(
              settings_menu_.context, current.session_id,
              current.view_revision, choice);
        }
        if (!result.accepted && choice ==
                thps::settings_transaction::DirtyNavigationChoice::Discard)
          PresentCurrentRunRestoreFailures(restore, context, base);
      } else if (script == kRestartReviewBackScript) {
        if (!settings_menu_.review_back)
          return;
        result = settings_menu_.review_back(
            settings_menu_.context, current.session_id,
            current.view_revision);
      } else if (script == kApplyRecoveryContinueScript) {
        if (!settings_menu_.resolve_apply_recovery)
          return;
        result = settings_menu_.resolve_apply_recovery(
            settings_menu_.context, current.session_id,
            current.view_revision);
      } else {
        if (!settings_menu_.resolve_restart)
          return;
        const auto choice = script == kRestartNowScript
            ? thps::RestartChoice::Now
            : script == kRestartLaterScript
                  ? thps::RestartChoice::Later
                  : thps::RestartChoice::Review;
        result = settings_menu_.resolve_restart(
            settings_menu_.context, current.session_id,
            current.view_revision, choice);
      }
    } catch (...) {
      return;
    }
    if (!result.accepted)
      return;
    const bool successful_apply =
        script == kApplyScript &&
        (result.status == thps::SettingsMenuActionStatus::Navigate ||
         (result.status == thps::SettingsMenuActionStatus::Prompt &&
          !result.apply_recovery && result.view &&
          result.view->phase ==
              thps::SettingsMenuPhase::AwaitingRestartChoice));
    if (successful_apply && current.rumble_baseline &&
        current.rumble_preview &&
        current.rumble_baseline != current.rumble_preview) {
      std::lock_guard lock(settings_menu_mutex_);
      ++committed_rumble_generation_;
      if (committed_rumble_generation_ == 0)
        ++committed_rumble_generation_;
      committed_rumble_intent_ = current.rumble_preview;
      serialized_rumble_generation_.reset();
    }
    next_view = std::move(result.view);
    {
      std::lock_guard lock(settings_menu_mutex_);
      if (script == kContinueScript &&
          result.status == thps::SettingsMenuActionStatus::Stay)
        suppress_next_settings_back_ = true;
      if (result.status == thps::SettingsMenuActionStatus::Prompt) {
        ++settings_menu_snapshot_.prompt_calls;
        if (result.apply_recovery) {
          switch (*result.apply_recovery) {
          case thps::ApplyRecoveryKind::RevisionConflict:
            guest_route = kRevisionConflictDialogScript;
            break;
          case thps::ApplyRecoveryKind::SaveFailed:
            guest_route = kSaveFailedDialogScript;
            break;
          case thps::ApplyRecoveryKind::DurabilityUncertain:
            guest_route = kDurabilityUncertainDialogScript;
            break;
          }
        } else {
          guest_route = next_view &&
                              next_view->phase ==
                                  thps::SettingsMenuPhase::AwaitingRestartChoice
                          ? kRestartRequiredDialogScript
                          : kCreateDirtyDialogScript;
        }
      } else if (result.status == thps::SettingsMenuActionStatus::Navigate) {
        ++settings_menu_snapshot_.navigate_calls;
        guest_route = kExitSettingsScript;
      } else if (result.status == thps::SettingsMenuActionStatus::Stay) {
        ++settings_menu_snapshot_.stay_calls;
        if (script == kRestartReviewScript && next_view &&
            next_view->phase == thps::SettingsMenuPhase::ReviewingRestart) {
          constexpr std::uint32_t kReviewRequestedOnCurrentOn = 0x6E719653u;
          constexpr std::uint32_t kReviewRequestedOnCurrentOff = 0x9E043FBDu;
          constexpr std::uint32_t kReviewRequestedOnCurrentUnknown = 0x369F65B2u;
          constexpr std::uint32_t kReviewRequestedOffCurrentOn = 0x4F89868Cu;
          constexpr std::uint32_t kReviewRequestedOffCurrentOff = 0x884908E8u;
          constexpr std::uint32_t kReviewRequestedOffCurrentUnknown = 0x5A6BED2Eu;
          if (next_view->performance_enabled) {
            guest_route = !next_view->effective_performance_enabled
                              ? kReviewRequestedOnCurrentUnknown
                              : *next_view->effective_performance_enabled
                                    ? kReviewRequestedOnCurrentOn
                                    : kReviewRequestedOnCurrentOff;
          } else {
            guest_route = !next_view->effective_performance_enabled
                              ? kReviewRequestedOffCurrentUnknown
                              : *next_view->effective_performance_enabled
                                    ? kReviewRequestedOffCurrentOn
                                    : kReviewRequestedOffCurrentOff;
          }
        }
      } else if (result.status ==
                 thps::SettingsMenuActionStatus::RestartUnavailable) {
        // NOW's retail helper closes the dialog before the host can discover
        // that relaunch is unavailable. Recreate the truthful decision so the
        // saved session never leaves the player looking at a dead menu.
        guest_route = kRestartUnavailableDialogScript;
      }
      settings_menu_snapshot_.view = next_view;
    }
    if (!guest_route)
      return;
    const auto retail_result = context;
    bool routed = false;
    if (guest_script_call_) {
      try {
        const guest::GuestExecutionFrame frame{
            &context, reinterpret_cast<std::uintptr_t>(base), true};
        routed = guest_script_call_(guest_script_context_, *guest_route, frame);
      } catch (...) {
        routed = false;
      }
    }
    context = retail_result;
    if (routed) {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.guest_route_calls;
      return;
    }
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.guest_route_failures;
    }

    // The host transition cannot leave the visible retail menu stranded when
    // its authored navigation helper faults. Undo a failed prompt by choosing
    // Continue Editing through the same session. A failed exit follows a
    // terminal session action, so begin one fresh view from the authority
    // exposed by the callback rather than inventing a second transaction.
    std::optional<thps::SettingsMenuView> recovery_view;
    bool recovered = false;
    try {
      if (*guest_route == kCreateDirtyDialogScript && next_view &&
          settings_menu_.resolve_back) {
        auto recovery = settings_menu_.resolve_back(
            settings_menu_.context, next_view->session_id,
            next_view->view_revision,
            thps::settings_transaction::DirtyNavigationChoice::ContinueEditing);
        recovered = recovery.accepted &&
            recovery.status == thps::SettingsMenuActionStatus::Stay &&
            recovery.view.has_value();
        recovery_view = std::move(recovery.view);
      } else if ((*guest_route == kRevisionConflictDialogScript ||
                  *guest_route == kSaveFailedDialogScript ||
                  *guest_route == kDurabilityUncertainDialogScript) &&
                 next_view && settings_menu_.resolve_apply_recovery) {
        auto recovery = settings_menu_.resolve_apply_recovery(
            settings_menu_.context, next_view->session_id,
            next_view->view_revision);
        recovered = recovery.accepted &&
            recovery.status == thps::SettingsMenuActionStatus::Stay &&
            recovery.view &&
            recovery.view->phase == thps::SettingsMenuPhase::Editing;
        recovery_view = std::move(recovery.view);
      } else if (script == kRestartReviewScript && next_view &&
                 settings_menu_.review_back) {
        auto recovery = settings_menu_.review_back(
            settings_menu_.context, next_view->session_id,
            next_view->view_revision);
        recovered = recovery.accepted && recovery.view &&
            recovery.view->phase ==
                thps::SettingsMenuPhase::AwaitingRestartChoice;
        recovery_view = std::move(recovery.view);
      } else if ((*guest_route == kRestartRequiredDialogScript ||
                  *guest_route == kRestartUnavailableDialogScript) &&
                 next_view &&
                 settings_menu_.resolve_restart) {
        auto later = settings_menu_.resolve_restart(
            settings_menu_.context, next_view->session_id,
            next_view->view_revision, thps::RestartChoice::Later);
        bool exited = false;
        if (later.accepted &&
            later.status == thps::SettingsMenuActionStatus::Navigate &&
            guest_script_call_) {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          exited = guest_script_call_(guest_script_context_,
                                      kExitSettingsScript, frame);
          context = retail_result;
        }
        recovered = later.accepted && exited;
        recovery_view.reset();
      } else if (*guest_route == kExitSettingsScript && settings_menu_.begin) {
        recovery_view = settings_menu_.begin(settings_menu_.context);
        recovered = recovery_view.has_value();
      }
    } catch (...) {
      recovered = false;
      recovery_view.reset();
    }
    {
      std::lock_guard lock(settings_menu_mutex_);
      if (recovered) {
        ++settings_menu_snapshot_.route_recoveries;
        settings_menu_snapshot_.view = std::move(recovery_view);
      } else {
        ++settings_menu_snapshot_.route_recovery_failures;
      }
    }
    return;
  }

  if (!next_view)
    return;
  {
    std::lock_guard lock(settings_menu_mutex_);
    if (script == kSettingsMenuCreateScript)
      suppress_next_settings_back_ = false;
    if (IsAuthoredSettingsStateCreateScript(script))
      settings_menu_snapshot_.profiles_page_active = profiles_create;
    settings_menu_snapshot_.view = *next_view;
  }
  if (next_view->phase != thps::SettingsMenuPhase::Editing)
    return;
  if (!guest_script_call_)
    return;

  const auto retail_result = context;
  bool presented = false;
  if (profiles_create) {
    bool available = false;
    try {
      available = settings_menu_.open_profiles_available &&
          settings_menu_.open_profiles_available(settings_menu_.context);
    } catch (...) {
      available = false;
    }
    presented = PresentOpenProfilesAvailability(available, context, base);
  } else if (graphics_create ||
             script == kSettingsMenuTogglePerformanceScript) {
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      presented = guest_script_call_(guest_script_context_,
          next_view->performance_enabled ? kSettingsMenuPerformanceOnScript
                                         : kSettingsMenuPerformanceOffScript,
          frame);
    } catch (...) {
      presented = false;
    }
    context = retail_result;
    if (presented) {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.presentation_calls;
    }
  } else if (audio_create || output_gain_action) {
    std::uint32_t route = 0x8486AB13u;
    if (!output_gain_unavailable && next_view->output_gain_preview) {
      const double value = *next_view->output_gain_preview;
      if (value == 1.0)
        route = 0x01144F26u;
      else if (value == 0.5)
        route = 0xAB52E575u;
      else if (value == 0.0)
        route = 0xF3B2D890u;
      else if (std::isfinite(value) && value >= 0.0 && value <= 1.0)
        route = 0x8B919EF3u;
    }
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      presented = guest_script_call_(guest_script_context_, route, frame);
    } catch (...) { presented = false; }
    context = retail_result;
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.output_gain_presentations;
      if (!presented)
        ++settings_menu_snapshot_.output_gain_failures;
    }
  } else if (controls_create || rumble_toggle) {
    const std::uint32_t route = rumble_unavailable || !next_view->rumble_preview
        ? 0x4F21EC44u
        : *next_view->rumble_preview ? 0xC8A79F41u : 0x6D1B98FCu;
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      presented = guest_script_call_(guest_script_context_, route, frame);
    } catch (...) {
      presented = false;
    }
    context = retail_result;
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.rumble_presentations;
      if (!presented)
        ++settings_menu_snapshot_.rumble_failures;
    }
  } else if (trick_string_toggle) {
    const std::uint32_t route =
        trick_string_unavailable || !next_view->trick_string_preview
            ? kDisplayMenuTrickStringUnavailableScript
            : *next_view->trick_string_preview
                  ? kDisplayMenuTrickStringOnScript
                  : kDisplayMenuTrickStringOffScript;
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      presented = guest_script_call_(guest_script_context_, route, frame);
    } catch (...) {
      presented = false;
    }
    context = retail_result;
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.trick_string_presentations;
      if (!presented)
        ++settings_menu_snapshot_.trick_string_failures;
    }
  } else if (brightness_action) {
    const std::uint32_t route =
        brightness_unavailable || !next_view->brightness_preview ||
                *next_view->brightness_preview < 0 ||
                *next_view->brightness_preview > 10
            ? kDisplayMenuBrightnessUnavailableScript
            : kDisplayMenuBrightnessPresentationScripts[
                  static_cast<std::size_t>(*next_view->brightness_preview)];
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      presented = guest_script_call_(guest_script_context_, route, frame);
    } catch (...) {
      presented = false;
    }
    context = retail_result;
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.brightness_presentations;
      if (!presented)
        ++settings_menu_snapshot_.brightness_failures;
    }
  } else if (subtitles_toggle) {
    const std::uint32_t route =
        subtitles_unavailable || !next_view->subtitles_preview
            ? kDisplayMenuSubtitlesUnavailableScript
            : *next_view->subtitles_preview
                  ? kDisplayMenuSubtitlesOnScript
                  : kDisplayMenuSubtitlesOffScript;
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      presented = guest_script_call_(guest_script_context_, route, frame);
    } catch (...) {
      presented = false;
    }
    context = retail_result;
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.subtitles_presentations;
      if (!presented)
        ++settings_menu_snapshot_.subtitles_failures;
    }
  } else if (display_action) {
    constexpr std::array<std::uint32_t, 6> kWindowScripts{
        0x6688FE58u, 0xFA661DE6u, 0xC2B573FAu,
        0x44CD1DC9u, 0x1FDD2A30u, 0x86861043u};
    constexpr std::array<std::string_view, 5> kWindowValues{
        "720p", "1080p", "1440p", "4k", "1280x800"};
    constexpr std::array<std::uint32_t, 4> kMonitorScripts{
        0x2855DE42u, 0xB15C8FF8u, 0xC65BBF6Eu, 0x583F2ACDu};
    std::optional<std::uint32_t> window_script = kWindowScripts[0];
    if (next_view->window_size) {
      window_script.reset();
      for (std::size_t i = 0; i < kWindowValues.size(); ++i) {
        if (*next_view->window_size == kWindowValues[i]) {
          window_script = kWindowScripts[i + 1];
          break;
        }
      }
    }
    std::vector<thps::DisplayOption> displays;
    try {
      if (settings_menu_.display_catalog)
        displays = settings_menu_.display_catalog(settings_menu_.context);
    } catch (...) {
      displays.clear();
    }
    const auto monitor_presentation = [&](std::optional<int> selected,
                                          std::uint32_t sparse,
                                          std::uint32_t unavailable,
                                          const auto &scripts) {
      if (!selected)
        return sparse;
      const bool available = std::any_of(
          displays.begin(), displays.end(), [selected](const auto &display) {
            return display.index == *selected;
          });
      if (!available || *selected < 0 ||
          *selected >= static_cast<int>(scripts.size()))
        return unavailable;
      return scripts[static_cast<std::size_t>(*selected)];
    };
    const std::uint32_t monitor_script = monitor_presentation(
        next_view->monitor, 0xCEFEF3D0u, 0x4D2729EAu,
        kMonitorScripts);
    const std::uint32_t mode_script = !next_view->fullscreen
        ? 0xA7D52EA8u
        : *next_view->fullscreen ? 0xFF093D2Au : 0xFF5CD26Eu;
    std::optional<std::uint32_t> output_fit_script;
    if (next_view->output_fit == "preserve_aspect")
      output_fit_script = 0x10CD4077u;
    else if (next_view->output_fit == "stretch")
      output_fit_script = 0x29733CC5u;

    std::optional<std::uint32_t> effective_window_script = 0x75D338D9u;
    std::uint32_t effective_monitor_script = 0x95052F50u;
    std::uint32_t effective_mode_script = 0xD059F87Du;
    if (next_view->display_startup_effective_known) {
      constexpr std::array<std::uint32_t, 5> kEffectiveWindowScripts{
          0x04A785EBu, 0xBCFACEDFu, 0x3A82A0ECu,
          0x468BFB6Du, 0x0F0818C2u};
      effective_window_script = 0x3BAB9FC1u;
      if (next_view->effective_window_size) {
        effective_window_script = 0xEE5484D6u;
        for (std::size_t i = 0; i < kWindowValues.size(); ++i) {
          if (*next_view->effective_window_size == kWindowValues[i]) {
            effective_window_script = kEffectiveWindowScripts[i];
            break;
          }
        }
      }
      constexpr std::array<std::uint32_t, 4> kEffectiveMonitorScripts{
          0x7A0932A2u, 0xE3006318u, 0x9407538Eu, 0x0A63C62Du};
      effective_monitor_script = monitor_presentation(
          next_view->effective_monitor, 0xDB7D8848u, 0x10044873u,
          kEffectiveMonitorScripts);
      effective_mode_script = !next_view->effective_fullscreen
          ? 0x9E215F65u
          : *next_view->effective_fullscreen ? 0xEA8A46B2u : 0x1AB09812u;
    }
    const std::uint32_t effective_output_fit_script =
        !next_view->effective_output_fit
            ? 0xCEDBFFFBu
            : *next_view->effective_output_fit == "preserve_aspect"
                  ? 0x16332DCCu
                  : *next_view->effective_output_fit == "stretch"
                        ? 0x6209A73Fu
                        : 0xCEDBFFFBu;
    // Startup requests continue to drive restart semantics. The size witness
    // alone is replaced by an actual presenter observation when the runtime
    // supplies this capability; never substitute a requested preset for it.
    std::optional<display::ObservedOutput> observed_output;
    if (settings_menu_.present_observed_output) {
      try {
        if (settings_menu_.read_observed_output)
          observed_output = settings_menu_.read_observed_output(
              settings_menu_.context);
      } catch (...) {
        observed_output.reset();
      }
      if (observed_output && !display::IsValidObservedOutput(*observed_output))
        observed_output.reset();
      std::lock_guard lock(settings_menu_mutex_);
      settings_menu_snapshot_.observed_output = observed_output;
    }
    // Keep the authored row order exact: four requested controls followed by
    // their four non-actionable witnesses. OUTPUT CHECK is refreshed on these
    // menu actions, not advertised as a continuously live value.
    const std::array<std::optional<std::uint32_t>, 8> routes{
        window_script, monitor_script, mode_script, output_fit_script,
        effective_window_script, effective_monitor_script,
        effective_mode_script, effective_output_fit_script};
    bool all_presented = true;
    for (std::size_t row = 0; row < routes.size(); ++row) {
      const auto route = routes[row];
      bool row_presented = false;
      if (row == 4 && settings_menu_.present_observed_output) {
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          row_presented = settings_menu_.present_observed_output(
              settings_menu_.context, display::FormatObservedOutput(observed_output),
              frame);
        } catch (...) {
          row_presented = false;
        }
      } else if (route) {
        try {
          const guest::GuestExecutionFrame frame{
              &context, reinterpret_cast<std::uintptr_t>(base), true};
          row_presented = guest_script_call_(guest_script_context_, *route,
                                             frame);
        } catch (...) {
          row_presented = false;
        }
      }
      context = retail_result;
      {
        std::lock_guard lock(settings_menu_mutex_);
        ++settings_menu_snapshot_.display_presentation_calls;
        if (row_presented)
          ++settings_menu_snapshot_.display_presentation_successes;
        else
          ++settings_menu_snapshot_.display_presentation_failures;
      }
      all_presented = all_presented && row_presented;
    }
    presented = all_presented;
    const std::uint32_t trick_string_route =
        trick_string_unavailable || !next_view->trick_string_preview
            ? kDisplayMenuTrickStringUnavailableScript
            : *next_view->trick_string_preview
                  ? kDisplayMenuTrickStringOnScript
                  : kDisplayMenuTrickStringOffScript;
    bool trick_string_presented = false;
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      trick_string_presented = guest_script_call_(
          guest_script_context_, trick_string_route, frame);
    } catch (...) {
      trick_string_presented = false;
    }
    context = retail_result;
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.trick_string_presentations;
      if (!trick_string_presented)
        ++settings_menu_snapshot_.trick_string_failures;
    }
    presented = presented && trick_string_presented;
    const std::uint32_t subtitles_route =
        subtitles_unavailable || !next_view->subtitles_preview
            ? kDisplayMenuSubtitlesUnavailableScript
            : *next_view->subtitles_preview
                  ? kDisplayMenuSubtitlesOnScript
                  : kDisplayMenuSubtitlesOffScript;
    bool subtitles_presented = false;
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      subtitles_presented = guest_script_call_(guest_script_context_,
                                               subtitles_route, frame);
    } catch (...) {
      subtitles_presented = false;
    }
    context = retail_result;
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.subtitles_presentations;
      if (!subtitles_presented)
        ++settings_menu_snapshot_.subtitles_failures;
    }
    presented = presented && subtitles_presented;
    const std::uint32_t brightness_route =
        brightness_unavailable || !next_view->brightness_preview ||
                *next_view->brightness_preview < 0 ||
                *next_view->brightness_preview > 10
            ? kDisplayMenuBrightnessUnavailableScript
            : kDisplayMenuBrightnessPresentationScripts[
                  static_cast<std::size_t>(*next_view->brightness_preview)];
    bool brightness_presented = false;
    try {
      const guest::GuestExecutionFrame frame{
          &context, reinterpret_cast<std::uintptr_t>(base), true};
      brightness_presented = guest_script_call_(guest_script_context_,
                                                brightness_route, frame);
    } catch (...) {
      brightness_presented = false;
    }
    context = retail_result;
    {
      std::lock_guard lock(settings_menu_mutex_);
      ++settings_menu_snapshot_.brightness_presentations;
      if (!brightness_presented)
        ++settings_menu_snapshot_.brightness_failures;
    }
    presented = presented && brightness_presented;
  }
  REXLOG_INFO(
      "thp8-settings-menu: script={:08X} session={} revision={} "
      "performance={} dirty={} presented={}",
      script, next_view->session_id, next_view->view_revision,
      next_view->performance_enabled, next_view->dirty, presented);
}

void TitleStateHooks::ObserveSettingsMenuEventForTesting(
    std::uint32_t event, std::uint32_t target,
    std::uintptr_t entry_owner, std::uintptr_t return_owner,
    PPCContext &context, std::uint8_t *base) noexcept {
  std::optional<std::uint64_t> ui_tree_identity;
  if (const auto snapshot = CurrentSnapshot()) {
    const auto& ui_tree = snapshot->domains[static_cast<std::size_t>(
        state::StateDomain::UiTree)];
    if (ui_tree.identity)
      ui_tree_identity = ui_tree.identity->value;
  }
  std::optional<thps8::input::SurfaceState> surface_state;
  {
    std::lock_guard lock(settings_menu_mutex_);
    if (settings_menu_snapshot_.view) {
      const auto& view = *settings_menu_snapshot_.view;
      thps8::input::SurfaceState state;
      switch (view.phase) {
      case thps::SettingsMenuPhase::Editing:
        state.phase = thps8::input::SurfacePhase::Editing;
        break;
      case thps::SettingsMenuPhase::AwaitingBackChoice:
        state.phase = thps8::input::SurfacePhase::AwaitingBackChoice;
        break;
      case thps::SettingsMenuPhase::AwaitingApplyRecovery:
        state.phase = thps8::input::SurfacePhase::AwaitingApplyRecovery;
        break;
      case thps::SettingsMenuPhase::AwaitingRestartChoice:
        state.phase = thps8::input::SurfacePhase::AwaitingRestartChoice;
        break;
      case thps::SettingsMenuPhase::ReviewingRestart:
        state.phase = thps8::input::SurfacePhase::ReviewingRestart;
        break;
      }
      if (view.apply_recovery) {
        switch (*view.apply_recovery) {
        case thps::ApplyRecoveryKind::RevisionConflict:
          state.recovery = thps8::input::RecoveryKind::RevisionConflict;
          break;
        case thps::ApplyRecoveryKind::SaveFailed:
          state.recovery = thps8::input::RecoveryKind::SaveFailed;
          break;
        case thps::ApplyRecoveryKind::DurabilityUncertain:
          state.recovery = thps8::input::RecoveryKind::DurabilityUncertain;
          break;
        }
      }
      surface_state = state;
      surface_state->profiles_active =
          settings_menu_snapshot_.profiles_page_active;
      surface_state->ui_tree_identity = ui_tree_identity;
    }
  }
  if (!surface_state)
    return;
  const auto record = thps8::input::ResolveSettingsInput(
      event, target, *surface_state);
  if (!record)
    return;
  ObserveSettingsMenuScriptForTesting(
                                      record->command_qbkey, entry_owner,
                                      return_owner, context, base, false, true);
}

SettingsMenuBridgeSnapshot
TitleStateHooks::SettingsMenuSnapshotForTesting() const noexcept {
  std::lock_guard lock(settings_menu_mutex_);
  return settings_menu_snapshot_;
}

std::optional<bool>
TitleStateHooks::CommittedRumbleIntentForTesting() const noexcept {
  std::lock_guard lock(settings_menu_mutex_);
  return committed_rumble_intent_;
}

std::optional<std::uint64_t>
TitleStateHooks::ReassertCommittedRumbleBeforeSerializer(
    PPCContext &context, std::uint8_t *base) noexcept {
  std::optional<bool> intent;
  std::uint64_t generation = 0;
  {
    std::lock_guard lock(settings_menu_mutex_);
    intent = committed_rumble_intent_;
    generation = committed_rumble_generation_;
  }
  if (!intent || !guest_rumble_call_ || !base ||
      shutdown_state_.load(std::memory_order_acquire) !=
          ShutdownState::Running) {
    return std::nullopt;
  }

  const auto retail_context = context;
  std::optional<bool> observed;
  auto status = RumbleSaveReassertStatus::Unavailable;
  try {
    const guest::GuestExecutionFrame frame{
        &context, reinterpret_cast<std::uintptr_t>(base), true};
    observed = guest_rumble_call_(guest_rumble_context_, intent, frame);
    status = !observed
        ? RumbleSaveReassertStatus::Unavailable
        : *observed == *intent ? RumbleSaveReassertStatus::Verified
                               : RumbleSaveReassertStatus::Mismatch;
  } catch (...) {
    status = RumbleSaveReassertStatus::Fault;
  }
  context = retail_context;
  std::lock_guard lock(settings_menu_mutex_);
  ++settings_menu_snapshot_.rumble_save_reassert_attempts;
  settings_menu_snapshot_.rumble_save_reassert_status = status;
  if (status == RumbleSaveReassertStatus::Verified)
    ++settings_menu_snapshot_.rumble_save_reassert_verified;
  else
    ++settings_menu_snapshot_.rumble_save_reassert_failures;
  return status == RumbleSaveReassertStatus::Verified
      ? std::optional<std::uint64_t>{generation}
      : std::nullopt;
}

void TitleStateHooks::MarkCommittedRumbleSerializedAfterSerializer(
    std::optional<std::uint64_t> reasserted_generation) noexcept {
  if (!reasserted_generation)
    return;
  std::lock_guard lock(settings_menu_mutex_);
  if (committed_rumble_intent_ &&
      committed_rumble_generation_ == *reasserted_generation) {
    serialized_rumble_generation_ = *reasserted_generation;
  }
}

std::optional<std::uint64_t>
TitleStateHooks::CaptureCommittedRumbleGenerationBeforeAuthoritativeLoad()
    const noexcept {
  std::lock_guard lock(settings_menu_mutex_);
  return committed_rumble_intent_ && serialized_rumble_generation_ &&
          *serialized_rumble_generation_ == committed_rumble_generation_
      ? std::optional<std::uint64_t>{committed_rumble_generation_}
      : std::nullopt;
}

void TitleStateHooks::ClearCommittedRumbleAfterAuthoritativeLoad(
    std::optional<std::uint64_t> captured_generation) noexcept {
  if (!captured_generation)
    return;
  std::lock_guard lock(settings_menu_mutex_);
  if (committed_rumble_intent_ &&
      committed_rumble_generation_ == *captured_generation &&
      serialized_rumble_generation_ == captured_generation) {
    committed_rumble_intent_.reset();
    serialized_rumble_generation_.reset();
  }
}

void TitleStateHooks::CancelSettingsMenu() noexcept {
  if (!settings_menu_.cancel && !settings_menu_.cancel_rumble &&
      !settings_menu_.cancel_previews && !settings_menu_.cancel_all_previews)
    return;
  bool canceled = false;
  try {
    canceled = settings_menu_.cancel_all_previews
        ? settings_menu_.cancel_all_previews(settings_menu_.context, false,
                                             false, false, false, false, true)
        : settings_menu_.cancel_previews
        ? settings_menu_.cancel_previews(settings_menu_.context, false, false,
                                         true)
        : settings_menu_.cancel_rumble
              ? settings_menu_.cancel_rumble(settings_menu_.context, false,
                                              true)
              : settings_menu_.cancel(settings_menu_.context);
  } catch (...) {
    canceled = false;
  }
  std::lock_guard lock(settings_menu_mutex_);
  ++settings_menu_snapshot_.cancel_calls;
  if (canceled) {
    settings_menu_snapshot_.view.reset();
    settings_menu_snapshot_.profiles_page_active = false;
    suppress_next_settings_back_ = false;
  }
}

std::optional<bool> TitleStateHooks::SamplePredicate(
    PPCContext &context, std::uint8_t *base,
    std::optional<trace::FrontendUnavailableReason> *unavailable) {
  if (predicate_call_) {
    return predicate_call_(predicate_context_, predicate_, context, base);
  }
  if (predicate_)
    return CallInFrontend(predicate_, context, base);

  const auto read = +[](void *opaque, std::uint32_t address, void *destination,
                        std::size_t byte_count) {
    auto *guest_base = static_cast<std::uint8_t *>(opaque);
    std::memcpy(destination, guest_base + address, byte_count);
    return true;
  };
  const auto observed = state::ReadFrontendState(read, base);
  if (observed.state == state::FrontendReadState::Unavailable) {
    *unavailable = TraceUnavailableReason(observed.reason);
    return std::nullopt;
  }
  return observed.state == state::FrontendReadState::Frontend;
}

std::optional<bool> TitleStateHooks::SamplePause(
    std::uint8_t *base,
    std::optional<trace::PauseUnavailableReason> *unavailable) {
  const auto read = +[](void *opaque, std::uint32_t address, void *destination,
                        std::size_t byte_count) {
    auto *guest_base = static_cast<std::uint8_t *>(opaque);
    std::memcpy(destination, guest_base + address, byte_count);
    return true;
  };
  const auto observed =
      pause_read_ ? state::ReadPauseState(pause_read_, pause_read_context_)
                  : state::ReadPauseState(read, base);
  if (observed.state == state::PauseReadState::Unavailable) {
    *unavailable = TraceUnavailableReason(observed.reason);
    return std::nullopt;
  }
  return observed.state == state::PauseReadState::Paused;
}

state::FrontendReadResult
TitleStateHooks::SampleFrontendMap(std::uint8_t *base) const {
  const auto direct_read = +[](void *opaque, std::uint32_t address,
                               void *destination, std::size_t byte_count) {
    auto *guest_base = static_cast<std::uint8_t *>(opaque);
    std::memcpy(destination, guest_base + address, byte_count);
    return true;
  };
  return frontend_read_
             ? state::ReadFrontendState(frontend_read_, frontend_read_context_)
             : state::ReadFrontendState(direct_read, base);
}

void TitleStateHooks::ProjectFrontendMap(
    const std::optional<trace::BoundaryTicket> &trace_boundary,
    const state::FrontendReadResult &sample,
    state::WriterToken writer) noexcept {
  if (!core_)
    return;

  std::optional<bool> next_asserted;
  trace::PhaseProjectionReason reason;
  if (sample.state == state::FrontendReadState::Frontend) {
    reason = core_->frontend_claim_active
                 ? trace::PhaseProjectionReason::StableFrontendHeld
                 : trace::PhaseProjectionReason::FrontendAsserted;
    next_asserted = true;
  } else if (sample.state == state::FrontendReadState::NotFrontend) {
    reason = trace::PhaseProjectionReason::StableNotFrontendWithdrawn;
    if (core_->frontend_claim_active)
      next_asserted = false;
  } else {
    reason = core_->frontend_claim_active
                 ? trace::PhaseProjectionReason::FrontendUnavailableInvalidated
                 : trace::PhaseProjectionReason::FrontendUnavailableInactive;
    if (core_->frontend_claim_active)
      next_asserted = false;
  }
  trace::PhaseClaimObservation claim_trace;
  claim_trace.source = state::SourceId::FrontendMap;
  claim_trace.reason = reason;
  claim_trace.asserted = core_->frontend_claim_active;
  claim_trace.resolution = core_->phase_projector.resolution();
  claim_trace.source_sequence = core_->frontend_source_sequence;
  claim_trace.generation_before = core_->spine.Current()->snapshot_generation;

  const bool edge = next_asserted.has_value() &&
                    core_->frontend_claim_active != *next_asserted;
  if (next_asserted && edge) {
    state::PhaseClaim claim;
    claim.source = state::SourceId::FrontendMap;
    claim.sequence = core_->frontend_source_sequence + 1;
    claim.phase = *next_asserted
                      ? std::optional{state::TitlePhase::Frontend}
                      : std::nullopt;
    if (!*next_asserted &&
        reason == trace::PhaseProjectionReason::FrontendUnavailableInvalidated) {
      claim.history_reset = state::HistoryResetReason::SourceInvalidated;
    }

    auto candidate_projector = core_->phase_projector;
    const auto projected = candidate_projector.Submit(claim);
    claim_trace.source_sequence = claim.sequence;
    claim_trace.claim_submitted = true;
    claim_trace.claim_accepted = projected.accepted;
    claim_trace.claim_state_changed = projected.state_changed;
    claim_trace.claim_diagnostic = projected.diagnostic;
    claim_trace.resolution = projected.resolution;
    claim_trace.reset_requested = claim.history_reset.has_value();
    claim_trace.reset_reason = claim.history_reset;

    auto observations = projected.observations;
    if (core_->fail_next_frontend_reduction_for_testing &&
        observations.size != 0) {
      core_->fail_next_frontend_reduction_for_testing = false;
      observations.values[observations.size - 1] =
          state::PhaseObservation{static_cast<state::TitlePhase>(255)};
    }
    const auto reduced =
        projected.accepted
            ? core_->spine.ReduceBatch(observations.span(), writer)
            : state::TitleStateSpine::BatchReduceResult{};
    std::size_t observation_index = 0;
    for (const auto &observation : projected.observations.span()) {
      const bool changed = reduced.accepted &&
                           observation_index < reduced.reductions.size() &&
                           reduced.reductions[observation_index].state_changed;
      if (observation_index == 0 &&
          std::holds_alternative<state::HistoryResetObservation>(observation)) {
        claim_trace.reset_reduce_accepted = reduced.accepted;
        claim_trace.reset_reduce_changed = changed;
      } else {
        claim_trace.phase_reduce_accepted = reduced.accepted;
        claim_trace.phase_reduce_changed = changed;
      }
      ++observation_index;
    }
    if (projected.accepted && reduced.accepted) {
      core_->phase_projector = candidate_projector;
      core_->frontend_source_sequence = claim.sequence;
      core_->frontend_claim_active = *next_asserted;
      claim_trace.transaction_committed = true;
    }
    claim_trace.asserted = core_->frontend_claim_active;
  }
  claim_trace.generation_after = core_->spine.Current()->snapshot_generation;
  if (trace_boundary && core_->trace_recorder)
    core_->trace_recorder->PhaseClaimObserved(*trace_boundary, claim_trace);
}

void TitleStateHooks::OnFrameBoundary(PPCContext &context, std::uint8_t *base) {
  pause::BoundaryOwnerToken owner = 0;
  bool proven_owner = false;
  if (rex::system::XThread::IsInThread()) {
    auto *thread = rex::system::XThread::GetCurrentThread();
    owner = reinterpret_cast<std::uintptr_t>(thread);
    proven_owner = thread && thread->is_guest_thread() && thread->main_thread();
  }
  OnFrameBoundaryWithOwner(context, base, owner, proven_owner);
}

void TitleStateHooks::DrainPauseIngress(
    const std::optional<trace::BoundaryTicket> &trace_boundary,
    pause::BoundaryOwnerToken owner, bool project, std::optional<bool> paused,
    std::optional<trace::PauseUnavailableReason> pause_unavailable,
    state::WriterToken writer) noexcept {
  std::array<pause::PauseTransitionEvidence,
             pause::PauseTransitionIngress::kCapacity>
      pause_transitions{};
  const auto pause_drain = pause_ingress_.Drain(owner, pause_transitions);
  const auto counters = pause_ingress_.Counters();
  if (trace_boundary && core_ && core_->trace_recorder &&
      pause_drain.status == pause::DrainStatus::WrongBoundaryOwner) {
    core_->trace_recorder->PauseIngressWrongOwnerObserved(*trace_boundary,
                                                          counters);
  }
  if (trace_boundary && core_ && core_->trace_recorder &&
      pause_drain.status == pause::DrainStatus::Drained) {
    for (std::size_t index = 0; index < pause_drain.count; ++index) {
      core_->trace_recorder->PauseSetterObserved(*trace_boundary,
                                                 pause_transitions[index]);
    }
  }
  if (trace_boundary && core_ && core_->trace_recorder) {
    core_->trace_recorder->PauseIngressCountersObserved(*trace_boundary,
                                                        counters);
  }

  if (!core_)
    return;
  const auto previous = core_->pause_counters;
  // A foreign/absent owner may make its failed attempt visible, but cannot
  // move the trusted delta baseline. The retained admissions are therefore
  // still evaluated in full when the proven owner returns.
  if (pause_drain.status == pause::DrainStatus::Drained) {
    core_->pause_counters = counters;
  }
  if (!project)
    return; // Shutdown drains preserve accounting only.

  const auto delta = [](std::uint64_t after, std::uint64_t before) {
    return after >= before ? after - before : after;
  };
  const auto dropped_delta = delta(counters.dropped, previous.dropped);
  const auto mismatch_delta = delta(counters.mismatches, previous.mismatches);
  const auto accepted_delta = delta(counters.accepted, previous.accepted);
  const auto drained_delta = delta(counters.drained, previous.drained);

  trace::PauseProjectionReason reason =
      trace::PauseProjectionReason::ReadUnavailable;
  std::optional<bool> next_asserted;
  if (pause_drain.status == pause::DrainStatus::WrongBoundaryOwner) {
    reason = trace::PauseProjectionReason::WrongBoundaryOwner;
    next_asserted = false;
  } else if (pause_unavailable || !paused) {
    reason = trace::PauseProjectionReason::ReadUnavailable;
    next_asserted = false;
  } else if (dropped_delta != 0 || accepted_delta != pause_drain.count ||
             drained_delta != pause_drain.count) {
    reason = trace::PauseProjectionReason::IngressLoss;
    next_asserted = false;
  } else if (mismatch_delta != 0) {
    reason = trace::PauseProjectionReason::ValueDisagreement;
    next_asserted = false;
  } else if (pause_drain.count > 1) {
    reason = trace::PauseProjectionReason::MultipleSetterRecords;
    next_asserted = false;
  } else if (pause_drain.count == 0) {
    if (*paused) {
      // A raw true byte cannot establish a claim, but an already-proven claim
      // remains active until explicit exit or contradictory/unavailable data.
      reason = trace::PauseProjectionReason::StablePausedHeld;
    } else {
      reason = trace::PauseProjectionReason::StableRunningWithdrawn;
      next_asserted = false;
    }
  } else {
    const auto &evidence = pause_transitions[0];
    const auto &observation = evidence.observation;
    if (!observation.guest_owner_thread) {
      reason = trace::PauseProjectionReason::OwnerThreadMismatch;
      next_asserted = false;
    } else if (observation.caller != pause::PauseCallerClass::PauseGame &&
               observation.caller != pause::PauseCallerClass::UnPauseGame) {
      reason = trace::PauseProjectionReason::UnknownOrInternalCaller;
      next_asserted = false;
    } else if (!evidence.usable) {
      reason = trace::PauseProjectionReason::UnusableSetterRecord;
      next_asserted = false;
    } else if (observation.caller == pause::PauseCallerClass::PauseGame) {
      const bool agrees = observation.requested_low_byte == 1 &&
                          observation.global_byte == 1 &&
                          observation.owner_plus_18_byte == 1 && *paused;
      reason = agrees ? trace::PauseProjectionReason::PauseGameAsserted
                      : trace::PauseProjectionReason::ValueDisagreement;
      next_asserted = agrees;
    } else {
      const bool agrees = observation.requested_low_byte == 0 &&
                          observation.global_byte == 0 &&
                          observation.owner_plus_18_byte == 0 && !*paused;
      reason = agrees ? trace::PauseProjectionReason::UnPauseGameWithdrawn
                      : trace::PauseProjectionReason::ValueDisagreement;
      next_asserted = false;
    }
  }

  if (core_->pause_retry_asserted) {
    next_asserted = core_->pause_retry_asserted;
    reason = core_->pause_retry_reason;
  }

  trace::PhaseClaimObservation claim_trace;
  claim_trace.source = state::SourceId::OfflinePauseTransition;
  claim_trace.reason = reason;
  claim_trace.asserted = core_->pause_claim_active;
  claim_trace.resolution = core_->phase_projector.resolution();
  claim_trace.generation_before = core_->spine.Current()->snapshot_generation;
  claim_trace.source_sequence = core_->pause_source_sequence;

  // Stable source observations are evaluations, not new claims. Submit only
  // an actual active-state edge, or retry an edge whose all-or-nothing spine
  // transaction did not commit. This keeps the source sequence semantic: it
  // counts committed source changes rather than frame boundaries.
  const bool pending_retry = core_->pause_retry_asserted.has_value();
  const bool active_edge =
      next_asserted.has_value() && core_->pause_claim_active != *next_asserted;
  if (next_asserted.has_value() && (active_edge || pending_retry)) {
    const bool edge = core_->pause_claim_active != *next_asserted;
    state::PhaseClaim claim;
    claim.source = state::SourceId::OfflinePauseTransition;
    claim.sequence = core_->pause_source_sequence + 1;
    claim.phase = *next_asserted
                      ? std::optional{state::TitlePhase::PauseOrModal}
                      : std::nullopt;
    if (edge) {
      const bool proven_transition =
          reason == trace::PauseProjectionReason::PauseGameAsserted ||
          reason == trace::PauseProjectionReason::UnPauseGameWithdrawn;
      claim.history_reset = proven_transition
                                ? state::HistoryResetReason::PauseTransition
                                : state::HistoryResetReason::SourceInvalidated;
    }
    // Project against a candidate. Source sequence, active state, and the
    // projector itself commit only when every emitted spine reduction accepts.
    // A failed reduction can therefore be retried with the same source edge.
    auto candidate_projector = core_->phase_projector;
    const auto projected = candidate_projector.Submit(claim);
    claim_trace.source_sequence = claim.sequence;
    claim_trace.claim_submitted = true;
    claim_trace.claim_accepted = projected.accepted;
    claim_trace.claim_state_changed = projected.state_changed;
    claim_trace.claim_diagnostic = projected.diagnostic;
    claim_trace.resolution = projected.resolution;
    claim_trace.reset_requested = claim.history_reset.has_value();
    claim_trace.reset_reason = claim.history_reset;

    auto observations = projected.observations;
    if (core_->fail_next_pause_reduction_for_testing &&
        observations.size != 0) {
      core_->fail_next_pause_reduction_for_testing = false;
      // Exercise the real all-or-nothing reducer failure path. Corrupt the
      // final candidate only; a reset preceding it must still roll back.
      observations.values[observations.size - 1] =
          state::PhaseObservation{static_cast<state::TitlePhase>(255)};
    }
    const auto reduced =
        projected.accepted
            ? core_->spine.ReduceBatch(observations.span(), writer)
            : state::TitleStateSpine::BatchReduceResult{};
    const bool reductions_accepted = reduced.accepted;
    std::size_t observation_index = 0;
    for (const auto &projected_observation : projected.observations.span()) {
      const bool accepted = reduced.accepted;
      const bool changed = accepted &&
                           observation_index < reduced.reductions.size() &&
                           reduced.reductions[observation_index].state_changed;
      if (observation_index == 0 &&
          std::holds_alternative<state::HistoryResetObservation>(
              projected_observation)) {
        claim_trace.reset_reduce_accepted = accepted;
        claim_trace.reset_reduce_changed = changed;
      } else {
        claim_trace.phase_reduce_accepted = accepted;
        claim_trace.phase_reduce_changed = changed;
      }
      ++observation_index;
    }
    if (projected.accepted && reductions_accepted) {
      core_->phase_projector = candidate_projector;
      core_->pause_source_sequence = claim.sequence;
      core_->pause_claim_active = *next_asserted;
      core_->pause_retry_asserted.reset();
      claim_trace.transaction_committed = true;
    } else if (projected.accepted) {
      core_->pause_retry_asserted = next_asserted;
      core_->pause_retry_reason = reason;
    }
    claim_trace.asserted = core_->pause_claim_active;
  }
  claim_trace.generation_after = core_->spine.Current()->snapshot_generation;
  if (trace_boundary && core_->trace_recorder) {
    core_->trace_recorder->PhaseClaimObserved(*trace_boundary, claim_trace);
  }
}

void TitleStateHooks::DrainMovieIngress(
    const std::optional<trace::BoundaryTicket> &trace_boundary,
    movie::BoundaryOwnerToken owner) noexcept {
  std::array<movie::MovieTransitionEvidence,
             movie::MovieTransitionIngress::kCapacity>
      observations{};
  const auto drain = movie_ingress_.Drain(owner, observations);
  const auto counters = movie_ingress_.Counters();
  if (!trace_boundary || !core_ || !core_->trace_recorder)
    return;
  if (drain.status == movie::DrainStatus::WrongBoundaryOwner) {
    core_->trace_recorder->MovieIngressWrongOwnerObserved(*trace_boundary,
                                                          counters);
  } else {
    for (std::size_t index = 0; index < drain.count; ++index) {
      core_->trace_recorder->MovieUpdaterObserved(*trace_boundary,
                                                  observations[index]);
    }
  }
  core_->trace_recorder->MovieIngressCountersObserved(*trace_boundary,
                                                      counters);
}

void TitleStateHooks::DrainLoadingScreenIngress(
    const std::optional<trace::BoundaryTicket> &trace_boundary,
    loading_screen::BoundaryOwnerToken owner) noexcept {
  std::array<loading_screen::Evidence,
             loading_screen::TransitionIngress::kCapacity>
      observations{};
  loading_screen::DrainResult drain{};
  loading_screen::Counters counters{};
  loading_screen::PrebindCounters prebind_counters{};
  {
    std::lock_guard lock(loading_screen_ingress_mutex_);
    if (!loading_screen_ingress_)
      return;
    drain = loading_screen_ingress_->Drain(owner, observations);
    counters = loading_screen_ingress_->SnapshotCounters();
    prebind_counters = loading_screen_prebind_.SnapshotCounters();
  }
  std::optional<loading_screen::BoundaryNormalization> normalization;
  if (drain.status == loading_screen::DrainStatus::Drained &&
      drain.count != 0) {
    normalization = loading_screen_normalizer_.ProcessBoundary(
        std::span<const loading_screen::Evidence>(observations.data(),
                                                  drain.count));
  }
  if (!core_)
    return;

  // Projection is downstream of the already owner-adjudicated V50 reducer.
  // Trace availability is deliberately irrelevant to semantic authority.
  if (drain.status == loading_screen::DrainStatus::Drained) {
    const bool transport_was_dirty = core_->loading_transport_dirty;
    const bool transport_clean =
        counters.dropped == 0 && counters.rejected_closed == 0 &&
        counters.wrong_owner_drains == 0 &&
        counters.producer_owner_mismatches == 0 &&
        counters.unknown_callers == 0 &&
        counters.caller_operation_mismatches == 0 &&
        counters.invalid_active_reads == 0 &&
        counters.postcondition_mismatches == 0 && prebind_counters.integrity &&
        prebind_counters.lost == 0 && prebind_counters.overflow == 0 &&
        prebind_counters.replay_failures == 0 &&
        prebind_counters.shutdown_discards == 0;
    core_->loading_transport_dirty |= !transport_clean;
    const bool evaluate_projection =
        normalization.has_value() || core_->loading_retry_asserted.has_value() ||
        (!transport_was_dirty && core_->loading_transport_dirty);

    std::optional<bool> next_asserted;
    auto reason = trace::PhaseProjectionReason::LoadingInactive;
    if (core_->loading_transport_dirty ||
        (normalization && !normalization->valid())) {
      reason = core_->loading_claim_active
                   ? trace::PhaseProjectionReason::LoadingEvidenceInvalidated
                   : trace::PhaseProjectionReason::LoadingInactive;
      if (core_->loading_claim_active)
        next_asserted = false;
      else
        core_->loading_retry_asserted.reset();
    } else if (normalization && normalization->valid()) {
      // A complete newer boundary supersedes an uncommitted retry. Re-evaluate
      // from committed source state and the newest normalized final value;
      // never let a stale failed edge overwrite later retail evidence.
      core_->loading_retry_asserted.reset();
      next_asserted = normalization->final_active;
      if (normalization->final_active) {
        reason = core_->loading_claim_active
                     ? trace::PhaseProjectionReason::StableLoadingHeld
                     : trace::PhaseProjectionReason::LoadingAsserted;
      } else {
        reason = core_->loading_claim_active
                     ? trace::PhaseProjectionReason::LoadingWithdrawn
                     : trace::PhaseProjectionReason::StableNotLoadingHeld;
      }
    } else if (core_->loading_retry_asserted) {
      next_asserted = core_->loading_retry_asserted;
      reason = core_->loading_retry_reason;
    }

    trace::PhaseClaimObservation claim_trace;
    claim_trace.source = state::SourceId::LoadingScreenNormalized;
    claim_trace.reason = reason;
    claim_trace.asserted = core_->loading_claim_active;
    claim_trace.resolution = core_->phase_projector.resolution();
    claim_trace.source_sequence = core_->loading_source_sequence;
    claim_trace.generation_before = core_->spine.Current()->snapshot_generation;

    const bool pending_retry = core_->loading_retry_asserted.has_value();
    const bool edge = next_asserted.has_value() &&
                      core_->loading_claim_active != *next_asserted;
    if (next_asserted && (edge || pending_retry)) {
      state::PhaseClaim claim;
      claim.source = state::SourceId::LoadingScreenNormalized;
      claim.sequence = core_->loading_source_sequence + 1;
      claim.phase = *next_asserted ? std::optional{state::TitlePhase::Loading}
                                   : std::nullopt;

      auto candidate_projector = core_->phase_projector;
      const auto projected = candidate_projector.Submit(claim);
      claim_trace.source_sequence = claim.sequence;
      claim_trace.claim_submitted = true;
      claim_trace.claim_accepted = projected.accepted;
      claim_trace.claim_state_changed = projected.state_changed;
      claim_trace.claim_diagnostic = projected.diagnostic;
      claim_trace.resolution = projected.resolution;

      auto reductions = projected.observations;
      if (core_->fail_next_loading_reduction_for_testing &&
          reductions.size != 0) {
        core_->fail_next_loading_reduction_for_testing = false;
        reductions.values[reductions.size - 1] =
            state::PhaseObservation{static_cast<state::TitlePhase>(255)};
      }
      const auto reduced =
          projected.accepted
              ? core_->spine.ReduceBatch(reductions.span(),
                                         state::WriterToken::FromOpaqueIdentity(owner))
              : state::TitleStateSpine::BatchReduceResult{};
      std::size_t index = 0;
      for (const auto &unused : projected.observations.span()) {
        (void)unused;
        claim_trace.phase_reduce_accepted = reduced.accepted;
        claim_trace.phase_reduce_changed =
            reduced.accepted && index < reduced.reductions.size() &&
            reduced.reductions[index].state_changed;
        ++index;
      }
      if (projected.accepted && reduced.accepted) {
        core_->phase_projector = candidate_projector;
        core_->loading_source_sequence = claim.sequence;
        core_->loading_claim_active = *next_asserted;
        core_->loading_retry_asserted.reset();
        claim_trace.transaction_committed = true;
      } else if (projected.accepted) {
        core_->loading_retry_asserted = next_asserted;
        core_->loading_retry_reason = reason;
      }
      claim_trace.asserted = core_->loading_claim_active;
    }
    claim_trace.generation_after = core_->spine.Current()->snapshot_generation;
    if (evaluate_projection && trace_boundary && core_->trace_recorder)
      core_->trace_recorder->PhaseClaimObserved(*trace_boundary, claim_trace);
  }

  if (!trace_boundary || !core_->trace_recorder)
    return;
  if (drain.status == loading_screen::DrainStatus::WrongBoundaryOwner) {
    core_->trace_recorder->LoadingScreenIngressWrongOwnerObserved(
        *trace_boundary, counters, prebind_counters);
  } else {
    for (std::size_t index = 0; index < drain.count; ++index) {
      core_->trace_recorder->LoadingScreenObserved(*trace_boundary,
                                                   observations[index]);
    }
    if (normalization) {
      core_->trace_recorder->LoadingScreenNormalizationObserved(
          *trace_boundary, *normalization);
    }
  }
  core_->trace_recorder->LoadingScreenIngressCountersObserved(
      *trace_boundary, counters, prebind_counters);
}

void TitleStateHooks::DrainLevelLaunchIngress(
    level_launch::BoundaryOwnerToken owner) noexcept {
  std::array<level_launch::Evidence, level_launch::Ingress::kCapacity>
      observations{};
  level_launch::DrainResult drain{};
  level_launch::Counters counters{};
  level_launch::PrebindCounters prebind{};
  {
    std::lock_guard lock(level_launch_ingress_mutex_);
    if (!level_launch_ingress_)
      return;
    drain = level_launch_ingress_->Drain(owner, observations);
    counters = level_launch_ingress_->SnapshotCounters();
    prebind = level_launch_prebind_.SnapshotCounters();
  }
  if (drain.status == level_launch::DrainStatus::Drained && drain.count != 0) {
    const auto batch = std::span<const level_launch::Evidence>(
        observations.data(), drain.count);
    if (core_ && core_->trace_recorder) {
      core_->trace_recorder->LevelLaunchBatchObserved(
          trace::LevelLaunchRecordProvenance::BoundaryOwnerDrain, batch,
          counters, prebind);
    }
    if (level_launch_trace_.boundary_drained) {
      level_launch_trace_.boundary_drained(
          level_launch_trace_.context,
          LevelLaunchDrainProvenance::BoundaryOwner, batch, counters, prebind);
    }
  }
}

void TitleStateHooks::DrainLevelLaunchFollowupIngress(
    level_launch_followup::BoundaryOwnerToken owner) noexcept {
  std::array<level_launch_followup::Evidence,
             level_launch_followup::Ingress::kCapacity> observations{};
  level_launch_followup::DrainResult drain{};
  level_launch_followup::IngressCounters counters{};
  level_launch_followup::PrebindCounters prebind{};
  {
    std::lock_guard lock(level_launch_followup_ingress_mutex_);
    if (!level_launch_followup_ingress_)
      return;
    drain = level_launch_followup_ingress_->Drain(owner, observations);
    counters = level_launch_followup_ingress_->SnapshotCounters();
    prebind = level_launch_followup_prebind_.SnapshotCounters();
  }
  if (drain.status == level_launch_followup::DrainStatus::Drained &&
      drain.count != 0) {
    const auto batch = std::span<const level_launch_followup::Evidence>(
        observations.data(), drain.count);
    if (core_ && core_->trace_recorder) {
      core_->trace_recorder->LevelLaunchFollowupBatchObserved(
          trace::LevelLaunchRecordProvenance::BoundaryOwnerDrain, batch,
          counters, prebind);
    }
    if (level_launch_followup_trace_.boundary_drained) {
      level_launch_followup_trace_.boundary_drained(
          level_launch_followup_trace_.context,
          LevelLaunchDrainProvenance::BoundaryOwner, batch, counters, prebind);
    }
  }
}

void TitleStateHooks::DrainLevelLaunchCoreIngress(
    level_launch_core::BoundaryOwnerToken owner) noexcept {
  std::array<level_launch_core::Evidence,
             level_launch_core::Ingress::kCapacity> observations{};
  level_launch_core::DrainResult drain{};
  level_launch_core::IngressCounters counters{};
  level_launch_core::PrebindCounters prebind{};
  {
    std::lock_guard lock(level_launch_core_ingress_mutex_);
    if (!level_launch_core_ingress_)
      return;
    drain = level_launch_core_ingress_->Drain(owner, observations);
    counters = level_launch_core_ingress_->SnapshotCounters();
    prebind = level_launch_core_prebind_.SnapshotCounters();
  }
  if (drain.status != level_launch_core::DrainStatus::Drained ||
      drain.count == 0)
    return;
  const auto batch = std::span<const level_launch_core::Evidence>(
      observations.data(), drain.count);
  if (core_ && core_->trace_recorder) {
    core_->trace_recorder->LevelLaunchCoreBatchObserved(
        trace::LevelLaunchRecordProvenance::BoundaryOwnerDrain, batch,
        counters, prebind);
  }
  if (level_launch_core_trace_.boundary_drained) {
    level_launch_core_trace_.boundary_drained(
        level_launch_core_trace_.context,
        LevelLaunchDrainProvenance::BoundaryOwner, batch, counters, prebind);
  }
}

void TitleStateHooks::DrainLevelLaunchV55BranchIngress(
    level_launch_v55_branch::ProducerToken owner) noexcept {
  std::array<level_launch_v55_branch::Evidence,
             level_launch_v55_branch::Ingress::kCapacity>
      observations{};
  std::size_t count = 0;
  level_launch_v55_branch::IngressCounters counters{};
  level_launch_v55_branch::PrebindCounters prebind{};
  {
    std::lock_guard lock(level_launch_v55_branch_ingress_mutex_);
    if (!level_launch_v55_branch_ingress_)
      return;
    count = level_launch_v55_branch_ingress_->Drain(owner, observations);
    counters = level_launch_v55_branch_ingress_->SnapshotCounters();
    prebind = level_launch_v55_branch_prebind_.SnapshotCounters();
  }
  if (count != 0 && core_ && core_->trace_recorder) {
    core_->trace_recorder->LevelLaunchPredicateShapeBatchObserved(
        std::span<const level_launch_v55_branch::Evidence>(observations.data(),
                                                           count),
        counters, prebind);
  }
}

void TitleStateHooks::DrainManagerSlotTransferV56Ingress(
    manager_slot_transfer_v56::ProducerToken owner) noexcept {
  std::array<manager_slot_transfer_v56::Evidence,
             manager_slot_transfer_v56::Ingress::kCapacity> observations{};
  std::size_t count = 0;
  manager_slot_transfer_v56::IngressCounters counters{};
  manager_slot_transfer_v56::PrebindCounters prebind{};
  {
    std::lock_guard lock(manager_slot_transfer_v56_ingress_mutex_);
    if (!manager_slot_transfer_v56_ingress_)
      return;
    count = manager_slot_transfer_v56_ingress_->Drain(owner, observations);
    counters = manager_slot_transfer_v56_ingress_->SnapshotCounters();
    prebind = manager_slot_transfer_v56_prebind_.SnapshotCounters();
  }
  if (count != 0 && core_ && core_->trace_recorder) {
    core_->trace_recorder->ManagerSlotTransferBatchObserved(
        std::span<const manager_slot_transfer_v56::Evidence>(
            observations.data(), count),
        counters, prebind);
  }
}

void TitleStateHooks::DrainRestartLevelV57Ingress(
    restart_level_v57::ProducerToken owner) noexcept {
  std::array<restart_level_v57::Evidence,
             restart_level_v57::Ingress::kCapacity> observations{};
  std::size_t count = 0;
  restart_level_v57::IngressCounters counters{};
  restart_level_v57::PrebindCounters prebind{};
  {
    std::lock_guard lock(restart_level_v57_ingress_mutex_);
    if (!restart_level_v57_ingress_)
      return;
    count = restart_level_v57_ingress_->Drain(owner, observations);
    counters = restart_level_v57_ingress_->SnapshotCounters();
    prebind = restart_level_v57_prebind_.SnapshotCounters();
  }
  if (count != 0 && core_ && core_->trace_recorder) {
    core_->trace_recorder->RestartLevelV57BatchObserved(
        std::span<const restart_level_v57::Evidence>(observations.data(),
                                                      count),
        counters, prebind);
  }
}

void TitleStateHooks::DrainDispatchWindowV73Ingress(
    dispatch_window_v73::ProducerToken owner) noexcept {
  std::array<dispatch_window_v73::Evidence,
             dispatch_window_v73::Ingress::kCapacity> observations{};
  std::size_t count = 0;
  dispatch_window_v73::IngressCounters counters{};
  dispatch_window_v73::PrebindCounters prebind{};
  {
    std::lock_guard lock(dispatch_window_v73_ingress_mutex_);
    if (!dispatch_window_v73_ingress_) return;
    count = dispatch_window_v73_ingress_->Drain(owner, observations);
    counters = dispatch_window_v73_ingress_->SnapshotCounters();
    prebind = dispatch_window_v73_prebind_.SnapshotCounters();
  }
  if (count != 0 && core_ && core_->trace_recorder)
    core_->trace_recorder->DispatchWindowV73BatchObserved(
        std::span<const dispatch_window_v73::Evidence>(observations.data(), count),
        counters, prebind);
}

void TitleStateHooks::DrainNotifyBailDoneV58Ingress(
    notify_bail_done_v58::ProducerToken owner) noexcept {
  std::array<notify_bail_done_v58::Evidence,
             notify_bail_done_v58::Ingress::kCapacity> observations{};
  std::size_t count = 0;
  notify_bail_done_v58::IngressCounters counters{};
  notify_bail_done_v58::PrebindCounters prebind{};
  {
    std::lock_guard lock(notify_bail_done_v58_ingress_mutex_);
    if (!notify_bail_done_v58_ingress_)
      return;
    count = notify_bail_done_v58_ingress_->Drain(owner, observations);
    counters = notify_bail_done_v58_ingress_->SnapshotCounters();
    prebind = notify_bail_done_v58_prebind_.SnapshotCounters();
  }
  if (count != 0 && core_ && core_->trace_recorder) {
    core_->trace_recorder->NotifyBailDoneV58BatchObserved(
        std::span<const notify_bail_done_v58::Evidence>(observations.data(),
                                                        count),
        counters, prebind);
  }
}

void TitleStateHooks::DrainViewportRegistryMembershipV59Ingress(
    viewport_registry_membership_v59::BoundaryOwnerToken owner) noexcept {
  namespace v59 = viewport_registry_membership_v59;
  std::array<v59::PublicEvent, v59::Ingress::kEventCapacity> events{};
  v59::DrainResult drain{};
  v59::Counters counters{};
  v59::PrebindCounters prebind{};
  {
    std::lock_guard lock(viewport_registry_membership_v59_ingress_mutex_);
    if (!viewport_registry_membership_v59_ingress_)
      return;
    drain = viewport_registry_membership_v59_ingress_->Drain(owner, events);
    counters = viewport_registry_membership_v59_ingress_->SnapshotCounters();
    prebind = viewport_registry_membership_v59_prebind_.SnapshotCounters();
  }
  if (drain.status == v59::DrainStatus::Drained && drain.count != 0 && core_ &&
      core_->trace_recorder) {
    core_->trace_recorder->ViewportRegistryMembershipV59EventsObserved(
        std::span<const v59::PublicEvent>(events.data(), drain.count), counters,
        prebind);
  }
}

void TitleStateHooks::DrainCameraAssignmentIngress(
    const std::optional<trace::BoundaryTicket> &trace_boundary,
    camera_assignment::BoundaryOwnerToken owner) noexcept {
  std::array<camera_assignment::Evidence,
             camera_assignment::AssignmentIngress::kCapacity>
      observations{};
  camera_assignment::DrainResult drain{};
  camera_assignment::Counters counters{};
  {
    std::lock_guard lock(camera_assignment_ingress_mutex_);
    if (!camera_assignment_ingress_)
      return;
    drain = camera_assignment_ingress_->Drain(owner, observations);
    counters = camera_assignment_ingress_->SnapshotCounters();
  }
  if (!trace_boundary || !core_ || !core_->trace_recorder)
    return;
  const auto unbound = camera_assignment_unbound_owner_rejections_.load(
      std::memory_order_acquire);
  if (drain.status == camera_assignment::DrainStatus::WrongBoundaryOwner) {
    core_->trace_recorder->CameraAssignmentIngressWrongOwnerObserved(
        *trace_boundary, counters, unbound,
        camera_assignment_correlation_losses_.load(std::memory_order_acquire));
  } else {
    for (std::size_t index = 0; index < drain.count; ++index) {
      core_->trace_recorder->CameraAssignmentObserved(*trace_boundary,
                                                      observations[index]);
    }
  }
  core_->trace_recorder->CameraAssignmentIngressCountersObserved(
      *trace_boundary, counters, unbound,
      camera_assignment_correlation_losses_.load(std::memory_order_acquire));
}

void TitleStateHooks::DrainCameraContinuityIngress(
    const std::optional<trace::BoundaryTicket> &trace_boundary,
    camera_continuity::BoundaryOwner owner) noexcept {
  std::array<camera_continuity::Evidence, camera_continuity::Ingress::kCapacity>
      observations{};
  std::size_t drained = 0;
  camera_continuity::Counters counters{};
  std::size_t pending = 0;
  {
    std::lock_guard lock(camera_continuity_ingress_mutex_);
    if (!camera_continuity_ingress_)
      return;
    drained = camera_continuity_ingress_->Drain(owner, observations);
    counters = camera_continuity_ingress_->SnapshotCounters();
    counters.prebind_buffer = camera_continuity_prebind_counters_;
    counters.unbound_owner_rejections =
        camera_continuity_unbound_owner_rejections_.load(
            std::memory_order_acquire);
    pending = camera_continuity_ingress_->Pending();
    camera_continuity_terminal_counters_ = counters;
    camera_continuity_terminal_pending_ = pending;
  }
  for (std::size_t index = 0; index < drained; ++index) {
    if (observations[index].kind ==
        camera_continuity::EvidenceKind::Lifecycle) {
      if (trace_boundary && core_ && core_->trace_recorder) {
        core_->trace_recorder->CameraLifecycleObserved(*trace_boundary,
                                                       observations[index]);
      }
    } else if (trace_boundary && core_ && core_->trace_recorder) {
      core_->trace_recorder->CameraCollectorObserved(*trace_boundary,
                                                     observations[index]);
    }
  }
  if (!trace_boundary || !core_ || !core_->trace_recorder)
    return;
  core_->trace_recorder->CameraLifecycleIngressCountersObserved(
      *trace_boundary, counters, pending,
      camera_assignment_correlation_losses_.load(std::memory_order_acquire));
}

void TitleStateHooks::DrainMainHandoffIngress(
    const std::optional<trace::BoundaryTicket> &trace_boundary,
    main_handoff::DrainOwnerToken owner) noexcept {
  std::array<main_handoff::Evidence, main_handoff::CaptureIngress::kCapacity>
      observations{};
  main_handoff::DrainResult drain{};
  main_handoff::Counters counters{};
  {
    std::lock_guard lock(main_handoff_ingress_mutex_);
    drain = main_handoff_ingress_.Drain(owner, observations);
    counters = main_handoff_ingress_.SnapshotCounters();
    main_handoff_terminal_counters_ = counters;
    main_handoff_terminal_pending_ = counters.pending;
  }
  if (!trace_boundary || !core_ || !core_->trace_recorder)
    return;
  if (drain.status == main_handoff::DrainStatus::Drained) {
    for (std::size_t index = 0; index < drain.count; ++index) {
      core_->trace_recorder->MainHandoffObserved(*trace_boundary,
                                                observations[index]);
    }
  }
  core_->trace_recorder->MainHandoffIngressCountersObserved(*trace_boundary,
                                                            counters);
}

void TitleStateHooks::DrainMainTailTaskVisitIngress(
    const std::optional<trace::BoundaryTicket> &trace_boundary,
    main_tail_task_visit::DrainOwnerToken owner) noexcept {
  std::array<main_tail_task_visit::Evidence,
             main_tail_task_visit::Ingress::kCapacity>
      observations{};
  main_tail_task_visit::DrainResult drain{};
  main_tail_task_visit::IngressCounters counters{};
  {
    std::lock_guard lock(main_tail_task_visit_ingress_mutex_);
    drain = main_tail_task_visit_ingress_.Drain(owner, observations);
    counters = main_tail_task_visit_ingress_.SnapshotCounters();
    main_tail_task_visit_terminal_counters_ = counters;
  }
  if (!trace_boundary || !core_ || !core_->trace_recorder)
    return;
  if (drain.status == main_tail_task_visit::DrainStatus::Drained) {
    for (std::size_t index = 0; index < drain.count; ++index) {
      core_->trace_recorder->MainTailTaskVisitObserved(*trace_boundary,
                                                      observations[index]);
    }
  }
  core_->trace_recorder->MainTailTaskVisitIngressCountersObserved(
      *trace_boundary, counters);
}

void TitleStateHooks::DrainSkaterIngress(
    const std::optional<trace::BoundaryTicket> &trace_boundary,
    skater::BoundaryOwnerToken owner) noexcept {
  std::array<skater::RegistryEvidence, skater::SkaterLifetimeIngress::kCapacity>
      observations{};
  skater::DrainResult drain{};
  skater::RegistryIngressCounters counters{};
  {
    std::lock_guard lock(skater_ingress_mutex_);
    if (skater_ingress_) {
      drain = skater_ingress_->Drain(owner, observations);
      counters = skater_ingress_->Counters();
    }
    counters.unbound_owner_rejections =
        skater_unbound_owner_rejections_.load(std::memory_order_acquire);
  }
  if (!trace_boundary || !core_ || !core_->trace_recorder)
    return;
  if (drain.status == skater::DrainStatus::WrongBoundaryOwner) {
    core_->trace_recorder->SkaterIngressWrongOwnerObserved(*trace_boundary,
                                                           counters);
  } else {
    for (std::size_t index = 0; index < drain.count; ++index) {
      core_->trace_recorder->SkaterRegistryObserved(*trace_boundary,
                                                    observations[index]);
    }
  }
  core_->trace_recorder->SkaterIngressCountersObserved(*trace_boundary,
                                                       counters);
}

frontend_readiness::DrainResult
TitleStateHooks::DrainFrontendWitnessIngress(
    frontend_readiness::BoundaryOwnerToken owner) noexcept {
  std::lock_guard lock(frontend_witness_ingress_mutex_);
  if (!frontend_witness_ingress_) {
    frontend_witness_last_drain_ =
        frontend_readiness::DrainStatus::WrongBoundaryOwner;
    return {frontend_readiness::DrainStatus::WrongBoundaryOwner, std::nullopt};
  }
  auto result = frontend_witness_ingress_->Drain(owner);
  frontend_witness_last_drain_ = result.status;
  if (result.status == frontend_readiness::DrainStatus::Drained &&
      result.witness && !frontend_witness_winner_) {
    frontend_witness_winner_ = result.witness;
  }
  return result;
}

void TitleStateHooks::OnFrameBoundaryWithOwner(
    PPCContext &context, std::uint8_t *base, pause::BoundaryOwnerToken owner,
    bool proven_owner, bool gate_already_held, bool original_already_called) {
  // An unbound, auxiliary, or otherwise unproven thread may execute the retail
  // function, but it cannot establish writer authority or touch title state.
  if (!proven_owner || owner == 0) {
    if (!original_already_called)
      original_(context, base);
    return;
  }
  const auto queue_bind = ObserveBoundaryOwner(owner);
  const auto latched_writer = state::WriterToken::FromOpaqueIdentity(
      boundary_owner_.load(std::memory_order_acquire));
  std::optional<trace::BoundaryTicket> trace_boundary;
  const bool valid_owner =
      latched_writer.valid() &&
      state::WriterToken::FromOpaqueIdentity(owner) == latched_writer;
  if (!valid_owner) {
    if (!original_already_called)
      original_(context, base);
    // A conflicting proven guest identity is evidence, not authority. Record
    // the rejected drain attempt while retaining the capacity-one witness for
    // the exact owner that established this ingress. A direct test-boundary
    // path must acquire the same gate lease that production Wrapper already
    // holds, so it cannot race terminal closure.
    auto mismatch_lease = gate_already_held ? ProducerGate::Lease{}
                                            : producer_gate_.TryAcquire();
    if (gate_already_held || mismatch_lease)
      (void)DrainFrontendWitnessIngress(owner);
    return;
  }
  auto boundary_lease =
      gate_already_held ? ProducerGate::Lease{} : producer_gate_.TryAcquire();
  if (!gate_already_held && !boundary_lease) {
    if (!original_already_called)
      original_(context, base);
    return;
  }
  if (trace_identity_) {
    trace_boundary = core_->trace_recorder->BeginBoundary(
        CurrentThreadObservation(), MonotonicMicroseconds());
  }

  // Preserve retail behavior and its register results before guest sampling,
  // semantic reduction, or command execution.
  if (!original_already_called)
    original_(context, base);
  if (trace_boundary)
    core_->trace_recorder->OriginalReturned(*trace_boundary);
  // The witness remains pointer-free and cannot project title phase or mutate
  // the frontend cache. Its sole product effect is to release an already-armed
  // seed registration after this drain classifies the producer as the exact
  // logical boundary owner.
  const auto frontend_witness_drain = DrainFrontendWitnessIngress(owner);
  if (trace_boundary) {
    if (frontend_witness_drain.status ==
            frontend_readiness::DrainStatus::Drained &&
        frontend_witness_drain.witness) {
      core_->trace_recorder->FrontendWitnessObserved(
          *trace_boundary, *frontend_witness_drain.witness);
    }
    core_->trace_recorder->GuestQueueOwnerBindObserved(
        *trace_boundary, queue_bind, core_->queue.Snapshot());
  }
  if (shutdown_state_.load(std::memory_order_acquire) !=
      ShutdownState::Running) {
    // A boundary can acquire its producer lease while Running and return from
    // retail after another thread has moved the lifecycle to Closing. It must
    // not execute or cancel queued guest work: the shutdown winner owns all
    // ingress closure and ordered cancellation, but only after gate quiescence.
    // Close this already-open diagnostic boundary without sampling or draining.
    if (trace_boundary) {
      core_->trace_recorder->EndBoundary(*trace_boundary);
      MaybeEmitTrace();
    }
    return;
  }
  if (frontend_witness_drain.status ==
          frontend_readiness::DrainStatus::Drained &&
      frontend_witness_drain.witness &&
      frontend_witness_drain.witness->producer_class ==
          frontend_readiness::ProducerClass::SameOwner) {
    ExecutePendingSeedRegistration(frontend_witness_drain.witness->evidence,
                                   owner, context, base);
  }

  std::optional<bool> in_frontend;
  std::optional<trace::FrontendUnavailableReason> frontend_unavailable;
  std::optional<bool> paused;
  std::optional<trace::PauseUnavailableReason> pause_unavailable;
  const auto generation_before = core_->spine.Current()->snapshot_generation;
  // Both pieces of pause evidence are captured exactly once after the retail
  // original. The fixed ingress batch is retained through same-boundary
  // evaluation; neither raw state nor setter evidence can project alone.
  paused = SamplePause(base, &pause_unavailable);
  if (trace_boundary) {
    if (paused) {
      core_->trace_recorder->PauseObserved(*trace_boundary, *paused);
    } else if (pause_unavailable) {
      core_->trace_recorder->PauseUnavailableObserved(*trace_boundary,
                                                      *pause_unavailable);
    }
  }
  // Movie updater evidence is diagnostic-only. Consume it on the same proven
  // post-original owner boundary as the other ingress, but never project it,
  // populate a cache, or make it visible to the guest command executor.
  DrainMovieIngress(trace_boundary, owner);
  // Loading-screen edges are normalized after retail on the already-proven
  // main guest owner. V70 may project only the conservative boundary-final
  // Loading claim; it never invokes guest commands or infers Gameplay.
  DrainLoadingScreenIngress(trace_boundary, owner);
  // Launch evidence is diagnostic-only and is consumed after retail by the
  // exact already-latched owner. The callback seam runs outside ingress locks.
  DrainLevelLaunchIngress(owner);
  DrainLevelLaunchFollowupIngress(owner);
  DrainLevelLaunchCoreIngress(owner);
  DrainLevelLaunchV55BranchIngress(owner);
  DrainManagerSlotTransferV56Ingress(owner);
  DrainRestartLevelV57Ingress(owner);
  DrainDispatchWindowV73Ingress(owner);
  DrainNotifyBailDoneV58Ingress(owner);
  DrainViewportRegistryMembershipV59Ingress(owner);
  // Camera assignment intervals remain pointer-free diagnostics. Consume only
  // on the proven post-retail owner boundary and never project them.
  DrainCameraAssignmentIngress(trace_boundary, owner);
  DrainCameraContinuityIngress(trace_boundary, owner);
  // E0B8 completion is diagnostics-only and acquires no writer authority.
  // The next real, proven frame boundary binds and consumes the handoff FIFO
  // before that boundary ends, preserving the observed cross-phase order.
  DrainMainHandoffIngress(trace_boundary, owner);
  // Task-service visits are composed after the handoff drain on the same
  // proven post-original boundary. Their interval ordinal remains a separate
  // capture domain; the recorder pairs by boundary and observed order.
  DrainMainTailTaskVisitIngress(trace_boundary, owner);
  // Registry evidence has no semantic title-state authority. It is consumed
  // only by the already-proven post-retail main guest owner and forwarded to
  // the pointer-free diagnostic trace.
  DrainSkaterIngress(trace_boundary, owner);
  DrainPauseIngress(trace_boundary, owner, true, paused, pause_unavailable,
                    latched_writer);

  // The semantic FrontendMap source is the bounded, two-pass memory reader.
  // Tests opt in through an injected reader; linked production without a
  // callable guest predicate uses the direct base+address reader. A nested
  // guest predicate is diagnostic-only and can never feed this transaction.
  const bool project_frontend_map =
      sample_predicate_ &&
      (frontend_read_ != nullptr ||
       (predicate_call_ == nullptr && predicate_ == nullptr));
  if (project_frontend_map) {
    const auto frontend_generation_before =
        core_->spine.Current()->snapshot_generation;
    const auto frontend_sample = SampleFrontendMap(base);
    if (frontend_sample.state == state::FrontendReadState::Unavailable) {
      cached_frontend_.store(-1, std::memory_order_release);
      if (trace_boundary) {
        core_->trace_recorder->FrontendUnavailableObserved(
            *trace_boundary, TraceUnavailableReason(frontend_sample.reason));
      }
    } else {
      const bool value =
          frontend_sample.state == state::FrontendReadState::Frontend;
      cached_frontend_.store(value ? 1 : 0, std::memory_order_release);
    }
    ProjectFrontendMap(trace_boundary, frontend_sample, latched_writer);
    const auto frontend_generation_after =
        core_->spine.Current()->snapshot_generation;
    if (trace_boundary &&
        frontend_sample.state != state::FrontendReadState::Unavailable) {
      core_->trace_recorder->PredicateObserved(
          *trace_boundary,
          frontend_sample.state == state::FrontendReadState::Frontend,
          frontend_generation_before, frontend_generation_after);
    }
  }
  if (sample_predicate_ && !project_frontend_map) {
    in_frontend = SamplePredicate(context, base, &frontend_unavailable);
    if (in_frontend) {
      cached_frontend_.store(*in_frontend ? 1 : 0, std::memory_order_release);
    }
  }
  if (trace_boundary) {
    if (in_frontend) {
      core_->trace_recorder->PredicateObserved(
          *trace_boundary, *in_frontend, generation_before, generation_before);
    } else if (frontend_unavailable) {
      core_->trace_recorder->FrontendUnavailableObserved(*trace_boundary,
                                                         *frontend_unavailable);
    }
    if (!core_->trace_probe_admitted) {
      guest::CommandSubmission probe;
      // The retail 0x821C6840 predicate fault-looped when called during boot.
      // Trace admission therefore remains host-diagnostic only; typed guest
      // predicates require an explicit external enqueue and a safe caller-
      // established eligibility contract.
      probe.command = guest::DiagnosticCommand{};
      probe.revision = core_->queue.CurrentRevision();
      probe.target = kBoundaryTarget;
      const auto admission = core_->queue.Enqueue(std::move(probe));
      if (admission.status == guest::AdmissionStatus::Accepted) {
        core_->trace_probe_admitted = true;
        core_->trace_probe_id = admission.id;
        core_->trace_recorder->CommandAdmitted(*trace_boundary, admission.id,
                                               admission.enqueue_sequence,
                                               core_->queue.Outstanding());
      }
      core_->trace_recorder->GuestQueueAdmissionObserved(
          *trace_boundary, admission.status, core_->queue.Snapshot());
    }
  }
  const guest::GuestExecutionFrame guest_frame{
      &context, reinterpret_cast<std::uintptr_t>(base), true};
  guest::DrainResult drained;
  std::vector<guest::CommandCompletion> completions;
  // Public TakeCompletions cannot steal a just-completed cohort before this
  // boundary has traced and retained it. This lock is not core_mutex and is
  // intentionally held across guest execution and the complete harvest.
  std::unique_lock completion_lock(core_->completion_mutex);
  drained = core_->queue.Drain(kBoundaryTarget, owner, guest_frame, *core_);
  completions = core_->queue.TakeCompletions();
  std::vector<trace::CompletionObservation> observations;
  if (trace_boundary) {
    observations.reserve(completions.size());
    for (const auto &completion : completions) {
      std::optional<bool> predicate_result;
      if (const auto *value =
              std::get_if<guest::PredicateResult>(&completion.result)) {
        predicate_result = value->value;
      }
      observations.push_back(
          {completion.id, TraceStatus(completion.status), predicate_result,
           completion.execution_mode});
    }
  }
  const auto queue_snapshot = core_->queue.Snapshot();
  for (auto &completion : completions) {
    if (!core_->trace_probe_id || completion.id != *core_->trace_probe_id) {
      core_->retained_completions.push_back(std::move(completion));
    }
  }
  completion_lock.unlock();
  if (trace_boundary) {
    core_->trace_recorder->QueueObserved(*trace_boundary, drained,
                                         queue_snapshot, observations);
    core_->trace_recorder->EndBoundary(*trace_boundary);
    MaybeEmitTrace();
  }
}

void TitleStateHooks::Wrapper(PPCContext &context, std::uint8_t *base) {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (owner && lease) {
    pause::BoundaryOwnerToken boundary_owner = 0;
    bool proven_owner = false;
    if (rex::system::XThread::IsInThread()) {
      auto *thread = rex::system::XThread::GetCurrentThread();
      boundary_owner = reinterpret_cast<std::uintptr_t>(thread);
      proven_owner =
          thread && thread->is_guest_thread() && thread->main_thread();
    }
    owner->OnFrameBoundaryWithOwner(context, base, boundary_owner, proven_owner,
                                    true);
  } else if (auto *original =
                 g_wrapper_original.load(std::memory_order_acquire)) {
    // Dispatcher installation has no outer link wrapper to provide fallback.
    // Once production is sealed, keep retail execution alive without touching
    // the retiring owner object.
    original(context, base);
  }
}

bool TitleStateHooks::DispatchLinked(PPCContext &context, std::uint8_t *base) {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (owner && lease) {
    pause::BoundaryOwnerToken boundary_owner = 0;
    bool proven_owner = false;
    if (rex::system::XThread::IsInThread()) {
      auto *thread = rex::system::XThread::GetCurrentThread();
      boundary_owner = reinterpret_cast<std::uintptr_t>(thread);
      proven_owner =
          thread && thread->is_guest_thread() && thread->main_thread();
    }
    owner->OnFrameBoundaryWithOwner(context, base, boundary_owner, proven_owner,
                                    true, true);
    return true;
  }
  return false;
}

void TitleStateHooks::ExecuteLinkedPendingSeedAfterRetail(
    std::uint32_t return_address, std::uintptr_t entry_owner,
    std::uintptr_t return_owner, PPCContext &context,
    std::uint8_t *base) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (owner && lease) {
    owner->ExecutePendingSeedAfterRetail(return_address, entry_owner,
                                         return_owner, context, base);
  }
}

void TitleStateHooks::ObserveLinkedPauseOptionsCreateAfterRetail(
    std::uintptr_t entry_owner, std::uintptr_t return_owner,
    PPCContext &context, std::uint8_t *base) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (owner && lease) {
    owner->ObservePauseOptionsCreate(entry_owner, return_owner, context, base);
  }
}

void TitleStateHooks::ObserveLinkedPauseOptionsDestroyAfterRetail(
    std::uintptr_t entry_owner, std::uintptr_t return_owner,
    PPCContext &context, std::uint8_t *base) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (owner && lease) {
    owner->ObservePauseOptionsDestroy(entry_owner, return_owner, context, base);
  }
}

std::optional<UiTreeDestroyAdmissionToken>
TitleStateHooks::CaptureLinkedUiTreeDestroyBeforeRetail(
    std::uint32_t script, std::uintptr_t entry_owner) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  return owner && lease
             ? owner->CaptureUiTreeDestroyForTesting(script, entry_owner)
             : std::nullopt;
}

void TitleStateHooks::ObserveLinkedSettingsMenuScriptAfterRetail(
    std::uint32_t script, std::uintptr_t entry_owner,
    std::uintptr_t return_owner, PPCContext &context, std::uint8_t *base,
    bool recursive,
    std::optional<UiTreeDestroyAdmissionToken> destroy_token) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (owner && lease) {
    owner->ObserveSettingsMenuScriptForTesting(
        script, entry_owner, return_owner, context, base, recursive, false,
        destroy_token);
  }
}

void TitleStateHooks::ObserveLinkedSettingsMenuEventBeforeRetail(
    std::uint32_t event, std::uint32_t target,
    std::uintptr_t entry_owner) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (!owner || !lease || entry_owner == 0 ||
      !owner->IsLatchedBoundaryOwner(entry_owner) ||
      owner->shutdown_state_.load(std::memory_order_acquire) !=
          ShutdownState::Running ||
      event != kSettingsMenuPadBackEvent ||
      target != kSettingsMenuDialogVerticalMenu)
    return;
  std::lock_guard lock(owner->settings_menu_mutex_);
  if (owner->settings_menu_snapshot_.view &&
      owner->settings_menu_snapshot_.view->phase ==
          thps::SettingsMenuPhase::AwaitingApplyRecovery)
    owner->suppress_next_settings_back_ = true;
}

void TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
    std::uint32_t event, std::uint32_t target,
    std::uintptr_t entry_owner, std::uintptr_t return_owner,
    PPCContext &context, std::uint8_t *base) noexcept {
  const auto retail_context = context;
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (owner && lease) {
    owner->ObserveSettingsMenuEventForTesting(
        event, target, entry_owner, return_owner, context, base);
  }
  context = retail_context;
}

#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
void TitleStateHooks::ReadLinkedSettingsUiForDiagnostic(
    std::uint32_t event, std::uint32_t target,
    std::uintptr_t entry_owner, std::uintptr_t return_owner,
    void (*inspect)(std::uint32_t, std::uint32_t) noexcept) noexcept {
  TitleStateHooks* owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner) lease = owner->producer_gate_.TryAcquire();
  }
  if (!owner || !lease || !inspect || entry_owner == 0 ||
      entry_owner != return_owner || !owner->IsLatchedBoundaryOwner(entry_owner) ||
      owner->shutdown_state_.load(std::memory_order_acquire) != ShutdownState::Running ||
      !input::IsProvenSettingsInputCandidate(event, target))
    return;
  inspect(event, target);
}
#endif

void TitleStateHooks::RunLinkedControllerPreferencesSerializer(
    ::PPCFunc *original, PPCContext &context, std::uint8_t *base) {
  if (!original)
    return;
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  const auto generation = owner && lease
      ? owner->ReassertCommittedRumbleBeforeSerializer(context, base)
      : std::nullopt;
  original(context, base);
  if (owner && lease)
    owner->MarkCommittedRumbleSerializedAfterSerializer(generation);
}

void TitleStateHooks::RunLinkedAuthoritativeControllerPreferencesLoad(
    ::PPCFunc *original, PPCContext &context, std::uint8_t *base) {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  const auto generation = owner && lease
      ? owner->CaptureCommittedRumbleGenerationBeforeAuthoritativeLoad()
      : std::nullopt;
  if (!original)
    return;
  original(context, base);
  if (owner && lease)
    owner->ClearCommittedRumbleAfterAuthoritativeLoad(generation);
}

void TitleStateHooks::ObserveLinkedPauseSetter(
    pause::PauseSetterObservation observation) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (!owner || !lease)
    return;
  observation.guest_owner_thread =
      rex::system::XThread::IsInThread() &&
      rex::system::XThread::GetCurrentThread()->main_thread();
  (void)owner->pause_ingress_.Submit(observation);
}

void TitleStateHooks::ObserveLinkedMovieUpdater(
    movie::MovieUpdaterObservation observation,
    movie::BoundaryOwnerToken producer_owner) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (!owner || !lease)
    return;
  (void)owner->movie_ingress_.Submit(observation, producer_owner);
}

void TitleStateHooks::ObserveLinkedLoadingScreen(
    loading_screen::Observation observation,
    loading_screen::BoundaryOwnerToken producer_owner) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (!owner || !lease)
    return;
  std::lock_guard lock(owner->loading_screen_ingress_mutex_);
  if (!owner->loading_screen_ingress_) {
    (void)owner->loading_screen_prebind_.Buffer(observation, producer_owner);
    return;
  }
  (void)owner->loading_screen_ingress_->Submit(observation, producer_owner);
}

TitleStateHooks::LevelLaunchProducerLease
TitleStateHooks::AcquireLinkedLevelLaunchProducer() noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  return owner && lease
             ? LevelLaunchProducerLease(owner, std::move(lease))
             : LevelLaunchProducerLease{};
}

level_launch::CaptureCounters *
TitleStateHooks::LevelLaunchProducerLease::CaptureCounters() const noexcept {
  return owner_ ? &owner_->level_launch_capture_counters_ : nullptr;
}

void TitleStateHooks::ObserveLinkedLevelLaunch(
    LevelLaunchProducerLease &lease, level_launch::Observation observation,
    level_launch::BoundaryOwnerToken producer_owner) noexcept {
  if (!lease)
    return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->level_launch_ingress_mutex_);
  if (!owner->level_launch_ingress_) {
    (void)owner->level_launch_prebind_.Buffer(observation, producer_owner);
    return;
  }
  (void)owner->level_launch_ingress_->Submit(observation, producer_owner);
}

TitleStateHooks::LevelLaunchFollowupProducerLease
TitleStateHooks::AcquireLinkedLevelLaunchFollowupProducer() noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  return owner && lease
             ? LevelLaunchFollowupProducerLease(owner, std::move(lease))
             : LevelLaunchFollowupProducerLease{};
}

level_launch_followup::CaptureCounters *TitleStateHooks::
    LevelLaunchFollowupProducerLease::CaptureCounters() const noexcept {
  return owner_ ? &owner_->level_launch_followup_capture_counters_ : nullptr;
}

void TitleStateHooks::ObserveLinkedLevelLaunchFollowup(
    LevelLaunchFollowupProducerLease &lease,
    level_launch_followup::Observation observation,
    level_launch_followup::BoundaryOwnerToken producer_owner) noexcept {
  if (!lease)
    return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->level_launch_followup_ingress_mutex_);
  if (!owner->level_launch_followup_ingress_) {
    (void)owner->level_launch_followup_prebind_.Buffer(observation,
                                                       producer_owner);
    return;
  }
  (void)owner->level_launch_followup_ingress_->Submit(observation,
                                                      producer_owner);
}

TitleStateHooks::LevelLaunchCoreProducerLease
TitleStateHooks::AcquireLinkedLevelLaunchCoreProducer() noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  return owner && lease
             ? LevelLaunchCoreProducerLease(owner, std::move(lease))
             : LevelLaunchCoreProducerLease{};
}

level_launch_core::CaptureCounters *
TitleStateHooks::LevelLaunchCoreProducerLease::CaptureCounters() const noexcept {
  return owner_ ? &owner_->level_launch_core_capture_counters_ : nullptr;
}

void TitleStateHooks::ObserveLinkedLevelLaunchCore(
    LevelLaunchCoreProducerLease &lease,
    level_launch_core::Observation observation,
    level_launch_core::BoundaryOwnerToken producer_owner) noexcept {
  if (!lease)
    return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->level_launch_core_ingress_mutex_);
  if (!owner->level_launch_core_ingress_) {
    (void)owner->level_launch_core_prebind_.Buffer(observation,
                                                   producer_owner);
    return;
  }
  (void)owner->level_launch_core_ingress_->Submit(observation, producer_owner);
}

void TitleStateHooks::AccumulateLinkedLevelLaunchV55BranchCapture(
    LevelLaunchProducerLease &lease,
    const level_launch_v55_branch::CaptureCounters &before,
    const level_launch_v55_branch::CaptureCounters &after,
    std::size_t before_active_depth,
    std::size_t after_active_depth) noexcept {
  if (!lease)
    return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->level_launch_v55_branch_ingress_mutex_);
  auto &total = owner->level_launch_v55_branch_capture_counters_;
#define THPSP8_ACCUMULATE_V55(field) total.field += after.field - before.field
  THPSP8_ACCUMULATE_V55(scopes_admitted);
  THPSP8_ACCUMULATE_V55(scopes_rejected_capacity);
  THPSP8_ACCUMULATE_V55(scopes_closed_normal);
  THPSP8_ACCUMULATE_V55(scopes_discarded_fault);
  THPSP8_ACCUMULATE_V55(calls_ignored_outside_scope);
  THPSP8_ACCUMULATE_V55(foreign_calls_ignored);
  THPSP8_ACCUMULATE_V55(calls_observed);
  THPSP8_ACCUMULATE_V55(duplicate_faults);
  THPSP8_ACCUMULATE_V55(order_faults);
  THPSP8_ACCUMULATE_V55(unrelated_lr_calls_ignored);
  THPSP8_ACCUMULATE_V55(records_published);
  THPSP8_ACCUMULATE_V55(records_rejected);
#undef THPSP8_ACCUMULATE_V55
  if (after_active_depth >= before_active_depth) {
    owner->level_launch_v55_branch_capture_active_depth_ +=
        after_active_depth - before_active_depth;
  } else {
    owner->level_launch_v55_branch_capture_active_depth_ -=
        before_active_depth - after_active_depth;
  }
}

bool TitleStateHooks::ObserveLinkedLevelLaunchV55Branch(
    LevelLaunchProducerLease &lease,
    level_launch_v55_branch::Observation observation,
    level_launch_v55_branch::ProducerToken producer_owner) noexcept {
  if (!lease)
    return false;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->level_launch_v55_branch_ingress_mutex_);
  if (!owner->level_launch_v55_branch_ingress_) {
    return owner->level_launch_v55_branch_prebind_.Buffer(observation,
                                                          producer_owner) ==
           level_launch_v55_branch::PrebindStatus::Buffered;
  }
  return owner->level_launch_v55_branch_ingress_
             ->Submit(observation, producer_owner)
             .status == level_launch_v55_branch::AdmissionStatus::Accepted;
}

TitleStateHooks::ManagerSlotTransferV56ProducerLease
TitleStateHooks::AcquireLinkedManagerSlotTransferV56Producer() noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  return owner && lease
             ? ManagerSlotTransferV56ProducerLease(owner, std::move(lease))
             : ManagerSlotTransferV56ProducerLease{};
}

bool TitleStateHooks::ObserveLinkedManagerSlotTransferV56(
    ManagerSlotTransferV56ProducerLease &lease,
    manager_slot_transfer_v56::Observation observation,
    manager_slot_transfer_v56::ProducerToken producer_owner) noexcept {
  if (!lease)
    return false;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->manager_slot_transfer_v56_ingress_mutex_);
  if (!owner->manager_slot_transfer_v56_ingress_) {
    return owner->manager_slot_transfer_v56_prebind_.Buffer(
               observation, producer_owner) ==
           manager_slot_transfer_v56::PrebindStatus::Buffered;
  }
  return owner->manager_slot_transfer_v56_ingress_
             ->Submit(observation, producer_owner)
             .status == manager_slot_transfer_v56::AdmissionStatus::Accepted;
}

void TitleStateHooks::AccumulateLinkedManagerSlotTransferV56Capture(
    ManagerSlotTransferV56ProducerLease &lease,
    const manager_slot_transfer_v56::CaptureCounters &capture) noexcept {
  if (!lease)
    return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->manager_slot_transfer_v56_ingress_mutex_);
  auto &total = owner->manager_slot_transfer_v56_capture_counters_;
#define THPSP8_ACCUMULATE_V56(field) total.field += capture.field
  THPSP8_ACCUMULATE_V56(calls);
  THPSP8_ACCUMULATE_V56(original_attempts);
  THPSP8_ACCUMULATE_V56(original_returns);
  THPSP8_ACCUMULATE_V56(original_faults);
  THPSP8_ACCUMULATE_V56(original_inflight);
  THPSP8_ACCUMULATE_V56(known_callers);
  THPSP8_ACCUMULATE_V56(unknown_callers);
  THPSP8_ACCUMULATE_V56(pre_coherent);
  THPSP8_ACCUMULATE_V56(pre_unavailable);
  THPSP8_ACCUMULATE_V56(pre_torn);
  THPSP8_ACCUMULATE_V56(post_coherent);
  THPSP8_ACCUMULATE_V56(post_unavailable);
  THPSP8_ACCUMULATE_V56(post_torn);
  THPSP8_ACCUMULATE_V56(records_published);
  THPSP8_ACCUMULATE_V56(records_rejected);
  THPSP8_ACCUMULATE_V56(sink_faults);
#undef THPSP8_ACCUMULATE_V56
}

TitleStateHooks::RestartLevelV57ProducerLease
TitleStateHooks::AcquireLinkedRestartLevelV57Producer() noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  return owner && lease
             ? RestartLevelV57ProducerLease(owner, std::move(lease))
             : RestartLevelV57ProducerLease{};
}

TitleStateHooks::DispatchWindowV73ProducerLease
TitleStateHooks::AcquireLinkedDispatchWindowV73Producer() noexcept {
  TitleStateHooks *owner = nullptr; ProducerGate::Lease lease;
  { std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner) lease = owner->producer_gate_.TryAcquire(); }
  return owner && lease ? DispatchWindowV73ProducerLease(owner, std::move(lease))
                        : DispatchWindowV73ProducerLease{};
}

bool TitleStateHooks::ObserveLinkedDispatchWindowV73(
    DispatchWindowV73ProducerLease &lease,
    dispatch_window_v73::Observation observation,
    dispatch_window_v73::ProducerToken producer) noexcept {
  if (!lease) return false;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->dispatch_window_v73_ingress_mutex_);
  if (!owner->dispatch_window_v73_ingress_)
    return owner->dispatch_window_v73_prebind_.Buffer(observation, producer) ==
           dispatch_window_v73::PrebindStatus::Buffered;
  return owner->dispatch_window_v73_ingress_->Submit(observation, producer).status ==
         dispatch_window_v73::AdmissionStatus::Accepted;
}

void TitleStateHooks::AccumulateLinkedDispatchWindowV73Capture(
    DispatchWindowV73ProducerLease &lease,
    const dispatch_window_v73::CaptureCounters &before,
    const dispatch_window_v73::CaptureCounters &after,
    std::size_t before_depth, std::size_t after_depth) noexcept {
  if (!lease) return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->dispatch_window_v73_ingress_mutex_);
  auto &t = owner->dispatch_window_v73_capture_counters_;
#define THPSP8_ACCUMULATE_V73(field) \
  AccumulateCheckedDelta(t.field, before.field, after.field, \
                         t.arithmetic_faults)
  THPSP8_ACCUMULATE_V73(scopes_requested); THPSP8_ACCUMULATE_V73(scopes_admitted);
  THPSP8_ACCUMULATE_V73(scopes_rejected_capacity); THPSP8_ACCUMULATE_V73(scopes_closed_normal);
  THPSP8_ACCUMULATE_V73(scopes_closed_fault);
  THPSP8_ACCUMULATE_V73(barriers_entered); THPSP8_ACCUMULATE_V73(barriers_exited);
  THPSP8_ACCUMULATE_V73(suppressed_calls); THPSP8_ACCUMULATE_V73(dispatch_calls);
  THPSP8_ACCUMULATE_V73(outside_scope_ignored); THPSP8_ACCUMULATE_V73(foreign_ignored);
  THPSP8_ACCUMULATE_V73(unrelated_ignored); THPSP8_ACCUMULATE_V73(target_key_matches);
  THPSP8_ACCUMULATE_V73(target_returned); THPSP8_ACCUMULATE_V73(target_faulted);
  THPSP8_ACCUMULATE_V73(later_key_matches); THPSP8_ACCUMULATE_V73(later_returned);
  THPSP8_ACCUMULATE_V73(later_faulted); THPSP8_ACCUMULATE_V73(wrong_key_faults);
  THPSP8_ACCUMULATE_V73(duplicate_faults); THPSP8_ACCUMULATE_V73(order_faults);
  THPSP8_ACCUMULATE_V73(outer_original_attempts); THPSP8_ACCUMULATE_V73(outer_original_returns);
  THPSP8_ACCUMULATE_V73(outer_original_faults); THPSP8_ACCUMULATE_V73(outer_original_inflight);
  THPSP8_ACCUMULATE_V73(dispatch_original_attempts); THPSP8_ACCUMULATE_V73(dispatch_original_returns);
  THPSP8_ACCUMULATE_V73(dispatch_original_faults); THPSP8_ACCUMULATE_V73(dispatch_original_inflight);
  THPSP8_ACCUMULATE_V73(records_published); THPSP8_ACCUMULATE_V73(records_rejected);
  if (after.arithmetic_faults < before.arithmetic_faults)
    SaturatingFault(t.arithmetic_faults);
  else {
    const auto delta = after.arithmetic_faults - before.arithmetic_faults;
    if (delta > std::numeric_limits<std::uint64_t>::max() - t.arithmetic_faults)
      t.arithmetic_faults = std::numeric_limits<std::uint64_t>::max();
    else
      t.arithmetic_faults += delta;
  }
#undef THPSP8_ACCUMULATE_V73
  if (after_depth >= before_depth) {
    const auto delta = after_depth-before_depth;
    if (delta > std::numeric_limits<std::size_t>::max() -
                    owner->dispatch_window_v73_capture_active_depth_) {
      owner->dispatch_window_v73_capture_active_depth_ =
          std::numeric_limits<std::size_t>::max();
      SaturatingFault(t.arithmetic_faults);
    } else owner->dispatch_window_v73_capture_active_depth_ += delta;
  } else {
    const auto delta = before_depth-after_depth;
    if (delta > owner->dispatch_window_v73_capture_active_depth_) {
      owner->dispatch_window_v73_capture_active_depth_ = 0;
      SaturatingFault(t.arithmetic_faults);
    } else owner->dispatch_window_v73_capture_active_depth_ -= delta;
  }
  t.active_scopes = owner->dispatch_window_v73_capture_active_depth_;
}

bool TitleStateHooks::ObserveLinkedRestartLevelV57(
    RestartLevelV57ProducerLease &lease,
    restart_level_v57::Observation observation,
    restart_level_v57::ProducerToken producer_owner) noexcept {
  if (!lease)
    return false;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->restart_level_v57_ingress_mutex_);
  if (!owner->restart_level_v57_ingress_) {
    return owner->restart_level_v57_prebind_.Buffer(observation,
                                                    producer_owner) ==
           restart_level_v57::PrebindStatus::Buffered;
  }
  return owner->restart_level_v57_ingress_
             ->Submit(observation, producer_owner)
             .status == restart_level_v57::AdmissionStatus::Accepted;
}

void TitleStateHooks::AccumulateLinkedRestartLevelV57Capture(
    RestartLevelV57ProducerLease &lease,
    const restart_level_v57::CaptureCounters &before,
    const restart_level_v57::CaptureCounters &after,
    std::size_t before_active_depth,
    std::size_t after_active_depth) noexcept {
  if (!lease)
    return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->restart_level_v57_ingress_mutex_);
  auto &total = owner->restart_level_v57_capture_counters_;
#define THPSP8_ACCUMULATE_V57(field) total.field += after.field - before.field
  THPSP8_ACCUMULATE_V57(outer_calls);
  THPSP8_ACCUMULATE_V57(outer_qualified);
  THPSP8_ACCUMULATE_V57(outer_unqualified);
  THPSP8_ACCUMULATE_V57(scopes_requested);
  THPSP8_ACCUMULATE_V57(scopes_admitted);
  THPSP8_ACCUMULATE_V57(scopes_rejected_capacity);
  THPSP8_ACCUMULATE_V57(scopes_closed_normal);
  THPSP8_ACCUMULATE_V57(scopes_discarded_fault);
  THPSP8_ACCUMULATE_V57(correlation_barriers_entered);
  THPSP8_ACCUMULATE_V57(correlation_barriers_exited);
  THPSP8_ACCUMULATE_V57(correlation_overflow_entered);
  THPSP8_ACCUMULATE_V57(correlation_overflow_exited);
  THPSP8_ACCUMULATE_V57(correlation_overflow_depth);
  THPSP8_ACCUMULATE_V57(correlation_overflow_peak);
  THPSP8_ACCUMULATE_V57(consumer_calls_suppressed);
  THPSP8_ACCUMULATE_V57(consumer_calls);
  THPSP8_ACCUMULATE_V57(consumer_observed);
  THPSP8_ACCUMULATE_V57(consumer_unrelated_lr_ignored);
  THPSP8_ACCUMULATE_V57(consumer_outside_scope_ignored);
  THPSP8_ACCUMULATE_V57(consumer_foreign_ignored);
  THPSP8_ACCUMULATE_V57(duplicate_faults);
  THPSP8_ACCUMULATE_V57(outer_original_attempts);
  THPSP8_ACCUMULATE_V57(outer_original_returns);
  THPSP8_ACCUMULATE_V57(outer_original_faults);
  THPSP8_ACCUMULATE_V57(outer_original_inflight);
  THPSP8_ACCUMULATE_V57(consumer_original_attempts);
  THPSP8_ACCUMULATE_V57(consumer_original_returns);
  THPSP8_ACCUMULATE_V57(consumer_original_faults);
  THPSP8_ACCUMULATE_V57(consumer_original_inflight);
  THPSP8_ACCUMULATE_V57(records_published);
  THPSP8_ACCUMULATE_V57(records_rejected);
#undef THPSP8_ACCUMULATE_V57
  if (after_active_depth >= before_active_depth) {
    owner->restart_level_v57_capture_active_depth_ +=
        after_active_depth - before_active_depth;
  } else {
    owner->restart_level_v57_capture_active_depth_ -=
        before_active_depth - after_active_depth;
  }
}

TitleStateHooks::NotifyBailDoneV58ProducerLease
TitleStateHooks::AcquireLinkedNotifyBailDoneV58Producer() noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  return owner && lease
             ? NotifyBailDoneV58ProducerLease(owner, std::move(lease))
             : NotifyBailDoneV58ProducerLease{};
}

bool TitleStateHooks::ObserveLinkedNotifyBailDoneV58(
    NotifyBailDoneV58ProducerLease &lease,
    notify_bail_done_v58::Observation observation,
    notify_bail_done_v58::ProducerToken producer_owner) noexcept {
  if (!lease)
    return false;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->notify_bail_done_v58_ingress_mutex_);
  if (!owner->notify_bail_done_v58_ingress_) {
    return owner->notify_bail_done_v58_prebind_.Buffer(observation,
                                                       producer_owner) ==
           notify_bail_done_v58::PrebindStatus::Buffered;
  }
  return owner->notify_bail_done_v58_ingress_
             ->Submit(observation, producer_owner)
             .status == notify_bail_done_v58::AdmissionStatus::Accepted;
}

void TitleStateHooks::AccumulateLinkedNotifyBailDoneV58Capture(
    NotifyBailDoneV58ProducerLease &lease,
    const notify_bail_done_v58::CaptureCounters &before,
    const notify_bail_done_v58::CaptureCounters &after) noexcept {
  if (!lease)
    return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->notify_bail_done_v58_ingress_mutex_);
  auto &total = owner->notify_bail_done_v58_capture_counters_;
#define THPSP8_ACCUMULATE_V58(field) total.field += after.field - before.field
  THPSP8_ACCUMULATE_V58(calls);
  THPSP8_ACCUMULATE_V58(expected_direct);
  THPSP8_ACCUMULATE_V58(other_callers);
  THPSP8_ACCUMULATE_V58(input_r3_zero);
  THPSP8_ACCUMULATE_V58(input_r3_nonzero);
  THPSP8_ACCUMULATE_V58(script_zero);
  THPSP8_ACCUMULATE_V58(script_nonzero);
  THPSP8_ACCUMULATE_V58(original_attempts);
  THPSP8_ACCUMULATE_V58(original_returns);
  THPSP8_ACCUMULATE_V58(original_faults);
  THPSP8_ACCUMULATE_V58(original_inflight);
  THPSP8_ACCUMULATE_V58(return_exact_one);
  THPSP8_ACCUMULATE_V58(return_other);
  THPSP8_ACCUMULATE_V58(records_published);
  THPSP8_ACCUMULATE_V58(records_rejected);
  THPSP8_ACCUMULATE_V58(sink_faults);
#undef THPSP8_ACCUMULATE_V58
}

TitleStateHooks::ViewportRegistryMembershipV59ProducerLease
TitleStateHooks::AcquireLinkedViewportRegistryMembershipV59Producer() noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  return owner && lease
             ? ViewportRegistryMembershipV59ProducerLease(owner,
                                                          std::move(lease))
             : ViewportRegistryMembershipV59ProducerLease{};
}

void TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Insertion(
    ViewportRegistryMembershipV59ProducerLease &lease,
    viewport_registry_membership_v59::Observation observation,
    viewport_registry_membership_v59::PrivateInsertion insertion,
    viewport_registry_membership_v59::ProducerToken producer) noexcept {
  namespace v59 = viewport_registry_membership_v59;
  if (!lease || lease.owner_ == nullptr)
    return;
  auto *owner = lease.owner_;
  bool trace_now = false;
  std::lock_guard lock(owner->viewport_registry_membership_v59_ingress_mutex_);
  auto &bridge = owner->viewport_registry_membership_v59_bridge_counters_;
  ++bridge.observations;
  if (owner->core_ && owner->core_->trace_recorder) {
    trace_now = true;
  } else if (owner->viewport_registry_membership_v59_pretrace_size_ <
             owner->viewport_registry_membership_v59_pretrace_.size()) {
    owner->viewport_registry_membership_v59_pretrace_[
        owner->viewport_registry_membership_v59_pretrace_size_++] =
        observation;
  }
  if (trace_now)
    owner->core_->trace_recorder
        ->ViewportRegistryMembershipV59ObservationObserved(observation);
  if (!observation.usable) {
    ++bridge.unusable_observations;
    return;
  }
  if (observation.relation_usable)
    ++bridge.producer_relation_usable;
  else
    ++bridge.producer_relation_unusable;
  ++bridge.usable_insertions;
  const v59::InsertionInput input{
      .node = insertion.node,
      .owner = insertion.owner,
      .producer = producer,
      .complete = true,
      .relation_token = insertion.relation_token,
      .relation_usable = observation.relation_usable,
      .generation_tuple = insertion.descriptor_tuple,
      .tuple_status = insertion.tuple_status,
  };
  bool accepted = false;
  if (!owner->viewport_registry_membership_v59_ingress_) {
    ++bridge.prebind_attempts;
    const auto result = owner->viewport_registry_membership_v59_prebind_.Buffer(
        std::span<const v59::InsertionInput>(&input, 1));
    accepted = result.status == v59::PrebindStatus::Buffered &&
               result.count == 1;
  } else {
    ++bridge.direct_ingress_attempts;
    (void)owner->viewport_registry_membership_v59_ingress_->AdmitInsertions(
        std::span<const v59::InsertionInput>(&input, 1));
    // Transport acceptance means the complete private envelope reached the
    // owner-bound ingress. Its semantic admission/rejection is accounted by
    // the ingress itself and must not be conflated with bridge loss.
    accepted = true;
  }
  if (accepted)
    ++bridge.transport_accepts;
  else
    ++bridge.transport_rejections;
}

void TitleStateHooks::ObserveLinkedViewportRegistryMembershipV59Collector(
    ViewportRegistryMembershipV59ProducerLease &lease,
    std::span<const camera_collector::PrivateRemovalEnvelope> removals,
    viewport_registry_membership_v59::BoundaryOwnerToken producer) noexcept {
  namespace v59 = viewport_registry_membership_v59;
  if (!lease || lease.owner_ == nullptr)
    return;
  // One sentinel beyond ingress capacity permits an arbitrary oversized
  // borrowed span to be rejected as one batch without allocating in this
  // noexcept bridge or partially forwarding its prefix.
  std::array<v59::CollectorRemovalInput, v59::Ingress::kActiveCapacity + 1>
      batch{};
  const auto count = std::min(removals.size(), batch.size());
  for (std::size_t index = 0; index < count; ++index) {
    const auto &input = removals[index];
    const auto &value = input.observation;
    batch[index] = {
        .node = input.private_node,
        .owner = input.private_owner,
        .producer = producer,
        .envelope_complete =
            value.status == camera_collector::RemovalStatus::Complete &&
            value.clear_returned && value.teardown_clear_returned &&
            value.teardown_returned && value.allocator_returned &&
            value.postcondition_known && value.node_absent_post,
        .relation_token = input.relation_token,
        .relation_complete = input.relation_status ==
                             camera_collector::RelationStatus::Complete,
        .generation_tuple = input.descriptor_tuple,
        .tuple_status = input.tuple_status,
    };
  }
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->viewport_registry_membership_v59_ingress_mutex_);
  auto &bridge = owner->viewport_registry_membership_v59_bridge_counters_;
  if (!owner->viewport_registry_membership_v59_ingress_ && removals.empty()) {
    // Empty sweeps before the first proven owner carry no membership fact and
    // have nothing to retain or reconcile. Keep true absence neutral.
    return;
  }
  ++bridge.collector_batches;
  bridge.collector_candidates += removals.size();
  for (const auto &removal : removals) {
    if (removal.relation_status == camera_collector::RelationStatus::Complete)
      ++bridge.collector_relation_complete;
    else
      ++bridge.collector_relation_incomplete;
  }
  if (!owner->viewport_registry_membership_v59_ingress_) {
    // A collector before the first proven boundary cannot close a generation
    // or be safely replayed later. Preserve its batch/candidate activity while
    // retaining no private identity: the deliberate bridge/ingress mismatch
    // makes schema 51 fail closed instead of silently inventing a lifetime.
    ++bridge.unbound_nonempty_collector_batches;
    return;
  }
  (void)owner->viewport_registry_membership_v59_ingress_->AdmitRemovals(
      std::span<const v59::CollectorRemovalInput>(batch.data(), count));
}

void TitleStateHooks::ObserveLinkedAllocatorReuseV63Producer(
    ViewportRegistryMembershipV59ProducerLease &lease,
    producer_allocator_capture_v63::ScopeSnapshot capture,
    viewport_registry_membership_v59::Observation observation,
    viewport_registry_membership_v59::PrivateInsertion insertion,
    viewport_registry_membership_v59::ProducerToken producer,
    bool allocator_scope_attempted) noexcept {
  if (!lease || lease.owner_ == nullptr) return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->viewport_registry_membership_v59_ingress_mutex_);
  auto &bridge = owner->allocator_reuse_v63_bridge_counters_;
  bool allocator_owner_restart_authorized = false;
  if (allocator_scope_attempted) {
#define V63_ADD(field) bridge.producer_capture.field += capture.counters.field
    V63_ADD(calls); V63_ADD(complete); V63_ADD(null_results); V63_ADD(foreign);
    V63_ADD(missing_scope); V63_ADD(nested); V63_ADD(duplicate);
    V63_ADD(overflow); V63_ADD(order); V63_ADD(original_threw);
#undef V63_ADD
    ++bridge.producer_scopes;
    if (capture.state != producer_allocator_capture_v63::State::Complete) {
      ++bridge.producer_scope_rejected;
    } else if (!observation.usable) {
      ++bridge.producer_v59_unusable;
    } else if (capture.allocation == 0 ||
               insertion.owner != capture.allocation) {
      ++bridge.producer_allocation_mismatch;
    } else if (owner->allocator_reuse_v63_sidecar_) {
      const auto result =
          owner->allocator_reuse_v63_sidecar_->ObserveAllocationWithLineage(
              {.owner = capture.allocation, .producer = producer});
      allocator_owner_restart_authorized = result.known_lineage_reuse;
    }
  }

  // V66 composes the already-returned retail producer, the ended exact
  // allocator scope, and V59 admission under one owner lock. The private
  // authorization is synchronous and is never retained in prebind storage.
  namespace v59 = viewport_registry_membership_v59;
  auto &registry_bridge = owner->viewport_registry_membership_v59_bridge_counters_;
  ++registry_bridge.observations;
  bool trace_now = false;
  if (owner->core_ && owner->core_->trace_recorder) {
    trace_now = true;
  } else if (owner->viewport_registry_membership_v59_pretrace_size_ <
             owner->viewport_registry_membership_v59_pretrace_.size()) {
    owner->viewport_registry_membership_v59_pretrace_[
        owner->viewport_registry_membership_v59_pretrace_size_++] = observation;
  }
  if (trace_now)
    owner->core_->trace_recorder
        ->ViewportRegistryMembershipV59ObservationObserved(observation);
  if (!observation.usable) {
    ++registry_bridge.unusable_observations;
    return;
  }
  if (observation.relation_usable)
    ++registry_bridge.producer_relation_usable;
  else
    ++registry_bridge.producer_relation_unusable;
  ++registry_bridge.usable_insertions;
  const v59::InsertionInput input{
      .node = insertion.node,
      .owner = insertion.owner,
      .producer = producer,
      .complete = true,
      .relation_token = insertion.relation_token,
      .relation_usable = observation.relation_usable,
      .allocator_owner_restart_authorized =
          allocator_owner_restart_authorized,
      .generation_tuple = insertion.descriptor_tuple,
      .tuple_status = insertion.tuple_status,
  };
  bool accepted = false;
  if (!owner->viewport_registry_membership_v59_ingress_) {
    ++registry_bridge.prebind_attempts;
    auto buffered = input;
    buffered.allocator_owner_restart_authorized = false;
    const auto result = owner->viewport_registry_membership_v59_prebind_.Buffer(
        std::span<const v59::InsertionInput>(&buffered, 1));
    accepted = result.status == v59::PrebindStatus::Buffered &&
               result.count == 1;
  } else {
    ++registry_bridge.direct_ingress_attempts;
    (void)owner->viewport_registry_membership_v59_ingress_->AdmitInsertions(
        std::span<const v59::InsertionInput>(&input, 1));
    accepted = true;
  }
  if (accepted)
    ++registry_bridge.transport_accepts;
  else
    ++registry_bridge.transport_rejections;
}

void TitleStateHooks::ObserveLinkedAllocatorReuseV63Collector(
    ViewportRegistryMembershipV59ProducerLease &lease,
    std::span<const camera_collector::PrivateRemovalEnvelope> removals,
    viewport_registry_membership_v59::BoundaryOwnerToken producer) noexcept {
  if (!lease || lease.owner_ == nullptr) return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->viewport_registry_membership_v59_ingress_mutex_);
  auto &bridge = owner->allocator_reuse_v63_bridge_counters_;
  for (const auto &removal : removals) {
    ++bridge.collector_candidates;
    const auto index = static_cast<std::size_t>(removal.object_free_status);
    if (index < bridge.collector_status.size()) ++bridge.collector_status[index];
    if (!removal.object_free_complete) continue;
    ++bridge.collector_complete;
    if (owner->allocator_reuse_v63_sidecar_)
      (void)owner->allocator_reuse_v63_sidecar_->ObserveFree(
          {.owner = removal.private_owner, .producer = producer});
  }
}

void TitleStateHooks::ObserveLinkedCameraRegistryProducerWithV59Lease(
    ViewportRegistryMembershipV59ProducerLease &lease,
    camera_registry_producer::Observation observation,
    std::uint32_t private_owner,
    camera_registry_producer::BoundaryOwnerToken producer_owner) noexcept {
  if (!lease || lease.owner_ == nullptr)
    return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->camera_continuity_ingress_mutex_);
  if (!owner->camera_continuity_ingress_) {
    auto &counters = owner->camera_continuity_prebind_counters_;
    ++counters.observed;
    if (owner->camera_continuity_prebind_size_ <
        owner->camera_continuity_prebind_.size()) {
      owner->camera_continuity_prebind_
          [owner->camera_continuity_prebind_size_++] = {
              observation, private_owner, producer_owner};
      ++counters.retained;
      ++counters.pending;
    } else {
      ++counters.lost;
      ++counters.overflow;
      counters.integrity = false;
    }
    return;
  }
  owner->camera_continuity_ingress_->SubmitRegistryProducer(
      observation, private_owner, producer_owner);
}

void TitleStateHooks::ObserveLinkedCameraCollectorWithV59Lease(
    ViewportRegistryMembershipV59ProducerLease &lease,
    camera_collector::SweepObservation sweep,
    std::span<const camera_collector::PrivateRemovalEnvelope> removals,
    camera_continuity::BoundaryOwner producer_owner) noexcept {
  if (!lease || lease.owner_ == nullptr)
    return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->camera_continuity_ingress_mutex_);
  if (!owner->camera_continuity_ingress_) {
    owner->camera_continuity_unbound_owner_rejections_.fetch_add(
        1, std::memory_order_acq_rel);
    return;
  }
  (void)owner->camera_continuity_ingress_->SubmitCollectorBatch(
      sweep, removals, producer_owner);
}

void TitleStateHooks::ObserveLinkedCameraAssignment(
    camera_assignment::Observation observation,
    camera_assignment::BoundaryOwnerToken producer_owner) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (!owner || !lease)
    return;
  std::lock_guard lock(owner->camera_assignment_ingress_mutex_);
  if (!owner->camera_assignment_ingress_) {
    owner->camera_assignment_unbound_owner_rejections_.fetch_add(
        1, std::memory_order_acq_rel);
    return;
  }
  (void)owner->camera_assignment_ingress_->Submit(observation, producer_owner);
}

void TitleStateHooks::ObserveLinkedCameraContinuity(
    camera_lifecycle::Observation observation, std::uint32_t private_owner,
    camera_continuity::CheckedSlot private_pre,
    camera_continuity::CheckedSlot private_post,
    std::uint32_t private_requested,
    camera_continuity::BoundaryOwner producer_owner) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (!owner || !lease)
    return;
  std::lock_guard lock(owner->camera_continuity_ingress_mutex_);
  if (!owner->camera_continuity_ingress_) {
    owner->camera_continuity_unbound_owner_rejections_.fetch_add(
        1, std::memory_order_acq_rel);
    if (observation.kind == camera_lifecycle::OuterKind::Assignment) {
      owner->camera_assignment_unbound_owner_rejections_.fetch_add(
          1, std::memory_order_acq_rel);
    }
    return;
  }
  const auto continuity_admission = owner->camera_continuity_ingress_->Submit(
      observation, private_owner, private_pre, private_post, private_requested,
      producer_owner);
  if (observation.kind == camera_lifecycle::OuterKind::Assignment) {
    std::lock_guard assignment_lock(owner->camera_assignment_ingress_mutex_);
    camera_assignment::Admission assignment_admission{
        camera_assignment::AdmissionStatus::QueueFull, 0};
    if (!owner->camera_assignment_ingress_) {
      owner->camera_assignment_unbound_owner_rejections_.fetch_add(
          1, std::memory_order_acq_rel);
    } else {
      assignment_admission = owner->camera_assignment_ingress_->Submit(
          {.caller = LegacyAssignmentCaller(observation.caller),
           .kind = LegacyAssignmentKind(private_pre, private_post,
                                        private_requested),
           .owner_present = observation.owner_present,
           .requested_present = private_requested != 0,
           .pre_read_valid = private_pre.valid,
           .post_read_valid = private_post.valid,
           .retail_postcondition_match = observation.postcondition_match},
          producer_owner);
    }
    const auto continuity_class =
        continuity_admission.status == camera_continuity::AdmitStatus::Accepted
            ? 0
        : continuity_admission.status == camera_continuity::AdmitStatus::Full
            ? 1
            : 2;
    const auto assignment_class =
        assignment_admission.status ==
                camera_assignment::AdmissionStatus::Accepted
            ? 0
        : assignment_admission.status ==
                  camera_assignment::AdmissionStatus::QueueFull
            ? 1
            : 2;
    if (continuity_class != assignment_class) {
      owner->camera_assignment_correlation_losses_.fetch_add(
          1, std::memory_order_acq_rel);
    }
  }
}

void TitleStateHooks::ObserveLinkedCameraRegistryProducer(
    camera_registry_producer::Observation observation,
    std::uint32_t private_owner,
    camera_registry_producer::BoundaryOwnerToken producer_owner) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (!owner || !lease)
    return;
  std::lock_guard lock(owner->camera_continuity_ingress_mutex_);
  if (!owner->camera_continuity_ingress_) {
    auto &counters = owner->camera_continuity_prebind_counters_;
    ++counters.observed;
    if (owner->camera_continuity_prebind_size_ <
        owner->camera_continuity_prebind_.size()) {
      owner->camera_continuity_prebind_
          [owner->camera_continuity_prebind_size_++] = {
              observation, private_owner, producer_owner};
      ++counters.retained;
      ++counters.pending;
    } else {
      ++counters.lost;
      ++counters.overflow;
      counters.integrity = false;
    }
    return;
  }
  owner->camera_continuity_ingress_->SubmitRegistryProducer(
      observation, private_owner, producer_owner);
}

main_handoff::ReportDisposition
TitleStateHooks::ObserveLinkedMainHandoffCompleted(
    main_handoff::Evidence evidence) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner != nullptr)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (owner == nullptr)
    return main_handoff::ReportDisposition::Unavailable;
  if (!lease)
    return main_handoff::ReportDisposition::Rejected;
  std::lock_guard lock(owner->main_handoff_ingress_mutex_);
  const auto admission = owner->main_handoff_ingress_.SubmitEvidence(evidence);
  return admission.status == main_handoff::AdmissionStatus::Accepted
             ? main_handoff::ReportDisposition::Accepted
             : main_handoff::ReportDisposition::Rejected;
}

main_tail_task_visit::ReportDisposition
TitleStateHooks::ObserveLinkedMainTailTaskVisitCompleted(
    main_tail_task_visit::Evidence evidence) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner != nullptr)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (owner == nullptr)
    return main_tail_task_visit::ReportDisposition::Unavailable;
  if (!lease)
    return main_tail_task_visit::ReportDisposition::Rejected;
  std::lock_guard lock(owner->main_tail_task_visit_ingress_mutex_);
  const auto admission =
      owner->main_tail_task_visit_ingress_.SubmitEvidence(evidence);
  return admission.status == main_tail_task_visit::AdmissionStatus::Accepted
             ? main_tail_task_visit::ReportDisposition::Accepted
             : main_tail_task_visit::ReportDisposition::Rejected;
}

TitleStateHooks::CollectorProducerLease
TitleStateHooks::AcquireLinkedCameraCollectorProducer() noexcept {
  std::lock_guard owner_lock(g_wrapper_owner_mutex);
  auto *owner = g_wrapper_owner.load(std::memory_order_acquire);
  if (owner == nullptr)
    return {};
  auto lease = owner->producer_gate_.TryAcquire();
  return lease ? CollectorProducerLease(owner, std::move(lease))
               : CollectorProducerLease{};
}

TitleStateHooks::FrontendWitnessProducerLease
TitleStateHooks::AcquireLinkedFrontendWitnessProducer() noexcept {
  std::lock_guard owner_lock(g_wrapper_owner_mutex);
  auto *owner = g_wrapper_owner.load(std::memory_order_acquire);
  if (owner == nullptr)
    return {};
  auto lease = owner->producer_gate_.TryAcquire();
  return lease ? FrontendWitnessProducerLease(owner, std::move(lease))
               : FrontendWitnessProducerLease{};
}

std::uint64_t TitleStateHooks::CaptureLinkedFrontendWitness(
    FrontendWitnessProducerLease &lease,
    const frontend_readiness::CaptureOps &ops, void *guest_context,
    std::uint8_t *base, std::uint32_t link_register,
    std::uint32_t entry_receiver,
    frontend_readiness::ProducerToken private_producer) {
  // A stale/unavailable route remains a transparent retail fallback. It must
  // not touch per-owner capture state or publish diagnostic evidence.
  if (!lease || lease.owner_ == nullptr)
    return ops.original(ops.original_context, guest_context, base);
  return lease.owner_->frontend_witness_capture_.Capture(
      ops, guest_context, base, link_register, entry_receiver,
      private_producer);
}

TitleStateHooks::DispatcherWrapperTransaction
TitleStateHooks::AcquireLinkedDispatcherWrapperTransaction(
    std::uint32_t lr) noexcept {
  const auto lr_class = lr == camera_collector::kCollectorDerivedDestructorLr
                            ? trace::DispatcherWrapperLrClass::ExpectedCollector
                            : trace::DispatcherWrapperLrClass::Other;

  std::lock_guard owner_lock(g_wrapper_owner_mutex);
  auto *owner = g_wrapper_owner.load(std::memory_order_acquire);
  if (owner == nullptr)
    return {};
  auto lease = owner->producer_gate_.TryAcquire();
  if (!lease)
    return {};
  {
    std::lock_guard counters_lock(owner->dispatcher_wrapper_counters_mutex_);
    ++owner->dispatcher_wrapper_counters_.entries;
    switch (lr_class) {
    case trace::DispatcherWrapperLrClass::ExpectedCollector:
      ++owner->dispatcher_wrapper_counters_.expected_collector_entries;
      break;
    case trace::DispatcherWrapperLrClass::KnownDirect:
      ++owner->dispatcher_wrapper_counters_.known_direct_entries;
      break;
    case trace::DispatcherWrapperLrClass::Other:
      ++owner->dispatcher_wrapper_counters_.other_entries;
      break;
    }
  }
  return DispatcherWrapperTransaction(owner, std::move(lease));
}

void TitleStateHooks::DispatcherWrapperTransaction::RetailReturned() noexcept {
  if (!*this || retail_returned_)
    return;
  std::lock_guard lock(owner_->dispatcher_wrapper_counters_mutex_);
  ++owner_->dispatcher_wrapper_counters_.returns;
  retail_returned_ = true;
}

void TitleStateHooks::ObserveLinkedCameraCollector(
    CollectorProducerLease &lease, camera_collector::SweepObservation sweep,
    std::span<const camera_collector::PrivateRemovalEnvelope> removals,
    camera_continuity::BoundaryOwner producer_owner) noexcept {
  // The outer collector wrapper acquired this lease before its pre-scan. Do
  // not reacquire the gate here: shutdown must treat the entire retail
  // transaction, including nested callbacks and this synchronous copy, as one
  // admitted producer scope.
  if (!lease || lease.owner_ == nullptr)
    return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->camera_continuity_ingress_mutex_);
  if (!owner->camera_continuity_ingress_) {
    owner->camera_continuity_unbound_owner_rejections_.fetch_add(
        1, std::memory_order_acq_rel);
    return;
  }
  (void)owner->camera_continuity_ingress_->SubmitCollectorBatch(
      sweep, removals, producer_owner);
}

void TitleStateHooks::ObserveLinkedFrontendWitness(
    FrontendWitnessProducerLease &lease,
    frontend_readiness::WitnessEvidence evidence,
    frontend_readiness::ProducerToken private_producer) noexcept {
  // The natural-call wrapper owns the lease across both retail execution and
  // synchronous observation. Do not reacquire: shutdown must wait until the
  // borrowed evidence has either reached ingress or been rejected pre-owner.
  if (!lease || lease.owner_ == nullptr)
    return;
  auto *owner = lease.owner_;
  std::lock_guard lock(owner->frontend_witness_ingress_mutex_);
  if (!owner->frontend_witness_ingress_) {
    auto &counters = owner->frontend_witness_prebind_counters_;
    ++counters.observed;
    if (!owner->frontend_witness_prebind_) {
      owner->frontend_witness_prebind_ =
          FrontendWitnessPrebindEnvelope{evidence, private_producer};
      ++counters.retained;
      counters.pending = 1;
    } else {
      ++counters.overflow;
    }
    return;
  }
  (void)owner->frontend_witness_ingress_->Submit(evidence, private_producer);
}

void TitleStateHooks::ObserveLinkedSkaterRegistry(
    skater::RegistryObservation observation,
    skater::PrivateRegistryEnvelope envelope) noexcept {
  TitleStateHooks *owner = nullptr;
  ProducerGate::Lease lease;
  {
    std::lock_guard owner_lock(g_wrapper_owner_mutex);
    owner = g_wrapper_owner.load(std::memory_order_acquire);
    if (owner)
      lease = owner->producer_gate_.TryAcquire();
  }
  if (!owner || !lease)
    return;
  std::lock_guard lock(owner->skater_ingress_mutex_);
  if (!owner->skater_ingress_) {
    owner->skater_unbound_owner_rejections_.fetch_add(
        1, std::memory_order_acq_rel);
    return;
  }
  (void)owner->skater_ingress_->Submit(observation, envelope);
}

void TitleStateHooks::BeginShutdown() noexcept {
  auto expected = ShutdownState::Running;
  if (!shutdown_state_.compare_exchange_strong(expected, ShutdownState::Closing,
                                               std::memory_order_acq_rel,
                                               std::memory_order_acquire)) {
    if (expected == ShutdownState::Closed)
      return;
    std::unique_lock lock(shutdown_mutex_);
    shutdown_cv_.wait(lock, [this] {
      return shutdown_state_.load(std::memory_order_acquire) ==
             ShutdownState::Closed;
    });
    return;
  }

  ObserveShutdownLifecycle(
      {trace::ShutdownLifecycleStage::ShutdownClaimWon,
       trace::ShutdownLifecycleActor::HooksShutdown});

  // Capture sealing is a non-blocking publication barrier. It prevents new
  // coordinator/writer scopes from joining this generation but deliberately
  // does not wait for a scope already active in retail code.
  if (main_handoff_epoch_owned_)
    main_handoff::SealCaptureEpoch();
  if (main_tail_task_visit_epoch_owned_)
    main_tail_task_visit::SealCaptureEpoch();

  // Seal first, then wait for every callback admitted before the seal. Producer
  // evidence scope linearizes at this seal: post-seal attempts do not reach an
  // ingress and therefore do not mutate its rejected/counter state. Only the
  // completed barrier may close and snapshot ingress.
  producer_gate_.SealAndWait();
  // The lock-free capture facade is process-lifetime state, so isolate only
  // observations made during this hooks owner's lifetime. Saturating,
  // reset-aware subtraction is delegated to the capture module; a regressive
  // snapshot returns delta_valid=false and therefore fails the trace gate
  // closed rather than wrapping into apparently coherent counts.
  main_handoff_terminal_capture_delta_ = main_handoff::DeltaCaptureCounters(
      main_handoff::SnapshotCaptureCounters(), main_handoff_capture_baseline_);
  if (!main_handoff_epoch_owned_)
    main_handoff_terminal_capture_delta_.delta_valid = false;
  main_tail_task_visit_terminal_capture_delta_ =
      main_tail_task_visit::DeltaCounters(
          main_tail_task_visit::SnapshotCounters(),
          main_tail_task_visit_capture_baseline_);
  if (!main_tail_task_visit_epoch_owned_)
    main_tail_task_visit_terminal_capture_delta_.delta_valid = false;
  ObserveShutdownLifecycle(
      {trace::ShutdownLifecycleStage::ProducerGateSealed,
       trace::ShutdownLifecycleActor::HooksShutdown});

  // A natural-call witness has no semantic state authority and cannot be
  // replayed after shutdown. Atomically seal its ingress, censor any retained
  // capacity-one item, and freeze exact pointer-free terminal accounting.
  {
    std::lock_guard lock(frontend_witness_ingress_mutex_);
    frontend_witness_terminal_snapshot_ = {};
    frontend_witness_terminal_snapshot_.terminal = true;
    frontend_witness_terminal_snapshot_.capture =
        frontend_witness_capture_.Snapshot();
    frontend_witness_terminal_snapshot_.winner = frontend_witness_winner_;
    frontend_witness_terminal_snapshot_.last_drain =
        frontend_witness_last_drain_;
    if (frontend_witness_prebind_) {
      frontend_witness_prebind_.reset();
      ++frontend_witness_prebind_counters_.shutdown_censored;
      frontend_witness_prebind_counters_.pending = 0;
    }
    auto &prebind = frontend_witness_prebind_counters_;
    prebind.observation_partition_valid =
        prebind.observed == prebind.retained + prebind.overflow;
    prebind.retention_balance_valid =
        prebind.retained ==
        prebind.replayed + prebind.shutdown_censored + prebind.pending;
    frontend_witness_terminal_snapshot_.prebind = prebind;
    if (frontend_witness_ingress_) {
      (void)frontend_witness_ingress_->CloseAndCancelForShutdown();
      frontend_witness_terminal_snapshot_.ingress_bound = true;
      frontend_witness_terminal_snapshot_.counters =
          frontend_witness_ingress_->Counters();
    }
  }

  // No producer can mutate continuity ingress beyond this point. Preserve all
  // accepted evidence that arrived after the last real boundary by draining
  // it with the exact owner already proven and latched by that boundary. A
  // missing owner is not authority to invent one: Close() below will retain
  // the pending count as terminally incomplete in that case.
  std::array<camera_continuity::Evidence,
             camera_continuity::Ingress::kCapacity>
      camera_continuity_terminal_observations{};
  std::size_t camera_continuity_terminal_drained = 0;
  const auto terminal_owner = static_cast<camera_continuity::BoundaryOwner>(
      boundary_owner_.load(std::memory_order_acquire));
  std::array<level_launch::Evidence, level_launch::Ingress::kCapacity>
      level_launch_terminal_observations{};
  std::size_t level_launch_terminal_count = 0;
  {
    std::lock_guard lock(level_launch_ingress_mutex_);
    if (terminal_owner != 0 && level_launch_ingress_) {
      const auto drain = level_launch_ingress_->Drain(
          terminal_owner, level_launch_terminal_observations);
      if (drain.status == level_launch::DrainStatus::Drained)
        level_launch_terminal_count = drain.count;
    }
    level_launch_prebind_.Close();
    if (level_launch_ingress_)
      level_launch_ingress_->Close();
    level_launch_terminal_snapshot_ = {
        .ingress_bound = level_launch_ingress_.has_value(),
        .ingress_closed = level_launch_ingress_ &&
                          level_launch_ingress_->Closed(),
        .pending = level_launch_ingress_ ? level_launch_ingress_->Pending()
                                        : level_launch_prebind_.Pending(),
        .capture = level_launch_capture_counters_.Snapshot(),
        .ingress = level_launch_ingress_
                       ? level_launch_ingress_->SnapshotCounters()
                       : level_launch::Counters{},
        .prebind = level_launch_prebind_.SnapshotCounters()};
  }
  if (level_launch_terminal_count != 0) {
    const auto batch = std::span<const level_launch::Evidence>(
        level_launch_terminal_observations.data(), level_launch_terminal_count);
    if (core_ && core_->trace_recorder) {
      core_->trace_recorder->LevelLaunchBatchObserved(
          trace::LevelLaunchRecordProvenance::TerminalOwnerDrain, batch,
          level_launch_terminal_snapshot_.ingress,
          level_launch_terminal_snapshot_.prebind);
    }
    if (level_launch_trace_.boundary_drained) {
      level_launch_trace_.boundary_drained(
          level_launch_trace_.context,
          LevelLaunchDrainProvenance::TerminalOwnerDrain, batch,
          level_launch_terminal_snapshot_.ingress,
          level_launch_terminal_snapshot_.prebind);
    }
  }
  if (core_ && core_->trace_recorder) {
    const auto& snapshot = level_launch_terminal_snapshot_;
    core_->trace_recorder->LevelLaunchTerminalSnapshot(
        snapshot.ingress_bound, snapshot.ingress_closed, snapshot.pending,
        snapshot.capture, snapshot.ingress, snapshot.prebind);
  }
  if (level_launch_trace_.terminal)
    level_launch_trace_.terminal(level_launch_trace_.context,
                                 level_launch_terminal_snapshot_);
  std::array<level_launch_followup::Evidence,
             level_launch_followup::Ingress::kCapacity>
      level_launch_followup_terminal_observations{};
  std::size_t level_launch_followup_terminal_count = 0;
  {
    std::lock_guard lock(level_launch_followup_ingress_mutex_);
    if (terminal_owner != 0 && level_launch_followup_ingress_) {
      const auto drain = level_launch_followup_ingress_->Drain(
          terminal_owner, level_launch_followup_terminal_observations);
      if (drain.status == level_launch_followup::DrainStatus::Drained)
        level_launch_followup_terminal_count = drain.count;
    }
    level_launch_followup_prebind_.Close();
    if (level_launch_followup_ingress_)
      level_launch_followup_ingress_->Close();
    level_launch_followup_terminal_snapshot_ = {
        .ingress_bound = level_launch_followup_ingress_.has_value(),
        .ingress_closed = level_launch_followup_ingress_ &&
                          level_launch_followup_ingress_->Closed(),
        .pending = level_launch_followup_ingress_
                       ? level_launch_followup_ingress_->Pending()
                       : level_launch_followup_prebind_.Pending(),
        .capture = level_launch_followup_capture_counters_.SnapshotCounters(),
        .ingress = level_launch_followup_ingress_
                       ? level_launch_followup_ingress_->SnapshotCounters()
                       : level_launch_followup::IngressCounters{},
        .prebind = level_launch_followup_prebind_.SnapshotCounters()};
  }
  if (level_launch_followup_terminal_count != 0) {
    const auto batch = std::span<const level_launch_followup::Evidence>(
        level_launch_followup_terminal_observations.data(),
        level_launch_followup_terminal_count);
    if (core_ && core_->trace_recorder) {
      core_->trace_recorder->LevelLaunchFollowupBatchObserved(
          trace::LevelLaunchRecordProvenance::TerminalOwnerDrain, batch,
          level_launch_followup_terminal_snapshot_.ingress,
          level_launch_followup_terminal_snapshot_.prebind);
    }
    if (level_launch_followup_trace_.boundary_drained) {
      level_launch_followup_trace_.boundary_drained(
          level_launch_followup_trace_.context,
          LevelLaunchDrainProvenance::TerminalOwnerDrain, batch,
          level_launch_followup_terminal_snapshot_.ingress,
          level_launch_followup_terminal_snapshot_.prebind);
    }
  }
  if (core_ && core_->trace_recorder) {
    const auto &snapshot = level_launch_followup_terminal_snapshot_;
    core_->trace_recorder->LevelLaunchFollowupTerminalObserved(
        snapshot.ingress_bound, snapshot.ingress_closed, snapshot.pending,
        snapshot.capture, snapshot.ingress, snapshot.prebind);
  }
  if (level_launch_followup_trace_.terminal) {
    level_launch_followup_trace_.terminal(
        level_launch_followup_trace_.context,
        level_launch_followup_terminal_snapshot_);
  }
  std::array<level_launch_core::Evidence,
             level_launch_core::Ingress::kCapacity>
      level_launch_core_terminal_observations{};
  std::size_t level_launch_core_terminal_count = 0;
  {
    std::lock_guard lock(level_launch_core_ingress_mutex_);
    if (terminal_owner != 0 && level_launch_core_ingress_) {
      const auto drain = level_launch_core_ingress_->Drain(
          terminal_owner, level_launch_core_terminal_observations);
      if (drain.status == level_launch_core::DrainStatus::Drained)
        level_launch_core_terminal_count = drain.count;
    }
    level_launch_core_prebind_.Close();
    if (level_launch_core_ingress_)
      level_launch_core_ingress_->Close();
    level_launch_core_terminal_snapshot_ = {
        .ingress_bound = level_launch_core_ingress_.has_value(),
        .ingress_closed = level_launch_core_ingress_ &&
                          level_launch_core_ingress_->Closed(),
        .pending = level_launch_core_ingress_
                       ? level_launch_core_ingress_->Pending()
                       : level_launch_core_prebind_.Pending(),
        .capture = level_launch_core_capture_counters_.SnapshotCounters(),
        .ingress = level_launch_core_ingress_
                       ? level_launch_core_ingress_->SnapshotCounters()
                       : level_launch_core::IngressCounters{},
        .prebind = level_launch_core_prebind_.SnapshotCounters()};
  }
  if (level_launch_core_terminal_count != 0) {
    const auto batch = std::span<const level_launch_core::Evidence>(
        level_launch_core_terminal_observations.data(),
        level_launch_core_terminal_count);
    if (core_ && core_->trace_recorder) {
      core_->trace_recorder->LevelLaunchCoreBatchObserved(
          trace::LevelLaunchRecordProvenance::TerminalOwnerDrain, batch,
          level_launch_core_terminal_snapshot_.ingress,
          level_launch_core_terminal_snapshot_.prebind);
    }
    if (level_launch_core_trace_.boundary_drained) {
      level_launch_core_trace_.boundary_drained(
          level_launch_core_trace_.context,
          LevelLaunchDrainProvenance::TerminalOwnerDrain, batch,
          level_launch_core_terminal_snapshot_.ingress,
          level_launch_core_terminal_snapshot_.prebind);
    }
  }
  if (core_ && core_->trace_recorder) {
    const auto &snapshot = level_launch_core_terminal_snapshot_;
    core_->trace_recorder->LevelLaunchCoreTerminalObserved(
        snapshot.ingress_bound, snapshot.ingress_closed, snapshot.pending,
        snapshot.capture, snapshot.ingress, snapshot.prebind);
  }
  if (level_launch_core_trace_.terminal) {
    level_launch_core_trace_.terminal(level_launch_core_trace_.context,
                                      level_launch_core_terminal_snapshot_);
  }
  std::array<level_launch_v55_branch::Evidence,
             level_launch_v55_branch::Ingress::kCapacity>
      level_launch_v55_branch_terminal_observations{};
  std::size_t level_launch_v55_branch_terminal_count = 0;
  {
    std::lock_guard lock(level_launch_v55_branch_ingress_mutex_);
    if (terminal_owner != 0 && level_launch_v55_branch_ingress_) {
      level_launch_v55_branch_terminal_count =
          level_launch_v55_branch_ingress_->Drain(
              terminal_owner, level_launch_v55_branch_terminal_observations);
    }
    level_launch_v55_branch_prebind_.Close();
    if (level_launch_v55_branch_ingress_)
      level_launch_v55_branch_ingress_->Close();
    level_launch_v55_branch_terminal_snapshot_ = {
        .ingress_bound = level_launch_v55_branch_ingress_.has_value(),
        .ingress_closed = level_launch_v55_branch_ingress_.has_value(),
        .capture_active_depth =
            level_launch_v55_branch_capture_active_depth_,
        .capture = level_launch_v55_branch_capture_counters_,
        .ingress = level_launch_v55_branch_ingress_
                       ? level_launch_v55_branch_ingress_->SnapshotCounters()
                       : level_launch_v55_branch::IngressCounters{},
        .prebind = level_launch_v55_branch_prebind_.SnapshotCounters()};
  }
  if (level_launch_v55_branch_terminal_count != 0 && core_ &&
      core_->trace_recorder) {
    core_->trace_recorder->LevelLaunchPredicateShapeBatchObserved(
        std::span<const level_launch_v55_branch::Evidence>(
            level_launch_v55_branch_terminal_observations.data(),
            level_launch_v55_branch_terminal_count),
        level_launch_v55_branch_terminal_snapshot_.ingress,
        level_launch_v55_branch_terminal_snapshot_.prebind);
  }
  if (core_ && core_->trace_recorder) {
    const auto &snapshot = level_launch_v55_branch_terminal_snapshot_;
    core_->trace_recorder->LevelLaunchPredicateShapeTerminalObserved(
        snapshot.ingress_bound, snapshot.ingress_closed,
        snapshot.capture_active_depth, snapshot.capture, snapshot.ingress,
        snapshot.prebind);
  }
  std::array<manager_slot_transfer_v56::Evidence,
             manager_slot_transfer_v56::Ingress::kCapacity>
      manager_slot_transfer_v56_terminal_observations{};
  std::size_t manager_slot_transfer_v56_terminal_count = 0;
  {
    std::lock_guard lock(manager_slot_transfer_v56_ingress_mutex_);
    if (terminal_owner != 0 && manager_slot_transfer_v56_ingress_) {
      manager_slot_transfer_v56_terminal_count =
          manager_slot_transfer_v56_ingress_->Drain(
              terminal_owner, manager_slot_transfer_v56_terminal_observations);
    }
    manager_slot_transfer_v56_prebind_.Close();
    if (manager_slot_transfer_v56_ingress_)
      manager_slot_transfer_v56_ingress_->Close();
    manager_slot_transfer_v56_terminal_snapshot_ = {
        .ingress_bound = manager_slot_transfer_v56_ingress_.has_value(),
        .capture = manager_slot_transfer_v56_capture_counters_,
        .ingress = manager_slot_transfer_v56_ingress_
                       ? manager_slot_transfer_v56_ingress_->SnapshotCounters()
                       : manager_slot_transfer_v56::IngressCounters{},
        .prebind = manager_slot_transfer_v56_prebind_.SnapshotCounters()};
  }
  if (manager_slot_transfer_v56_terminal_count != 0 && core_ &&
      core_->trace_recorder) {
    core_->trace_recorder->ManagerSlotTransferBatchObserved(
        std::span<const manager_slot_transfer_v56::Evidence>(
            manager_slot_transfer_v56_terminal_observations.data(),
            manager_slot_transfer_v56_terminal_count),
        manager_slot_transfer_v56_terminal_snapshot_.ingress,
        manager_slot_transfer_v56_terminal_snapshot_.prebind);
  }
  if (core_ && core_->trace_recorder) {
    const auto &snapshot = manager_slot_transfer_v56_terminal_snapshot_;
    core_->trace_recorder->ManagerSlotTransferTerminalObserved(
        snapshot.ingress_bound, snapshot.capture, snapshot.ingress,
        snapshot.prebind);
  }
  std::array<restart_level_v57::Evidence,
             restart_level_v57::Ingress::kCapacity>
      restart_level_v57_terminal_observations{};
  std::size_t restart_level_v57_terminal_count = 0;
  {
    std::lock_guard lock(restart_level_v57_ingress_mutex_);
    if (terminal_owner != 0 && restart_level_v57_ingress_) {
      restart_level_v57_terminal_count = restart_level_v57_ingress_->Drain(
          terminal_owner, restart_level_v57_terminal_observations);
    }
    restart_level_v57_prebind_.Close();
    if (restart_level_v57_ingress_)
      restart_level_v57_ingress_->Close();
    restart_level_v57_terminal_snapshot_ = {
        .ingress_bound = restart_level_v57_ingress_.has_value(),
        .capture_active_depth = restart_level_v57_capture_active_depth_,
        .capture = restart_level_v57_capture_counters_,
        .ingress = restart_level_v57_ingress_
                       ? restart_level_v57_ingress_->SnapshotCounters()
                       : restart_level_v57::IngressCounters{},
        .prebind = restart_level_v57_prebind_.SnapshotCounters()};
  }
  if (restart_level_v57_terminal_count != 0 && core_ &&
      core_->trace_recorder) {
    core_->trace_recorder->RestartLevelV57BatchObserved(
        std::span<const restart_level_v57::Evidence>(
            restart_level_v57_terminal_observations.data(),
            restart_level_v57_terminal_count),
        restart_level_v57_terminal_snapshot_.ingress,
        restart_level_v57_terminal_snapshot_.prebind);
  }
  if (core_ && core_->trace_recorder) {
    const auto &snapshot = restart_level_v57_terminal_snapshot_;
    core_->trace_recorder->RestartLevelV57TerminalObserved(
        snapshot.ingress_bound, snapshot.capture_active_depth,
        snapshot.capture, snapshot.ingress, snapshot.prebind);
  }
  std::array<dispatch_window_v73::Evidence,
             dispatch_window_v73::Ingress::kCapacity>
      dispatch_window_v73_terminal_observations{};
  std::size_t dispatch_window_v73_terminal_count = 0;
  {
    std::lock_guard lock(dispatch_window_v73_ingress_mutex_);
    if (terminal_owner != 0 && dispatch_window_v73_ingress_)
      dispatch_window_v73_terminal_count = dispatch_window_v73_ingress_->Drain(
          terminal_owner, dispatch_window_v73_terminal_observations);
    dispatch_window_v73_prebind_.Close();
    if (dispatch_window_v73_ingress_) dispatch_window_v73_ingress_->Close();
    dispatch_window_v73_terminal_snapshot_ = {
        .ingress_bound = dispatch_window_v73_ingress_.has_value(),
        .capture_active_depth = dispatch_window_v73_capture_active_depth_,
        .capture = dispatch_window_v73_capture_counters_,
        .ingress = dispatch_window_v73_ingress_
                       ? dispatch_window_v73_ingress_->SnapshotCounters()
                       : dispatch_window_v73::IngressCounters{},
        .prebind = dispatch_window_v73_prebind_.SnapshotCounters()};
  }
  if (core_ && core_->trace_recorder) {
    if (dispatch_window_v73_terminal_count != 0)
      core_->trace_recorder->DispatchWindowV73BatchObserved(
          std::span<const dispatch_window_v73::Evidence>(
              dispatch_window_v73_terminal_observations.data(),
              dispatch_window_v73_terminal_count),
          dispatch_window_v73_terminal_snapshot_.ingress,
          dispatch_window_v73_terminal_snapshot_.prebind);
    const auto &snapshot = dispatch_window_v73_terminal_snapshot_;
    core_->trace_recorder->DispatchWindowV73TerminalObserved(
        snapshot.ingress_bound, snapshot.capture_active_depth,
        snapshot.capture, snapshot.ingress, snapshot.prebind);
  }
  std::array<notify_bail_done_v58::Evidence,
             notify_bail_done_v58::Ingress::kCapacity>
      notify_bail_done_v58_terminal_observations{};
  std::size_t notify_bail_done_v58_terminal_count = 0;
  {
    std::lock_guard lock(notify_bail_done_v58_ingress_mutex_);
    if (terminal_owner != 0 && notify_bail_done_v58_ingress_) {
      notify_bail_done_v58_terminal_count =
          notify_bail_done_v58_ingress_->Drain(
              terminal_owner, notify_bail_done_v58_terminal_observations);
    }
    notify_bail_done_v58_prebind_.Close();
    if (notify_bail_done_v58_ingress_)
      notify_bail_done_v58_ingress_->Close();
    notify_bail_done_v58_terminal_snapshot_ = {
        .ingress_bound = notify_bail_done_v58_ingress_.has_value(),
        .capture = notify_bail_done_v58_capture_counters_,
        .ingress = notify_bail_done_v58_ingress_
                       ? notify_bail_done_v58_ingress_->SnapshotCounters()
                       : notify_bail_done_v58::IngressCounters{},
        .prebind = notify_bail_done_v58_prebind_.SnapshotCounters()};
  }
  if (notify_bail_done_v58_terminal_count != 0 && core_ &&
      core_->trace_recorder) {
    core_->trace_recorder->NotifyBailDoneV58BatchObserved(
        std::span<const notify_bail_done_v58::Evidence>(
            notify_bail_done_v58_terminal_observations.data(),
            notify_bail_done_v58_terminal_count),
        notify_bail_done_v58_terminal_snapshot_.ingress,
        notify_bail_done_v58_terminal_snapshot_.prebind);
  }
  if (core_ && core_->trace_recorder) {
    const auto &snapshot = notify_bail_done_v58_terminal_snapshot_;
    core_->trace_recorder->NotifyBailDoneV58TerminalObserved(
        snapshot.ingress_bound, snapshot.capture, snapshot.ingress,
        snapshot.prebind);
  }
  {
    namespace v59 = viewport_registry_membership_v59;
    std::array<v59::PublicEvent, v59::Ingress::kEventCapacity> first{};
    std::array<v59::PublicEvent, v59::Ingress::kEventCapacity> second{};
    v59::DrainResult first_drain{};
    v59::DrainResult second_drain{};
    v59::Counters first_counters{};
    v59::PrebindCounters first_prebind{};
    {
      std::lock_guard lock(viewport_registry_membership_v59_ingress_mutex_);
      if (terminal_owner != 0 && viewport_registry_membership_v59_ingress_)
        first_drain = viewport_registry_membership_v59_ingress_->Drain(
            terminal_owner, first);
      first_counters = viewport_registry_membership_v59_ingress_
                           ? viewport_registry_membership_v59_ingress_
                                 ->SnapshotCounters()
                           : v59::Counters{};
      first_prebind =
          viewport_registry_membership_v59_prebind_.SnapshotCounters();
      viewport_registry_membership_v59_prebind_.Close();
      if (viewport_registry_membership_v59_ingress_) {
        viewport_registry_membership_v59_ingress_->Close();
        if (terminal_owner != 0)
          second_drain = viewport_registry_membership_v59_ingress_->Drain(
              terminal_owner, second);
      }
      viewport_registry_membership_v59_terminal_snapshot_ = {
          .ingress_bound =
              viewport_registry_membership_v59_ingress_.has_value(),
          .bridge = viewport_registry_membership_v59_bridge_counters_,
          .ingress = viewport_registry_membership_v59_ingress_
                         ? viewport_registry_membership_v59_ingress_
                               ->SnapshotCounters()
                         : v59::Counters{},
          .relation_census = viewport_registry_membership_v59_ingress_
                                 ? viewport_registry_membership_v59_ingress_
                                       ->SnapshotRelationCensus()
                                 : v59::RelationCensusCounters{},
          .generation_tuple_census =
              viewport_registry_membership_v59_ingress_
                  ? viewport_registry_membership_v59_ingress_
                        ->SnapshotGenerationTupleCensus()
                  : v59::GenerationTupleCensusCounters{},
          .prebind =
              viewport_registry_membership_v59_prebind_.SnapshotCounters(),
      };
      if (allocator_reuse_v63_sidecar_)
        allocator_reuse_v63_sidecar_->Close();
      allocator_reuse_v63_terminal_snapshot_ = {
          .bound = allocator_reuse_v63_sidecar_.has_value(),
          .bridge = allocator_reuse_v63_bridge_counters_,
          .sidecar = allocator_reuse_v63_sidecar_
                         ? allocator_reuse_v63_sidecar_->Snapshot()
                         : allocator_reuse_sidecar_v63::Counters{},
      };
    }
    if (core_ && core_->trace_recorder) {
      if (first_drain.status == v59::DrainStatus::Drained &&
          first_drain.count != 0) {
        core_->trace_recorder->ViewportRegistryMembershipV59EventsObserved(
            std::span<const v59::PublicEvent>(first.data(), first_drain.count),
            first_counters, first_prebind);
      }
      if (second_drain.status == v59::DrainStatus::Drained &&
          second_drain.count != 0) {
        core_->trace_recorder->ViewportRegistryMembershipV59EventsObserved(
            std::span<const v59::PublicEvent>(second.data(),
                                             second_drain.count),
            viewport_registry_membership_v59_terminal_snapshot_.ingress,
            viewport_registry_membership_v59_terminal_snapshot_.prebind);
      }
      const auto &snapshot =
          viewport_registry_membership_v59_terminal_snapshot_;
      core_->trace_recorder->ViewportRegistryMembershipV59TerminalObserved(
          snapshot.ingress_bound, snapshot.bridge, snapshot.ingress,
          snapshot.prebind, snapshot.relation_census,
          snapshot.generation_tuple_census);
      const auto &allocator = allocator_reuse_v63_terminal_snapshot_;
      const auto &capture = allocator.bridge.producer_capture;
      core_->trace_recorder->AllocatorReuseV63TerminalObserved(
          allocator.bound,
          {.producer_calls = capture.calls,
           .producer_complete = capture.complete,
           .producer_null_results = capture.null_results,
           .producer_foreign = capture.foreign,
           .producer_missing_scope = capture.missing_scope,
           .producer_nested = capture.nested,
           .producer_duplicate = capture.duplicate,
           .producer_overflow = capture.overflow,
           .producer_order = capture.order,
           .producer_original_threw = capture.original_threw,
           .producer_scopes = allocator.bridge.producer_scopes,
           .producer_scope_rejected = allocator.bridge.producer_scope_rejected,
           .producer_v59_unusable = allocator.bridge.producer_v59_unusable,
           .producer_allocation_mismatch = allocator.bridge.producer_allocation_mismatch,
           .collector_candidates = allocator.bridge.collector_candidates,
           .collector_complete = allocator.bridge.collector_complete,
           .collector_status = allocator.bridge.collector_status},
          allocator.sidecar);
    }
  }
  if (terminal_owner != 0) {
    std::lock_guard lock(camera_continuity_ingress_mutex_);
    if (camera_continuity_ingress_) {
      camera_continuity_terminal_drained = camera_continuity_ingress_->Drain(
          terminal_owner, camera_continuity_terminal_observations);
    }
  }

  // Recorder work is deliberately separated from the ingress critical
  // section. This is terminal evidence provenance, not a fabricated guest
  // boundary, and performs neither predicate sampling nor guest execution.
  if (camera_continuity_terminal_drained != 0) {
    std::lock_guard lock(core_mutex_);
    if (core_ && core_->trace_recorder) {
      core_->trace_recorder->CameraContinuityTerminalBatchObserved(
          std::span<const camera_continuity::Evidence>(
              camera_continuity_terminal_observations.data(),
              camera_continuity_terminal_drained));
    }
  }

  std::array<main_handoff::Evidence, main_handoff::CaptureIngress::kCapacity>
      main_handoff_terminal_observations{};
  std::size_t main_handoff_terminal_drained = 0;
  if (terminal_owner != 0) {
    std::lock_guard lock(main_handoff_ingress_mutex_);
    const auto result = main_handoff_ingress_.Drain(
        terminal_owner, main_handoff_terminal_observations);
    if (result.status == main_handoff::DrainStatus::Drained)
      main_handoff_terminal_drained = result.count;
  }
  if (main_handoff_terminal_drained != 0) {
    std::lock_guard lock(core_mutex_);
    if (core_ && core_->trace_recorder) {
      core_->trace_recorder->MainHandoffTerminalBatchObserved(
          std::span<const main_handoff::Evidence>(
              main_handoff_terminal_observations.data(),
              main_handoff_terminal_drained));
    }
  }
  std::array<main_tail_task_visit::Evidence,
             main_tail_task_visit::Ingress::kCapacity>
      main_tail_task_visit_terminal_observations{};
  std::size_t main_tail_task_visit_terminal_drained = 0;
  if (terminal_owner != 0) {
    std::lock_guard lock(main_tail_task_visit_ingress_mutex_);
    const auto result = main_tail_task_visit_ingress_.Drain(
        terminal_owner, main_tail_task_visit_terminal_observations);
    if (result.status == main_tail_task_visit::DrainStatus::Drained)
      main_tail_task_visit_terminal_drained = result.count;
  }
  if (main_tail_task_visit_terminal_drained != 0) {
    std::lock_guard lock(core_mutex_);
    if (core_ && core_->trace_recorder) {
      core_->trace_recorder->MainTailTaskVisitTerminalBatchObserved(
          std::span<const main_tail_task_visit::Evidence>(
              main_tail_task_visit_terminal_observations.data(),
              main_tail_task_visit_terminal_drained));
    }
  }
  ObserveShutdownLifecycle(
      {trace::ShutdownLifecycleStage::TerminalIngressDrained,
       trace::ShutdownLifecycleActor::HooksShutdown});

  pause_ingress_.Close();
  movie_ingress_.Close();
  std::optional<loading_screen::Counters> loading_screen_counters;
  loading_screen::PrebindCounters loading_screen_prebind_counters{};
  {
    std::lock_guard lock(loading_screen_ingress_mutex_);
    loading_screen_prebind_.Close();
    loading_screen_prebind_counters =
        loading_screen_prebind_.SnapshotCounters();
    if (loading_screen_ingress_) {
      loading_screen_ingress_->Close();
      loading_screen_counters = loading_screen_ingress_->SnapshotCounters();
    }
    loading_screen_normalizer_.Close();
  }
  std::optional<camera_assignment::Counters> camera_assignment_counters;
  {
    std::lock_guard lock(camera_assignment_ingress_mutex_);
    if (camera_assignment_ingress_) {
      camera_assignment_ingress_->Close();
      camera_assignment_counters =
          camera_assignment_ingress_->SnapshotCounters();
    }
  }
  {
    std::lock_guard lock(camera_continuity_ingress_mutex_);
    if (camera_continuity_ingress_) {
      camera_continuity_ingress_->Close();
      camera_continuity_terminal_counters_ =
          camera_continuity_ingress_->SnapshotCounters();
      camera_continuity_terminal_counters_.prebind_buffer =
          camera_continuity_prebind_counters_;
      camera_continuity_terminal_counters_.unbound_owner_rejections =
          camera_continuity_unbound_owner_rejections_.load(
              std::memory_order_acquire);
      camera_continuity_terminal_pending_ =
          camera_continuity_ingress_->Pending();
    } else if (camera_continuity_prebind_size_ != 0) {
      camera_continuity_prebind_counters_.lost +=
          camera_continuity_prebind_counters_.pending;
      camera_continuity_prebind_counters_.pending = 0;
      camera_continuity_prebind_counters_.integrity = false;
      camera_continuity_prebind_ = {};
      camera_continuity_prebind_size_ = 0;
      camera_continuity_terminal_counters_.prebind_buffer =
          camera_continuity_prebind_counters_;
    }
  }
  {
    std::lock_guard lock(main_handoff_ingress_mutex_);
    main_handoff_ingress_.Close();
    main_handoff_terminal_counters_ =
        main_handoff_ingress_.SnapshotCounters();
    main_handoff_terminal_pending_ = main_handoff_terminal_counters_.pending;
  }
  {
    std::lock_guard lock(main_tail_task_visit_ingress_mutex_);
    main_tail_task_visit_ingress_.Close();
    main_tail_task_visit_terminal_counters_ =
        main_tail_task_visit_ingress_.SnapshotCounters();
  }
  std::optional<skater::RegistryIngressCounters> skater_counters;
  {
    std::lock_guard lock(skater_ingress_mutex_);
    if (skater_ingress_) {
      skater_ingress_->Close();
      skater_counters = skater_ingress_->Counters();
    }
    if (!skater_counters)
      skater_counters.emplace();
    skater_counters->unbound_owner_rejections =
        skater_unbound_owner_rejections_.load(std::memory_order_acquire);
  }
  ObserveShutdownLifecycle(
      {trace::ShutdownLifecycleStage::IngressesClosed,
       trace::ShutdownLifecycleActor::HooksShutdown});
  {
    std::lock_guard lock(core_mutex_);
    // A preflighted request deferred until the first proven owner has not
    // entered the guest queue yet. Terminal closure censors it without a guest
    // attempt; an admitted request below receives the queue's normal ordered
    // cancellation completion.
    seed_request_pending_ = false;
    seed_registration_pending_ = false;
    pause_options_extension_enabled_ = false;
    pause_options_instance_open_ = false;
    seed_request_game_root_.clear();
    if (core_) {
      // The producer gate is sealed, so no later boundary may acquire a lease
      // or begin a drain. Retire every pending command in enqueue order without
      // fabricating an owner boundary, execution frame, or guest predicate
      // call, then retain externally submitted completions for delivery.
      std::size_t shutdown_cancellations = 0;
      {
        std::lock_guard completion_lock(core_->completion_mutex);
        shutdown_cancellations = core_->queue.CancelAllForShutdown();
        auto shutdown_completions = core_->queue.TakeCompletions();
        for (auto &completion : shutdown_completions) {
          if (!core_->trace_probe_id ||
              completion.id != *core_->trace_probe_id) {
            core_->retained_completions.push_back(std::move(completion));
          }
        }
      }
      if (core_->trace_recorder) {
        core_->trace_recorder->ShutdownLifecycleObserved(
            {trace::ShutdownLifecycleStage::GuestQueueDrained,
             trace::ShutdownLifecycleActor::HooksShutdown});
        core_->trace_recorder->GuestQueueLifecycleSnapshot(
            core_->queue.Snapshot());
        core_->trace_recorder->GuestQueueTerminalSnapshot(
            core_->queue.Snapshot(), shutdown_cancellations);
      }
      if (core_->trace_recorder) {
        RefreshDispatcherWrapperTraceSnapshotLocked();
        const auto &witness = frontend_witness_terminal_snapshot_;
        core_->trace_recorder->FrontendWitnessTerminalSnapshot(
            witness.capture, witness.ingress_bound, witness.counters,
            {.observed = witness.prebind.observed,
             .retained = witness.prebind.retained,
             .replayed = witness.prebind.replayed,
             .overflow = witness.prebind.overflow,
             .shutdown_censored = witness.prebind.shutdown_censored,
             .pending = witness.prebind.pending,
             .observation_partition_valid =
                 witness.prebind.observation_partition_valid,
             .retention_balance_valid =
                 witness.prebind.retention_balance_valid});
        core_->trace_recorder->PauseIngressLifecycleSnapshot(
            pause_ingress_.Counters());
        core_->trace_recorder->MovieIngressLifecycleSnapshot(
            movie_ingress_.Counters());
        core_->trace_recorder->LoadingScreenIngressLifecycleSnapshot(
            loading_screen_counters.value_or(loading_screen::Counters{}),
            loading_screen_prebind_counters);
        core_->trace_recorder->LoadingScreenNormalizerTerminalSnapshot(
            loading_screen_normalizer_.SnapshotCounters(),
            loading_screen_normalizer_.has_state(),
            loading_screen_normalizer_.active(),
            loading_screen_normalizer_.expected_sequence(),
            loading_screen_normalizer_.closed());
        core_->trace_recorder->CameraAssignmentIngressLifecycleSnapshot(
            camera_assignment_counters.value_or(camera_assignment::Counters{}),
            camera_assignment_unbound_owner_rejections_.load(
                std::memory_order_acquire),
                camera_assignment_correlation_losses_.load(
                    std::memory_order_acquire));
        core_->trace_recorder->CameraLifecycleIngressLifecycleSnapshot(
            camera_continuity_terminal_counters_,
            camera_continuity_terminal_pending_,
            camera_assignment_correlation_losses_.load(
                std::memory_order_acquire));
        core_->trace_recorder->MainHandoffIngressLifecycleSnapshot(
            main_handoff_terminal_counters_);
        core_->trace_recorder->MainHandoffIngressTerminalSnapshot(
            main_handoff_terminal_counters_,
            main_handoff_terminal_capture_delta_);
        core_->trace_recorder->MainTailTaskVisitIngressLifecycleSnapshot(
            main_tail_task_visit_terminal_counters_);
        core_->trace_recorder->MainTailTaskVisitIngressTerminalSnapshot(
            main_tail_task_visit_terminal_counters_,
            main_tail_task_visit_terminal_capture_delta_);
        if (skater_counters) {
          core_->trace_recorder->SkaterIngressLifecycleSnapshot(
              *skater_counters);
        }
        core_->trace_recorder->BeginShutdown(core_->queue.Outstanding());
      }
    }
  }
  ObserveShutdownLifecycle(
      {trace::ShutdownLifecycleStage::ShutdownStateClosed,
       trace::ShutdownLifecycleActor::HooksShutdown});
  {
    // Publish the terminal predicate under the same mutex used by waiters.
    // This prevents a waiter from slipping between its predicate check and
    // sleep after the notification has already been delivered.
    std::lock_guard lock(shutdown_mutex_);
    shutdown_state_.store(ShutdownState::Closed, std::memory_order_release);
  }
  shutdown_cv_.notify_all();
}

void TitleStateHooks::GuestThreadExited(rex::system::XThread *thread) noexcept {
  GuestThreadExitedIdentity(reinterpret_cast<std::uintptr_t>(thread),
                            ExitedThreadObservation(thread));
}

bool TitleStateHooks::IsLatchedBoundaryOwner(
    std::uintptr_t identity) const noexcept {
  return identity != 0 &&
         identity == boundary_owner_.load(std::memory_order_acquire);
}

void TitleStateHooks::PublishShutdownTerminal() noexcept {
  ObservePublicationRequested(trace::ShutdownLifecycleActor::TerminalPublisher);
  BeginShutdown();
  PublishTerminal(nullptr);
}

void TitleStateHooks::ObserveShutdownLifecycle(
    const trace::ShutdownLifecycleObservation &observation) noexcept {
  std::lock_guard lock(core_mutex_);
  if (core_ && core_->trace_recorder) {
    core_->trace_recorder->ShutdownLifecycleObserved(observation);
  }
}

void TitleStateHooks::ObservePublicationRequested(
    trace::ShutdownLifecycleActor actor,
    trace::ShutdownOwnerRelation owner_relation) noexcept {
  bool expected = false;
  if (!publication_requested_observed_.compare_exchange_strong(
          expected, true, std::memory_order_acq_rel,
          std::memory_order_acquire)) {
    return;
  }
  ObserveShutdownLifecycle(
      {trace::ShutdownLifecycleStage::PublicationRequested, actor,
       owner_relation});
}

void TitleStateHooks::OnFrameBoundaryForTesting(PPCContext &context,
                                                std::uint8_t *base,
                                                std::uintptr_t owner_identity,
                                                bool proven_owner) {
  OnFrameBoundaryWithOwner(context, base, owner_identity, proven_owner);
}

void TitleStateHooks::ExecutePendingSeedAfterRetailForTesting(
    std::uint32_t return_address, std::uintptr_t entry_owner,
    std::uintptr_t return_owner, PPCContext &context,
    std::uint8_t *base) noexcept {
  ExecutePendingSeedAfterRetail(return_address, entry_owner, return_owner,
                                context, base);
}

void TitleStateHooks::ExecutePendingSeedRegistrationForTesting(
    frontend_readiness::WitnessEvidence evidence,
    frontend_readiness::ProducerToken producer, PPCContext &context,
    std::uint8_t *base) noexcept {
  ExecutePendingSeedRegistration(evidence, producer, context, base);
}

void TitleStateHooks::ObservePauseOptionsCreateForTesting(
    std::uintptr_t entry_owner, std::uintptr_t return_owner,
    PPCContext &context, std::uint8_t *base) noexcept {
  ObservePauseOptionsCreate(entry_owner, return_owner, context, base);
}

void TitleStateHooks::ObservePauseOptionsDestroyForTesting(
    std::uintptr_t entry_owner, std::uintptr_t return_owner,
    PPCContext &context, std::uint8_t *base) noexcept {
  ObservePauseOptionsDestroy(entry_owner, return_owner, context, base);
}

void TitleStateHooks::SetPauseOptionsExtensionEnabledForTesting(
    bool enabled) noexcept {
  std::lock_guard lock(core_mutex_);
  pause_options_extension_enabled_ = enabled;
}

void TitleStateHooks::GuestThreadExitedForTesting(
    std::uintptr_t identity) noexcept {
  trace::ThreadObservation observation;
  observation.guest_identity = identity;
  observation.is_guest_thread = true;
  observation.name_class = trace::ThreadNameClass::Other;
  GuestThreadExitedIdentity(identity, observation);
}

pause::Admission TitleStateHooks::SubmitPauseSetterForTesting(
    pause::PauseSetterObservation observation) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {pause::AdmissionStatus::Closed, 0};
  const auto admission = pause_ingress_.Submit(observation);
  return admission;
}

movie::Admission TitleStateHooks::SubmitMovieUpdaterForTesting(
    movie::MovieUpdaterObservation observation,
    movie::BoundaryOwnerToken producer_owner) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {movie::AdmissionStatus::Closed, 0};
  const auto admission = movie_ingress_.Submit(observation, producer_owner);
  return admission;
}

loading_screen::Admission TitleStateHooks::SubmitLoadingScreenForTesting(
    loading_screen::Observation observation,
    loading_screen::BoundaryOwnerToken producer_owner) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {loading_screen::AdmissionStatus::Closed, 0};
  std::lock_guard lock(loading_screen_ingress_mutex_);
  if (!loading_screen_ingress_) {
    switch (loading_screen_prebind_.Buffer(observation, producer_owner)) {
    case loading_screen::PrebindStatus::Buffered:
      return {loading_screen::AdmissionStatus::Accepted, 0};
    case loading_screen::PrebindStatus::Full:
      return {loading_screen::AdmissionStatus::QueueFull, 0};
    case loading_screen::PrebindStatus::Closed:
      return {loading_screen::AdmissionStatus::Closed, 0};
    }
  }
  return loading_screen_ingress_->Submit(observation, producer_owner);
}

loading_screen::PrebindCounters
TitleStateHooks::LoadingScreenPrebindCountersForTesting() const noexcept {
  std::lock_guard lock(loading_screen_ingress_mutex_);
  return loading_screen_prebind_.SnapshotCounters();
}

level_launch::Admission TitleStateHooks::SubmitLevelLaunchForTesting(
    level_launch::Observation observation,
    level_launch::BoundaryOwnerToken producer_owner) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {level_launch::AdmissionStatus::Closed, 0};
  std::lock_guard lock(level_launch_ingress_mutex_);
  if (!level_launch_ingress_) {
    switch (level_launch_prebind_.Buffer(observation, producer_owner)) {
    case level_launch::PrebindStatus::Buffered:
      return {level_launch::AdmissionStatus::Accepted, 0};
    case level_launch::PrebindStatus::Full:
      return {level_launch::AdmissionStatus::QueueFull, 0};
    case level_launch::PrebindStatus::Closed:
      return {level_launch::AdmissionStatus::Closed, 0};
    }
  }
  return level_launch_ingress_->Submit(observation, producer_owner);
}

LevelLaunchTerminalSnapshot
TitleStateHooks::LevelLaunchSnapshotForTesting() const noexcept {
  std::lock_guard lock(level_launch_ingress_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) != ShutdownState::Running)
    return level_launch_terminal_snapshot_;
  return {.ingress_bound = level_launch_ingress_.has_value(),
          .ingress_closed = level_launch_ingress_ &&
                            level_launch_ingress_->Closed(),
          .pending = level_launch_ingress_ ? level_launch_ingress_->Pending()
                                          : level_launch_prebind_.Pending(),
          .capture = level_launch_capture_counters_.Snapshot(),
          .ingress = level_launch_ingress_
                         ? level_launch_ingress_->SnapshotCounters()
                         : level_launch::Counters{},
          .prebind = level_launch_prebind_.SnapshotCounters()};
}

level_launch_followup::Admission
TitleStateHooks::SubmitLevelLaunchFollowupForTesting(
    level_launch_followup::Observation observation,
    level_launch_followup::BoundaryOwnerToken producer_owner) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {level_launch_followup::AdmissionStatus::Closed, 0};
  std::lock_guard lock(level_launch_followup_ingress_mutex_);
  if (!level_launch_followup_ingress_) {
    switch (level_launch_followup_prebind_.Buffer(observation,
                                                  producer_owner)) {
    case level_launch_followup::PrebindStatus::Buffered:
      return {level_launch_followup::AdmissionStatus::Accepted, 0};
    case level_launch_followup::PrebindStatus::Full:
      return {level_launch_followup::AdmissionStatus::QueueFull, 0};
    case level_launch_followup::PrebindStatus::Closed:
      return {level_launch_followup::AdmissionStatus::Closed, 0};
    }
  }
  return level_launch_followup_ingress_->Submit(observation, producer_owner);
}

LevelLaunchFollowupTerminalSnapshot
TitleStateHooks::LevelLaunchFollowupSnapshotForTesting() const noexcept {
  std::lock_guard lock(level_launch_followup_ingress_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) != ShutdownState::Running)
    return level_launch_followup_terminal_snapshot_;
  return {
      .ingress_bound = level_launch_followup_ingress_.has_value(),
      .ingress_closed = level_launch_followup_ingress_ &&
                        level_launch_followup_ingress_->Closed(),
      .pending = level_launch_followup_ingress_
                     ? level_launch_followup_ingress_->Pending()
                     : level_launch_followup_prebind_.Pending(),
      .capture = level_launch_followup_capture_counters_.SnapshotCounters(),
      .ingress = level_launch_followup_ingress_
                     ? level_launch_followup_ingress_->SnapshotCounters()
                     : level_launch_followup::IngressCounters{},
      .prebind = level_launch_followup_prebind_.SnapshotCounters()};
}

level_launch_core::Admission TitleStateHooks::SubmitLevelLaunchCoreForTesting(
    level_launch_core::Observation observation,
    level_launch_core::BoundaryOwnerToken producer_owner) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {level_launch_core::AdmissionStatus::Closed, 0};
  std::lock_guard lock(level_launch_core_ingress_mutex_);
  if (!level_launch_core_ingress_) {
    switch (level_launch_core_prebind_.Buffer(observation, producer_owner)) {
    case level_launch_core::PrebindStatus::Buffered:
      return {level_launch_core::AdmissionStatus::Accepted, 0};
    case level_launch_core::PrebindStatus::Full:
      return {level_launch_core::AdmissionStatus::QueueFull, 0};
    case level_launch_core::PrebindStatus::Closed:
      return {level_launch_core::AdmissionStatus::Closed, 0};
    }
  }
  return level_launch_core_ingress_->Submit(observation, producer_owner);
}

LevelLaunchCoreTerminalSnapshot
TitleStateHooks::LevelLaunchCoreSnapshotForTesting() const noexcept {
  std::lock_guard lock(level_launch_core_ingress_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) != ShutdownState::Running)
    return level_launch_core_terminal_snapshot_;
  return {
      .ingress_bound = level_launch_core_ingress_.has_value(),
      .ingress_closed = level_launch_core_ingress_ &&
                        level_launch_core_ingress_->Closed(),
      .pending = level_launch_core_ingress_
                     ? level_launch_core_ingress_->Pending()
                     : level_launch_core_prebind_.Pending(),
      .capture = level_launch_core_capture_counters_.SnapshotCounters(),
      .ingress = level_launch_core_ingress_
                     ? level_launch_core_ingress_->SnapshotCounters()
                     : level_launch_core::IngressCounters{},
      .prebind = level_launch_core_prebind_.SnapshotCounters()};
}

LevelLaunchV55BranchTerminalSnapshot
TitleStateHooks::LevelLaunchV55BranchSnapshotForTesting() const noexcept {
  std::lock_guard lock(level_launch_v55_branch_ingress_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) != ShutdownState::Running)
    return level_launch_v55_branch_terminal_snapshot_;
  return {
      .ingress_bound = level_launch_v55_branch_ingress_.has_value(),
      .ingress_closed = false,
      .capture_active_depth = level_launch_v55_branch_capture_active_depth_,
      .capture = level_launch_v55_branch_capture_counters_,
      .ingress = level_launch_v55_branch_ingress_
                     ? level_launch_v55_branch_ingress_->SnapshotCounters()
                     : level_launch_v55_branch::IngressCounters{},
      .prebind = level_launch_v55_branch_prebind_.SnapshotCounters()};
}

ManagerSlotTransferV56TerminalSnapshot
TitleStateHooks::ManagerSlotTransferV56SnapshotForTesting() const noexcept {
  std::lock_guard lock(manager_slot_transfer_v56_ingress_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) != ShutdownState::Running)
    return manager_slot_transfer_v56_terminal_snapshot_;
  return {
      .ingress_bound = manager_slot_transfer_v56_ingress_.has_value(),
      .capture = manager_slot_transfer_v56_capture_counters_,
      .ingress = manager_slot_transfer_v56_ingress_
                     ? manager_slot_transfer_v56_ingress_->SnapshotCounters()
                     : manager_slot_transfer_v56::IngressCounters{},
      .prebind = manager_slot_transfer_v56_prebind_.SnapshotCounters()};
}

RestartLevelV57TerminalSnapshot
TitleStateHooks::RestartLevelV57SnapshotForTesting() const noexcept {
  std::lock_guard lock(restart_level_v57_ingress_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) != ShutdownState::Running)
    return restart_level_v57_terminal_snapshot_;
  return {
      .ingress_bound = restart_level_v57_ingress_.has_value(),
      .capture_active_depth = restart_level_v57_capture_active_depth_,
      .capture = restart_level_v57_capture_counters_,
      .ingress = restart_level_v57_ingress_
                     ? restart_level_v57_ingress_->SnapshotCounters()
                     : restart_level_v57::IngressCounters{},
      .prebind = restart_level_v57_prebind_.SnapshotCounters()};
}

DispatchWindowV73TerminalSnapshot
TitleStateHooks::DispatchWindowV73SnapshotForTesting() const noexcept {
  std::lock_guard lock(dispatch_window_v73_ingress_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) != ShutdownState::Running)
    return dispatch_window_v73_terminal_snapshot_;
  return {.ingress_bound = dispatch_window_v73_ingress_.has_value(),
          .capture_active_depth = dispatch_window_v73_capture_active_depth_,
          .capture = dispatch_window_v73_capture_counters_,
          .ingress = dispatch_window_v73_ingress_
                         ? dispatch_window_v73_ingress_->SnapshotCounters()
                         : dispatch_window_v73::IngressCounters{},
          .prebind = dispatch_window_v73_prebind_.SnapshotCounters()};
}

NotifyBailDoneV58TerminalSnapshot
TitleStateHooks::NotifyBailDoneV58SnapshotForTesting() const noexcept {
  std::lock_guard lock(notify_bail_done_v58_ingress_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) != ShutdownState::Running)
    return notify_bail_done_v58_terminal_snapshot_;
  return {
      .ingress_bound = notify_bail_done_v58_ingress_.has_value(),
      .capture = notify_bail_done_v58_capture_counters_,
      .ingress = notify_bail_done_v58_ingress_
                     ? notify_bail_done_v58_ingress_->SnapshotCounters()
                     : notify_bail_done_v58::IngressCounters{},
      .prebind = notify_bail_done_v58_prebind_.SnapshotCounters()};
}

ViewportRegistryMembershipV59TerminalSnapshot
TitleStateHooks::ViewportRegistryMembershipV59SnapshotForTesting() const
    noexcept {
  std::lock_guard lock(viewport_registry_membership_v59_ingress_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) != ShutdownState::Running)
    return viewport_registry_membership_v59_terminal_snapshot_;
  return {
      .ingress_bound = viewport_registry_membership_v59_ingress_.has_value(),
      .bridge = viewport_registry_membership_v59_bridge_counters_,
      .ingress = viewport_registry_membership_v59_ingress_
                     ? viewport_registry_membership_v59_ingress_
                           ->SnapshotCounters()
                     : viewport_registry_membership_v59::Counters{},
      .relation_census = viewport_registry_membership_v59_ingress_
                             ? viewport_registry_membership_v59_ingress_
                                   ->SnapshotRelationCensus()
                             : viewport_registry_membership_v59::RelationCensusCounters{},
      .generation_tuple_census =
          viewport_registry_membership_v59_ingress_
              ? viewport_registry_membership_v59_ingress_
                    ->SnapshotGenerationTupleCensus()
              : viewport_registry_membership_v59::GenerationTupleCensusCounters{},
      .prebind =
          viewport_registry_membership_v59_prebind_.SnapshotCounters(),
  };
}

AllocatorReuseV63TerminalSnapshot
TitleStateHooks::AllocatorReuseV63SnapshotForTesting() const noexcept {
  std::lock_guard lock(viewport_registry_membership_v59_ingress_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) != ShutdownState::Running)
    return allocator_reuse_v63_terminal_snapshot_;
  return {.bound = allocator_reuse_v63_sidecar_.has_value(),
          .bridge = allocator_reuse_v63_bridge_counters_,
          .sidecar = allocator_reuse_v63_sidecar_
                         ? allocator_reuse_v63_sidecar_->Snapshot()
                         : allocator_reuse_sidecar_v63::Counters{}};
}

camera_assignment::Admission TitleStateHooks::SubmitCameraAssignmentForTesting(
    camera_assignment::Observation observation,
    camera_assignment::BoundaryOwnerToken producer_owner) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {camera_assignment::AdmissionStatus::Closed, 0};
  std::lock_guard lock(camera_assignment_ingress_mutex_);
  if (!camera_assignment_ingress_) {
    camera_assignment_unbound_owner_rejections_.fetch_add(
        1, std::memory_order_acq_rel);
    return {camera_assignment::AdmissionStatus::QueueFull, 0};
  }
  return camera_assignment_ingress_->Submit(observation, producer_owner);
}

camera_continuity::Admission TitleStateHooks::SubmitCameraContinuityForTesting(
    camera_lifecycle::Observation observation, std::uint32_t private_owner,
    camera_continuity::CheckedSlot private_pre,
    camera_continuity::CheckedSlot private_post,
    std::uint32_t private_requested,
    camera_continuity::BoundaryOwner producer_owner) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {camera_continuity::AdmitStatus::Closed, 0};
  std::lock_guard lock(camera_continuity_ingress_mutex_);
  if (!camera_continuity_ingress_) {
    camera_continuity_unbound_owner_rejections_.fetch_add(
        1, std::memory_order_acq_rel);
    return {camera_continuity::AdmitStatus::Full, 0};
  }
  return camera_continuity_ingress_->Submit(observation, private_owner,
                                            private_pre, private_post,
                                            private_requested, producer_owner);
}

camera_continuity::Admission TitleStateHooks::SubmitCameraCollectorForTesting(
    camera_collector::SweepObservation sweep,
    std::span<const camera_collector::PrivateRemovalEnvelope> removals,
    camera_continuity::BoundaryOwner producer_owner) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {camera_continuity::AdmitStatus::Closed, 0};
  std::lock_guard lock(camera_continuity_ingress_mutex_);
  if (!camera_continuity_ingress_) {
    camera_continuity_unbound_owner_rejections_.fetch_add(
        1, std::memory_order_acq_rel);
    return {camera_continuity::AdmitStatus::Full, 0};
  }
  return camera_continuity_ingress_->SubmitCollectorBatch(sweep, removals,
                                                          producer_owner);
}

camera_continuity::Counters
TitleStateHooks::CameraContinuityCountersForTesting() const noexcept {
  std::lock_guard lock(camera_continuity_ingress_mutex_);
  auto counters = camera_continuity_ingress_
                      ? camera_continuity_ingress_->SnapshotCounters()
                      : camera_continuity_terminal_counters_;
  counters.prebind_buffer = camera_continuity_prebind_counters_;
  counters.unbound_owner_rejections =
      camera_continuity_unbound_owner_rejections_.load(
          std::memory_order_acquire);
  return counters;
}

std::size_t
TitleStateHooks::CameraContinuityPendingForTesting() const noexcept {
  std::lock_guard lock(camera_continuity_ingress_mutex_);
  return camera_continuity_ingress_ ? camera_continuity_ingress_->Pending()
                                    : camera_continuity_terminal_pending_;
}

main_handoff::Admission TitleStateHooks::SubmitMainHandoffForTesting(
    main_handoff::Evidence evidence) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {main_handoff::AdmissionStatus::Closed, 0};
  std::lock_guard lock(main_handoff_ingress_mutex_);
  return main_handoff_ingress_.SubmitEvidence(evidence);
}

main_handoff::Counters
TitleStateHooks::MainHandoffCountersForTesting() const noexcept {
  std::lock_guard lock(main_handoff_ingress_mutex_);
  return shutdown_state_.load(std::memory_order_acquire) ==
                 ShutdownState::Closed
             ? main_handoff_terminal_counters_
             : main_handoff_ingress_.SnapshotCounters();
}

main_tail_task_visit::Admission
TitleStateHooks::SubmitMainTailTaskVisitForTesting(
    main_tail_task_visit::Evidence evidence) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {main_tail_task_visit::AdmissionStatus::Closed, 0};
  std::lock_guard lock(main_tail_task_visit_ingress_mutex_);
  return main_tail_task_visit_ingress_.SubmitEvidence(evidence);
}

main_tail_task_visit::IngressCounters
TitleStateHooks::MainTailTaskVisitCountersForTesting() const noexcept {
  std::lock_guard lock(main_tail_task_visit_ingress_mutex_);
  return shutdown_state_.load(std::memory_order_acquire) ==
                 ShutdownState::Closed
             ? main_tail_task_visit_terminal_counters_
             : main_tail_task_visit_ingress_.SnapshotCounters();
}

skater::Admission TitleStateHooks::SubmitSkaterRegistryForTesting(
    skater::RegistryObservation observation,
    skater::PrivateRegistryEnvelope envelope) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return {skater::AdmissionStatus::Closed, 0};
  std::lock_guard lock(skater_ingress_mutex_);
  if (!skater_ingress_) {
    skater_unbound_owner_rejections_.fetch_add(1, std::memory_order_acq_rel);
    return {skater::AdmissionStatus::QueueFull, 0};
  }
  return skater_ingress_->Submit(observation, envelope);
}

frontend_readiness::DrainResult
TitleStateHooks::DrainFrontendWitnessForTesting(
    frontend_readiness::BoundaryOwnerToken owner) noexcept {
  return DrainFrontendWitnessIngress(owner);
}

TitleStateHooks::FrontendWitnessHookSnapshot
TitleStateHooks::FrontendWitnessSnapshotForTesting() const noexcept {
  std::lock_guard lock(frontend_witness_ingress_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) ==
      ShutdownState::Closed) {
    return frontend_witness_terminal_snapshot_;
  }
  FrontendWitnessHookSnapshot snapshot;
  snapshot.capture = frontend_witness_capture_.Snapshot();
  snapshot.winner = frontend_witness_winner_;
  snapshot.last_drain = frontend_witness_last_drain_;
  snapshot.prebind = frontend_witness_prebind_counters_;
  snapshot.prebind.pending = frontend_witness_prebind_ ? 1u : 0u;
  snapshot.prebind.observation_partition_valid =
      snapshot.prebind.observed ==
      snapshot.prebind.retained + snapshot.prebind.overflow;
  snapshot.prebind.retention_balance_valid =
      snapshot.prebind.retained == snapshot.prebind.replayed +
                                       snapshot.prebind.shutdown_censored +
                                       snapshot.prebind.pending;
  if (frontend_witness_ingress_) {
    snapshot.ingress_bound = true;
    snapshot.counters = frontend_witness_ingress_->Counters();
  }
  return snapshot;
}

bool TitleStateHooks::RunProducerForTesting(void (*callback)(void *),
                                            void *context) noexcept {
  auto lease = producer_gate_.TryAcquire();
  if (!lease)
    return false;
  if (callback)
    callback(context);
  return true;
}

void TitleStateHooks::FailNextPauseReductionForTesting() noexcept {
  std::lock_guard lock(core_mutex_);
  if (core_)
    core_->fail_next_pause_reduction_for_testing = true;
}

void TitleStateHooks::FailNextFrontendReductionForTesting() noexcept {
  std::lock_guard lock(core_mutex_);
  if (core_)
    core_->fail_next_frontend_reduction_for_testing = true;
}

void TitleStateHooks::FailNextLoadingReductionForTesting() noexcept {
  std::lock_guard lock(core_mutex_);
  if (core_)
    core_->fail_next_loading_reduction_for_testing = true;
}

guest::OwnerBindStatus
TitleStateHooks::ObserveBoundaryOwner(std::uintptr_t identity) noexcept {
  if (identity == 0)
    return guest::OwnerBindStatus::ZeroOwner;
  std::uintptr_t expected = 0;
  (void)boundary_owner_.compare_exchange_strong(
      expected, identity, std::memory_order_acq_rel, std::memory_order_acquire);
  const auto owner = boundary_owner_.load(std::memory_order_acquire);
  if (owner != identity)
    return guest::OwnerBindStatus::ConflictingOwner;
  EnsureCore(state::WriterToken::FromOpaqueIdentity(owner));
  const auto queue_bind = core_->queue.BindOwner(owner);
  {
    std::lock_guard lock(frontend_witness_ingress_mutex_);
    if (!frontend_witness_ingress_) {
      frontend_witness_ingress_.emplace(owner);
      if (frontend_witness_prebind_) {
        const auto admission = frontend_witness_ingress_->Submit(
            frontend_witness_prebind_->evidence,
            frontend_witness_prebind_->private_producer);
        if (admission.status ==
            frontend_readiness::AdmissionStatus::Accepted) {
          frontend_witness_prebind_.reset();
          ++frontend_witness_prebind_counters_.replayed;
          frontend_witness_prebind_counters_.pending = 0;
        }
      }
    }
  }
  {
    std::lock_guard lock(skater_ingress_mutex_);
    if (!skater_ingress_) {
      skater_ingress_.emplace(owner);
    }
  }
  {
    std::lock_guard loading_lock(loading_screen_ingress_mutex_);
    if (!loading_screen_ingress_) {
      loading_screen_ingress_.emplace(owner);
      loading_screen_prebind_.BindAndReplay(
          &*loading_screen_ingress_,
          [](void *context, loading_screen::Observation observation,
             loading_screen::BoundaryOwnerToken producer) noexcept {
            auto *ingress =
                static_cast<loading_screen::TransitionIngress *>(context);
            return ingress->Submit(observation, producer).status ==
                   loading_screen::AdmissionStatus::Accepted;
          });
    }
  }
  {
    std::lock_guard launch_lock(level_launch_ingress_mutex_);
    if (!level_launch_ingress_) {
      level_launch_ingress_.emplace(owner);
      level_launch_prebind_.BindAndReplay(
          &*level_launch_ingress_,
          [](void *context, level_launch::Observation observation,
             level_launch::BoundaryOwnerToken producer) noexcept {
            auto *ingress = static_cast<level_launch::Ingress *>(context);
            return ingress->Submit(observation, producer).status ==
                   level_launch::AdmissionStatus::Accepted;
          });
    }
  }
  {
    std::lock_guard followup_lock(level_launch_followup_ingress_mutex_);
    if (!level_launch_followup_ingress_) {
      level_launch_followup_ingress_.emplace(owner);
      level_launch_followup_prebind_.BindAndReplay(
          &*level_launch_followup_ingress_,
          [](void *context, level_launch_followup::Observation observation,
             level_launch_followup::BoundaryOwnerToken producer) noexcept {
            auto *ingress =
                static_cast<level_launch_followup::Ingress *>(context);
            return ingress->Submit(observation, producer).status ==
                   level_launch_followup::AdmissionStatus::Accepted;
          });
    }
  }
  {
    std::lock_guard core_lock(level_launch_core_ingress_mutex_);
    if (!level_launch_core_ingress_) {
      level_launch_core_ingress_.emplace(owner);
      level_launch_core_prebind_.BindAndReplay(
          &*level_launch_core_ingress_,
          [](void *context, level_launch_core::Observation observation,
             level_launch_core::BoundaryOwnerToken producer) noexcept {
            auto *ingress = static_cast<level_launch_core::Ingress *>(context);
            return ingress->Submit(observation, producer).status ==
                   level_launch_core::AdmissionStatus::Accepted;
          });
    }
  }
  {
    std::lock_guard branch_lock(level_launch_v55_branch_ingress_mutex_);
    if (!level_launch_v55_branch_ingress_) {
      level_launch_v55_branch_ingress_.emplace(owner);
      level_launch_v55_branch_prebind_.BindAndReplay(
          *level_launch_v55_branch_ingress_);
    }
  }
  {
    std::lock_guard transfer_lock(manager_slot_transfer_v56_ingress_mutex_);
    if (!manager_slot_transfer_v56_ingress_) {
      manager_slot_transfer_v56_ingress_.emplace(owner);
      manager_slot_transfer_v56_prebind_.BindAndReplay(
          *manager_slot_transfer_v56_ingress_);
    }
  }
  {
    std::lock_guard restart_lock(restart_level_v57_ingress_mutex_);
    if (!restart_level_v57_ingress_) {
      restart_level_v57_ingress_.emplace(owner);
      restart_level_v57_prebind_.BindAndReplay(*restart_level_v57_ingress_);
    }
  }
  {
    std::lock_guard dispatch_lock(dispatch_window_v73_ingress_mutex_);
    if (!dispatch_window_v73_ingress_) {
      dispatch_window_v73_ingress_.emplace(owner);
      dispatch_window_v73_prebind_.BindAndReplay(*dispatch_window_v73_ingress_);
    }
  }
  {
    std::lock_guard bail_lock(notify_bail_done_v58_ingress_mutex_);
    if (!notify_bail_done_v58_ingress_) {
      notify_bail_done_v58_ingress_.emplace(owner);
      notify_bail_done_v58_prebind_.BindAndReplay(
          *notify_bail_done_v58_ingress_);
    }
  }
  {
    namespace v59 = viewport_registry_membership_v59;
    std::array<v59::Observation,
               kViewportRegistryMembershipV59PretraceCapacity>
        pretrace{};
    std::size_t pretrace_size = 0;
    std::lock_guard registry_lock(
        viewport_registry_membership_v59_ingress_mutex_);
    if (!viewport_registry_membership_v59_ingress_) {
      viewport_registry_membership_v59_ingress_.emplace(owner, owner);
      allocator_reuse_v63_sidecar_.emplace(owner);
      viewport_registry_membership_v59_prebind_.BindAndReplay(
          &*viewport_registry_membership_v59_ingress_,
          [](void *context,
             std::span<const v59::InsertionInput> batch) noexcept {
            return static_cast<v59::Ingress *>(context)->AdmitInsertions(batch);
          });
    }
    pretrace_size = viewport_registry_membership_v59_pretrace_size_;
    for (std::size_t index = 0; index < pretrace_size; ++index)
      pretrace[index] = viewport_registry_membership_v59_pretrace_[index];
    viewport_registry_membership_v59_pretrace_ = {};
    viewport_registry_membership_v59_pretrace_size_ = 0;
    if (core_ && core_->trace_recorder) {
      for (std::size_t index = 0; index < pretrace_size; ++index)
        core_->trace_recorder
            ->ViewportRegistryMembershipV59ObservationObserved(
                pretrace[index]);
    }
  }
  {
    std::lock_guard camera_lock(camera_assignment_ingress_mutex_);
    if (!camera_assignment_ingress_) {
      camera_assignment_ingress_.emplace(owner);
    }
  }
  {
    std::lock_guard camera_lock(camera_continuity_ingress_mutex_);
    if (!camera_continuity_ingress_) {
      camera_continuity_ingress_.emplace(owner);
      for (std::size_t index = 0; index < camera_continuity_prebind_size_;
           ++index) {
        const auto &pending = camera_continuity_prebind_[index];
        camera_continuity_ingress_->SubmitRegistryProducer(
            pending.observation, pending.private_owner, pending.producer_owner);
        ++camera_continuity_prebind_counters_.drained;
        --camera_continuity_prebind_counters_.pending;
      }
      camera_continuity_prebind_ = {};
      camera_continuity_prebind_size_ = 0;
      if (camera_continuity_prebind_counters_.overflow != 0)
        camera_continuity_ingress_->InvalidatePrebindRegistryCorrelation();
    }
  }
  {
    std::lock_guard handoff_lock(main_handoff_ingress_mutex_);
    (void)main_handoff_ingress_.BindBoundaryOwner(owner);
  }
  {
    std::lock_guard task_visit_lock(main_tail_task_visit_ingress_mutex_);
    (void)main_tail_task_visit_ingress_.BindBoundaryOwner(owner);
  }
  return queue_bind;
}

void TitleStateHooks::GuestThreadExitedIdentity(
    std::uintptr_t identity,
    const trace::ThreadObservation &observation) noexcept {
  // XThread exit callbacks cover auxiliary guest threads too. Only the exact
  // object which first proved ownership of the recovered boundary may close
  // admission and finalize the terminal trace.
  const auto owner = boundary_owner_.load(std::memory_order_acquire);
  const auto relation =
      identity == 0
          ? trace::ShutdownOwnerRelation::ZeroIdentity
          : identity == owner
                ? trace::ShutdownOwnerRelation::BoundaryOwner
                : trace::ShutdownOwnerRelation::AuxiliaryGuest;
  ObserveShutdownLifecycle(
      {trace::ShutdownLifecycleStage::GuestOwnerExitObserved,
       trace::ShutdownLifecycleActor::GuestExitCallback, relation});
  if (identity == 0 || identity != owner) {
    return;
  }
  ObservePublicationRequested(trace::ShutdownLifecycleActor::GuestExitCallback,
                              relation);
  BeginShutdown();
  PublishTerminal(&observation);
}

void TitleStateHooks::PublishTerminal(
    const trace::ThreadObservation *exit_observation) noexcept {
  bool expected_terminal = false;
  if (!terminal_emitted_.compare_exchange_strong(expected_terminal, true,
                                                 std::memory_order_acq_rel)) {
    return;
  }
  ObserveShutdownLifecycle(
      {trace::ShutdownLifecycleStage::PublicationClaimWon,
       trace::ShutdownLifecycleActor::TerminalPublisher});
  std::string terminal_trace;
  {
    std::lock_guard lock(core_mutex_);
    if (!core_ || !core_->trace_recorder)
      return;
    // Exit callbacks are not proven boundary writers and therefore never
    // consume ingress. Snapshot exact aggregate/pending state visibly.
    core_->trace_recorder->PauseIngressLifecycleSnapshot(
        pause_ingress_.Counters());
    core_->trace_recorder->MovieIngressLifecycleSnapshot(
        movie_ingress_.Counters());
    {
      std::lock_guard ingress_lock(loading_screen_ingress_mutex_);
      core_->trace_recorder->LoadingScreenIngressLifecycleSnapshot(
          loading_screen_ingress_ ? loading_screen_ingress_->SnapshotCounters()
                                  : loading_screen::Counters{},
          loading_screen_prebind_.SnapshotCounters());
    }
    {
      std::lock_guard ingress_lock(camera_assignment_ingress_mutex_);
      core_->trace_recorder->CameraAssignmentIngressLifecycleSnapshot(
          camera_assignment_ingress_
              ? camera_assignment_ingress_->SnapshotCounters()
              : camera_assignment::Counters{},
          camera_assignment_unbound_owner_rejections_.load(
              std::memory_order_acquire),
          camera_assignment_correlation_losses_.load(
              std::memory_order_acquire));
    }
    // BeginShutdown closed the ingress and captured this immutable state after
    // the producer gate drained. A distinct terminal record avoids ambiguously
    // overwriting the live lifecycle snapshot at owner exit.
    core_->trace_recorder->CameraLifecycleIngressTerminalSnapshot(
        camera_continuity_terminal_counters_,
        camera_continuity_terminal_pending_,
        camera_assignment_correlation_losses_.load(std::memory_order_acquire));
    {
      std::lock_guard ingress_lock(skater_ingress_mutex_);
      if (skater_ingress_) {
        auto counters = skater_ingress_->Counters();
        counters.unbound_owner_rejections =
            skater_unbound_owner_rejections_.load(std::memory_order_acquire);
        core_->trace_recorder->SkaterIngressLifecycleSnapshot(counters);
      } else {
        skater::RegistryIngressCounters counters{};
        counters.unbound_owner_rejections =
            skater_unbound_owner_rejections_.load(std::memory_order_acquire);
        core_->trace_recorder->SkaterIngressLifecycleSnapshot(counters);
      }
    }
    if (exit_observation) {
      core_->trace_recorder->GuestThreadExited(*exit_observation,
                                               core_->queue.Outstanding());
    }
    RefreshDispatcherWrapperTraceSnapshotLocked();
    core_->trace_recorder->ShutdownLifecycleObserved(
        {trace::ShutdownLifecycleStage::TerminalSnapshotReady,
         trace::ShutdownLifecycleActor::TerminalPublisher});
    try {
      terminal_trace = core_->trace_recorder->Serialize();
    } catch (...) {
      // Diagnostics must never perturb guest teardown.
    }
  }
  // Never invoke an external sink while holding the core mutex. This also
  // makes publication visibly follow the complete recorder transaction.
  if (!terminal_trace.empty() && trace_sink_) {
    try {
      trace_sink_(trace_sink_context_, terminal_trace);
      if (terminal_sink_returned_observer_)
        terminal_sink_returned_observer_(terminal_sink_returned_context_);
    } catch (...) {
      // Diagnostics must never perturb guest teardown.
    }
  }
}

void TitleStateHooks::RefreshDispatcherWrapperTraceSnapshotLocked() const
    noexcept {
  if (!core_ || !core_->trace_recorder)
    return;
  trace::DispatcherWrapperSnapshot snapshot;
  {
    std::lock_guard lock(dispatcher_wrapper_counters_mutex_);
    snapshot = dispatcher_wrapper_counters_;
  }
  core_->trace_recorder->DispatcherWrapperLifecycleSnapshot(snapshot);
}

void TitleStateHooks::MaybeEmitTrace(bool force) noexcept {
  if (!core_ || !core_->trace_recorder || !trace_sink_)
    return;
  if (!force)
    ++traced_boundaries_;
  if (!force && traced_boundaries_ != 1 && traced_boundaries_ % 120 != 0) {
    return;
  }
  try {
    RefreshDispatcherWrapperTraceSnapshotLocked();
    const auto serialized = core_->trace_recorder->Serialize();
    trace_sink_(trace_sink_context_, serialized);
  } catch (...) {
    // Diagnostics must never perturb the guest boundary or teardown path.
  }
}

std::string TitleStateHooks::SerializeTrace() const {
  std::lock_guard lock(core_mutex_);
  RefreshDispatcherWrapperTraceSnapshotLocked();
  return core_ && core_->trace_recorder ? core_->trace_recorder->Serialize()
                                        : std::string{};
}

bool TitleStateHooks::Installed() const noexcept {
  return installed_.load(std::memory_order_acquire);
}

bool TitleStateHooks::CoreCreated() const noexcept {
  std::lock_guard lock(core_mutex_);
  return static_cast<bool>(core_);
}

std::optional<bool> TitleStateHooks::CachedInFrontend() const noexcept {
  const int value = cached_frontend_.load(std::memory_order_acquire);
  if (value < 0)
    return std::nullopt;
  return value != 0;
}

state::Snapshot TitleStateHooks::CurrentSnapshot() const {
  std::lock_guard lock(core_mutex_);
  return core_ ? core_->spine.Current() : state::Snapshot{};
}

std::optional<state::ConsumerRead>
TitleStateHooks::ReadState(state::EventCursor cursor,
                           std::size_t max_events) const {
  // Keep the Core alive and preserve the public lock order (core -> spine)
  // through the complete coherent read.
  std::lock_guard lock(core_mutex_);
  if (!core_)
    return std::nullopt;
  return core_->spine.ReadConsumer(cursor, max_events);
}

std::optional<state::EventCursor> TitleStateHooks::StateTailCursor() const {
  std::lock_guard lock(core_mutex_);
  if (!core_)
    return std::nullopt;
  return core_->spine.TailCursor();
}

guest::Admission TitleStateHooks::Enqueue(guest::CommandSubmission submission) {
  // Package commands are admitted only by the fixed preflighted product API.
  // Keeping this check outside the lifecycle lock also makes the bypass
  // refusal independent of whether a guest owner has appeared yet.
  if (std::holds_alternative<guest::LoadPackageCommand>(submission.command))
    return {guest::AdmissionStatus::UnsupportedTarget, 0, 0};
  std::lock_guard lock(core_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) !=
      ShutdownState::Running) {
    return {guest::AdmissionStatus::ShuttingDown, 0, 0};
  }
  if (!core_) {
    return {guest::AdmissionStatus::GuestUnavailable, 0, 0};
  }
  return core_->queue.Enqueue(std::move(submission));
}

SeedAdmission TitleStateHooks::EnqueueRecompUiSeed(
    const std::filesystem::path &launch_game_root,
    thp8_seed_guest::PackageId package) {
  SeedAdmission result;
  result.preflight = thps::thp8_seed::Preflight(
      thps::thp8_seed::Bundle::RecompUiSeed, launch_game_root);
  if (!result.preflight.accepted) {
    result.admission = {guest::AdmissionStatus::GuestUnavailable, 0, 0};
    return result;
  }
  if (package != thp8_seed_guest::PackageId::RecompUiSeed &&
      package != thp8_seed_guest::PackageId::RecompUiSeedLoadOnly) {
    result.admission = {guest::AdmissionStatus::UnsupportedTarget, 0, 0};
    return result;
  }
  std::lock_guard lock(core_mutex_);
  if (shutdown_state_.load(std::memory_order_acquire) !=
      ShutdownState::Running) {
    result.admission = {guest::AdmissionStatus::ShuttingDown, 0, 0};
    return result;
  }
  if (seed_request_pending_ || seed_request_consumed_) {
    result.admission = {guest::AdmissionStatus::StaleRevision, 0, 0};
    return result;
  }
  // Host setup only records the authoritative launch root. The unconditional
  // startup retail LoadPak return atomically claims and revalidates it before
  // executing on that same guest call frame.
  seed_request_pending_ = true;
  seed_request_game_root_ = launch_game_root;
  seed_request_package_ = package;
  result.admission = {guest::AdmissionStatus::Accepted, 0, 0};
  result.deferred_until_boundary = true;
  return result;
}

std::vector<guest::CommandCompletion> TitleStateHooks::TakeCompletions() {
  std::vector<guest::CommandCompletion> result;
  {
    std::lock_guard seed_lock(seed_completion_mutex_);
    result = std::move(seed_completions_);
    seed_completions_.clear();
  }
  std::lock_guard lock(core_mutex_);
  if (!core_)
    return result;
  std::lock_guard completion_lock(core_->completion_mutex);
  auto retained = std::move(core_->retained_completions);
  core_->retained_completions.clear();
  auto queued = core_->queue.TakeCompletions();
  result.insert(result.end(), std::make_move_iterator(retained.begin()),
                std::make_move_iterator(retained.end()));
  result.insert(result.end(), std::make_move_iterator(queued.begin()),
                std::make_move_iterator(queued.end()));
  return result;
}

} // namespace thps8::hooks
