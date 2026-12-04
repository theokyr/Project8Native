#include "title_state_hook_trace.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace thps8::hooks::trace {
namespace {

constexpr std::array<ShutdownLifecycleStage, 15> kShutdownLifecycleStages = {
    ShutdownLifecycleStage::RequestObserved,
    ShutdownLifecycleStage::UiQueueAttempted,
    ShutdownLifecycleStage::UiQueueRejected,
    ShutdownLifecycleStage::UiQueueAccepted,
    ShutdownLifecycleStage::UiCallbackClaimed,
    ShutdownLifecycleStage::PublicationRequested,
    ShutdownLifecycleStage::ShutdownClaimWon,
    ShutdownLifecycleStage::ProducerGateSealed,
    ShutdownLifecycleStage::TerminalIngressDrained,
    ShutdownLifecycleStage::IngressesClosed,
    ShutdownLifecycleStage::GuestQueueDrained,
    ShutdownLifecycleStage::ShutdownStateClosed,
    ShutdownLifecycleStage::PublicationClaimWon,
    ShutdownLifecycleStage::GuestOwnerExitObserved,
    ShutdownLifecycleStage::TerminalSnapshotReady,
};

std::optional<std::size_t> ShutdownStageIndex(
    ShutdownLifecycleStage value) noexcept {
  for (std::size_t index = 0; index < kShutdownLifecycleStages.size(); ++index)
    if (kShutdownLifecycleStages[index] == value) return index;
  return std::nullopt;
}

std::string_view StableName(ShutdownLifecycleStage value) {
  switch (value) {
    case ShutdownLifecycleStage::RequestObserved: return "request_observed";
    case ShutdownLifecycleStage::UiQueueAttempted: return "ui_queue_attempted";
    case ShutdownLifecycleStage::UiQueueRejected: return "ui_queue_rejected";
    case ShutdownLifecycleStage::UiQueueAccepted: return "ui_queue_accepted";
    case ShutdownLifecycleStage::UiCallbackClaimed: return "ui_callback_claimed";
    case ShutdownLifecycleStage::PublicationRequested: return "publication_requested";
    case ShutdownLifecycleStage::ShutdownClaimWon: return "shutdown_claim_won";
    case ShutdownLifecycleStage::ProducerGateSealed: return "producer_gate_sealed";
    case ShutdownLifecycleStage::TerminalIngressDrained: return "terminal_ingress_drained";
    case ShutdownLifecycleStage::IngressesClosed: return "ingresses_closed";
    case ShutdownLifecycleStage::GuestQueueDrained: return "guest_queue_drained";
    case ShutdownLifecycleStage::ShutdownStateClosed: return "shutdown_state_closed";
    case ShutdownLifecycleStage::PublicationClaimWon: return "publication_claim_won";
    case ShutdownLifecycleStage::GuestOwnerExitObserved: return "guest_owner_exit_observed";
    case ShutdownLifecycleStage::TerminalSnapshotReady: return "terminal_snapshot_ready";
  }
  throw std::invalid_argument("unknown ShutdownLifecycleStage");
}

bool ValidShutdownActor(ShutdownLifecycleActor value) noexcept {
  return value == ShutdownLifecycleActor::RuntimeWatcher ||
         value == ShutdownLifecycleActor::UiThread ||
         value == ShutdownLifecycleActor::GuestExitCallback ||
         value == ShutdownLifecycleActor::HooksShutdown ||
         value == ShutdownLifecycleActor::TerminalPublisher;
}

std::string_view StableName(ShutdownLifecycleActor value) {
  switch (value) {
    case ShutdownLifecycleActor::RuntimeWatcher: return "runtime_watcher";
    case ShutdownLifecycleActor::UiThread: return "ui_thread";
    case ShutdownLifecycleActor::GuestExitCallback: return "guest_exit_callback";
    case ShutdownLifecycleActor::HooksShutdown: return "hooks_shutdown";
    case ShutdownLifecycleActor::TerminalPublisher: return "terminal_publisher";
  }
  throw std::invalid_argument("unknown ShutdownLifecycleActor");
}

bool ValidShutdownOwnerRelation(ShutdownOwnerRelation value) noexcept {
  return value == ShutdownOwnerRelation::NotApplicable ||
         value == ShutdownOwnerRelation::BoundaryOwner ||
         value == ShutdownOwnerRelation::AuxiliaryGuest ||
         value == ShutdownOwnerRelation::ZeroIdentity;
}

std::string_view StableName(ShutdownOwnerRelation value) {
  switch (value) {
    case ShutdownOwnerRelation::NotApplicable: return "not_applicable";
    case ShutdownOwnerRelation::BoundaryOwner: return "boundary_owner";
    case ShutdownOwnerRelation::AuxiliaryGuest: return "auxiliary_guest";
    case ShutdownOwnerRelation::ZeroIdentity: return "zero_identity";
  }
  throw std::invalid_argument("unknown ShutdownOwnerRelation");
}

void ValidateToken(std::string_view value, std::string_view field) {
  if (value.empty() || value.size() > 160) {
    throw std::invalid_argument(std::string(field) +
                                " must be a non-empty opaque token");
  }
  for (const unsigned char ch : value) {
    const bool alphanumeric =
        (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
        (ch >= '0' && ch <= '9');
    if (!(alphanumeric || ch == '.' || ch == '_' || ch == ':' || ch == '+' ||
          ch == '-')) {
      throw std::invalid_argument(std::string(field) +
                                  " contains a non-token character");
    }
  }
  if (value.size() > 2 && value[0] == '0' &&
      (value[1] == 'x' || value[1] == 'X')) {
    throw std::invalid_argument(std::string(field) +
                                " must not be pointer-shaped");
  }
}

void AppendQuoted(std::string& out, std::string_view value) {
  out.push_back('"');
  for (const unsigned char ch : value) {
    if (ch == '"' || ch == '\\') out.push_back('\\');
    out.push_back(static_cast<char>(ch));
  }
  out.push_back('"');
}

std::string_view StableName(ThreadNameClass value) {
  switch (value) {
    case ThreadNameClass::Unavailable: return "unavailable";
    case ThreadNameClass::MainXThread: return "main_xthread";
    case ThreadNameClass::Other: return "other";
  }
  throw std::invalid_argument("unknown ThreadNameClass");
}

std::string_view StableName(frontend_readiness::WitnessDisposition value) {
  using D = frontend_readiness::WitnessDisposition;
  switch (value) {
    case D::CapturedFalse: return "captured_false";
    case D::CapturedTrue: return "captured_true";
    case D::ReadUnavailable: return "read_unavailable";
    case D::ZeroPointer: return "zero_pointer";
    case D::AddressOverflow: return "address_overflow";
    case D::TornSnapshot: return "torn_snapshot";
    case D::ReceiverMismatch: return "receiver_mismatch";
    case D::NonCanonicalResult: return "noncanonical_result";
  }
  throw std::invalid_argument("unknown WitnessDisposition");
}

std::string_view StableName(frontend_readiness::ProducerClass value) {
  using P = frontend_readiness::ProducerClass;
  switch (value) {
    case P::SameOwner: return "same_owner";
    case P::OtherOwner: return "other_owner";
    case P::ZeroOwner: return "zero_owner";
  }
  throw std::invalid_argument("unknown ProducerClass");
}

std::string_view StableName(frontend_readiness::CapturePhase value) {
  using P = frontend_readiness::CapturePhase;
  switch (value) {
    case P::Armed: return "armed";
    case P::Capturing: return "capturing";
    case P::Captured: return "captured";
    case P::Failed: return "failed";
  }
  throw std::invalid_argument("unknown CapturePhase");
}

enum class MainHandoffProvenance : std::uint8_t {
  OwnerBoundaryDrain,
  TerminalIngressDrain,
};

std::string_view StableName(MainHandoffProvenance value) {
  switch (value) {
    case MainHandoffProvenance::OwnerBoundaryDrain:
      return "owner_boundary_drain";
    case MainHandoffProvenance::TerminalIngressDrain:
      return "terminal_ingress_drain";
  }
  throw std::invalid_argument("unknown MainHandoffProvenance");
}

struct MainHandoffDerived {
  std::uint32_t ack_open = 0;
  bool ack_balance_valid = false;
  bool ack_caller_partition_valid = false;
  std::uint32_t df50_open = 0;
  bool df50_balance_valid = false;
  std::uint32_t producer_caller_sum = 0;
  bool producer_caller_sum_wrapped = false;
  bool producer_equation_valid = false;
  bool producer_thread_partition_valid = false;
  bool producer_owner_partition_valid = false;
  bool composed_valid = false;
  bool operator==(const MainHandoffDerived&) const = default;
};

struct MainHandoffShape {
  main_handoff::Evidence evidence{};
  MainHandoffDerived derived{};

  bool operator==(const MainHandoffShape& other) const {
    const auto& left = evidence;
    const auto& right = other.evidence;
    return left.ack_entries == right.ack_entries &&
           left.ack_returns == right.ack_returns &&
           left.ack_expected == right.ack_expected &&
           left.ack_unknown == right.ack_unknown &&
           left.ack_balanced == right.ack_balanced &&
           left.ack_caller_stable == right.ack_caller_stable &&
           left.ack_thread_match == right.ack_thread_match &&
           left.ack_before_coordinator == right.ack_before_coordinator &&
           left.ack_reentered == right.ack_reentered &&
           left.ack_attached == right.ack_attached &&
           left.df50_entries == right.df50_entries &&
           left.df50_returns == right.df50_returns &&
           left.producer_publications == right.producer_publications &&
           left.producer_path_a == right.producer_path_a &&
           left.producer_path_b == right.producer_path_b &&
           left.producer_unknown == right.producer_unknown &&
           left.producer_same_thread == right.producer_same_thread &&
           left.producer_other_thread == right.producer_other_thread &&
           left.producer_same_owner == right.producer_same_owner &&
           left.producer_other_owner == right.producer_other_owner &&
           left.coordinator_thread_stable == right.coordinator_thread_stable &&
           left.coordinator_exclusive == right.coordinator_exclusive &&
           left.df50_thread_match == right.df50_thread_match &&
           left.df50_owner_stable == right.df50_owner_stable &&
           left.df50_balanced == right.df50_balanced &&
           left.producer_epoch_stable == right.producer_epoch_stable &&
           left.nested_scope == right.nested_scope &&
           left.usable == right.usable && derived == other.derived;
  }
};

struct MainHandoffRun {
  MainHandoffShape shape{};
  MainHandoffProvenance provenance =
      MainHandoffProvenance::OwnerBoundaryDrain;
  std::uint64_t first_boundary = 0;
  std::uint64_t last_boundary = 0;
  std::uint64_t first_sequence = 0;
  std::uint64_t last_sequence = 0;
  std::uint64_t count = 0;
};

struct MainHandoffRecordRef {
  bool run = false;
  std::size_t index = 0;
};

struct MainTailTaskVisitDerived {
  std::uint32_t task_open = 0;
  std::uint32_t opaque_open = 0;
  bool balance_valid = false;
  bool caller_partition_valid = false;
  bool opaque_balance_valid = false;
  bool opaque_caller_partition_valid = false;
  bool order_valid = false;
  bool composed_valid = false;
  bool operator==(const MainTailTaskVisitDerived&) const = default;
};

MainTailTaskVisitDerived DeriveMainTailTaskVisit(
    const main_tail_task_visit::Evidence& evidence) noexcept {
  MainTailTaskVisitDerived out{};
  out.balance_valid = evidence.task_entries >= evidence.task_returns;
  if (out.balance_valid) out.task_open = evidence.task_entries - evidence.task_returns;
  out.caller_partition_valid =
      static_cast<std::uint64_t>(evidence.expected_caller_entries) +
      evidence.unknown_caller_entries == evidence.task_entries;
  out.opaque_balance_valid = evidence.opaque_entries >= evidence.opaque_returns;
  if (out.opaque_balance_valid)
    out.opaque_open = evidence.opaque_entries - evidence.opaque_returns;
  out.opaque_caller_partition_valid =
      static_cast<std::uint64_t>(evidence.expected_opaque_caller_entries) +
          evidence.unknown_opaque_caller_entries == evidence.opaque_entries;
  out.order_valid = evidence.task_before_opaque;
  out.composed_valid =
      evidence.usable && evidence.interval_ordinal != 0 &&
      evidence.sequence != 0 && evidence.task_entries == 1 &&
      evidence.task_returns == 1 && out.task_open == 0 &&
      evidence.expected_caller_entries == 1 &&
      evidence.unknown_caller_entries == 0 &&
      evidence.opaque_entries == 1 && evidence.opaque_returns == 1 &&
      out.opaque_open == 0 &&
      evidence.expected_opaque_caller_entries == 1 &&
      evidence.unknown_opaque_caller_entries == 0 &&
      evidence.interval_thread_stable && evidence.task_thread_match &&
      evidence.task_caller_stable && evidence.task_balanced &&
      !evidence.reentered && evidence.opaque_thread_match &&
      evidence.opaque_caller_stable && evidence.opaque_balanced &&
      !evidence.opaque_reentered && out.order_valid &&
      evidence.boundary_thread_match && out.caller_partition_valid &&
      out.opaque_balance_valid && out.opaque_caller_partition_valid;
  return out;
}

struct MainTailTaskVisitShape {
  main_tail_task_visit::Evidence evidence{};
  MainTailTaskVisitDerived derived{};
  bool operator==(const MainTailTaskVisitShape& other) const {
    auto left = evidence;
    auto right = other.evidence;
    left.sequence = right.sequence = 0;
    left.interval_ordinal = right.interval_ordinal = 0;
    return left.task_entries == right.task_entries &&
           left.task_returns == right.task_returns &&
           left.expected_caller_entries == right.expected_caller_entries &&
           left.unknown_caller_entries == right.unknown_caller_entries &&
           left.opaque_entries == right.opaque_entries &&
           left.opaque_returns == right.opaque_returns &&
           left.expected_opaque_caller_entries == right.expected_opaque_caller_entries &&
           left.unknown_opaque_caller_entries == right.unknown_opaque_caller_entries &&
           left.interval_thread_stable == right.interval_thread_stable &&
           left.task_thread_match == right.task_thread_match &&
           left.task_caller_stable == right.task_caller_stable &&
           left.task_balanced == right.task_balanced &&
           left.reentered == right.reentered &&
           left.opaque_thread_match == right.opaque_thread_match &&
           left.opaque_caller_stable == right.opaque_caller_stable &&
           left.opaque_balanced == right.opaque_balanced &&
           left.opaque_reentered == right.opaque_reentered &&
           left.task_before_opaque == right.task_before_opaque &&
           left.boundary_thread_match == right.boundary_thread_match &&
           left.usable == right.usable && derived == other.derived;
  }
};

struct MainTailTaskVisitRun {
  MainTailTaskVisitShape shape{};
  bool terminal = false;
  std::uint64_t first_boundary = 0, last_boundary = 0;
  std::uint64_t first_handoff_sequence = 0, last_handoff_sequence = 0;
  std::uint64_t first_sequence = 0, last_sequence = 0;
  std::uint64_t first_interval_ordinal = 0, last_interval_ordinal = 0;
  std::uint64_t count = 0;
};

MainHandoffShape MakeMainHandoffShape(
    const main_handoff::Evidence& evidence,
    const MainHandoffDerived& derived) noexcept {
  auto normalized = evidence;
  normalized.sequence = 0;
  return {.evidence = normalized, .derived = derived};
}

MainHandoffDerived DeriveMainHandoff(
    const main_handoff::Evidence& evidence) noexcept {
  MainHandoffDerived derived{};
  derived.ack_balance_valid = evidence.ack_entries >= evidence.ack_returns;
  if (derived.ack_balance_valid)
    derived.ack_open = evidence.ack_entries - evidence.ack_returns;
  derived.ack_caller_partition_valid =
      static_cast<std::uint64_t>(evidence.ack_expected) +
          evidence.ack_unknown == evidence.ack_entries;
  derived.df50_balance_valid = evidence.df50_entries >= evidence.df50_returns;
  if (derived.df50_balance_valid)
    derived.df50_open = evidence.df50_entries - evidence.df50_returns;

  const std::uint64_t caller_sum =
      static_cast<std::uint64_t>(evidence.producer_path_a) +
      evidence.producer_path_b + evidence.producer_unknown;
  derived.producer_caller_sum_wrapped =
      caller_sum > std::numeric_limits<std::uint32_t>::max();
  derived.producer_caller_sum = static_cast<std::uint32_t>(caller_sum);
  derived.producer_equation_valid =
      derived.producer_caller_sum == evidence.producer_publications;

  const std::uint64_t thread_sum =
      static_cast<std::uint64_t>(evidence.producer_same_thread) +
      evidence.producer_other_thread;
  derived.producer_thread_partition_valid =
      thread_sum == evidence.producer_publications;
  const std::uint64_t owner_sum =
      static_cast<std::uint64_t>(evidence.producer_same_owner) +
      evidence.producer_other_owner;
  derived.producer_owner_partition_valid =
      owner_sum == evidence.producer_publications;
  derived.composed_valid =
      evidence.sequence != 0 && evidence.ack_entries == 1 &&
      evidence.ack_returns == 1 && derived.ack_open == 0 &&
      evidence.ack_expected == 1 && evidence.ack_unknown == 0 &&
      derived.ack_balance_valid && derived.ack_caller_partition_valid &&
      evidence.ack_balanced && evidence.ack_caller_stable &&
      evidence.ack_thread_match && evidence.ack_before_coordinator &&
      !evidence.ack_reentered && evidence.ack_attached &&
      evidence.coordinator_thread_stable &&
      evidence.coordinator_exclusive &&
      evidence.df50_thread_match && evidence.df50_owner_stable &&
      evidence.df50_balanced && derived.df50_balance_valid &&
      evidence.df50_entries == 1 && evidence.df50_returns == 1 &&
      derived.df50_open == 0 && !evidence.nested_scope &&
      evidence.producer_epoch_stable && !derived.producer_caller_sum_wrapped &&
      derived.producer_equation_valid &&
      derived.producer_thread_partition_valid &&
      derived.producer_owner_partition_valid && evidence.usable;
  return derived;
}

std::string_view StableName(CompletionStatus value) {
  switch (value) {
    case CompletionStatus::Success: return "success";
    case CompletionStatus::Rejected: return "rejected";
    case CompletionStatus::Cancelled: return "cancelled";
    case CompletionStatus::Expired: return "expired";
    case CompletionStatus::GuestUnavailable: return "guest_unavailable";
    case CompletionStatus::WrongThread: return "wrong_thread";
    case CompletionStatus::GuestFault: return "guest_fault";
  }
  throw std::invalid_argument("unknown CompletionStatus");
}

std::string_view StableName(guest::ExecutionMode value) {
  switch (value) {
    case guest::ExecutionMode::None: return "none";
    case guest::ExecutionMode::GuestCallFrame: return "guest_call_frame";
    case guest::ExecutionMode::HostDiagnostic: return "host_diagnostic";
  }
  throw std::invalid_argument("unknown guest ExecutionMode");
}

std::string_view StableName(guest::OwnerBindStatus value) {
  switch (value) {
    case guest::OwnerBindStatus::Bound: return "bound";
    case guest::OwnerBindStatus::AlreadyBound: return "already_bound";
    case guest::OwnerBindStatus::ZeroOwner: return "zero_owner";
    case guest::OwnerBindStatus::ConflictingOwner: return "conflicting_owner";
  }
  throw std::invalid_argument("unknown guest OwnerBindStatus");
}

std::string_view StableName(guest::AdmissionStatus value) {
  switch (value) {
    case guest::AdmissionStatus::Accepted: return "accepted";
    case guest::AdmissionStatus::QueueFull: return "queue_full";
    case guest::AdmissionStatus::ShuttingDown: return "shutting_down";
    case guest::AdmissionStatus::UnsupportedTarget: return "unsupported_target";
    case guest::AdmissionStatus::StaleRevision: return "stale_revision";
    case guest::AdmissionStatus::GuestUnavailable: return "guest_unavailable";
  }
  throw std::invalid_argument("unknown guest AdmissionStatus");
}

std::string_view StableName(guest::DrainStatus value) {
  switch (value) {
    case guest::DrainStatus::Drained: return "drained";
    case guest::DrainStatus::UnboundOwner: return "unbound_owner";
    case guest::DrainStatus::ZeroOwner: return "zero_owner";
    case guest::DrainStatus::WrongOwner: return "wrong_owner";
    case guest::DrainStatus::MissingExecutionFrame:
      return "missing_execution_frame";
    case guest::DrainStatus::Sealed: return "sealed";
  }
  throw std::invalid_argument("unknown guest DrainStatus");
}

constexpr std::size_t kFrontendUnavailableReasonCount = 10;

std::string_view StableName(FrontendUnavailableReason value) {
  switch (value) {
    case FrontendUnavailableReason::None: return "none";
    case FrontendUnavailableReason::ReadFailure: return "read_failure";
    case FrontendUnavailableReason::ReadBudgetExhausted:
      return "read_budget_exhausted";
    case FrontendUnavailableReason::NullPointer: return "null_pointer";
    case FrontendUnavailableReason::MisalignedPointer:
      return "misaligned_pointer";
    case FrontendUnavailableReason::AddressOverflow: return "address_overflow";
    case FrontendUnavailableReason::TornSnapshot: return "torn_snapshot";
    case FrontendUnavailableReason::InvalidHashBits: return "invalid_hash_bits";
    case FrontendUnavailableReason::LookupMiss: return "lookup_miss";
    case FrontendUnavailableReason::CycleDetected: return "cycle_detected";
    case FrontendUnavailableReason::EntryBudgetExhausted:
      return "entry_budget_exhausted";
  }
  throw std::invalid_argument("unknown FrontendUnavailableReason");
}

std::size_t ReasonIndex(FrontendUnavailableReason value) {
  switch (value) {
    case FrontendUnavailableReason::ReadFailure: return 0;
    case FrontendUnavailableReason::ReadBudgetExhausted: return 1;
    case FrontendUnavailableReason::NullPointer: return 2;
    case FrontendUnavailableReason::MisalignedPointer: return 3;
    case FrontendUnavailableReason::AddressOverflow: return 4;
    case FrontendUnavailableReason::TornSnapshot: return 5;
    case FrontendUnavailableReason::InvalidHashBits: return 6;
    case FrontendUnavailableReason::LookupMiss: return 7;
    case FrontendUnavailableReason::CycleDetected: return 8;
    case FrontendUnavailableReason::EntryBudgetExhausted: return 9;
    case FrontendUnavailableReason::None:
      throw std::invalid_argument("None is not an unavailable reason");
  }
  throw std::invalid_argument("unknown FrontendUnavailableReason");
}

constexpr std::array<FrontendUnavailableReason,
                     kFrontendUnavailableReasonCount>
    kFrontendUnavailableReasons = {
        FrontendUnavailableReason::ReadFailure,
        FrontendUnavailableReason::ReadBudgetExhausted,
        FrontendUnavailableReason::NullPointer,
        FrontendUnavailableReason::MisalignedPointer,
        FrontendUnavailableReason::AddressOverflow,
        FrontendUnavailableReason::TornSnapshot,
        FrontendUnavailableReason::InvalidHashBits,
        FrontendUnavailableReason::LookupMiss,
        FrontendUnavailableReason::CycleDetected,
        FrontendUnavailableReason::EntryBudgetExhausted,
};

constexpr std::size_t kPauseUnavailableReasonCount = 3;

std::string_view StableName(PauseUnavailableReason value) {
  switch (value) {
    case PauseUnavailableReason::None: return "none";
    case PauseUnavailableReason::ReadFailure: return "read_failure";
    case PauseUnavailableReason::ReadBudgetExhausted:
      return "read_budget_exhausted";
    case PauseUnavailableReason::TornSnapshot: return "torn_snapshot";
  }
  throw std::invalid_argument("unknown PauseUnavailableReason");
}

std::string_view StableName(pause::PauseCallerClass value) {
  using Caller = pause::PauseCallerClass;
  switch (value) {
    case Caller::PauseGame: return "pause_game";
    case Caller::UnPauseGame: return "unpause_game";
    case Caller::DirectPause82198460: return "internal_pause_a";
    case Caller::DirectUnpause821984B8: return "internal_unpause_a";
    case Caller::DirectCaller8217D3E8: return "internal_clear_b";
    case Caller::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown PauseCallerClass");
}

constexpr std::size_t kPhaseProjectionReasonCount = 23;

std::string_view StableName(PhaseProjectionReason value) {
  switch (value) {
    case PauseProjectionReason::PauseGameAsserted: return "pause_game_asserted";
    case PauseProjectionReason::UnPauseGameWithdrawn:
      return "unpause_game_withdrawn";
    case PauseProjectionReason::StableRunningWithdrawn:
      return "stable_running_withdrawn";
    case PauseProjectionReason::StablePausedHeld: return "stable_paused_held";
    case PauseProjectionReason::ReadUnavailable: return "read_unavailable";
    case PauseProjectionReason::WrongBoundaryOwner:
      return "wrong_boundary_owner";
    case PauseProjectionReason::IngressLoss: return "ingress_loss";
    case PauseProjectionReason::MultipleSetterRecords:
      return "multiple_setter_records";
    case PauseProjectionReason::UnusableSetterRecord:
      return "unusable_setter_record";
    case PauseProjectionReason::UnknownOrInternalCaller:
      return "unknown_or_internal_caller";
    case PauseProjectionReason::OwnerThreadMismatch:
      return "owner_thread_mismatch";
    case PauseProjectionReason::ValueDisagreement: return "value_disagreement";
    case PhaseProjectionReason::FrontendAsserted: return "frontend_asserted";
    case PhaseProjectionReason::StableNotFrontendWithdrawn:
      return "stable_not_frontend_withdrawn";
    case PhaseProjectionReason::StableFrontendHeld:
      return "stable_frontend_held";
    case PhaseProjectionReason::FrontendUnavailableInvalidated:
      return "frontend_unavailable_invalidated";
    case PhaseProjectionReason::FrontendUnavailableInactive:
      return "frontend_unavailable_inactive";
    case PhaseProjectionReason::LoadingAsserted: return "loading_asserted";
    case PhaseProjectionReason::LoadingWithdrawn: return "loading_withdrawn";
    case PhaseProjectionReason::StableLoadingHeld:
      return "stable_loading_held";
    case PhaseProjectionReason::StableNotLoadingHeld:
      return "stable_not_loading_held";
    case PhaseProjectionReason::LoadingEvidenceInvalidated:
      return "loading_evidence_invalidated";
    case PhaseProjectionReason::LoadingInactive: return "loading_inactive";
  }
  throw std::invalid_argument("unknown PhaseProjectionReason");
}

constexpr std::array<PhaseProjectionReason, kPhaseProjectionReasonCount>
    kPhaseProjectionReasons = {
        PauseProjectionReason::PauseGameAsserted,
        PauseProjectionReason::UnPauseGameWithdrawn,
        PauseProjectionReason::StableRunningWithdrawn,
        PauseProjectionReason::StablePausedHeld,
        PauseProjectionReason::ReadUnavailable,
        PauseProjectionReason::WrongBoundaryOwner,
        PauseProjectionReason::IngressLoss,
        PauseProjectionReason::MultipleSetterRecords,
        PauseProjectionReason::UnusableSetterRecord,
        PauseProjectionReason::UnknownOrInternalCaller,
        PauseProjectionReason::OwnerThreadMismatch,
        PauseProjectionReason::ValueDisagreement,
        PhaseProjectionReason::FrontendAsserted,
        PhaseProjectionReason::StableNotFrontendWithdrawn,
        PhaseProjectionReason::StableFrontendHeld,
        PhaseProjectionReason::FrontendUnavailableInvalidated,
        PhaseProjectionReason::FrontendUnavailableInactive,
        PhaseProjectionReason::LoadingAsserted,
        PhaseProjectionReason::LoadingWithdrawn,
        PhaseProjectionReason::StableLoadingHeld,
        PhaseProjectionReason::StableNotLoadingHeld,
        PhaseProjectionReason::LoadingEvidenceInvalidated,
        PhaseProjectionReason::LoadingInactive,
};

std::size_t ReasonIndex(PhaseProjectionReason value) {
  for (std::size_t i = 0; i < kPhaseProjectionReasons.size(); ++i) {
    if (kPhaseProjectionReasons[i] == value) return i;
  }
  throw std::invalid_argument("unknown PhaseProjectionReason");
}

bool PhaseReasonCompatible(state::SourceId source,
                           PhaseProjectionReason reason) noexcept {
  switch (source) {
    case state::SourceId::OfflinePauseTransition:
      return reason >= PhaseProjectionReason::PauseGameAsserted &&
             reason <= PhaseProjectionReason::ValueDisagreement;
    case state::SourceId::FrontendMap:
      return reason >= PhaseProjectionReason::FrontendAsserted &&
             reason <= PhaseProjectionReason::FrontendUnavailableInactive;
    case state::SourceId::LoadingScreenNormalized:
      return reason >= PhaseProjectionReason::LoadingAsserted &&
             reason <= PhaseProjectionReason::LoadingInactive;
    case state::SourceId::Count: return false;
  }
  return false;
}

std::size_t SourceIndex(state::SourceId value) {
  const auto index = static_cast<std::size_t>(value);
  if (index >= state::kSourceCount)
    throw std::invalid_argument("unknown phase claim source");
  return index;
}

std::string_view StableName(state::SourceId value) {
  switch (value) {
    case state::SourceId::OfflinePauseTransition:
      return "offline_pause_transition";
    case state::SourceId::FrontendMap: return "frontend_map";
    case state::SourceId::LoadingScreenNormalized:
      return "loading_screen_normalized";
    case state::SourceId::Count: break;
  }
  throw std::invalid_argument("unknown phase claim source");
}

std::string_view StableName(state::ClaimDiagnostic value) {
  using Diagnostic = state::ClaimDiagnostic;
  switch (value) {
    case Diagnostic::None: return "none";
    case Diagnostic::UnknownSource: return "unknown_source";
    case Diagnostic::SourceNotEligible: return "source_not_eligible";
    case Diagnostic::ZeroSequence: return "zero_sequence";
    case Diagnostic::StaleOrDuplicateSequence: return "stale_or_duplicate_sequence";
    case Diagnostic::InvalidPhase: return "invalid_phase";
    case Diagnostic::InvalidHistoryReset: return "invalid_history_reset";
    case Diagnostic::InvalidSourceCombination: return "invalid_source_combination";
  }
  throw std::invalid_argument("unknown ClaimDiagnostic");
}

std::string_view StableName(state::PhaseResolution value) {
  switch (value) {
    case state::PhaseResolution::NoClaims: return "no_claims";
    case state::PhaseResolution::Agreed: return "agreed";
    case state::PhaseResolution::Conflict: return "conflict";
  }
  throw std::invalid_argument("unknown PhaseResolution");
}

std::string_view StableName(state::HistoryResetReason value) {
  switch (value) {
    case state::HistoryResetReason::PauseTransition:
      return "pause_transition";
    case state::HistoryResetReason::SourceInvalidated:
      return "source_invalidated";
    default:
      return "other";
  }
}

std::size_t ReasonIndex(PauseUnavailableReason value) {
  switch (value) {
    case PauseUnavailableReason::ReadFailure: return 0;
    case PauseUnavailableReason::ReadBudgetExhausted: return 1;
    case PauseUnavailableReason::TornSnapshot: return 2;
    case PauseUnavailableReason::None:
      throw std::invalid_argument("None is not an unavailable reason");
  }
  throw std::invalid_argument("unknown PauseUnavailableReason");
}

constexpr std::array<PauseUnavailableReason, kPauseUnavailableReasonCount>
    kPauseUnavailableReasons = {
        PauseUnavailableReason::ReadFailure,
        PauseUnavailableReason::ReadBudgetExhausted,
        PauseUnavailableReason::TornSnapshot,
};

enum class MovieObservationReason : std::uint8_t {
  StructurallyUsable,
  UnknownCaller,
  ProducerOwnerMismatch,
  GlobalGateUnavailable,
  EnabledUnavailable,
  PlayingLatchUnavailable,
  PrimaryPresenceUnavailable,
  PrimaryPlus64Unavailable,
  SecondaryPresenceUnavailable,
};

constexpr std::array<MovieObservationReason, 9> kMovieObservationReasons = {
    MovieObservationReason::StructurallyUsable,
    MovieObservationReason::UnknownCaller,
    MovieObservationReason::ProducerOwnerMismatch,
    MovieObservationReason::GlobalGateUnavailable,
    MovieObservationReason::EnabledUnavailable,
    MovieObservationReason::PlayingLatchUnavailable,
    MovieObservationReason::PrimaryPresenceUnavailable,
    MovieObservationReason::PrimaryPlus64Unavailable,
    MovieObservationReason::SecondaryPresenceUnavailable,
};

std::string_view StableName(MovieObservationReason value) {
  switch (value) {
    case MovieObservationReason::StructurallyUsable:
      return "structurally_usable";
    case MovieObservationReason::UnknownCaller: return "unknown_caller";
    case MovieObservationReason::ProducerOwnerMismatch:
      return "producer_owner_mismatch";
    case MovieObservationReason::GlobalGateUnavailable:
      return "global_gate_unavailable";
    case MovieObservationReason::EnabledUnavailable:
      return "enabled_unavailable";
    case MovieObservationReason::PlayingLatchUnavailable:
      return "playing_latch_unavailable";
    case MovieObservationReason::PrimaryPresenceUnavailable:
      return "primary_presence_unavailable";
    case MovieObservationReason::PrimaryPlus64Unavailable:
      return "primary_plus_64_unavailable";
    case MovieObservationReason::SecondaryPresenceUnavailable:
      return "secondary_presence_unavailable";
  }
  throw std::invalid_argument("unknown MovieObservationReason");
}

std::size_t ReasonIndex(MovieObservationReason value) {
  for (std::size_t index = 0; index < kMovieObservationReasons.size(); ++index) {
    if (kMovieObservationReasons[index] == value) return index;
  }
  throw std::invalid_argument("unknown MovieObservationReason");
}

MovieObservationReason MovieReason(
    const movie::MovieTransitionEvidence& evidence) {
  const auto& value = evidence.observation;
  if (!evidence.producer_owner_match) {
    return MovieObservationReason::ProducerOwnerMismatch;
  }
  if (value.caller == movie::MovieCallerClass::Unknown) {
    return MovieObservationReason::UnknownCaller;
  }
  if (!value.global_gate_valid) {
    return MovieObservationReason::GlobalGateUnavailable;
  }
  if (!value.enabled_valid) return MovieObservationReason::EnabledUnavailable;
  if (!value.playing_latch_valid) {
    return MovieObservationReason::PlayingLatchUnavailable;
  }
  if (!value.primary_present_valid) {
    return MovieObservationReason::PrimaryPresenceUnavailable;
  }
  if (value.primary_present && !value.primary_plus_64_word_valid) {
    return MovieObservationReason::PrimaryPlus64Unavailable;
  }
  if (!value.secondary_present_valid) {
    return MovieObservationReason::SecondaryPresenceUnavailable;
  }
  return MovieObservationReason::StructurallyUsable;
}

std::string_view StableName(movie::MovieCallerClass value) {
  switch (value) {
    case movie::MovieCallerClass::MediaMovieUpdater:
      return "media_movie_updater";
    case movie::MovieCallerClass::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown MovieCallerClass");
}

enum class SkaterObservationReason : std::uint8_t {
  StructurallyUsable,
  ProducerOwnerMismatch,
  UnknownCaller,
  ManagerGlobalUnavailable,
  ManagerMismatch,
  ObjectUnavailable,
  PostKeyUnavailable,
  RequestedKeyMismatch,
  PostLinksUnavailable,
  LinkShapeUnavailable,
  RawObservation,
  IncompleteRekey,
  LinkShapeMismatch,
};

constexpr std::array<SkaterObservationReason, 13> kSkaterReasons = {
    SkaterObservationReason::StructurallyUsable,
    SkaterObservationReason::ProducerOwnerMismatch,
    SkaterObservationReason::UnknownCaller,
    SkaterObservationReason::ManagerGlobalUnavailable,
    SkaterObservationReason::ManagerMismatch,
    SkaterObservationReason::ObjectUnavailable,
    SkaterObservationReason::PostKeyUnavailable,
    SkaterObservationReason::RequestedKeyMismatch,
    SkaterObservationReason::PostLinksUnavailable,
    SkaterObservationReason::LinkShapeUnavailable,
    SkaterObservationReason::RawObservation,
    SkaterObservationReason::IncompleteRekey,
    SkaterObservationReason::LinkShapeMismatch,
};

std::string_view StableName(SkaterObservationReason value) {
  switch (value) {
    case SkaterObservationReason::StructurallyUsable: return "structurally_usable";
    case SkaterObservationReason::ProducerOwnerMismatch: return "producer_owner_mismatch";
    case SkaterObservationReason::UnknownCaller: return "unknown_caller";
    case SkaterObservationReason::ManagerGlobalUnavailable: return "manager_global_unavailable";
    case SkaterObservationReason::ManagerMismatch: return "manager_mismatch";
    case SkaterObservationReason::ObjectUnavailable: return "object_unavailable";
    case SkaterObservationReason::PostKeyUnavailable: return "post_key_unavailable";
    case SkaterObservationReason::RequestedKeyMismatch: return "requested_key_mismatch";
    case SkaterObservationReason::PostLinksUnavailable: return "post_links_unavailable";
    case SkaterObservationReason::LinkShapeUnavailable: return "link_shape_unavailable";
    case SkaterObservationReason::RawObservation: return "raw_observation";
    case SkaterObservationReason::IncompleteRekey: return "incomplete_rekey";
    case SkaterObservationReason::LinkShapeMismatch: return "link_shape_mismatch";
  }
  throw std::invalid_argument("unknown SkaterObservationReason");
}

std::string_view StableName(skater::RegistryCallerClass value) {
  switch (value) {
    case skater::RegistryCallerClass::RekeyInsert: return "rekey_insert";
    case skater::RegistryCallerClass::FinalAttach: return "final_attach";
    case skater::RegistryCallerClass::RekeyRemove: return "rekey_remove";
    case skater::RegistryCallerClass::FinalDetach: return "final_detach";
    case skater::RegistryCallerClass::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown RegistryCallerClass");
}

std::string_view StableName(skater::CandidateKind value) {
  switch (value) {
    case skater::CandidateKind::Raw: return "raw";
    case skater::CandidateKind::CandidateBegin: return "candidate_begin";
    case skater::CandidateKind::CandidateEnd: return "candidate_end";
    case skater::CandidateKind::CandidateRekey: return "candidate_rekey";
    case skater::CandidateKind::IncompleteRekey: return "incomplete_rekey";
  }
  throw std::invalid_argument("unknown CandidateKind");
}

std::string_view StableName(skater::LinkShape value) {
  switch (value) {
    case skater::LinkShape::Unavailable: return "unavailable";
    case skater::LinkShape::Detached: return "detached";
    case skater::LinkShape::Attached: return "attached";
    case skater::LinkShape::Partial: return "partial";
  }
  throw std::invalid_argument("unknown LinkShape");
}

template <typename T, std::size_t N>
std::size_t EnumIndex(const std::array<T, N>& values, T value,
                      const char* message) {
  for (std::size_t index = 0; index < values.size(); ++index) {
    if (values[index] == value) return index;
  }
  throw std::invalid_argument(message);
}

constexpr std::array<skater::RegistryCallerClass, 5> kSkaterCallers = {
    skater::RegistryCallerClass::RekeyInsert,
    skater::RegistryCallerClass::FinalAttach,
    skater::RegistryCallerClass::RekeyRemove,
    skater::RegistryCallerClass::FinalDetach,
    skater::RegistryCallerClass::Unknown,
};
constexpr std::array<skater::CandidateKind, 5> kSkaterKinds = {
    skater::CandidateKind::Raw, skater::CandidateKind::CandidateBegin,
    skater::CandidateKind::CandidateEnd, skater::CandidateKind::CandidateRekey,
    skater::CandidateKind::IncompleteRekey,
};
constexpr std::array<skater::LinkShape, 4> kSkaterShapes = {
    skater::LinkShape::Unavailable, skater::LinkShape::Detached,
    skater::LinkShape::Attached, skater::LinkShape::Partial,
};

SkaterObservationReason SkaterReason(const skater::RegistryEvidence& evidence) {
  const auto& value = evidence.observation;
  // Precedence is intentionally stable: authority, caller, then reads from
  // the registry root outward.
  if (!evidence.producer_owner_match) return SkaterObservationReason::ProducerOwnerMismatch;
  if (value.caller == skater::RegistryCallerClass::Unknown) return SkaterObservationReason::UnknownCaller;
  if (!value.manager_global_valid) return SkaterObservationReason::ManagerGlobalUnavailable;
  if (!value.manager_matches_global) return SkaterObservationReason::ManagerMismatch;
  if (!value.object_present) return SkaterObservationReason::ObjectUnavailable;
  if (!value.post_key_valid) return SkaterObservationReason::PostKeyUnavailable;
  const bool is_register = value.caller == skater::RegistryCallerClass::RekeyInsert ||
                           value.caller == skater::RegistryCallerClass::FinalAttach;
  if (is_register && !value.requested_key_matches_post) return SkaterObservationReason::RequestedKeyMismatch;
  if (!value.post_links_valid) return SkaterObservationReason::PostLinksUnavailable;
  if (value.link_shape == skater::LinkShape::Unavailable) return SkaterObservationReason::LinkShapeUnavailable;
  if (evidence.kind == skater::CandidateKind::Raw)
    return SkaterObservationReason::RawObservation;
  if (evidence.kind == skater::CandidateKind::IncompleteRekey)
    return SkaterObservationReason::IncompleteRekey;
  const bool shape_matches =
      ((evidence.kind == skater::CandidateKind::CandidateBegin ||
        evidence.kind == skater::CandidateKind::CandidateRekey) &&
       value.link_shape == skater::LinkShape::Attached) ||
      (evidence.kind == skater::CandidateKind::CandidateEnd &&
       value.link_shape == skater::LinkShape::Detached);
  if (!shape_matches) return SkaterObservationReason::LinkShapeMismatch;
  return SkaterObservationReason::StructurallyUsable;
}

bool ExpectedSkaterUsable(const skater::RegistryEvidence& evidence) {
  return SkaterReason(evidence) == SkaterObservationReason::StructurallyUsable;
}

enum class LoadingScreenReason : std::uint8_t {
  StructurallyUsable,
  ProducerOwnerMismatch,
  UnknownCaller,
  UnknownOperation,
  CallerOperationMismatch,
  ActiveReadUnavailable,
  PostconditionMismatch,
};

constexpr std::array<LoadingScreenReason, 7> kLoadingScreenReasons = {
    LoadingScreenReason::StructurallyUsable,
    LoadingScreenReason::ProducerOwnerMismatch,
    LoadingScreenReason::UnknownCaller,
    LoadingScreenReason::UnknownOperation,
    LoadingScreenReason::CallerOperationMismatch,
    LoadingScreenReason::ActiveReadUnavailable,
    LoadingScreenReason::PostconditionMismatch,
};
constexpr std::array<loading_screen::Operation, 3> kLoadingScreenOperations = {
    loading_screen::Operation::Show, loading_screen::Operation::Hide,
    loading_screen::Operation::Unknown};
constexpr std::array<loading_screen::CallerClass, 4> kLoadingScreenCallers = {
    loading_screen::CallerClass::ScriptShow,
    loading_screen::CallerClass::InternalShow,
    loading_screen::CallerClass::ScriptHide,
    loading_screen::CallerClass::Unknown};

std::string_view StableName(LoadingScreenReason value) {
  switch (value) {
    case LoadingScreenReason::StructurallyUsable: return "structurally_usable";
    case LoadingScreenReason::ProducerOwnerMismatch: return "producer_owner_mismatch";
    case LoadingScreenReason::UnknownCaller: return "unknown_caller";
    case LoadingScreenReason::UnknownOperation: return "unknown_operation";
    case LoadingScreenReason::CallerOperationMismatch: return "caller_operation_mismatch";
    case LoadingScreenReason::ActiveReadUnavailable: return "active_read_unavailable";
    case LoadingScreenReason::PostconditionMismatch: return "postcondition_mismatch";
  }
  throw std::invalid_argument("unknown LoadingScreenReason");
}

std::string_view StableName(loading_screen::Operation value) {
  switch (value) {
    case loading_screen::Operation::Show: return "show";
    case loading_screen::Operation::Hide: return "hide";
    case loading_screen::Operation::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown loading screen operation");
}

std::string_view StableName(loading_screen::CallerClass value) {
  switch (value) {
    case loading_screen::CallerClass::ScriptShow: return "script_show";
    case loading_screen::CallerClass::InternalShow: return "internal_show";
    case loading_screen::CallerClass::ScriptHide: return "script_hide";
    case loading_screen::CallerClass::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown loading screen caller");
}

LoadingScreenReason LoadingReason(const loading_screen::Evidence& evidence) {
  const auto& value = evidence.observation;
  if (!evidence.producer_owner_match)
    return LoadingScreenReason::ProducerOwnerMismatch;
  if (value.caller == loading_screen::CallerClass::Unknown)
    return LoadingScreenReason::UnknownCaller;
  if (value.operation == loading_screen::Operation::Unknown)
    return LoadingScreenReason::UnknownOperation;
  if (!evidence.caller_operation_match)
    return LoadingScreenReason::CallerOperationMismatch;
  if (!value.active_valid) return LoadingScreenReason::ActiveReadUnavailable;
  if (!evidence.postcondition_match)
    return LoadingScreenReason::PostconditionMismatch;
  return LoadingScreenReason::StructurallyUsable;
}

bool ExpectedLoadingScreenUsable(const loading_screen::Evidence& evidence) {
  return LoadingReason(evidence) == LoadingScreenReason::StructurallyUsable;
}

std::string_view StableName(LevelLaunchRecordProvenance value) {
  switch (value) {
    case LevelLaunchRecordProvenance::BoundaryOwnerDrain:
      return "boundary_owner_drain";
    case LevelLaunchRecordProvenance::TerminalOwnerDrain:
      return "terminal_owner_drain";
  }
  throw std::invalid_argument("unknown level launch provenance");
}

std::string_view StableName(level_launch::CallerClass value) {
  switch (value) {
    case level_launch::CallerClass::LaunchLevel: return "launch_level";
    case level_launch::CallerClass::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown level launch caller");
}

std::string_view StableName(level_launch::ManagerClass value) {
  switch (value) {
    case level_launch::ManagerClass::Usable: return "usable";
    case level_launch::ManagerClass::Null: return "null";
    case level_launch::ManagerClass::Misaligned: return "misaligned";
    case level_launch::ManagerClass::AddressOverflow:
      return "address_overflow";
  }
  throw std::invalid_argument("unknown level launch manager class");
}

std::string_view StableName(level_launch::ReadState value) {
  switch (value) {
    case level_launch::ReadState::Unavailable: return "unavailable";
    case level_launch::ReadState::Stable: return "stable";
    case level_launch::ReadState::Torn: return "torn";
  }
  throw std::invalid_argument("unknown level launch read state");
}

bool ExpectedLevelLaunchCallerMatch(const level_launch::Observation& value) {
  return value.caller == level_launch::CallerClass::LaunchLevel;
}

bool ExpectedLevelLaunchStructuralMatch(
    const level_launch::Observation& value) {
  return value.manager_class == level_launch::ManagerClass::Usable &&
         value.manager_global_state == level_launch::ReadState::Stable &&
         value.manager_matches_global &&
         value.pre_level_id_state == level_launch::ReadState::Stable &&
         value.pre_level_id_matches &&
         value.post_level_id_state == level_launch::ReadState::Stable &&
         value.post_level_id_matches &&
         value.post_launch_flag_state == level_launch::ReadState::Stable &&
         value.post_launch_flag_matches;
}

bool ExpectedLevelLaunchUsable(const level_launch::Evidence& evidence) {
  return evidence.producer_owner_match &&
         ExpectedLevelLaunchCallerMatch(evidence.observation) &&
         ExpectedLevelLaunchStructuralMatch(evidence.observation);
}

std::string_view StableName(level_launch_followup::Operation value) {
  switch (value) {
    case level_launch_followup::Operation::LaunchGame: return "launch_game";
  }
  return "unknown";
}

std::string_view StableName(level_launch_followup::ManagerClass value) {
  using M = level_launch_followup::ManagerClass;
  switch (value) {
    case M::Usable: return "usable";
    case M::Null: return "null";
    case M::Misaligned: return "misaligned";
    case M::AddressOverflow: return "address_overflow";
  }
  return "unknown";
}

std::string_view StableName(level_launch_followup::ReadState value) {
  using R = level_launch_followup::ReadState;
  switch (value) {
    case R::Unavailable: return "unavailable";
    case R::Stable: return "stable";
    case R::Torn: return "torn";
  }
  return "unknown";
}

std::string_view StableName(level_launch_followup::ManagerRelation value) {
  using R = level_launch_followup::ManagerRelation;
  switch (value) {
    case R::Unavailable: return "unavailable";
    case R::Same: return "same";
    case R::Changed: return "changed";
  }
  return "unknown";
}

bool ExpectedLevelLaunchFollowupOperationMatch(
    const level_launch_followup::Observation& value) {
  return value.operation == level_launch_followup::Operation::LaunchGame;
}

bool ExpectedLevelLaunchFollowupStructuralMatch(
    const level_launch_followup::Observation& value) {
  using M = level_launch_followup::ManagerClass;
  using R = level_launch_followup::ReadState;
  using Relation = level_launch_followup::ManagerRelation;
  return value.pre.manager_class == M::Usable &&
         value.post.manager_class == M::Usable &&
         value.manager_relation == Relation::Same &&
         value.pre.manager_global_state == R::Stable &&
         value.post.manager_global_state == R::Stable &&
         value.pre.launch_flag_state == R::Stable &&
         value.post.launch_flag_state == R::Stable &&
         value.pre.TokensCorrelate() && value.post.TokensCorrelate() &&
         value.pre.request_token != 0 &&
         value.pre.request_token == value.post.request_token &&
         value.pre.launch_flag_byte <= 1 && value.post.launch_flag_byte <= 1;
}

bool ExpectedLevelLaunchFollowupUsable(
    const level_launch_followup::Evidence& evidence) {
  return evidence.producer_owner_match &&
         ExpectedLevelLaunchFollowupOperationMatch(evidence.observation) &&
         ExpectedLevelLaunchFollowupStructuralMatch(evidence.observation);
}

std::string_view StableName(level_launch_core::CallerClass value) {
  using C = level_launch_core::CallerClass;
  switch (value) {
    case C::Unnamed: return "unnamed";
    case C::Retry: return "retry";
    case C::LaunchGame: return "launch_game";
    case C::DoneJoinLevelCleanup: return "done_join_level_cleanup";
    case C::Unknown: return "unknown";
  }
  return "unknown";
}

bool ExpectedLevelLaunchCoreCallerKnown(
    const level_launch_core::Observation& value) noexcept {
  using C = level_launch_core::CallerClass;
  return value.caller == C::Unnamed || value.caller == C::Retry ||
         value.caller == C::LaunchGame ||
         value.caller == C::DoneJoinLevelCleanup;
}

bool ExpectedLevelLaunchCoreUsable(
    const level_launch_core::Evidence& evidence) noexcept {
  return evidence.producer_owner_match &&
         ExpectedLevelLaunchCoreCallerKnown(evidence.observation);
}

std::string_view StableName(loading_screen::NormalizationStatus value) {
  using S = loading_screen::NormalizationStatus;
  switch (value) {
    case S::Normalized: return "normalized";
    case S::EmptyBoundary: return "empty_boundary";
    case S::UnusableEvidence: return "unusable_evidence";
    case S::SequenceZero: return "sequence_zero";
    case S::NoncontiguousSequence: return "noncontiguous_sequence";
    case S::Closed: return "closed";
  }
  throw std::invalid_argument("unknown loading normalization status");
}

enum class CameraAssignmentReason : std::uint8_t {
  StructurallyUsable,
  ProducerOwnerMismatch,
  UnknownCaller,
  IntervalUnavailable,
  PreReadUnavailable,
  PostReadUnavailable,
  RetailPostconditionMismatch,
};
constexpr std::array<CameraAssignmentReason, 7> kCameraAssignmentReasons = {
    CameraAssignmentReason::StructurallyUsable,
    CameraAssignmentReason::ProducerOwnerMismatch,
    CameraAssignmentReason::UnknownCaller,
    CameraAssignmentReason::IntervalUnavailable,
    CameraAssignmentReason::PreReadUnavailable,
    CameraAssignmentReason::PostReadUnavailable,
    CameraAssignmentReason::RetailPostconditionMismatch};
constexpr std::array<camera_assignment::CallerClass, 4>
    kCameraAssignmentCallers = {camera_assignment::CallerClass::PathA,
                                camera_assignment::CallerClass::PathB,
                                camera_assignment::CallerClass::PathC,
                                camera_assignment::CallerClass::Unknown};
constexpr std::array<camera_assignment::CandidateKind, 5>
    kCameraAssignmentKinds = {
        camera_assignment::CandidateKind::CandidateAttach,
        camera_assignment::CandidateKind::CandidateDetach,
        camera_assignment::CandidateKind::CandidateReplace,
        camera_assignment::CandidateKind::CandidateUnchanged,
        camera_assignment::CandidateKind::Unavailable};

std::string_view StableName(CameraAssignmentReason value) {
  switch (value) {
    case CameraAssignmentReason::StructurallyUsable: return "structurally_usable";
    case CameraAssignmentReason::ProducerOwnerMismatch: return "producer_owner_mismatch";
    case CameraAssignmentReason::UnknownCaller: return "unknown_caller";
    case CameraAssignmentReason::IntervalUnavailable: return "interval_unavailable";
    case CameraAssignmentReason::PreReadUnavailable: return "pre_read_unavailable";
    case CameraAssignmentReason::PostReadUnavailable: return "post_read_unavailable";
    case CameraAssignmentReason::RetailPostconditionMismatch:
      return "retail_postcondition_mismatch";
  }
  throw std::invalid_argument("unknown CameraAssignmentReason");
}

std::string_view StableName(camera_assignment::CallerClass value) {
  switch (value) {
    case camera_assignment::CallerClass::PathA: return "path_a";
    case camera_assignment::CallerClass::PathB: return "path_b";
    case camera_assignment::CallerClass::PathC: return "path_c";
    case camera_assignment::CallerClass::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown camera assignment caller");
}

std::string_view StableName(camera_assignment::CandidateKind value) {
  switch (value) {
    case camera_assignment::CandidateKind::CandidateAttach: return "candidate_attach";
    case camera_assignment::CandidateKind::CandidateDetach: return "candidate_detach";
    case camera_assignment::CandidateKind::CandidateReplace: return "candidate_replace";
    case camera_assignment::CandidateKind::CandidateUnchanged: return "candidate_unchanged";
    case camera_assignment::CandidateKind::Unavailable: return "unavailable";
  }
  throw std::invalid_argument("unknown camera assignment kind");
}

CameraAssignmentReason CameraReason(
    const camera_assignment::Evidence& evidence) {
  const auto& value = evidence.observation;
  if (!evidence.producer_owner_match)
    return CameraAssignmentReason::ProducerOwnerMismatch;
  if (value.caller == camera_assignment::CallerClass::Unknown)
    return CameraAssignmentReason::UnknownCaller;
  if (!value.pre_read_valid) return CameraAssignmentReason::PreReadUnavailable;
  if (!value.post_read_valid) return CameraAssignmentReason::PostReadUnavailable;
  if (!value.retail_postcondition_match)
    return CameraAssignmentReason::RetailPostconditionMismatch;
  if (value.kind == camera_assignment::CandidateKind::Unavailable)
    return CameraAssignmentReason::IntervalUnavailable;
  return CameraAssignmentReason::StructurallyUsable;
}

bool ExpectedCameraAssignmentUsable(
    const camera_assignment::Evidence& evidence) {
  return CameraReason(evidence) == CameraAssignmentReason::StructurallyUsable;
}

constexpr std::array<camera_lifecycle::OuterKind, 4> kCameraLifecycleKinds = {
    camera_lifecycle::OuterKind::Create,
    camera_lifecycle::OuterKind::Assignment,
    camera_lifecycle::OuterKind::LogicalRetire,
    camera_lifecycle::OuterKind::StandaloneClear};
constexpr std::size_t kCameraLifecycleAssignmentKindIndex = 1;
static_assert(kCameraLifecycleKinds[kCameraLifecycleAssignmentKindIndex] ==
              camera_lifecycle::OuterKind::Assignment);
constexpr std::array<camera_lifecycle::CallerRole, 4>
    kCameraLifecycleCallers = {camera_lifecycle::CallerRole::RoleA,
                               camera_lifecycle::CallerRole::RoleB,
                               camera_lifecycle::CallerRole::RoleC,
                               camera_lifecycle::CallerRole::Unknown};
constexpr std::array<camera_continuity::MissingOwnerTemporal, 4>
    kCameraMissingOwnerTemporals = {
        camera_continuity::MissingOwnerTemporal::FirstUnseen,
        camera_continuity::MissingOwnerTemporal::RepeatUnseen,
        camera_continuity::MissingOwnerTemporal::PriorRoleH,
        camera_continuity::MissingOwnerTemporal::InvalidatedUnavailable};
static_assert(kCameraLifecycleCallers.size() ==
              camera_continuity::PrivateOwnerCohortCounters::kCallerRoleCount);
static_assert(kCameraMissingOwnerTemporals.size() ==
              camera_continuity::PrivateOwnerCohortCounters::kTemporalCount);

std::string_view StableName(camera_continuity::MissingOwnerTemporal value) {
  switch (value) {
    case camera_continuity::MissingOwnerTemporal::FirstUnseen:
      return "first_unseen";
    case camera_continuity::MissingOwnerTemporal::RepeatUnseen:
      return "repeat_unseen";
    case camera_continuity::MissingOwnerTemporal::PriorRoleH:
      return "prior_role_h";
    case camera_continuity::MissingOwnerTemporal::InvalidatedUnavailable:
      return "invalidated_unavailable";
    case camera_continuity::MissingOwnerTemporal::Count: break;
  }
  throw std::invalid_argument("unknown camera missing-owner temporal");
}
constexpr std::array<camera_lifecycle::ClearRole, 11> kCameraClearRoles = {
    camera_lifecycle::ClearRole::RoleA, camera_lifecycle::ClearRole::RoleB,
    camera_lifecycle::ClearRole::RoleC, camera_lifecycle::ClearRole::RoleD,
    camera_lifecycle::ClearRole::RoleE, camera_lifecycle::ClearRole::RoleF,
    camera_lifecycle::ClearRole::RoleG, camera_lifecycle::ClearRole::RoleH,
    camera_lifecycle::ClearRole::RoleI, camera_lifecycle::ClearRole::RoleJ,
    camera_lifecycle::ClearRole::Unknown};
constexpr std::array<camera_lifecycle::CompositionStatus, 8>
    kCameraCompositionStatuses = {
        camera_lifecycle::CompositionStatus::Complete,
        camera_lifecycle::CompositionStatus::MissingNestedClear,
        camera_lifecycle::CompositionStatus::DuplicateNestedClear,
        camera_lifecycle::CompositionStatus::WrongNestedOwner,
        camera_lifecycle::CompositionStatus::WrongNestedLr,
        camera_lifecycle::CompositionStatus::ScopeOverflow,
        camera_lifecycle::CompositionStatus::ScopeUnderflow,
        camera_lifecycle::CompositionStatus::OrphanClear};
constexpr std::array<camera_continuity::EvidenceReason, 8>
    kCameraContinuityReasons = {
        camera_continuity::EvidenceReason::ContinuityAvailable,
        camera_continuity::EvidenceReason::StructuralInvalid,
        camera_continuity::EvidenceReason::ProducerOwnerMismatch,
        camera_continuity::EvidenceReason::ContinuityUnavailable,
        camera_continuity::EvidenceReason::PriorDisagreement,
        camera_continuity::EvidenceReason::TableCapacityExhausted,
        camera_continuity::EvidenceReason::UncorrelatedPhysicalRemoval,
        camera_continuity::EvidenceReason::PhysicalAfterInvalidLogicalRetire};
constexpr std::array<camera_continuity::AssignmentDisposition, 9>
    kCameraAssignmentDispositions = {
        camera_continuity::AssignmentDisposition::NotAssignment,
        camera_continuity::AssignmentDisposition::Available,
        camera_continuity::AssignmentDisposition::ProducerOwnerMismatch,
        camera_continuity::AssignmentDisposition::StructuralInvalid,
        camera_continuity::AssignmentDisposition::MissingEntry,
        camera_continuity::AssignmentDisposition::LogicalRetirePending,
        camera_continuity::AssignmentDisposition::InvalidLogicalRetire,
        camera_continuity::AssignmentDisposition::InvalidEntry,
        camera_continuity::AssignmentDisposition::PriorDisagreement};
constexpr std::size_t kCameraMissingEntryDispositionIndex = 4;
static_assert(kCameraAssignmentDispositions[kCameraMissingEntryDispositionIndex] ==
              camera_continuity::AssignmentDisposition::MissingEntry);
constexpr std::array<camera_registry_producer::Caller, 5>
    kCameraRegistryProducerCallers = {
        camera_registry_producer::Caller::CanonicalCreate,
        camera_registry_producer::Caller::SetupPrimary,
        camera_registry_producer::Caller::SetupSecondary,
        camera_registry_producer::Caller::Config,
        camera_registry_producer::Caller::Unknown};
constexpr std::array<camera_continuity::RegistryProducerDisposition, 7>
    kCameraRegistryProducerDispositions = {
        camera_continuity::RegistryProducerDisposition::Available,
        camera_continuity::RegistryProducerDisposition::ProducerMismatch,
        camera_continuity::RegistryProducerDisposition::UnknownCaller,
        camera_continuity::RegistryProducerDisposition::DescriptorMissing,
        camera_continuity::RegistryProducerDisposition::OwnerUnreadable,
        camera_continuity::RegistryProducerDisposition::OwnerNull,
        camera_continuity::RegistryProducerDisposition::CensusUnavailable};
static_assert(kCameraRegistryProducerCallers.size() ==
              camera_continuity::RegistryProducerCorrelationCounters::
                  kRegistryCallerCount);
static_assert(kCameraLifecycleCallers.size() ==
              camera_continuity::RegistryProducerCorrelationCounters::
                  kAssignmentCallerCount);
static_assert(kCameraRegistryProducerDispositions.size() ==
              camera_continuity::RegistryProducerCorrelationCounters::
                  kDispositionCount);
constexpr std::size_t kCameraRegistryProducerAvailableDispositionIndex = 0;
static_assert(kCameraRegistryProducerDispositions
                  [kCameraRegistryProducerAvailableDispositionIndex] ==
              camera_continuity::RegistryProducerDisposition::Available);
constexpr std::size_t kCameraStructuralInvalidReasonIndex = 1;
constexpr std::size_t kCameraContinuityAvailableReasonIndex = 0;
static_assert(kCameraContinuityReasons[kCameraContinuityAvailableReasonIndex] ==
              camera_continuity::EvidenceReason::ContinuityAvailable);
static_assert(kCameraContinuityReasons[kCameraStructuralInvalidReasonIndex] ==
              camera_continuity::EvidenceReason::StructuralInvalid);

enum class CameraContractClause : std::uint8_t {
  ContinuityFlags,
  Generation,
  Status,
  Reason,
  Caller,
  Owner,
  NestedClear,
  ClearRole,
  PreRead,
  PostRead,
  PostZero,
  Postcondition,
};
constexpr std::array<CameraContractClause, 12> kCameraContractClauses = {
    CameraContractClause::ContinuityFlags, CameraContractClause::Generation,
    CameraContractClause::Status, CameraContractClause::Reason,
    CameraContractClause::Caller, CameraContractClause::Owner,
    CameraContractClause::NestedClear, CameraContractClause::ClearRole,
    CameraContractClause::PreRead, CameraContractClause::PostRead,
    CameraContractClause::PostZero, CameraContractClause::Postcondition};

std::string_view StableName(CameraContractClause value) {
  switch (value) {
    case CameraContractClause::ContinuityFlags: return "continuity_flags";
    case CameraContractClause::Generation: return "generation";
    case CameraContractClause::Status: return "status";
    case CameraContractClause::Reason: return "reason";
    case CameraContractClause::Caller: return "caller";
    case CameraContractClause::Owner: return "standalone_owner_missing";
    case CameraContractClause::NestedClear: return "nested_clear";
    case CameraContractClause::ClearRole: return "clear_role";
    case CameraContractClause::PreRead: return "pre_read";
    case CameraContractClause::PostRead: return "post_read";
    case CameraContractClause::PostZero: return "post_zero";
    case CameraContractClause::Postcondition: return "postcondition";
  }
  throw std::invalid_argument("unknown camera contract clause");
}

std::string_view StableName(camera_lifecycle::OuterKind value) {
  switch (value) {
    case camera_lifecycle::OuterKind::Create: return "create";
    case camera_lifecycle::OuterKind::Assignment: return "assignment";
    case camera_lifecycle::OuterKind::LogicalRetire: return "logical_retire";
    case camera_lifecycle::OuterKind::StandaloneClear: return "standalone_clear";
  }
  throw std::invalid_argument("unknown camera lifecycle kind");
}

std::string_view StableName(camera_lifecycle::CallerRole value) {
  switch (value) {
    case camera_lifecycle::CallerRole::RoleA: return "role_a";
    case camera_lifecycle::CallerRole::RoleB: return "role_b";
    case camera_lifecycle::CallerRole::RoleC: return "role_c";
    case camera_lifecycle::CallerRole::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown camera lifecycle caller role");
}

std::string_view StableName(camera_lifecycle::ClearRole value) {
  switch (value) {
    case camera_lifecycle::ClearRole::RoleA: return "role_a";
    case camera_lifecycle::ClearRole::RoleB: return "role_b";
    case camera_lifecycle::ClearRole::RoleC: return "role_c";
    case camera_lifecycle::ClearRole::RoleD: return "role_d";
    case camera_lifecycle::ClearRole::RoleE: return "role_e";
    case camera_lifecycle::ClearRole::RoleF: return "role_f";
    case camera_lifecycle::ClearRole::RoleG: return "role_g";
    case camera_lifecycle::ClearRole::RoleH: return "role_h";
    case camera_lifecycle::ClearRole::RoleI: return "role_i";
    case camera_lifecycle::ClearRole::RoleJ: return "role_j";
    case camera_lifecycle::ClearRole::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown camera clear role");
}

std::string_view StableName(camera_lifecycle::CompositionStatus value) {
  switch (value) {
    case camera_lifecycle::CompositionStatus::Complete: return "complete";
    case camera_lifecycle::CompositionStatus::MissingNestedClear:
      return "missing_nested_clear";
    case camera_lifecycle::CompositionStatus::DuplicateNestedClear:
      return "duplicate_nested_clear";
    case camera_lifecycle::CompositionStatus::WrongNestedOwner:
      return "wrong_nested_owner";
    case camera_lifecycle::CompositionStatus::WrongNestedLr:
      return "wrong_nested_lr";
    case camera_lifecycle::CompositionStatus::ScopeOverflow:
      return "scope_overflow";
    case camera_lifecycle::CompositionStatus::ScopeUnderflow:
      return "scope_underflow";
    case camera_lifecycle::CompositionStatus::OrphanClear:
      return "orphan_clear";
  }
  throw std::invalid_argument("unknown camera composition status");
}

std::string_view StableName(camera_continuity::EvidenceReason value) {
  switch (value) {
    case camera_continuity::EvidenceReason::ContinuityAvailable:
      return "continuity_available";
    case camera_continuity::EvidenceReason::StructuralInvalid:
      return "structural_invalid";
    case camera_continuity::EvidenceReason::ProducerOwnerMismatch:
      return "producer_owner_mismatch";
    case camera_continuity::EvidenceReason::ContinuityUnavailable:
      return "continuity_unavailable";
    case camera_continuity::EvidenceReason::PriorDisagreement:
      return "prior_disagreement";
    case camera_continuity::EvidenceReason::TableCapacityExhausted:
      return "table_capacity_exhausted";
    case camera_continuity::EvidenceReason::UncorrelatedPhysicalRemoval:
      return "uncorrelated_physical_removal";
    case camera_continuity::EvidenceReason::PhysicalAfterInvalidLogicalRetire:
      return "physical_after_invalid_logical_retire";
  }
  throw std::invalid_argument("unknown camera continuity reason");
}

std::string_view StableName(camera_continuity::AssignmentDisposition value) {
  using camera_continuity::AssignmentDisposition;
  switch (value) {
    case AssignmentDisposition::NotAssignment: return "not_assignment";
    case AssignmentDisposition::Available: return "available";
    case AssignmentDisposition::ProducerOwnerMismatch:
      return "producer_owner_mismatch";
    case AssignmentDisposition::StructuralInvalid: return "structural_invalid";
    case AssignmentDisposition::MissingEntry: return "missing_entry";
    case AssignmentDisposition::LogicalRetirePending:
      return "logical_retire_pending";
    case AssignmentDisposition::InvalidLogicalRetire:
      return "invalid_logical_retire";
    case AssignmentDisposition::InvalidEntry: return "invalid_entry";
    case AssignmentDisposition::PriorDisagreement:
      return "prior_disagreement";
  }
  throw std::invalid_argument("unknown camera assignment disposition");
}

std::string_view StableName(camera_registry_producer::Caller value) {
  using camera_registry_producer::Caller;
  switch (value) {
    case Caller::CanonicalCreate: return "canonical_create";
    case Caller::SetupPrimary: return "setup_primary";
    case Caller::SetupSecondary: return "setup_secondary";
    case Caller::Config: return "config";
    case Caller::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown camera registry producer caller");
}

std::string_view StableName(
    camera_continuity::RegistryProducerDisposition value) {
  using camera_continuity::RegistryProducerDisposition;
  switch (value) {
    case RegistryProducerDisposition::Available: return "available";
    case RegistryProducerDisposition::ProducerMismatch:
      return "producer_mismatch";
    case RegistryProducerDisposition::UnknownCaller: return "unknown_caller";
    case RegistryProducerDisposition::DescriptorMissing:
      return "descriptor_missing";
    case RegistryProducerDisposition::OwnerUnreadable:
      return "owner_unreadable";
    case RegistryProducerDisposition::OwnerNull: return "owner_null";
    case RegistryProducerDisposition::CensusUnavailable:
      return "census_unavailable";
    case RegistryProducerDisposition::Count: break;
  }
  throw std::invalid_argument(
      "unknown camera registry producer disposition");
}

std::string_view StableName(
    camera_continuity::ConfigCandidateLossCause value) {
  using camera_continuity::ConfigCandidateLossCause;
  switch (value) {
    case ConfigCandidateLossCause::StandaloneRoleH: return "standalone_role_h";
    case ConfigCandidateLossCause::StandaloneRoleJ: return "standalone_role_j";
    case ConfigCandidateLossCause::OtherStandalone: return "other_standalone";
    case ConfigCandidateLossCause::LogicalRetire: return "logical_retire";
    case ConfigCandidateLossCause::AssignmentNonzeroPre:
      return "assignment_nonzero_pre";
    case ConfigCandidateLossCause::PhysicalRemoval: return "physical_removal";
    case ConfigCandidateLossCause::BulkInvalidation: return "bulk_invalidation";
    case ConfigCandidateLossCause::OverflowOrOther: return "overflow_or_other";
    case ConfigCandidateLossCause::Count: break;
  }
  throw std::invalid_argument("unknown camera config candidate loss cause");
}

std::string_view StableName(
    camera_continuity::ConfigCandidateLossWitness value) {
  using camera_continuity::ConfigCandidateLossWitness;
  switch (value) {
    case ConfigCandidateLossWitness::ExactRoleSpecificShape:
      return "exact_role_specific_shape";
    case ConfigCandidateLossWitness::StructuralInvalid:
      return "structural_invalid";
    case ConfigCandidateLossWitness::ProducerMismatch:
      return "producer_mismatch";
    case ConfigCandidateLossWitness::AuthoritativePhysicalRemoval:
      return "authoritative_physical_removal";
    case ConfigCandidateLossWitness::NonAuthoritativePhysicalRemoval:
      return "non_authoritative_physical_removal";
    case ConfigCandidateLossWitness::Bulk: return "bulk";
    case ConfigCandidateLossWitness::Count: break;
  }
  throw std::invalid_argument("unknown camera config candidate loss witness");
}

constexpr std::array<camera_continuity::ConfigCandidateLossCause, 8>
    kCameraConfigLossCauses = {
        camera_continuity::ConfigCandidateLossCause::StandaloneRoleH,
        camera_continuity::ConfigCandidateLossCause::StandaloneRoleJ,
        camera_continuity::ConfigCandidateLossCause::OtherStandalone,
        camera_continuity::ConfigCandidateLossCause::LogicalRetire,
        camera_continuity::ConfigCandidateLossCause::AssignmentNonzeroPre,
        camera_continuity::ConfigCandidateLossCause::PhysicalRemoval,
        camera_continuity::ConfigCandidateLossCause::BulkInvalidation,
        camera_continuity::ConfigCandidateLossCause::OverflowOrOther};
constexpr std::array<camera_continuity::ConfigCandidateLossWitness, 6>
    kCameraConfigLossWitnesses = {
        camera_continuity::ConfigCandidateLossWitness::ExactRoleSpecificShape,
        camera_continuity::ConfigCandidateLossWitness::StructuralInvalid,
        camera_continuity::ConfigCandidateLossWitness::ProducerMismatch,
        camera_continuity::ConfigCandidateLossWitness::AuthoritativePhysicalRemoval,
        camera_continuity::ConfigCandidateLossWitness::NonAuthoritativePhysicalRemoval,
        camera_continuity::ConfigCandidateLossWitness::Bulk};
static_assert(kCameraConfigLossCauses.size() ==
              camera_continuity::ConfigBootstrapCounters::kLossCauseCount);
static_assert(kCameraConfigLossWitnesses.size() ==
              camera_continuity::ConfigBootstrapCounters::kLossWitnessCount);
static_assert(kCameraLifecycleCallers.size() ==
              camera_continuity::ConfigBootstrapCounters::kAssignmentCallerCount);

std::string_view StableName(camera_collector::CallerRole value) {
  switch (value) {
    case camera_collector::CallerRole::Periodic: return "periodic";
    case camera_collector::CallerRole::Maintenance: return "maintenance";
    case camera_collector::CallerRole::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown camera collector caller role");
}

std::string_view StableName(camera_collector::ScanFault value) {
  switch (value) {
    case camera_collector::ScanFault::None: return "none";
    case camera_collector::ScanFault::Read: return "read";
    case camera_collector::ScanFault::Topology: return "topology";
    case camera_collector::ScanFault::Count: return "count";
    case camera_collector::ScanFault::Cycle: return "cycle";
    case camera_collector::ScanFault::DuplicateObject: return "duplicate_object";
    case camera_collector::ScanFault::Capacity: return "capacity";
  }
  throw std::invalid_argument("unknown camera collector scan fault");
}

std::string_view StableName(camera_collector::RemovalStatus value) {
  switch (value) {
    case camera_collector::RemovalStatus::Complete: return "complete";
    case camera_collector::RemovalStatus::MissingClear: return "missing_clear";
    case camera_collector::RemovalStatus::MissingTeardown:
      return "missing_teardown";
    case camera_collector::RemovalStatus::MissingTeardownClear:
      return "missing_teardown_clear";
    case camera_collector::RemovalStatus::MissingAllocator:
      return "missing_allocator";
    case camera_collector::RemovalStatus::WrongOwner: return "wrong_owner";
    case camera_collector::RemovalStatus::WrongNode: return "wrong_node";
    case camera_collector::RemovalStatus::WrongPool: return "wrong_pool";
    case camera_collector::RemovalStatus::WrongOrder: return "wrong_order";
    case camera_collector::RemovalStatus::DuplicateNestedCall:
      return "duplicate_nested_call";
    case camera_collector::RemovalStatus::PostconditionFailed:
      return "postcondition_failed";
  }
  throw std::invalid_argument("unknown camera collector removal status");
}

using CameraClauseFailures =
    std::array<bool, kCameraContractClauses.size()>;

CameraClauseFailures CameraLifecycleContractFailures(
    const camera_continuity::Evidence& evidence) noexcept {
  using camera_continuity::EvidenceReason;
  using camera_lifecycle::CallerRole;
  using camera_lifecycle::ClearRole;
  using camera_lifecycle::CompositionStatus;
  using camera_lifecycle::OuterKind;
  CameraClauseFailures failed{};
  const auto fail = [&failed](CameraContractClause clause) {
    failed[static_cast<std::size_t>(clause)] = true;
  };
  const auto& value = evidence.observation;
  const bool available = evidence.reason == EvidenceReason::ContinuityAvailable;
  if (available != evidence.continuity_valid ||
      (!available && evidence.continuity_valid))
    fail(CameraContractClause::ContinuityFlags);
  if ((available && evidence.provisional_generation == 0) ||
      (!available && evidence.provisional_generation != 0))
    fail(CameraContractClause::Generation);
  if (value.status != CompositionStatus::Complete && available)
    fail(CameraContractClause::Status);
  const bool public_invalid_reason =
      evidence.reason == EvidenceReason::StructuralInvalid ||
      evidence.reason == EvidenceReason::ProducerOwnerMismatch;
  if (value.kind == OuterKind::StandaloneClear) {
    const bool standalone_status =
        value.status == CompositionStatus::OrphanClear ||
        value.status == CompositionStatus::ScopeOverflow;
    if (!standalone_status) fail(CameraContractClause::Status);
    if (value.caller != CallerRole::Unknown) fail(CameraContractClause::Caller);
    if (value.clear_role == ClearRole::Unknown)
      fail(CameraContractClause::ClearRole);
    if (value.nested_clear_seen) fail(CameraContractClause::NestedClear);
    if (!public_invalid_reason) fail(CameraContractClause::Reason);
    const bool exact_owner_missing_unreadable =
        !value.owner_present && !value.pre_read_valid &&
        !value.post_read_valid && !value.post_zero &&
        !value.postcondition_match;
    if (!value.owner_present && !exact_owner_missing_unreadable)
      fail(CameraContractClause::Owner);
    if (value.owner_present) {
      if (value.post_zero && !value.post_read_valid)
        fail(CameraContractClause::PostRead);
      if (value.postcondition_match !=
          (value.post_read_valid && value.post_zero))
        fail(CameraContractClause::Postcondition);
    }
    return failed;
  }
  if (value.status != CompositionStatus::Complete) {
    // Non-standalone incomplete outer composition is itself a coarse public
    // contract failure, even when StructuralInvalid explains it.
    fail(CameraContractClause::Status);
    if (!public_invalid_reason) fail(CameraContractClause::Reason);
    return failed;
  }
  if (value.caller == CallerRole::Unknown) fail(CameraContractClause::Caller);
  if (!value.owner_present) fail(CameraContractClause::Owner);
  switch (value.kind) {
    case OuterKind::Create:
      if (value.nested_clear_seen) fail(CameraContractClause::NestedClear);
      if (value.clear_role != ClearRole::Unknown)
        fail(CameraContractClause::ClearRole);
      if (value.pre_read_valid) fail(CameraContractClause::PreRead);
      if (!value.post_read_valid) fail(CameraContractClause::PostRead);
      if (!value.post_zero) fail(CameraContractClause::PostZero);
      if (!value.postcondition_match)
        fail(CameraContractClause::Postcondition);
      break;
    case OuterKind::Assignment:
      if (!value.nested_clear_seen) fail(CameraContractClause::NestedClear);
      if (value.clear_role != ClearRole::RoleD)
        fail(CameraContractClause::ClearRole);
      if (!value.pre_read_valid) fail(CameraContractClause::PreRead);
      if (!value.post_read_valid) fail(CameraContractClause::PostRead);
      if (!value.postcondition_match)
        fail(CameraContractClause::Postcondition);
      break;
    case OuterKind::LogicalRetire:
      if (!value.nested_clear_seen) fail(CameraContractClause::NestedClear);
      if (value.clear_role != ClearRole::RoleE)
        fail(CameraContractClause::ClearRole);
      if (!value.pre_read_valid) fail(CameraContractClause::PreRead);
      if (!value.post_read_valid) fail(CameraContractClause::PostRead);
      if (!value.post_zero) fail(CameraContractClause::PostZero);
      if (!value.postcondition_match)
        fail(CameraContractClause::Postcondition);
      break;
    case OuterKind::StandaloneClear: break;
  }
  return failed;
}

bool CameraAssignmentDispositionValid(
    const camera_continuity::Evidence& evidence) noexcept {
  using camera_continuity::AssignmentDisposition;
  using camera_continuity::EvidenceReason;
  if (evidence.observation.kind != camera_lifecycle::OuterKind::Assignment)
    return evidence.assignment_disposition ==
           AssignmentDisposition::NotAssignment;
  switch (evidence.assignment_disposition) {
    case AssignmentDisposition::NotAssignment: return false;
    case AssignmentDisposition::Available:
      return evidence.reason == EvidenceReason::ContinuityAvailable &&
             evidence.continuity_valid;
    case AssignmentDisposition::ProducerOwnerMismatch:
      return evidence.reason == EvidenceReason::ProducerOwnerMismatch &&
             !evidence.continuity_valid;
    case AssignmentDisposition::StructuralInvalid:
      return evidence.reason == EvidenceReason::StructuralInvalid &&
             !evidence.continuity_valid;
    case AssignmentDisposition::MissingEntry:
    case AssignmentDisposition::LogicalRetirePending:
    case AssignmentDisposition::InvalidLogicalRetire:
    case AssignmentDisposition::InvalidEntry:
      return evidence.reason == EvidenceReason::ContinuityUnavailable &&
             !evidence.continuity_valid;
    case AssignmentDisposition::PriorDisagreement:
      return evidence.reason == EvidenceReason::PriorDisagreement &&
             !evidence.continuity_valid;
  }
  return false;
}

void ValidateCameraContinuityEvidence(
    const camera_continuity::Evidence& evidence) {
  switch (evidence.kind) {
    case camera_continuity::EvidenceKind::Lifecycle:
      (void)EnumIndex(kCameraLifecycleKinds, evidence.observation.kind,
                      "unknown camera lifecycle kind");
      (void)EnumIndex(kCameraLifecycleCallers, evidence.observation.caller,
                      "unknown camera lifecycle caller");
      (void)EnumIndex(kCameraClearRoles, evidence.observation.clear_role,
                      "unknown camera clear role");
      (void)EnumIndex(kCameraCompositionStatuses, evidence.observation.status,
                      "unknown camera composition status");
      (void)EnumIndex(kCameraContinuityReasons, evidence.reason,
                      "unknown camera continuity reason");
      (void)EnumIndex(kCameraAssignmentDispositions,
                      evidence.assignment_disposition,
                      "unknown camera assignment disposition");
      return;
    case camera_continuity::EvidenceKind::CollectorSweep:
      (void)EnumIndex(kCameraContinuityReasons, evidence.reason,
                      "unknown camera continuity reason");
      (void)StableName(evidence.collector_sweep.caller);
      (void)StableName(evidence.collector_sweep.pre_fault);
      (void)StableName(evidence.collector_sweep.post_fault);
      return;
    case camera_continuity::EvidenceKind::PhysicalRemoval:
      (void)EnumIndex(kCameraContinuityReasons, evidence.reason,
                      "unknown camera continuity reason");
      (void)StableName(evidence.physical_removal.status);
      return;
  }
  throw std::invalid_argument("unknown camera continuity evidence kind");
}

void AppendNullableClass(std::string& out, bool valid, std::uint32_t value) {
  if (!valid) {
    out += "null";
  } else {
    AppendQuoted(out, value == 0 ? "zero" : "nonzero");
  }
}

void AppendNullableBool(std::string& out, bool valid, bool value) {
  if (!valid) {
    out += "null";
  } else {
    out += value ? "true" : "false";
  }
}

void AppendBool(std::string& out, bool value) { out += value ? "true" : "false"; }

std::string_view StableName(level_launch_v55_branch::Path value) {
  switch (value) {
    case level_launch_v55_branch::Path::EarlyOnly: return "early_only";
    case level_launch_v55_branch::Path::EarlyThenPost:
      return "early_then_post";
  }
  return "invalid";
}

std::string_view StableName(level_launch_v55_branch::Reach value) {
  switch (value) {
    case level_launch_v55_branch::Reach::NotReached: return "not_reached";
    case level_launch_v55_branch::Reach::Returned: return "returned";
  }
  return "invalid";
}

std::string_view StableName(level_launch_v55_branch::ReturnShape value) {
  using S = level_launch_v55_branch::ReturnShape;
  switch (value) {
    case S::ExactZero64: return "exact_zero_64";
    case S::ExactOne64: return "exact_one_64";
    case S::Low32ZeroUpperNonzero: return "low32_zero_upper_nonzero";
    case S::Low32OneUpperNonzero: return "low32_one_upper_nonzero";
    case S::OtherNoncanonical: return "other_noncanonical";
  }
  return "invalid";
}

std::string_view StableName(manager_slot_transfer_v56::CallerClass value) {
  using V = manager_slot_transfer_v56::CallerClass;
  switch (value) {
    case V::CallerA: return "caller_a";
    case V::CallerB: return "caller_b";
    case V::CallerC: return "caller_c";
    case V::Unknown: return "unknown";
  }
  throw std::invalid_argument("unknown manager-slot caller class");
}
std::string_view StableName(manager_slot_transfer_v56::ManagerClass value) {
  using V = manager_slot_transfer_v56::ManagerClass;
  switch (value) {
    case V::Null: return "null";
    case V::Misaligned: return "misaligned";
    case V::Overflow: return "overflow";
    case V::Usable: return "usable";
  }
  throw std::invalid_argument("unknown manager class");
}
std::string_view StableName(manager_slot_transfer_v56::ReadState value) {
  using V = manager_slot_transfer_v56::ReadState;
  switch (value) {
    case V::Unavailable: return "unavailable";
    case V::Stable: return "stable";
    case V::Torn: return "torn";
  }
  throw std::invalid_argument("unknown manager-slot read state");
}
std::string_view StableName(manager_slot_transfer_v56::Relation value) {
  using V = manager_slot_transfer_v56::Relation;
  switch (value) {
    case V::Unavailable: return "unavailable";
    case V::Equal: return "equal";
    case V::Different: return "different";
  }
  throw std::invalid_argument("unknown manager-slot relation");
}

std::string_view StableName(restart_level_v57::ConsumerShape value) {
  using V = restart_level_v57::ConsumerShape;
  switch (value) {
    case V::NotObserved: return "not_observed";
    case V::Observed: return "observed";
  }
  throw std::invalid_argument("unknown restart-level consumer shape");
}
std::string_view StableName(dispatch_window_v73::DispatchState value) {
  using V=dispatch_window_v73::DispatchState; switch(value){case V::NotObserved:return "not_observed";case V::Returned:return "returned";case V::Faulted:return "faulted";} return "invalid";
}
std::string_view StableName(dispatch_window_v73::RelativeOrder value) {
  using V=dispatch_window_v73::RelativeOrder; switch(value){case V::NotComparable:return "not_comparable";case V::TargetBeforeLater:return "target_before_later";case V::LaterBeforeTarget:return "later_before_target";} return "invalid";
}
std::string_view StableName(dispatch_window_v73::WindowState value) {
  using V=dispatch_window_v73::WindowState; return value==V::Normal?"normal":"faulted";
}
std::string_view StableName(dispatch_window_v73::PoisonReason value) {
  using V=dispatch_window_v73::PoisonReason; switch(value){case V::None:return "none";case V::WrongTargetKey:return "wrong_target_key";case V::WrongLaterKey:return "wrong_later_key";case V::DuplicateTarget:return "duplicate_target";case V::DuplicateLater:return "duplicate_later";case V::LaterBeforeTarget:return "later_before_target";case V::Multiple:return "multiple";} return "invalid";
}
std::string_view StableName(notify_bail_done_v58::CallerClass value) {
  using V = notify_bail_done_v58::CallerClass;
  switch (value) { case V::ExpectedDirect: return "expected_direct"; case V::Other: return "other"; }
  throw std::invalid_argument("unknown NotifyBailDone caller class");
}
std::string_view StableName(notify_bail_done_v58::InputR3Class value) {
  using V = notify_bail_done_v58::InputR3Class;
  switch (value) { case V::Zero: return "zero"; case V::Nonzero: return "nonzero"; }
  throw std::invalid_argument("unknown NotifyBailDone input class");
}
std::string_view StableName(notify_bail_done_v58::ScriptClass value) {
  using V = notify_bail_done_v58::ScriptClass;
  switch (value) { case V::Zero: return "zero"; case V::Nonzero: return "nonzero"; }
  throw std::invalid_argument("unknown NotifyBailDone script class");
}
std::string_view StableName(notify_bail_done_v58::ReturnClass value) {
  using V = notify_bail_done_v58::ReturnClass;
  switch (value) { case V::ExactOne: return "exact_one"; case V::Other: return "other"; }
  throw std::invalid_argument("unknown NotifyBailDone return class");
}
std::string_view StableName(viewport_registry_membership_v59::CallerClass value) {
  using V = viewport_registry_membership_v59::CallerClass;
  switch (value) { case V::Canonical: return "canonical"; case V::Other: return "other"; }
  throw std::invalid_argument("unknown V59 caller class");
}
std::string_view StableName(viewport_registry_membership_v59::RequestClass value) {
  using V = viewport_registry_membership_v59::RequestClass;
  switch (value) { case V::Skip: return "skip"; case V::Insert: return "insert"; }
  throw std::invalid_argument("unknown V59 request class");
}
std::string_view StableName(viewport_registry_membership_v59::ScanFault value) {
  using V = viewport_registry_membership_v59::ScanFault;
  switch (value) {
    case V::None: return "none"; case V::Read: return "read";
    case V::Topology: return "topology"; case V::Count: return "count";
    case V::Cycle: return "cycle"; case V::DuplicateNode: return "duplicate_node";
    case V::DuplicateOwner: return "duplicate_owner"; case V::Capacity: return "capacity";
    case V::Unstable: return "unstable";
  }
  throw std::invalid_argument("unknown V59 scan fault");
}
std::string_view StableName(viewport_registry_membership_v59::EventKind value) {
  using V = viewport_registry_membership_v59::EventKind;
  switch (value) { case V::Began: return "began"; case V::Removed: return "removed";
    case V::TerminalCensored: return "terminal_censored"; }
  throw std::invalid_argument("unknown V59 event kind");
}

}  // namespace

struct HookTraceRecorder::Impl {
  enum class BoundaryStage : std::uint8_t { Entered, OriginalReturned };
  struct ActiveBoundary {
    BoundaryStage stage = BoundaryStage::Entered;
    ThreadObservation thread;
    std::uint64_t monotonic_us = 0;
  };

  explicit Impl(TraceIdentity identity_in, RecorderConfig config_in)
      : identity(std::move(identity_in)), config(config_in) {
    ValidateToken(identity.build_id, "build_id");
    ValidateToken(identity.media_id, "media_id");
    ValidateToken(identity.evidence_id, "evidence_id");
    if (config.cadence_window_boundaries == 0) {
      throw std::invalid_argument("cadence window must be non-zero");
    }
  }

  struct StandaloneKey {
    camera_lifecycle::OuterKind kind{};
    camera_lifecycle::CallerRole caller{};
    camera_lifecycle::ClearRole clear_role{};
    camera_lifecycle::CompositionStatus status{};
    camera_continuity::EvidenceReason reason{};
    bool owner_present = false;
    bool nested_clear_seen = false;
    bool pre_read_valid = false;
    bool post_read_valid = false;
    bool post_zero = false;
    bool postcondition_match = false;
    bool continuity_valid = false;
    std::uint64_t provisional_generation = 0;
    auto Tie() const noexcept {
      return std::tie(kind, caller, clear_role, status, reason, owner_present,
                      nested_clear_seen, pre_read_valid, post_read_valid,
                      post_zero, postcondition_match, continuity_valid,
                      provisional_generation);
    }
    bool operator==(const StandaloneKey& other) const noexcept {
      return Tie() == other.Tie();
    }
    bool operator<(const StandaloneKey& other) const noexcept {
      return Tie() < other.Tie();
    }
  };
  struct StandaloneShapeCount {
    StandaloneKey key{};
    std::uint64_t count = 0;
    bool operator==(const StandaloneShapeCount&) const noexcept = default;
  };
  struct StandaloneRun {
    std::uint64_t first_boundary = 0;
    std::uint64_t last_boundary = 0;
    std::uint64_t boundary_count = 0;
    std::uint64_t observations_per_boundary = 0;
    // Non-zero only for a boundary-free shutdown drain. In that case the
    // boundary fields remain zero and the single batch is the aggregation
    // unit; no synthetic hook boundary is manufactured.
    std::uint64_t terminal_batch = 0;
    std::vector<StandaloneShapeCount> shapes;
  };
  struct ContractExemplar {
    CameraContractClause clause{};
    camera_lifecycle::OuterKind kind{};
    camera_lifecycle::ClearRole clear_role{};
    camera_lifecycle::CallerRole caller{};
    camera_lifecycle::CompositionStatus status{};
    camera_continuity::EvidenceReason reason{};
    std::uint64_t boundary = 0;
    std::uint64_t terminal_batch = 0;
    std::uint64_t sequence = 0;
    bool owner_present = false;
    bool nested_clear_seen = false;
    bool pre_read_valid = false;
    bool post_read_valid = false;
    bool post_zero = false;
    bool postcondition_match = false;
    bool continuity_valid = false;
    std::uint64_t provisional_generation = 0;
  };
  struct CollectorCleanShape {
    std::uint64_t first_boundary = 0;
    std::uint64_t last_boundary = 0;
    std::uint64_t first_sequence = 0;
    std::uint64_t last_sequence = 0;
    std::uint64_t count = 0;
    std::uint64_t terminal_batch = 0;
    camera_collector::CallerRole caller = camera_collector::CallerRole::Unknown;
    std::uint32_t pre_count = 0;
    std::uint32_t post_count = 0;
    std::uint32_t observed_pre_nodes = 0;
    std::uint32_t observed_post_nodes = 0;
    std::uint32_t completed_removals = 0;
    std::uint32_t removal_candidates = 0;
    std::uint32_t envelope_count = 0;
  };

  static std::uint64_t SaturatingAdd(std::uint64_t left, std::uint64_t right,
                                     std::uint64_t& faults) noexcept {
    if (right > std::numeric_limits<std::uint64_t>::max() - left) {
      ++faults;
      return std::numeric_limits<std::uint64_t>::max();
    }
    return left + right;
  }

  static std::uint64_t SaturatingMultiply(
      std::uint64_t left, std::uint64_t right,
      std::uint64_t& faults) noexcept {
    if (left != 0 &&
        right > std::numeric_limits<std::uint64_t>::max() / left) {
      ++faults;
      return std::numeric_limits<std::uint64_t>::max();
    }
    return left * right;
  }

  void FinishStandaloneRun() {
    if (!pending_standalone_run) return;
    const auto represented = SaturatingMultiply(
        pending_standalone_run->observations_per_boundary,
        pending_standalone_run->boundary_count,
        camera_lifecycle_aggregation_arithmetic_faults);
    if (camera_lifecycle_spans.size() < config.max_camera_lifecycle_spans) {
      camera_lifecycle_span_observations = SaturatingAdd(
          camera_lifecycle_span_observations, represented,
          camera_lifecycle_aggregation_arithmetic_faults);
      camera_lifecycle_spans.push_back(std::move(*pending_standalone_run));
    } else {
      ++camera_lifecycle_span_overflows;
      camera_lifecycle_span_observations_lost = SaturatingAdd(
          camera_lifecycle_span_observations_lost, represented,
          camera_lifecycle_aggregation_arithmetic_faults);
    }
    pending_standalone_run.reset();
  }

  void FinalizeStandaloneHistogram(
      std::uint64_t boundary,
      std::vector<StandaloneShapeCount> standalone_histogram) {
    if (standalone_histogram.empty()) {
      FinishStandaloneRun();
      return;
    }
    std::sort(standalone_histogram.begin(), standalone_histogram.end(),
              [](const auto& left, const auto& right) {
                return left.key < right.key;
              });
    std::uint64_t total = 0;
    for (const auto& shape : standalone_histogram)
      total = SaturatingAdd(total, shape.count,
                            camera_lifecycle_aggregation_arithmetic_faults);
    if (pending_standalone_run &&
        pending_standalone_run->last_boundary + 1 == boundary &&
        pending_standalone_run->shapes == standalone_histogram) {
      pending_standalone_run->last_boundary = boundary;
      pending_standalone_run->boundary_count = SaturatingAdd(
          pending_standalone_run->boundary_count, 1,
          camera_lifecycle_aggregation_arithmetic_faults);
    } else {
      FinishStandaloneRun();
      pending_standalone_run = StandaloneRun{
          .first_boundary = boundary,
          .last_boundary = boundary,
          .boundary_count = 1,
          .observations_per_boundary = total,
          .shapes = std::move(standalone_histogram)};
    }
  }

  void FinishStandaloneBoundary(std::uint64_t boundary) {
    auto histogram_entry = standalone_histograms.find(boundary);
    std::vector<StandaloneShapeCount> histogram;
    if (histogram_entry != standalone_histograms.end()) {
      histogram = std::move(histogram_entry->second);
      standalone_histograms.erase(histogram_entry);
    }
    const bool inserted = completed_standalone_histograms
                              .emplace(boundary, std::move(histogram))
                              .second;
    if (!inserted) {
      ++camera_lifecycle_aggregation_order_faults;
      return;
    }
    while (true) {
      const auto next =
          completed_standalone_histograms.find(next_span_boundary_to_finalize);
      if (next == completed_standalone_histograms.end()) break;
      auto ready = std::move(next->second);
      completed_standalone_histograms.erase(next);
      FinalizeStandaloneHistogram(next_span_boundary_to_finalize,
                                  std::move(ready));
      if (next_span_boundary_to_finalize ==
          std::numeric_limits<std::uint64_t>::max()) {
        ++camera_lifecycle_aggregation_arithmetic_faults;
        break;
      }
      ++next_span_boundary_to_finalize;
    }
  }

  void AddStandalone(std::uint64_t boundary, const StandaloneKey& key) {
    auto& standalone_histogram = standalone_histograms[boundary];
    const auto found = std::find_if(
        standalone_histogram.begin(), standalone_histogram.end(),
        [&key](const auto& value) { return value.key == key; });
    if (found == standalone_histogram.end())
      standalone_histogram.push_back({key, 1});
    else
      found->count = SaturatingAdd(found->count, 1,
                                   camera_lifecycle_aggregation_arithmetic_faults);
  }

  void AddTerminalStandalone(std::uint64_t terminal_batch,
                             const StandaloneKey& key) {
    auto found_run = std::find_if(
        camera_lifecycle_spans.begin(), camera_lifecycle_spans.end(),
        [terminal_batch](const auto& run) {
          return run.terminal_batch == terminal_batch;
        });
    if (found_run == camera_lifecycle_spans.end()) {
      FinishStandaloneRun();
      if (camera_lifecycle_spans.size() >= config.max_camera_lifecycle_spans) {
        ++camera_lifecycle_span_overflows;
        camera_lifecycle_span_observations_lost = SaturatingAdd(
            camera_lifecycle_span_observations_lost, 1,
            camera_lifecycle_aggregation_arithmetic_faults);
        return;
      }
      camera_lifecycle_spans.push_back(
          {.boundary_count = 1,
           .observations_per_boundary = 0,
           .terminal_batch = terminal_batch});
      found_run = std::prev(camera_lifecycle_spans.end());
    }
    auto& run = *found_run;
    const auto found_shape = std::find_if(
        run.shapes.begin(), run.shapes.end(),
        [&key](const auto& value) { return value.key == key; });
    if (found_shape == run.shapes.end())
      run.shapes.push_back({key, 1});
    else
      found_shape->count = SaturatingAdd(
          found_shape->count, 1, camera_lifecycle_aggregation_arithmetic_faults);
    run.observations_per_boundary = SaturatingAdd(
        run.observations_per_boundary, 1,
        camera_lifecycle_aggregation_arithmetic_faults);
    camera_lifecycle_span_observations = SaturatingAdd(
        camera_lifecycle_span_observations, 1,
        camera_lifecycle_aggregation_arithmetic_faults);
  }

  void ObserveCameraSequence(const camera_continuity::Evidence& evidence) {
    if (evidence.sequence == 0) {
      ++camera_lifecycle_zero_sequences;
      return;
    }
    if (camera_lifecycle_first_sequence == 0) {
      camera_lifecycle_first_sequence = evidence.sequence;
      camera_lifecycle_sequence_gaps += evidence.sequence - 1;
    } else if (evidence.sequence <= camera_lifecycle_last_sequence) {
      ++camera_lifecycle_nonmonotonic_sequences;
    } else if (evidence.sequence - camera_lifecycle_last_sequence > 1) {
      camera_lifecycle_sequence_gaps +=
          evidence.sequence - camera_lifecycle_last_sequence - 1;
    }
    camera_lifecycle_last_sequence =
        std::max(camera_lifecycle_last_sequence, evidence.sequence);
  }

  static void AppendCameraProvenance(std::string& line,
                                     std::uint64_t boundary,
                                     std::uint64_t terminal_batch) {
    if (terminal_batch != 0) {
      line += ",\"provenance\":\"terminal_ingress_drain\","
              "\"terminal_batch\":" +
              std::to_string(terminal_batch);
    } else {
      line += ",\"boundary\":" + std::to_string(boundary);
    }
  }

  void RecordContractFailures(std::uint64_t boundary,
                              std::uint64_t terminal_batch,
                              const camera_continuity::Evidence& evidence,
                              const CameraClauseFailures& failures) {
    bool mismatch = false;
    for (std::size_t index = 0; index < failures.size(); ++index) {
      if (!failures[index]) continue;
      mismatch = true;
      ++camera_lifecycle_contract_clause_failures[index];
      const auto clause = kCameraContractClauses[index];
      const auto duplicate = std::any_of(
          camera_lifecycle_contract_exemplars.begin(),
          camera_lifecycle_contract_exemplars.end(), [&](const auto& value) {
            return value.clause == clause &&
                   value.kind == evidence.observation.kind &&
                   value.clear_role == evidence.observation.clear_role;
          });
      if (!duplicate) {
        const auto& value = evidence.observation;
        camera_lifecycle_contract_exemplars.push_back(
            {.clause = clause,
             .kind = value.kind,
             .clear_role = value.clear_role,
             .caller = value.caller,
             .status = value.status,
             .reason = evidence.reason,
             .boundary = boundary,
             .terminal_batch = terminal_batch,
             .sequence = evidence.sequence,
             .owner_present = value.owner_present,
             .nested_clear_seen = value.nested_clear_seen,
             .pre_read_valid = value.pre_read_valid,
             .post_read_valid = value.post_read_valid,
             .post_zero = value.post_zero,
             .postcondition_match = value.postcondition_match,
             .continuity_valid = evidence.continuity_valid,
             .provisional_generation = evidence.provisional_generation});
      }
    }
    if (mismatch) ++camera_lifecycle_contract_mismatches;
  }

  void SealCameraLifecycle() {
    if (camera_lifecycle_sealed) return;
    camera_lifecycle_sealed = true;
    const auto mark_unfinalized = [&](std::uint64_t boundary) {
      if (lifecycle_boundaries_awaiting_late_end.emplace(boundary, true).second)
        ++camera_lifecycle_terminal_unfinalized_boundaries;
    };
    for (const auto& entry : active_boundaries)
      mark_unfinalized(entry.first);
    const auto discard_histogram = [&](std::uint64_t boundary,
                                       const auto& histogram) {
      mark_unfinalized(boundary);
      for (const auto& shape : histogram) {
        camera_lifecycle_terminal_observations_lost = SaturatingAdd(
            camera_lifecycle_terminal_observations_lost, shape.count,
            camera_lifecycle_aggregation_arithmetic_faults);
      }
    };
    for (const auto& [boundary, histogram] : standalone_histograms)
      discard_histogram(boundary, histogram);
    for (const auto& [boundary, histogram] : completed_standalone_histograms)
      discard_histogram(boundary, histogram);
    standalone_histograms.clear();
    completed_standalone_histograms.clear();
    FinishStandaloneRun();
  }

  std::uint64_t IdentityOrdinal(
      std::unordered_map<std::uint64_t, std::uint64_t>& ordinals,
      std::uint64_t raw) {
    if (raw == 0) return 0;
    const auto found = ordinals.find(raw);
    if (found != ordinals.end()) return found->second;
    const auto ordinal = static_cast<std::uint64_t>(ordinals.size()) + 1;
    ordinals.emplace(raw, ordinal);
    return ordinal;
  }

  bool AddRecord(std::string record) {
    if (records.size() < config.max_observation_records) {
      records.push_back(std::move(record));
      return true;
    } else {
      ++dropped_records;
      return false;
    }
  }

  bool IsPostOriginal(BoundaryTicket boundary) {
    const auto found = active_boundaries.find(boundary.ordinal);
    if (found != active_boundaries.end() &&
        found->second.stage == BoundaryStage::OriginalReturned) {
      ++post_original_operations;
      return true;
    }
    ++order_violations;
    return false;
  }

  void ObserveThread(const ThreadObservation& thread, std::uint64_t boundary) {
    const auto guest = IdentityOrdinal(guest_ordinals, thread.guest_identity);
    const auto host = IdentityOrdinal(host_ordinals, thread.host_identity);
    if (!first_thread_seen) {
      first_thread_seen = true;
      first_guest_ordinal = guest;
      first_host_ordinal = host;
      first_thread = thread;
      std::string line =
          "{\"record\":\"thread_bind\",\"boundary\":" +
          std::to_string(boundary) + ",\"guest_thread_ordinal\":" +
          std::to_string(guest) + ",\"host_thread_ordinal\":" +
          std::to_string(host) + ",\"thread_state_bound\":";
      AppendBool(line, thread.thread_state_bound);
      line += ",\"xthread_bound\":";
      AppendBool(line, thread.xthread_bound);
      line += ",\"is_guest_thread\":";
      AppendBool(line, thread.is_guest_thread);
      line += ",\"is_main_thread\":";
      AppendBool(line, thread.is_main_thread);
      line += ",\"name_class\":";
      AppendQuoted(line, StableName(thread.name_class));
      line += "}\n";
      AddRecord(std::move(line));
      return;
    }
    if (guest != first_guest_ordinal || host != first_host_ordinal ||
        thread.thread_state_bound != first_thread.thread_state_bound ||
        thread.xthread_bound != first_thread.xthread_bound ||
        thread.is_guest_thread != first_thread.is_guest_thread ||
        thread.is_main_thread != first_thread.is_main_thread ||
        thread.name_class != first_thread.name_class) {
      if (guest != first_guest_ordinal ||
          thread.thread_state_bound != first_thread.thread_state_bound ||
          thread.xthread_bound != first_thread.xthread_bound ||
          thread.is_guest_thread != first_thread.is_guest_thread ||
          thread.is_main_thread != first_thread.is_main_thread ||
          thread.name_class != first_thread.name_class) {
        ++guest_owner_mismatches;
      } else if (host != first_host_ordinal) {
        ++host_worker_migrations;
      }
    }
  }

  void FinishCadenceWindow(std::uint64_t boundary) {
    if (window_calls != config.cadence_window_boundaries) return;
    const auto elapsed = window_last_us - window_first_us;
    const auto minimum = window_intervals == 0 ? 0 : window_min_interval_us;
    const auto maximum = window_intervals == 0 ? 0 : window_max_interval_us;
    AddRecord("{\"record\":\"cadence_window\",\"first_boundary\":" +
              std::to_string(window_first_boundary) +
              ",\"last_boundary\":" + std::to_string(boundary) +
              ",\"call_count\":" + std::to_string(window_calls) +
              ",\"elapsed_us\":" + std::to_string(elapsed) +
              ",\"min_interval_us\":" + std::to_string(minimum) +
              ",\"max_interval_us\":" + std::to_string(maximum) +
              ",\"distinct_guest_threads\":" +
              std::to_string(guest_ordinals.size()) +
              ",\"distinct_host_threads\":" +
              std::to_string(host_ordinals.size()) + "}\n");
    window_calls = 0;
    window_intervals = 0;
    window_min_interval_us = std::numeric_limits<std::uint64_t>::max();
    window_max_interval_us = 0;
  }

  TraceIdentity identity;
  RecorderConfig config;
  mutable std::mutex mutex;
  std::vector<std::string> records;
  std::unordered_map<std::uint64_t, std::uint64_t> guest_ordinals;
  std::unordered_map<std::uint64_t, std::uint64_t> host_ordinals;
  std::unordered_map<std::uint64_t, std::uint64_t> command_ordinals;
  std::unordered_map<std::uint64_t, ActiveBoundary> active_boundaries;
  std::uint64_t next_boundary = 1;
  std::uint64_t boundary_entries = 0;
  std::uint64_t original_returns = 0;
  std::uint64_t post_original_operations = 0;
  std::uint64_t order_violations = 0;
  // Guest-owner drift is a contract failure. A stable logical guest owner may
  // migrate between host workers, which remains visible but is not fatal.
  std::uint64_t guest_owner_mismatches = 0;
  std::uint64_t host_worker_migrations = 0;
  std::uint64_t completed_total = 0;
  std::uint64_t nonzero_drains = 0;
  std::uint64_t dropped_records = 0;
  guest::QueueSnapshot guest_queue_snapshot{};
  std::optional<guest::QueueSnapshot> guest_queue_terminal_snapshot;
  std::uint64_t guest_queue_shutdown_cancellations = 0;
  bool guest_queue_snapshot_seen = false;
  bool guest_queue_terminal_sealed = false;
  std::uint64_t frontend_witness_boundary_observations = 0;
  std::uint64_t frontend_witness_duplicate_observations = 0;
  std::optional<frontend_readiness::DrainedWitness> frontend_witness_winner;
  std::optional<frontend_readiness::CaptureSnapshot>
      frontend_witness_terminal_capture;
  frontend_readiness::IngressCounters frontend_witness_terminal_ingress{};
  FrontendWitnessPrebindCounters frontend_witness_terminal_prebind{};
  bool frontend_witness_terminal_ingress_bound = false;
  bool frontend_witness_terminal_seen = false;
  bool frontend_witness_terminal_sealed = false;
  std::optional<guest::OwnerBindStatus> guest_queue_last_bind_status;
  std::optional<guest::AdmissionStatus> guest_queue_last_admission_status;
  std::optional<guest::DrainStatus> guest_queue_last_drain_status;
  bool first_thread_seen = false;
  std::uint64_t first_guest_ordinal = 0;
  std::uint64_t first_host_ordinal = 0;
  ThreadObservation first_thread;
  std::optional<bool> predicate;
  std::uint64_t predicate_edges = 0;
  std::optional<FrontendUnavailableReason> frontend_unavailable_reason;
  std::uint64_t frontend_unavailable_total = 0;
  std::uint64_t frontend_unavailable_edges = 0;
  std::array<std::uint64_t, kFrontendUnavailableReasonCount>
      frontend_unavailable_by_reason{};
  std::optional<bool> pause;
  std::uint64_t pause_edges = 0;
  std::optional<PauseUnavailableReason> pause_unavailable_reason;
  std::uint64_t pause_unavailable_total = 0;
  std::uint64_t pause_unavailable_edges = 0;
  std::array<std::uint64_t, kPauseUnavailableReasonCount>
      pause_unavailable_by_reason{};
  std::uint64_t pause_setter_records = 0;
  pause::PauseIngressCounters pause_ingress_counters{};
  std::uint64_t movie_observations = 0;
  std::uint64_t movie_observation_records = 0;
  std::uint64_t movie_invalid_observations = 0;
  std::uint64_t movie_contract_mismatches = 0;
  std::array<std::uint64_t, kMovieObservationReasons.size()>
      movie_observations_by_reason{};
  std::optional<std::string> last_movie_observation_key;
  std::uint64_t movie_first_sequence = 0;
  std::uint64_t movie_last_sequence = 0;
  std::uint64_t movie_zero_sequences = 0;
  std::uint64_t movie_nonmonotonic_sequences = 0;
  std::uint64_t movie_sequence_gaps = 0;
  movie::MovieIngressCounters movie_ingress_counters{};
  std::uint64_t skater_observations = 0;
  std::uint64_t skater_observation_records = 0;
  std::uint64_t skater_invalid_observations = 0;
  std::uint64_t skater_contract_mismatches = 0;
  std::array<std::uint64_t, kSkaterReasons.size()> skater_by_reason{};
  std::array<std::uint64_t, kSkaterCallers.size()> skater_by_caller{};
  std::array<std::uint64_t, kSkaterKinds.size()> skater_by_kind{};
  std::array<std::uint64_t, kSkaterShapes.size()> skater_by_shape{};
  std::optional<std::string> last_skater_observation_key;
  std::uint64_t skater_first_sequence = 0;
  std::uint64_t skater_last_sequence = 0;
  std::uint64_t skater_zero_sequences = 0;
  std::uint64_t skater_nonmonotonic_sequences = 0;
  std::uint64_t skater_sequence_gaps = 0;
  skater::RegistryIngressCounters skater_ingress_counters{};
  std::uint64_t loading_screen_observations = 0;
  std::uint64_t loading_screen_observation_records = 0;
  std::uint64_t loading_screen_invalid_observations = 0;
  std::uint64_t loading_screen_contract_mismatches = 0;
  std::array<std::uint64_t, kLoadingScreenReasons.size()>
      loading_screen_by_reason{};
  std::array<std::uint64_t, kLoadingScreenOperations.size()>
      loading_screen_by_operation{};
  std::array<std::uint64_t, kLoadingScreenCallers.size()>
      loading_screen_by_caller{};
  std::optional<std::string> last_loading_screen_key;
  std::uint64_t loading_screen_first_sequence = 0;
  std::uint64_t loading_screen_last_sequence = 0;
  std::uint64_t loading_screen_zero_sequences = 0;
  std::uint64_t loading_screen_nonmonotonic_sequences = 0;
  std::uint64_t loading_screen_sequence_gaps = 0;
  loading_screen::Counters loading_screen_ingress_counters{};
  loading_screen::PrebindCounters loading_screen_prebind_counters{};
  std::uint64_t loading_screen_normalization_records = 0;
  struct LoadingScreenNormalizerTerminal {
    loading_screen::NormalizerCounters counters{};
    bool has_state = false;
    bool active = false;
    std::uint64_t expected_sequence = 0;
    bool closed = false;
  };
  std::optional<LoadingScreenNormalizerTerminal>
      loading_screen_normalizer_terminal;
  std::uint64_t level_launch_observations = 0;
  std::vector<std::string> level_launch_record_lines;
  std::uint64_t level_launch_records = 0;
  std::uint64_t level_launch_record_cap_losses = 0;
  std::uint64_t level_launch_boundary_records = 0;
  std::uint64_t level_launch_terminal_drain_records = 0;
  std::uint64_t level_launch_usable = 0;
  std::uint64_t level_launch_unusable = 0;
  std::uint64_t level_launch_contract_mismatches = 0;
  std::uint64_t level_launch_first_sequence = 0;
  std::uint64_t level_launch_last_sequence = 0;
  std::uint64_t level_launch_zero_sequences = 0;
  std::uint64_t level_launch_nonmonotonic_sequences = 0;
  std::uint64_t level_launch_sequence_gaps = 0;
  level_launch::Counters level_launch_ingress_counters{};
  level_launch::Counters level_launch_record_derived_counters{};
  level_launch::PrebindCounters level_launch_prebind_counters{};
  struct LevelLaunchTerminal {
    bool ingress_bound = false;
    bool ingress_closed = false;
    std::size_t pending = 0;
    level_launch::CaptureCounterSnapshot capture{};
    level_launch::Counters ingress{};
    level_launch::PrebindCounters prebind{};
  };
  std::optional<LevelLaunchTerminal> level_launch_terminal;
  std::uint64_t level_launch_followup_observations = 0;
  std::vector<std::string> level_launch_followup_record_lines;
  std::uint64_t level_launch_followup_records = 0;
  std::uint64_t level_launch_followup_record_cap_losses = 0;
  std::uint64_t level_launch_followup_boundary_records = 0;
  std::uint64_t level_launch_followup_terminal_drain_records = 0;
  std::uint64_t level_launch_followup_usable = 0;
  std::uint64_t level_launch_followup_unusable = 0;
  std::uint64_t level_launch_followup_contract_mismatches = 0;
  std::uint64_t level_launch_followup_derived_operation_mismatches = 0;
  std::uint64_t level_launch_followup_derived_structural_mismatches = 0;
  std::uint64_t level_launch_followup_first_sequence = 0;
  std::uint64_t level_launch_followup_last_sequence = 0;
  std::uint64_t level_launch_followup_zero_sequences = 0;
  std::uint64_t level_launch_followup_nonmonotonic_sequences = 0;
  std::uint64_t level_launch_followup_sequence_gaps = 0;
  std::uint64_t level_launch_followup_relation_same = 0;
  std::uint64_t level_launch_followup_relation_changed = 0;
  std::uint64_t level_launch_followup_relation_unavailable = 0;
  std::uint64_t level_launch_followup_coherence_failures = 0;
  std::uint64_t level_launch_followup_token_failures = 0;
  std::uint64_t level_launch_followup_canonical_flag_failures = 0;
  level_launch_followup::IngressCounters
      level_launch_followup_ingress_counters{};
  level_launch_followup::PrebindCounters
      level_launch_followup_prebind_counters{};
  struct LevelLaunchFollowupTerminal {
    bool ingress_bound = false;
    bool ingress_closed = false;
    std::size_t pending = 0;
    level_launch_followup::CaptureCounterSnapshot capture{};
    level_launch_followup::IngressCounters ingress{};
    level_launch_followup::PrebindCounters prebind{};
  };
  std::optional<LevelLaunchFollowupTerminal> level_launch_followup_terminal;
  std::uint64_t level_launch_core_observations = 0;
  std::vector<std::string> level_launch_core_record_lines;
  std::uint64_t level_launch_core_records = 0;
  std::uint64_t level_launch_core_record_cap_losses = 0;
  std::uint64_t level_launch_core_boundary_records = 0;
  std::uint64_t level_launch_core_terminal_drain_records = 0;
  std::uint64_t level_launch_core_usable = 0;
  std::uint64_t level_launch_core_unusable = 0;
  std::uint64_t level_launch_core_contract_mismatches = 0;
  std::array<std::uint64_t, 5> level_launch_core_by_caller{};
  std::uint64_t level_launch_core_first_sequence = 0;
  std::uint64_t level_launch_core_last_sequence = 0;
  std::uint64_t level_launch_core_zero_sequences = 0;
  std::uint64_t level_launch_core_nonmonotonic_sequences = 0;
  std::uint64_t level_launch_core_sequence_gaps = 0;
  level_launch_core::IngressCounters level_launch_core_ingress_counters{};
  level_launch_core::PrebindCounters level_launch_core_prebind_counters{};
  struct LevelLaunchCoreTerminal {
    bool ingress_bound = false;
    bool ingress_closed = false;
    std::size_t pending = 0;
    level_launch_core::CaptureCounterSnapshot capture{};
    level_launch_core::IngressCounters ingress{};
    level_launch_core::PrebindCounters prebind{};
  };
  std::optional<LevelLaunchCoreTerminal> level_launch_core_terminal;
  std::vector<std::string> level_launch_predicate_shape_record_lines;
  std::uint64_t level_launch_predicate_shape_observations = 0;
  std::uint64_t level_launch_predicate_shape_records = 0;
  std::uint64_t level_launch_predicate_shape_record_cap_losses = 0;
  std::uint64_t level_launch_predicate_shape_contract_mismatches = 0;
  std::uint64_t level_launch_predicate_shape_poisoned = 0;
  std::uint64_t level_launch_predicate_shape_producer_mismatches = 0;
  std::array<std::uint64_t, 2> level_launch_predicate_shape_paths{};
  std::array<std::uint64_t, 5> level_launch_predicate_shape_early_shapes{};
  std::array<std::uint64_t, 5> level_launch_predicate_shape_post_shapes{};
  std::uint64_t level_launch_predicate_shape_first_sequence = 0;
  std::uint64_t level_launch_predicate_shape_last_sequence = 0;
  std::uint64_t level_launch_predicate_shape_zero_sequences = 0;
  std::uint64_t level_launch_predicate_shape_nonmonotonic_sequences = 0;
  std::uint64_t level_launch_predicate_shape_sequence_gaps = 0;
  struct LevelLaunchPredicateShapeTerminal {
    bool ingress_bound = false;
    bool ingress_closed = false;
    std::size_t capture_active_depth = 0;
    level_launch_v55_branch::CaptureCounters capture{};
    level_launch_v55_branch::IngressCounters ingress{};
    level_launch_v55_branch::PrebindCounters prebind{};
  };
  std::optional<LevelLaunchPredicateShapeTerminal>
      level_launch_predicate_shape_terminal;
  std::vector<std::string> manager_slot_transfer_record_lines;
  std::uint64_t manager_slot_transfer_observations = 0;
  std::uint64_t manager_slot_transfer_records = 0;
  std::uint64_t manager_slot_transfer_record_cap_losses = 0;
  std::uint64_t manager_slot_transfer_contract_mismatches = 0;
  std::uint64_t manager_slot_transfer_usable = 0;
  std::uint64_t manager_slot_transfer_unusable = 0;
  std::array<std::uint64_t, 4> manager_slot_transfer_callers{};
  std::array<std::uint64_t, 4> manager_slot_transfer_managers{};
  std::array<std::uint64_t, 3> manager_slot_transfer_pre_reads{};
  std::array<std::uint64_t, 3> manager_slot_transfer_post_reads{};
  std::array<std::uint64_t, 3> manager_slot_transfer_relations{};
  std::uint64_t manager_slot_transfer_poisoned = 0;
  std::uint64_t manager_slot_transfer_producer_mismatches = 0;
  std::uint64_t manager_slot_transfer_first_sequence = 0;
  std::uint64_t manager_slot_transfer_last_sequence = 0;
  std::uint64_t manager_slot_transfer_zero_sequences = 0;
  std::uint64_t manager_slot_transfer_nonmonotonic_sequences = 0;
  std::uint64_t manager_slot_transfer_sequence_gaps = 0;
  struct ManagerSlotTransferTerminal {
    bool ingress_bound = false;
    manager_slot_transfer_v56::CaptureCounters capture{};
    manager_slot_transfer_v56::IngressCounters ingress{};
    manager_slot_transfer_v56::PrebindCounters prebind{};
  };
  std::optional<ManagerSlotTransferTerminal> manager_slot_transfer_terminal;
  std::vector<std::string> restart_level_v57_record_lines;
  std::uint64_t restart_level_v57_observations = 0;
  std::uint64_t restart_level_v57_records = 0;
  std::uint64_t restart_level_v57_record_cap_losses = 0;
  std::uint64_t restart_level_v57_contract_mismatches = 0;
  std::uint64_t restart_level_v57_usable = 0;
  std::uint64_t restart_level_v57_unusable = 0;
  std::array<std::uint64_t, 2> restart_level_v57_paths{};
  std::uint64_t restart_level_v57_poisoned = 0;
  std::uint64_t restart_level_v57_producer_mismatches = 0;
  std::uint64_t restart_level_v57_first_sequence = 0;
  std::uint64_t restart_level_v57_last_sequence = 0;
  std::uint64_t restart_level_v57_zero_sequences = 0;
  std::uint64_t restart_level_v57_nonmonotonic_sequences = 0;
  std::uint64_t restart_level_v57_sequence_gaps = 0;
  struct RestartLevelV57Terminal {
    bool ingress_bound = false;
    std::size_t active_depth = 0;
    restart_level_v57::CaptureCounters capture{};
    restart_level_v57::IngressCounters ingress{};
    restart_level_v57::PrebindCounters prebind{};
  };
  std::optional<RestartLevelV57Terminal> restart_level_v57_terminal;
  std::vector<std::string> dispatch_window_v73_record_lines;
  std::uint64_t dispatch_window_v73_observations = 0;
  std::uint64_t dispatch_window_v73_records = 0;
  std::uint64_t dispatch_window_v73_record_cap_losses = 0;
  std::uint64_t dispatch_window_v73_usable = 0;
  std::uint64_t dispatch_window_v73_unusable = 0;
  std::uint64_t dispatch_window_v73_contract_mismatches = 0;
  std::uint64_t dispatch_window_v73_zero_sequences = 0;
  std::uint64_t dispatch_window_v73_nonmonotonic_sequences = 0;
  std::uint64_t dispatch_window_v73_sequence_gaps = 0;
  std::uint64_t dispatch_window_v73_last_sequence = 0;
  struct DispatchWindowV73Terminal {
    bool ingress_bound = false;
    std::size_t active_depth = 0;
    dispatch_window_v73::CaptureCounters capture{};
    dispatch_window_v73::IngressCounters ingress{};
    dispatch_window_v73::PrebindCounters prebind{};
  };
  std::optional<DispatchWindowV73Terminal> dispatch_window_v73_terminal;
  std::vector<std::string> notify_bail_done_v58_record_lines;
  std::uint64_t notify_bail_done_v58_observations = 0;
  std::uint64_t notify_bail_done_v58_records = 0;
  std::uint64_t notify_bail_done_v58_record_cap_losses = 0;
  std::uint64_t notify_bail_done_v58_contract_mismatches = 0;
  std::uint64_t notify_bail_done_v58_usable = 0;
  std::uint64_t notify_bail_done_v58_unusable = 0;
  std::array<std::uint64_t, 2> notify_bail_done_v58_callers{};
  std::array<std::uint64_t, 2> notify_bail_done_v58_inputs{};
  std::array<std::uint64_t, 2> notify_bail_done_v58_scripts{};
  std::array<std::uint64_t, 2> notify_bail_done_v58_returns{};
  std::uint64_t notify_bail_done_v58_producer_mismatches = 0;
  std::uint64_t notify_bail_done_v58_first_sequence = 0;
  std::uint64_t notify_bail_done_v58_last_sequence = 0;
  std::uint64_t notify_bail_done_v58_zero_sequences = 0;
  std::uint64_t notify_bail_done_v58_nonmonotonic_sequences = 0;
  std::uint64_t notify_bail_done_v58_sequence_gaps = 0;
  struct NotifyBailDoneV58Terminal {
    bool ingress_bound = false;
    notify_bail_done_v58::CaptureCounters capture{};
    notify_bail_done_v58::IngressCounters ingress{};
    notify_bail_done_v58::PrebindCounters prebind{};
  };
  std::optional<NotifyBailDoneV58Terminal> notify_bail_done_v58_terminal;
  std::vector<std::string> viewport_registry_v59_observation_lines;
  std::vector<std::string> viewport_registry_v59_event_lines;
  std::uint64_t viewport_registry_v59_observations = 0;
  std::uint64_t viewport_registry_v59_observation_cap_losses = 0;
  std::uint64_t viewport_registry_v59_observation_contract_mismatches = 0;
  std::uint64_t viewport_registry_v59_usable = 0;
  std::uint64_t viewport_registry_v59_unusable = 0;
  std::array<std::uint64_t, 2> viewport_registry_v59_callers{};
  std::array<std::uint64_t, 2> viewport_registry_v59_requests{};
  std::uint64_t viewport_registry_v59_events = 0;
  std::uint64_t viewport_registry_v59_event_cap_losses = 0;
  std::uint64_t viewport_registry_v59_event_contract_mismatches = 0;
  std::array<std::uint64_t, 3> viewport_registry_v59_event_kinds{};
  std::uint64_t viewport_registry_v59_first_event_sequence = 0;
  std::uint64_t viewport_registry_v59_last_event_sequence = 0;
  std::uint64_t viewport_registry_v59_sequence_faults = 0;
  std::uint64_t viewport_registry_v59_lifecycle_faults = 0;
  std::unordered_map<std::uint64_t, viewport_registry_membership_v59::EventKind>
      viewport_registry_v59_active_generations;
  struct ViewportRegistryV59Terminal {
    bool ingress_bound = false;
    ViewportRegistryMembershipV59BridgeCounters bridge{};
    viewport_registry_membership_v59::Counters ingress{};
    viewport_registry_membership_v59::RelationCensusCounters relation_census{};
    viewport_registry_membership_v59::GenerationTupleCensusCounters
        generation_tuple_census{};
    viewport_registry_membership_v59::PrebindCounters prebind{};
  };
  std::optional<ViewportRegistryV59Terminal> viewport_registry_v59_terminal;
  struct AllocatorReuseV63Terminal {
    bool bound = false;
    AllocatorReuseV63BridgeCounters bridge{};
    allocator_reuse_sidecar_v63::Counters sidecar{};
  };
  std::optional<AllocatorReuseV63Terminal> allocator_reuse_v63_terminal;
  std::uint64_t camera_assignment_observations = 0;
  std::uint64_t camera_assignment_observation_records = 0;
  std::uint64_t camera_assignment_invalid_observations = 0;
  std::uint64_t camera_assignment_contract_mismatches = 0;
  std::array<std::uint64_t, kCameraAssignmentReasons.size()>
      camera_assignment_by_reason{};
  std::array<std::uint64_t, kCameraAssignmentCallers.size()>
      camera_assignment_by_caller{};
  std::array<std::uint64_t, kCameraAssignmentKinds.size()>
      camera_assignment_by_kind{};
  std::optional<std::string> last_camera_assignment_key;
  std::uint64_t camera_assignment_first_sequence = 0;
  std::uint64_t camera_assignment_last_sequence = 0;
  std::uint64_t camera_assignment_zero_sequences = 0;
  std::uint64_t camera_assignment_nonmonotonic_sequences = 0;
  std::uint64_t camera_assignment_sequence_gaps = 0;
  camera_assignment::Counters camera_assignment_ingress_counters{};
  std::uint64_t camera_assignment_unbound_owner_rejections = 0;
  std::uint64_t camera_assignment_correlation_losses = 0;
  std::uint64_t camera_lifecycle_observations = 0;
  std::uint64_t camera_lifecycle_contract_mismatches = 0;
  std::array<std::uint64_t, kCameraContractClauses.size()>
      camera_lifecycle_contract_clause_failures{};
  std::vector<ContractExemplar> camera_lifecycle_contract_exemplars;
  std::vector<StandaloneRun> camera_lifecycle_spans;
  std::vector<std::string> camera_lifecycle_critical_records;
  std::optional<StandaloneRun> pending_standalone_run;
  std::unordered_map<std::uint64_t, std::vector<StandaloneShapeCount>>
      standalone_histograms;
  std::unordered_map<std::uint64_t, std::vector<StandaloneShapeCount>>
      completed_standalone_histograms;
  std::uint64_t next_span_boundary_to_finalize = 1;
  std::uint64_t camera_lifecycle_individual_records = 0;
  std::uint64_t camera_lifecycle_shared_cap_losses = 0;
  std::uint64_t camera_lifecycle_critical_cap_losses = 0;
  std::uint64_t camera_lifecycle_span_observations = 0;
  std::uint64_t camera_lifecycle_span_observations_lost = 0;
  std::uint64_t camera_lifecycle_span_overflows = 0;
  std::uint64_t camera_lifecycle_aggregation_order_faults = 0;
  std::uint64_t camera_lifecycle_aggregation_arithmetic_faults = 0;
  std::uint64_t camera_lifecycle_owner_missing_envelopes = 0;
  bool camera_lifecycle_sealed = false;
  std::unordered_map<std::uint64_t, bool>
      lifecycle_boundaries_awaiting_late_end;
  std::uint64_t camera_lifecycle_terminal_late_observations = 0;
  std::uint64_t camera_lifecycle_terminal_late_snapshots = 0;
  std::uint64_t camera_lifecycle_terminal_late_boundary_ends = 0;
  std::uint64_t camera_lifecycle_terminal_unfinalized_boundaries = 0;
  std::uint64_t camera_lifecycle_terminal_observations_lost = 0;
  std::uint64_t camera_lifecycle_terminal_batches = 0;
  std::uint64_t camera_lifecycle_terminal_batch_records = 0;
  std::uint64_t camera_lifecycle_terminal_batches_rejected = 0;
  std::array<std::uint64_t, kCameraLifecycleKinds.size()>
      camera_lifecycle_by_kind{};
  std::array<std::uint64_t, kCameraLifecycleCallers.size()>
      camera_lifecycle_by_caller{};
  std::array<std::uint64_t, kCameraClearRoles.size()>
      camera_lifecycle_by_clear_role{};
  std::array<std::uint64_t, kCameraCompositionStatuses.size()>
      camera_lifecycle_by_status{};
  std::array<std::uint64_t, kCameraContinuityReasons.size()>
      camera_lifecycle_by_reason{};
  std::array<std::array<std::uint64_t,
                        kCameraAssignmentDispositions.size()>,
             kCameraLifecycleCallers.size()>
      camera_assignment_dispositions_by_caller{};
  std::uint64_t camera_assignment_disposition_contract_mismatches = 0;
  std::uint64_t camera_lifecycle_first_sequence = 0;
  std::uint64_t camera_lifecycle_last_sequence = 0;
  std::uint64_t camera_lifecycle_zero_sequences = 0;
  std::uint64_t camera_lifecycle_nonmonotonic_sequences = 0;
  std::uint64_t camera_lifecycle_sequence_gaps = 0;
  camera_continuity::Counters camera_lifecycle_ingress_counters{};
  std::size_t camera_lifecycle_pending = 0;
  std::uint64_t camera_lifecycle_correlation_losses = 0;
  std::optional<camera_continuity::Counters>
      camera_lifecycle_terminal_ingress_counters;
  std::size_t camera_lifecycle_terminal_pending = 0;
  std::uint64_t camera_lifecycle_terminal_correlation_losses = 0;
  DispatcherWrapperSnapshot dispatcher_wrapper_snapshot{};
  std::vector<MainHandoffRun> main_handoff_runs;
  std::optional<MainHandoffRun> pending_main_handoff_run;
  std::vector<std::string> main_handoff_critical_records;
  std::vector<MainHandoffRecordRef> main_handoff_record_order;
  std::uint64_t main_handoff_run_observations = 0;
  std::uint64_t main_handoff_critical_observations = 0;
  std::uint64_t main_handoff_terminal_censored_observations = 0;
  std::uint64_t main_handoff_run_cap_losses = 0;
  std::uint64_t main_handoff_boundary_run_cap_losses = 0;
  std::uint64_t main_handoff_terminal_run_cap_losses = 0;
  std::uint64_t main_handoff_critical_cap_losses = 0;
  std::uint64_t main_handoff_aggregation_arithmetic_faults = 0;
  std::uint64_t main_handoff_observations = 0;
  std::uint64_t main_handoff_boundary_drained = 0;
  std::uint64_t main_handoff_terminal_drained = 0;
  std::uint64_t main_handoff_boundary_expected_caller = 0;
  std::uint64_t main_handoff_boundary_same_owner = 0;
  std::uint64_t main_handoff_invalid_spans = 0;
  std::uint64_t main_handoff_composed = 0;
  std::uint64_t main_handoff_boundary_invalid_spans = 0;
  std::uint64_t main_handoff_boundary_composed = 0;
  std::uint64_t main_handoff_df50_balance_faults = 0;
  std::uint64_t main_handoff_df50_open = 0;
  std::uint64_t main_handoff_producer_equation_faults = 0;
  std::uint64_t main_handoff_producer_unstable_snapshots = 0;
  std::uint64_t main_handoff_producer_caller_sum_wraps = 0;
  std::uint64_t main_handoff_producer_thread_partition_faults = 0;
  std::uint64_t main_handoff_producer_owner_partition_faults = 0;
  std::uint64_t main_handoff_sequence_first = 0;
  std::uint64_t main_handoff_sequence_last = 0;
  std::uint64_t main_handoff_sequence_zero = 0;
  std::uint64_t main_handoff_sequence_nonmonotonic = 0;
  std::uint64_t main_handoff_sequence_gaps = 0;
  std::uint64_t main_handoff_terminal_batches = 0;
  main_handoff::Counters main_handoff_ingress_counters{};
  std::optional<main_handoff::Counters> main_handoff_terminal_counters;
  main_handoff::CaptureCounters main_handoff_terminal_capture_delta{};
  bool main_handoff_sealed = false;
  std::optional<std::pair<std::uint64_t, std::uint64_t>>
      main_handoff_boundary_sequence;
  std::vector<MainTailTaskVisitRun> main_tail_task_visit_runs;
  std::optional<MainTailTaskVisitRun> pending_main_tail_task_visit_run;
  std::vector<std::string> main_tail_task_visit_critical_records;
  std::vector<MainHandoffRecordRef> main_tail_task_visit_record_order;
  std::uint64_t main_tail_task_visit_observations = 0;
  std::uint64_t main_tail_task_visit_boundary_observations = 0;
  std::uint64_t main_tail_task_visit_terminal_observations = 0;
  std::uint64_t main_tail_task_visit_run_observations = 0;
  std::uint64_t main_tail_task_visit_critical_observations = 0;
  std::uint64_t main_tail_task_visit_boundary_critical_observations = 0;
  std::uint64_t main_tail_task_visit_terminal_critical_observations = 0;
  std::uint64_t main_tail_task_visit_run_losses = 0;
  std::uint64_t main_tail_task_visit_boundary_run_losses = 0;
  std::uint64_t main_tail_task_visit_terminal_run_losses = 0;
  std::uint64_t main_tail_task_visit_critical_losses = 0;
  std::uint64_t main_tail_task_visit_pairing_faults = 0;
  std::uint64_t main_tail_task_visit_arithmetic_faults = 0;
  main_tail_task_visit::IngressCounters main_tail_task_visit_ingress{};
  std::optional<main_tail_task_visit::IngressCounters>
      main_tail_task_visit_terminal_ingress;
  main_tail_task_visit::Counters main_tail_task_visit_terminal_capture{};
  bool main_tail_task_visit_sealed = false;
  std::uint64_t camera_collector_observations = 0;
  std::uint64_t camera_collector_sweeps = 0;
  std::uint64_t camera_collector_physical_removals = 0;
  std::uint64_t camera_collector_clean_sweeps = 0;
  std::uint64_t camera_collector_malformed_sweeps = 0;
  std::uint64_t camera_collector_clean_shape_losses = 0;
  std::uint64_t camera_collector_critical_cap_losses = 0;
  std::vector<CollectorCleanShape> camera_collector_clean_shapes;
  std::vector<std::string> camera_collector_critical_records;
  std::uint64_t camera_collector_expected_removals = 0;
  std::uint64_t camera_collector_batch_order_faults = 0;
  struct PhaseClaimSourceStats {
    std::uint64_t evaluated = 0;
    std::uint64_t records = 0;
    std::uint64_t submitted = 0;
    std::uint64_t accepted = 0;
    std::uint64_t rejected = 0;
    std::uint64_t resets_requested = 0;
    std::uint64_t reduce_failures = 0;
    std::array<std::uint64_t, kPhaseProjectionReasonCount> by_reason{};
    std::optional<PhaseProjectionReason> last_reason;
    std::optional<bool> last_asserted;
  };
  std::uint64_t phase_claim_evaluated = 0;
  std::uint64_t phase_claim_records = 0;
  std::uint64_t phase_claim_submitted = 0;
  std::uint64_t phase_claim_accepted = 0;
  std::uint64_t phase_claim_rejected = 0;
  std::uint64_t phase_claim_resets_requested = 0;
  std::uint64_t phase_claim_reduce_failures = 0;
  std::uint64_t phase_claim_source_reason_violations = 0;
  std::uint64_t phase_claim_arithmetic_faults = 0;
  std::array<std::uint64_t, kPhaseProjectionReasonCount>
      phase_claim_by_reason{};
  std::array<PhaseClaimSourceStats, state::kSourceCount>
      phase_claim_by_source{};
  bool shutdown_started = false;
  bool guest_exited = false;
  std::size_t shutdown_outstanding = 0;
  std::size_t exit_outstanding = 0;
  std::array<std::uint64_t, kShutdownLifecycleStages.size()>
      shutdown_lifecycle_stage_counts{};
  std::array<std::uint64_t, kShutdownLifecycleStages.size()>
      shutdown_lifecycle_first_ordinals{};
  std::array<ShutdownLifecycleActor, kShutdownLifecycleStages.size()>
      shutdown_lifecycle_first_actors{};
  std::array<ShutdownOwnerRelation, kShutdownLifecycleStages.size()>
      shutdown_lifecycle_first_owner_relations{};
  std::array<ShutdownLifecycleStage, kShutdownLifecycleStages.size()>
      shutdown_lifecycle_unique_sequence{};
  std::size_t shutdown_lifecycle_unique_size = 0;
  std::uint64_t shutdown_lifecycle_observations = 0;
  std::uint64_t shutdown_lifecycle_duplicates = 0;
  std::uint64_t shutdown_lifecycle_invalid_enums = 0;
  std::uint64_t shutdown_lifecycle_invalid_transitions = 0;
  std::array<std::uint64_t, 4> shutdown_guest_exits_by_owner_relation{};
  bool shutdown_lifecycle_sealed = false;
  std::size_t window_calls = 0;
  std::size_t window_intervals = 0;
  std::uint64_t window_first_boundary = 0;
  std::uint64_t window_first_us = 0;
  std::uint64_t window_last_us = 0;
  std::uint64_t window_min_interval_us =
      std::numeric_limits<std::uint64_t>::max();
  std::uint64_t window_max_interval_us = 0;

  void FlushMainHandoffRun() {
    if (!pending_main_handoff_run) return;
    if (main_handoff_runs.size() < config.max_main_handoff_runs) {
      main_handoff_record_order.push_back(
          {.run = true, .index = main_handoff_runs.size()});
      main_handoff_runs.push_back(std::move(*pending_main_handoff_run));
    } else {
      main_handoff_run_cap_losses = SaturatingAdd(
          main_handoff_run_cap_losses, pending_main_handoff_run->count,
          main_handoff_aggregation_arithmetic_faults);
      auto& provenance_losses =
          pending_main_handoff_run->provenance ==
                  MainHandoffProvenance::OwnerBoundaryDrain
              ? main_handoff_boundary_run_cap_losses
              : main_handoff_terminal_run_cap_losses;
      provenance_losses = SaturatingAdd(
          provenance_losses, pending_main_handoff_run->count,
          main_handoff_aggregation_arithmetic_faults);
    }
    pending_main_handoff_run.reset();
  }

  void AddMainHandoffRun(std::uint64_t boundary,
                         const main_handoff::Evidence& evidence,
                         const MainHandoffDerived& derived) {
    const auto shape = MakeMainHandoffShape(evidence, derived);
    const bool contiguous =
        pending_main_handoff_run &&
        pending_main_handoff_run->provenance ==
            MainHandoffProvenance::OwnerBoundaryDrain &&
        pending_main_handoff_run->shape == shape &&
        boundary > pending_main_handoff_run->last_boundary &&
        boundary - pending_main_handoff_run->last_boundary == 1 &&
        evidence.sequence > pending_main_handoff_run->last_sequence &&
        evidence.sequence - pending_main_handoff_run->last_sequence == 1;
    if (!contiguous) {
      FlushMainHandoffRun();
      pending_main_handoff_run =
          MainHandoffRun{.shape = shape,
                         .provenance =
                             MainHandoffProvenance::OwnerBoundaryDrain,
                         .first_boundary = boundary,
                         .last_boundary = boundary,
                         .first_sequence = evidence.sequence,
                         .last_sequence = evidence.sequence,
                         .count = 1};
    } else {
      pending_main_handoff_run->last_boundary = boundary;
      pending_main_handoff_run->last_sequence = evidence.sequence;
      pending_main_handoff_run->count = SaturatingAdd(
          pending_main_handoff_run->count, 1,
          main_handoff_aggregation_arithmetic_faults);
    }
    main_handoff_run_observations = SaturatingAdd(
        main_handoff_run_observations, 1,
        main_handoff_aggregation_arithmetic_faults);
  }

  void AddTerminalMainHandoffRun(const main_handoff::Evidence& evidence,
                                 const MainHandoffDerived& derived) {
    const auto shape = MakeMainHandoffShape(evidence, derived);
    const bool contiguous =
        pending_main_handoff_run &&
        pending_main_handoff_run->provenance ==
            MainHandoffProvenance::TerminalIngressDrain &&
        pending_main_handoff_run->shape == shape &&
        evidence.sequence > pending_main_handoff_run->last_sequence &&
        evidence.sequence - pending_main_handoff_run->last_sequence == 1;
    if (!contiguous) {
      FlushMainHandoffRun();
      pending_main_handoff_run =
          MainHandoffRun{.shape = shape,
                         .provenance =
                             MainHandoffProvenance::TerminalIngressDrain,
                         .first_sequence = evidence.sequence,
                         .last_sequence = evidence.sequence,
                         .count = 1};
    } else {
      pending_main_handoff_run->last_sequence = evidence.sequence;
      pending_main_handoff_run->count = SaturatingAdd(
          pending_main_handoff_run->count, 1,
          main_handoff_aggregation_arithmetic_faults);
    }
    main_handoff_run_observations = SaturatingAdd(
        main_handoff_run_observations, 1,
        main_handoff_aggregation_arithmetic_faults);
    main_handoff_terminal_censored_observations = SaturatingAdd(
        main_handoff_terminal_censored_observations, 1,
        main_handoff_aggregation_arithmetic_faults);
  }

  void FlushMainTailTaskVisitRun() {
    if (!pending_main_tail_task_visit_run) return;
    if (main_tail_task_visit_runs.size() <
        config.max_main_tail_task_visit_runs) {
      main_tail_task_visit_record_order.push_back(
          {.run = true, .index = main_tail_task_visit_runs.size()});
      main_tail_task_visit_runs.push_back(
          std::move(*pending_main_tail_task_visit_run));
    } else {
      main_tail_task_visit_run_losses = SaturatingAdd(
          main_tail_task_visit_run_losses,
          pending_main_tail_task_visit_run->count,
          main_tail_task_visit_arithmetic_faults);
      auto& losses = pending_main_tail_task_visit_run->terminal
          ? main_tail_task_visit_terminal_run_losses
          : main_tail_task_visit_boundary_run_losses;
      losses = SaturatingAdd(losses,
          pending_main_tail_task_visit_run->count,
          main_tail_task_visit_arithmetic_faults);
    }
    pending_main_tail_task_visit_run.reset();
  }

  void AddMainTailTaskVisitRun(std::uint64_t boundary,
                               std::uint64_t handoff_sequence, bool terminal,
                               const main_tail_task_visit::Evidence& evidence,
                               const MainTailTaskVisitDerived& derived) {
    MainTailTaskVisitShape shape{.evidence = evidence, .derived = derived};
    const bool contiguous = pending_main_tail_task_visit_run &&
        pending_main_tail_task_visit_run->terminal == terminal &&
        pending_main_tail_task_visit_run->shape == shape &&
        evidence.sequence > pending_main_tail_task_visit_run->last_sequence &&
        evidence.sequence - pending_main_tail_task_visit_run->last_sequence == 1 &&
        evidence.interval_ordinal > pending_main_tail_task_visit_run->last_interval_ordinal &&
        evidence.interval_ordinal - pending_main_tail_task_visit_run->last_interval_ordinal == 1 &&
        (terminal ||
         (boundary > pending_main_tail_task_visit_run->last_boundary &&
          boundary - pending_main_tail_task_visit_run->last_boundary == 1 &&
          handoff_sequence > pending_main_tail_task_visit_run->last_handoff_sequence &&
          handoff_sequence - pending_main_tail_task_visit_run->last_handoff_sequence == 1));
    if (!contiguous) {
      FlushMainTailTaskVisitRun();
      pending_main_tail_task_visit_run = MainTailTaskVisitRun{
          .shape = shape, .terminal = terminal,
          .first_boundary = boundary, .last_boundary = boundary,
          .first_handoff_sequence = handoff_sequence,
          .last_handoff_sequence = handoff_sequence,
          .first_sequence = evidence.sequence,
          .last_sequence = evidence.sequence,
          .first_interval_ordinal = evidence.interval_ordinal,
          .last_interval_ordinal = evidence.interval_ordinal, .count = 1};
    } else {
      auto& run = *pending_main_tail_task_visit_run;
      run.last_boundary = boundary;
      run.last_handoff_sequence = handoff_sequence;
      run.last_sequence = evidence.sequence;
      run.last_interval_ordinal = evidence.interval_ordinal;
      run.count = SaturatingAdd(run.count, 1,
                                main_tail_task_visit_arithmetic_faults);
    }
    main_tail_task_visit_run_observations = SaturatingAdd(
        main_tail_task_visit_run_observations, 1,
        main_tail_task_visit_arithmetic_faults);
  }
};

HookTraceRecorder::HookTraceRecorder(TraceIdentity identity,
                                     RecorderConfig config)
    : impl_(std::make_unique<Impl>(std::move(identity), config)) {}

HookTraceRecorder::~HookTraceRecorder() = default;

BoundaryTicket HookTraceRecorder::BeginBoundary(
    const ThreadObservation& thread, std::uint64_t monotonic_us) {
  std::lock_guard lock(impl_->mutex);
  const BoundaryTicket ticket{impl_->next_boundary++};
  ++impl_->boundary_entries;
  impl_->active_boundaries.emplace(
      ticket.ordinal,
      Impl::ActiveBoundary{Impl::BoundaryStage::Entered, thread, monotonic_us});
  return ticket;
}

void HookTraceRecorder::OriginalReturned(BoundaryTicket boundary) {
  std::lock_guard lock(impl_->mutex);
  const auto found = impl_->active_boundaries.find(boundary.ordinal);
  if (found == impl_->active_boundaries.end() ||
      found->second.stage != Impl::BoundaryStage::Entered) {
    ++impl_->order_violations;
    return;
  }
  found->second.stage = Impl::BoundaryStage::OriginalReturned;
  ++impl_->original_returns;
  impl_->ObserveThread(found->second.thread, boundary.ordinal);

  const auto monotonic_us = found->second.monotonic_us;
  if (impl_->window_calls == 0) {
    impl_->window_first_boundary = boundary.ordinal;
    impl_->window_first_us = monotonic_us;
  } else {
    const auto interval = monotonic_us >= impl_->window_last_us
                              ? monotonic_us - impl_->window_last_us
                              : 0;
    if (monotonic_us < impl_->window_last_us) ++impl_->order_violations;
    impl_->window_min_interval_us =
        std::min(impl_->window_min_interval_us, interval);
    impl_->window_max_interval_us =
        std::max(impl_->window_max_interval_us, interval);
    ++impl_->window_intervals;
  }
  impl_->window_last_us = monotonic_us;
  ++impl_->window_calls;
  impl_->FinishCadenceWindow(boundary.ordinal);
}

void HookTraceRecorder::PredicateObserved(
    BoundaryTicket boundary, bool value,
    std::uint64_t snapshot_generation_before,
    std::uint64_t snapshot_generation_after) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  // Any successful frontend read ends the current unavailable run, even when
  // its boolean value does not create a predicate edge.
  impl_->frontend_unavailable_reason.reset();
  if (impl_->predicate && *impl_->predicate == value) return;
  std::string line =
      "{\"record\":\"predicate_edge\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"old\":";
  if (impl_->predicate) {
    AppendBool(line, *impl_->predicate);
  } else {
    AppendQuoted(line, "unknown");
  }
  line += ",\"new\":";
  AppendBool(line, value);
  line += ",\"snapshot_generation_before\":" +
          std::to_string(snapshot_generation_before) +
          ",\"snapshot_generation_after\":" +
          std::to_string(snapshot_generation_after) + "}\n";
  impl_->AddRecord(std::move(line));
  impl_->predicate = value;
  ++impl_->predicate_edges;
}

void HookTraceRecorder::FrontendUnavailableObserved(
    BoundaryTicket boundary, FrontendUnavailableReason reason) {
  const auto reason_index = ReasonIndex(reason);
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  ++impl_->frontend_unavailable_total;
  ++impl_->frontend_unavailable_by_reason[reason_index];
  if (impl_->frontend_unavailable_reason == reason) return;

  std::string line =
      "{\"record\":\"frontend_unavailable_edge\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"reason\":";
  AppendQuoted(line, StableName(reason));
  line += "}\n";
  impl_->AddRecord(std::move(line));
  impl_->frontend_unavailable_reason = reason;
  ++impl_->frontend_unavailable_edges;
}

void HookTraceRecorder::PauseObserved(BoundaryTicket boundary, bool value) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  impl_->pause_unavailable_reason.reset();
  if (impl_->pause && *impl_->pause == value) return;
  std::string line =
      "{\"record\":\"candidate_edge\",\"candidate_id\":\"pause_byte\","
      "\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"old\":";
  if (impl_->pause) {
    AppendBool(line, *impl_->pause);
  } else {
    AppendQuoted(line, "unknown");
  }
  line += ",\"new\":";
  AppendBool(line, value);
  line += "}\n";
  impl_->AddRecord(std::move(line));
  impl_->pause = value;
  ++impl_->pause_edges;
}

void HookTraceRecorder::PauseUnavailableObserved(
    BoundaryTicket boundary, PauseUnavailableReason reason) {
  const auto reason_index = ReasonIndex(reason);
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  ++impl_->pause_unavailable_total;
  ++impl_->pause_unavailable_by_reason[reason_index];
  if (impl_->pause_unavailable_reason == reason) return;
  std::string line =
      "{\"record\":\"candidate_unavailable_edge\","
      "\"candidate_id\":\"pause_byte\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"reason\":";
  AppendQuoted(line, StableName(reason));
  line += "}\n";
  impl_->AddRecord(std::move(line));
  impl_->pause_unavailable_reason = reason;
  ++impl_->pause_unavailable_edges;
}

void HookTraceRecorder::PauseSetterObserved(
    BoundaryTicket boundary, const pause::PauseTransitionEvidence& evidence) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  std::string line =
      "{\"record\":\"pause_setter\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"sequence\":" +
      std::to_string(evidence.sequence) + ",\"caller\":";
  AppendQuoted(line, StableName(evidence.observation.caller));
  line += ",\"requested\":" +
          std::to_string(evidence.observation.requested_low_byte) +
          ",\"global\":" +
          std::to_string(evidence.observation.global_byte) +
          ",\"owner\":" +
          std::to_string(evidence.observation.owner_plus_18_byte) +
          ",\"guest_owner_thread\":";
  AppendBool(line, evidence.observation.guest_owner_thread);
  line += ",\"usable\":";
  AppendBool(line, evidence.usable);
  line += "}\n";
  impl_->AddRecord(std::move(line));
  ++impl_->pause_setter_records;
}

void HookTraceRecorder::PauseIngressCountersObserved(
    BoundaryTicket boundary, pause::PauseIngressCounters counters) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  impl_->pause_ingress_counters = counters;
}

void HookTraceRecorder::PauseIngressWrongOwnerObserved(
    BoundaryTicket boundary, pause::PauseIngressCounters counters) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  impl_->pause_ingress_counters = counters;
  impl_->AddRecord(
      "{\"record\":\"pause_ingress_unavailable\",\"boundary\":" +
      std::to_string(boundary.ordinal) +
      ",\"reason\":\"wrong_guest_boundary_owner\"}\n");
}

void HookTraceRecorder::PauseIngressLifecycleSnapshot(
    pause::PauseIngressCounters counters) noexcept {
  std::lock_guard lock(impl_->mutex);
  impl_->pause_ingress_counters = counters;
}

void HookTraceRecorder::MovieUpdaterObserved(
    BoundaryTicket boundary,
    const movie::MovieTransitionEvidence& evidence) {
  const auto reason = MovieReason(evidence);
  const auto reason_index = ReasonIndex(reason);
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;

  ++impl_->movie_observations;
  ++impl_->movie_observations_by_reason[reason_index];
  if (!evidence.usable) ++impl_->movie_invalid_observations;
  const bool derived_usable =
      reason == MovieObservationReason::StructurallyUsable;
  if (derived_usable != evidence.usable) ++impl_->movie_contract_mismatches;

  if (evidence.sequence == 0) {
    ++impl_->movie_zero_sequences;
  } else {
    if (impl_->movie_first_sequence == 0) {
      impl_->movie_first_sequence = evidence.sequence;
      impl_->movie_sequence_gaps += evidence.sequence - 1;
    } else if (evidence.sequence <= impl_->movie_last_sequence) {
      ++impl_->movie_nonmonotonic_sequences;
    } else if (evidence.sequence - impl_->movie_last_sequence > 1) {
      impl_->movie_sequence_gaps +=
          evidence.sequence - impl_->movie_last_sequence - 1;
    }
    if (evidence.sequence > impl_->movie_last_sequence) {
      impl_->movie_last_sequence = evidence.sequence;
    }
  }

  const auto& value = evidence.observation;
  std::string key;
  AppendQuoted(key, StableName(reason));
  key += '|';
  AppendQuoted(key, StableName(value.caller));
  key += '|';
  AppendBool(key, evidence.producer_owner_match);
  key += '|';
  AppendNullableClass(key, value.global_gate_valid, value.global_gate_byte);
  key += '|';
  AppendNullableClass(key, value.enabled_valid, value.enabled_byte);
  key += '|';
  AppendNullableClass(key, value.playing_latch_valid,
                      value.playing_latch_byte);
  key += '|';
  AppendNullableBool(key, value.primary_present_valid,
                     value.primary_present);
  key += '|';
  AppendNullableClass(key,
                      value.primary_present_valid && value.primary_present &&
                          value.primary_plus_64_word_valid,
                      value.primary_plus_64_word);
  key += '|';
  AppendNullableBool(key, value.secondary_present_valid,
                     value.secondary_present);
  key += '|';
  AppendQuoted(key, value.caller_state_byte == 0 ? "zero" : "nonzero");
  key += evidence.usable ? "|true" : "|false";
  if (impl_->last_movie_observation_key == key) return;
  impl_->last_movie_observation_key = key;

  std::string line =
      "{\"record\":\"movie_updater_observation\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"sequence\":" +
      std::to_string(evidence.sequence) + ",\"reason\":";
  AppendQuoted(line, StableName(reason));
  line += ",\"caller_class\":";
  AppendQuoted(line, StableName(value.caller));
  line += ",\"producer_owner_match\":";
  AppendBool(line, evidence.producer_owner_match);
  line += ",\"global_gate_class\":";
  AppendNullableClass(line, value.global_gate_valid, value.global_gate_byte);
  line += ",\"enabled_class\":";
  AppendNullableClass(line, value.enabled_valid, value.enabled_byte);
  line += ",\"playing_latch_class\":";
  AppendNullableClass(line, value.playing_latch_valid,
                      value.playing_latch_byte);
  line += ",\"primary_present\":";
  AppendNullableBool(line, value.primary_present_valid,
                     value.primary_present);
  line += ",\"primary_plus_64_class\":";
  AppendNullableClass(line,
                      value.primary_present_valid && value.primary_present &&
                          value.primary_plus_64_word_valid,
                      value.primary_plus_64_word);
  line += ",\"secondary_present\":";
  AppendNullableBool(line, value.secondary_present_valid,
                     value.secondary_present);
  line += ",\"caller_state_class\":";
  AppendQuoted(line, value.caller_state_byte == 0 ? "zero" : "nonzero");
  line += ",\"structurally_usable\":";
  AppendBool(line, evidence.usable);
  line += "}\n";
  impl_->AddRecord(std::move(line));
  ++impl_->movie_observation_records;
}

void HookTraceRecorder::MovieIngressCountersObserved(
    BoundaryTicket boundary, movie::MovieIngressCounters counters) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  impl_->movie_ingress_counters = counters;
}

void HookTraceRecorder::MovieIngressWrongOwnerObserved(
    BoundaryTicket boundary, movie::MovieIngressCounters counters) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  impl_->movie_ingress_counters = counters;
  impl_->AddRecord(
      "{\"record\":\"movie_ingress_unavailable\",\"boundary\":" +
      std::to_string(boundary.ordinal) +
      ",\"reason\":\"wrong_guest_boundary_owner\"}\n");
}

void HookTraceRecorder::MovieIngressLifecycleSnapshot(
    movie::MovieIngressCounters counters) noexcept {
  std::lock_guard lock(impl_->mutex);
  impl_->movie_ingress_counters = counters;
}

void HookTraceRecorder::SkaterRegistryObserved(
    BoundaryTicket boundary, const skater::RegistryEvidence& evidence) {
  const auto reason = SkaterReason(evidence);
  const auto reason_index = EnumIndex(kSkaterReasons, reason, "unknown skater reason");
  const auto caller_index = EnumIndex(kSkaterCallers, evidence.observation.caller,
                                      "unknown skater caller");
  const auto kind_index = EnumIndex(kSkaterKinds, evidence.kind, "unknown skater kind");
  const auto shape_index = EnumIndex(kSkaterShapes, evidence.observation.link_shape,
                                     "unknown skater link shape");
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  ++impl_->skater_observations;
  ++impl_->skater_by_reason[reason_index];
  ++impl_->skater_by_caller[caller_index];
  ++impl_->skater_by_kind[kind_index];
  ++impl_->skater_by_shape[shape_index];
  if (!evidence.usable) ++impl_->skater_invalid_observations;
  if (ExpectedSkaterUsable(evidence) != evidence.usable)
    ++impl_->skater_contract_mismatches;
  if (evidence.sequence == 0) {
    ++impl_->skater_zero_sequences;
  } else {
    if (impl_->skater_first_sequence == 0) {
      impl_->skater_first_sequence = evidence.sequence;
      impl_->skater_sequence_gaps += evidence.sequence - 1;
    } else if (evidence.sequence <= impl_->skater_last_sequence) {
      ++impl_->skater_nonmonotonic_sequences;
    } else if (evidence.sequence - impl_->skater_last_sequence > 1) {
      impl_->skater_sequence_gaps +=
          evidence.sequence - impl_->skater_last_sequence - 1;
    }
    impl_->skater_last_sequence =
        std::max(impl_->skater_last_sequence, evidence.sequence);
  }

  const auto& value = evidence.observation;
  std::string key;
  key += StableName(reason);
  key += '|'; key += StableName(value.caller);
  key += '|'; key += StableName(evidence.kind);
  key += '|'; key += StableName(value.link_shape);
  key += evidence.producer_owner_match ? "|1" : "|0";
  key += value.manager_global_valid ? "|1" : "|0";
  key += value.manager_matches_global ? "|1" : "|0";
  key += value.object_present ? "|1" : "|0";
  key += value.post_key_valid ? "|1" : "|0";
  key += value.requested_key_matches_post ? "|1" : "|0";
  key += value.post_links_valid ? "|1" : "|0";
  key += evidence.key_changed ? "|1" : "|0";
  key += evidence.usable ? "|1" : "|0";
  if (impl_->last_skater_observation_key == key) return;
  impl_->last_skater_observation_key = std::move(key);

  std::string line = "{\"record\":\"skater_registry_edge\",\"boundary\":" +
                     std::to_string(boundary.ordinal) + ",\"sequence\":" +
                     std::to_string(evidence.sequence) + ",\"reason\":";
  AppendQuoted(line, StableName(reason));
  line += ",\"caller_class\":"; AppendQuoted(line, StableName(value.caller));
  line += ",\"candidate_kind\":"; AppendQuoted(line, StableName(evidence.kind));
  line += ",\"link_shape\":"; AppendQuoted(line, StableName(value.link_shape));
  line += ",\"producer_owner_match\":"; AppendBool(line, evidence.producer_owner_match);
  line += ",\"manager_global_valid\":"; AppendBool(line, value.manager_global_valid);
  line += ",\"manager_matches_global\":"; AppendBool(line, value.manager_matches_global);
  line += ",\"object_present\":"; AppendBool(line, value.object_present);
  line += ",\"post_key_valid\":"; AppendBool(line, value.post_key_valid);
  line += ",\"requested_key_matches_post\":"; AppendBool(line, value.requested_key_matches_post);
  line += ",\"post_links_valid\":"; AppendBool(line, value.post_links_valid);
  line += ",\"key_changed\":"; AppendBool(line, evidence.key_changed);
  line += ",\"structurally_usable\":"; AppendBool(line, evidence.usable);
  line += "}\n";
  impl_->AddRecord(std::move(line));
  ++impl_->skater_observation_records;
}

void HookTraceRecorder::SkaterIngressCountersObserved(
    BoundaryTicket boundary, skater::RegistryIngressCounters counters) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  impl_->skater_ingress_counters = counters;
}

void HookTraceRecorder::SkaterIngressWrongOwnerObserved(
    BoundaryTicket boundary, skater::RegistryIngressCounters counters) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  impl_->skater_ingress_counters = counters;
  impl_->AddRecord("{\"record\":\"skater_ingress_unavailable\",\"boundary\":" +
                   std::to_string(boundary.ordinal) +
                   ",\"reason\":\"wrong_guest_boundary_owner\"}\n");
}

void HookTraceRecorder::SkaterIngressLifecycleSnapshot(
    skater::RegistryIngressCounters counters) noexcept {
  std::lock_guard lock(impl_->mutex);
  impl_->skater_ingress_counters = counters;
}

void HookTraceRecorder::LoadingScreenObserved(
    BoundaryTicket boundary, const loading_screen::Evidence& evidence) {
  const auto reason = LoadingReason(evidence);
  const auto reason_index =
      EnumIndex(kLoadingScreenReasons, reason, "unknown loading reason");
  const auto operation_index = EnumIndex(kLoadingScreenOperations,
                                         evidence.observation.operation,
                                         "unknown loading operation");
  const auto caller_index = EnumIndex(kLoadingScreenCallers,
                                      evidence.observation.caller,
                                      "unknown loading caller");
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  ++impl_->loading_screen_observations;
  ++impl_->loading_screen_by_reason[reason_index];
  ++impl_->loading_screen_by_operation[operation_index];
  ++impl_->loading_screen_by_caller[caller_index];
  if (!evidence.usable) ++impl_->loading_screen_invalid_observations;
  if (ExpectedLoadingScreenUsable(evidence) != evidence.usable)
    ++impl_->loading_screen_contract_mismatches;
  if (evidence.sequence == 0) {
    ++impl_->loading_screen_zero_sequences;
  } else {
    if (impl_->loading_screen_first_sequence == 0) {
      impl_->loading_screen_first_sequence = evidence.sequence;
      impl_->loading_screen_sequence_gaps += evidence.sequence - 1;
    } else if (evidence.sequence <= impl_->loading_screen_last_sequence) {
      ++impl_->loading_screen_nonmonotonic_sequences;
    } else if (evidence.sequence - impl_->loading_screen_last_sequence > 1) {
      impl_->loading_screen_sequence_gaps +=
          evidence.sequence - impl_->loading_screen_last_sequence - 1;
    }
    impl_->loading_screen_last_sequence =
        std::max(impl_->loading_screen_last_sequence, evidence.sequence);
  }

  const auto& value = evidence.observation;
  std::string key;
  key += StableName(reason);
  key += '|'; key += StableName(value.operation);
  key += '|'; key += StableName(value.caller);
  key += value.active_valid ? "|1" : "|0";
  if (value.active_valid) key += value.active_byte == 0 ? "|0" : "|1";
  key += evidence.producer_owner_match ? "|1" : "|0";
  key += evidence.caller_operation_match ? "|1" : "|0";
  key += evidence.postcondition_match ? "|1" : "|0";
  key += evidence.usable ? "|1" : "|0";
  if (impl_->last_loading_screen_key == key) return;
  impl_->last_loading_screen_key = std::move(key);

  std::string line =
      "{\"record\":\"loading_screen_edge\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"sequence\":" +
      std::to_string(evidence.sequence) + ",\"reason\":";
  AppendQuoted(line, StableName(reason));
  line += ",\"operation\":"; AppendQuoted(line, StableName(value.operation));
  line += ",\"caller_class\":"; AppendQuoted(line, StableName(value.caller));
  line += ",\"active_valid\":"; AppendBool(line, value.active_valid);
  line += ",\"active\":";
  if (value.active_valid) AppendBool(line, value.active_byte != 0);
  else line += "null";
  line += ",\"producer_owner_match\":";
  AppendBool(line, evidence.producer_owner_match);
  line += ",\"caller_operation_match\":";
  AppendBool(line, evidence.caller_operation_match);
  line += ",\"postcondition_match\":";
  AppendBool(line, evidence.postcondition_match);
  line += ",\"structurally_usable\":"; AppendBool(line, evidence.usable);
  line += "}\n";
  impl_->AddRecord(std::move(line));
  ++impl_->loading_screen_observation_records;
}

void HookTraceRecorder::LoadingScreenIngressCountersObserved(
    BoundaryTicket boundary, loading_screen::Counters counters,
    loading_screen::PrebindCounters prebind_counters) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  impl_->loading_screen_ingress_counters = counters;
  impl_->loading_screen_prebind_counters = prebind_counters;
}

void HookTraceRecorder::LoadingScreenIngressWrongOwnerObserved(
    BoundaryTicket boundary, loading_screen::Counters counters,
    loading_screen::PrebindCounters prebind_counters) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  impl_->loading_screen_ingress_counters = counters;
  impl_->loading_screen_prebind_counters = prebind_counters;
  impl_->AddRecord(
      "{\"record\":\"loading_screen_ingress_unavailable\",\"boundary\":" +
      std::to_string(boundary.ordinal) +
      ",\"reason\":\"wrong_guest_boundary_owner\"}\n");
}

void HookTraceRecorder::LoadingScreenIngressLifecycleSnapshot(
    loading_screen::Counters counters,
    loading_screen::PrebindCounters prebind_counters) noexcept {
  std::lock_guard lock(impl_->mutex);
  impl_->loading_screen_ingress_counters = counters;
  impl_->loading_screen_prebind_counters = prebind_counters;
}

void HookTraceRecorder::LoadingScreenNormalizationObserved(
    BoundaryTicket boundary,
    const loading_screen::BoundaryNormalization& normalization) {
  // Validate the closed enum before taking the recorder lock.
  (void)StableName(normalization.status);
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;

  std::string line =
      "{\"record\":\"loading_screen_normalization\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"status\":";
  AppendQuoted(line, StableName(normalization.status));
  line += ",\"input_count\":" + std::to_string(normalization.input_count) +
          ",\"output_count\":" + std::to_string(normalization.output_count) +
          ",\"error_count\":" + std::to_string(normalization.error_count) +
          ",\"usable_count\":" + std::to_string(normalization.usable_count) +
          ",\"unusable_count\":" + std::to_string(normalization.unusable_count) +
          ",\"show_count\":" + std::to_string(normalization.show_count) +
          ",\"hide_count\":" + std::to_string(normalization.hide_count) +
          ",\"establishment_count\":" +
              std::to_string(normalization.establishment_count) +
          ",\"had_prior_state\":";
  AppendBool(line, normalization.had_prior_state);
  line += ",\"initial_active\":"; AppendBool(line, normalization.initial_active);
  line += ",\"first_observed_active\":"; AppendBool(line, normalization.first_observed_active);
  line += ",\"final_active\":"; AppendBool(line, normalization.final_active);
  line += ",\"assertions\":" + std::to_string(normalization.assertions) +
          ",\"withdrawals\":" + std::to_string(normalization.withdrawals) +
          ",\"idempotent_repeats\":" +
              std::to_string(normalization.idempotent_repeats) +
          ",\"same_boundary_transient\":";
  AppendBool(line, normalization.same_boundary_transient);
  line += ",\"state_invalidated\":"; AppendBool(line, normalization.state_invalidated);
  line += ",\"state_reestablished\":"; AppendBool(line, normalization.state_reestablished);
  line += ",\"input_output_error_equation_valid\":";
  AppendBool(line, normalization.input_output_error_equation_valid);
  line += ",\"transition_equation_valid\":";
  AppendBool(line, normalization.transition_equation_valid);
  line += ",\"observation_equation_valid\":";
  AppendBool(line, normalization.observation_equation_valid);
  line += ",\"operation_equation_valid\":";
  AppendBool(line, normalization.operation_equation_valid);
  line += ",\"equations_valid\":"; AppendBool(line, normalization.equations_valid());
  line += ",\"valid\":"; AppendBool(line, normalization.valid());
  line += "}\n";
  impl_->AddRecord(std::move(line));
  ++impl_->loading_screen_normalization_records;
}

void HookTraceRecorder::LoadingScreenNormalizerTerminalSnapshot(
    loading_screen::NormalizerCounters counters, bool has_state, bool active,
    std::uint64_t expected_sequence, bool closed) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->loading_screen_normalizer_terminal) return;
  impl_->loading_screen_normalizer_terminal =
      Impl::LoadingScreenNormalizerTerminal{counters, has_state, active,
                                             expected_sequence, closed};
}

void HookTraceRecorder::LevelLaunchBatchObserved(
    LevelLaunchRecordProvenance provenance,
    std::span<const level_launch::Evidence> evidence,
    level_launch::Counters counters,
    level_launch::PrebindCounters prebind_counters) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->level_launch_terminal) return;
  impl_->level_launch_ingress_counters = counters;
  impl_->level_launch_prebind_counters = prebind_counters;
  for (const auto& item : evidence) {
    ++impl_->level_launch_observations;
    if (provenance == LevelLaunchRecordProvenance::BoundaryOwnerDrain)
      ++impl_->level_launch_boundary_records;
    else
      ++impl_->level_launch_terminal_drain_records;
    if (item.usable)
      ++impl_->level_launch_usable;
    else
      ++impl_->level_launch_unusable;
    if (ExpectedLevelLaunchCallerMatch(item.observation) != item.caller_match ||
        ExpectedLevelLaunchStructuralMatch(item.observation) !=
            item.structural_match ||
        ExpectedLevelLaunchUsable(item) != item.usable)
      ++impl_->level_launch_contract_mismatches;
    auto& derived = impl_->level_launch_record_derived_counters;
    const auto& raw = item.observation;
    if (!item.producer_owner_match) ++derived.producer_owner_mismatches;
    if (raw.caller == level_launch::CallerClass::Unknown)
      ++derived.unknown_callers;
    switch (raw.manager_class) {
      case level_launch::ManagerClass::Null: ++derived.null_managers; break;
      case level_launch::ManagerClass::Misaligned:
        ++derived.misaligned_managers;
        break;
      case level_launch::ManagerClass::AddressOverflow:
        ++derived.overflowing_managers;
        break;
      case level_launch::ManagerClass::Usable: break;
    }
    const auto classify_read = [](level_launch::ReadState state, bool matches,
                                  std::uint64_t& unavailable,
                                  std::uint64_t& torn,
                                  std::uint64_t& mismatch) {
      if (state == level_launch::ReadState::Unavailable)
        ++unavailable;
      else if (state == level_launch::ReadState::Torn)
        ++torn;
      else if (!matches)
        ++mismatch;
    };
    classify_read(raw.manager_global_state, raw.manager_matches_global,
                  derived.unavailable_manager_globals,
                  derived.torn_manager_globals, derived.manager_mismatches);
    classify_read(raw.pre_level_id_state, raw.pre_level_id_matches,
                  derived.unavailable_pre_level_ids,
                  derived.torn_pre_level_ids,
                  derived.pre_level_id_mismatches);
    classify_read(raw.post_level_id_state, raw.post_level_id_matches,
                  derived.unavailable_post_level_ids,
                  derived.torn_post_level_ids,
                  derived.post_level_id_mismatches);
    classify_read(raw.post_launch_flag_state, raw.post_launch_flag_matches,
                  derived.unavailable_post_launch_flags,
                  derived.torn_post_launch_flags,
                  derived.post_launch_flag_mismatches);
    if (item.sequence == 0) {
      ++impl_->level_launch_zero_sequences;
    } else {
      if (impl_->level_launch_first_sequence == 0) {
        impl_->level_launch_first_sequence = item.sequence;
        impl_->level_launch_sequence_gaps += item.sequence - 1;
      } else if (item.sequence <= impl_->level_launch_last_sequence) {
        ++impl_->level_launch_nonmonotonic_sequences;
      } else if (item.sequence - impl_->level_launch_last_sequence > 1) {
        impl_->level_launch_sequence_gaps +=
            item.sequence - impl_->level_launch_last_sequence - 1;
      }
      impl_->level_launch_last_sequence =
          std::max(impl_->level_launch_last_sequence, item.sequence);
    }

    const auto& value = item.observation;
    std::string line =
        "{\"record\":\"level_launch_evidence\",\"provenance\":";
    AppendQuoted(line, StableName(provenance));
    line += ",\"sequence\":" + std::to_string(item.sequence) +
            ",\"level_id\":" + std::to_string(value.level_id) +
            ",\"caller_class\":";
    AppendQuoted(line, StableName(value.caller));
    line += ",\"manager_class\":";
    AppendQuoted(line, StableName(value.manager_class));
    line += ",\"manager_global_state\":";
    AppendQuoted(line, StableName(value.manager_global_state));
    line += ",\"manager_matches_global\":";
    AppendBool(line, value.manager_matches_global);
    line += ",\"pre_level_id_state\":";
    AppendQuoted(line, StableName(value.pre_level_id_state));
    line += ",\"pre_level_id_matches\":";
    AppendBool(line, value.pre_level_id_matches);
    line += ",\"post_level_id_state\":";
    AppendQuoted(line, StableName(value.post_level_id_state));
    line += ",\"post_level_id_matches\":";
    AppendBool(line, value.post_level_id_matches);
    line += ",\"post_launch_flag_state\":";
    AppendQuoted(line, StableName(value.post_launch_flag_state));
    line += ",\"post_launch_flag_matches\":";
    AppendBool(line, value.post_launch_flag_matches);
    line += ",\"producer_owner_match\":";
    AppendBool(line, item.producer_owner_match);
    line += ",\"caller_match\":";
    AppendBool(line, item.caller_match);
    line += ",\"structural_match\":";
    AppendBool(line, item.structural_match);
    line += ",\"usable\":";
    AppendBool(line, item.usable);
    line += "}\n";
    if (impl_->level_launch_record_lines.size() <
        impl_->config.max_level_launch_records) {
      impl_->level_launch_record_lines.push_back(std::move(line));
      ++impl_->level_launch_records;
    } else {
      ++impl_->level_launch_record_cap_losses;
    }
  }
}

void HookTraceRecorder::LevelLaunchTerminalSnapshot(
    bool ingress_bound, bool ingress_closed, std::size_t pending,
    level_launch::CaptureCounterSnapshot capture,
    level_launch::Counters ingress,
    level_launch::PrebindCounters prebind) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->level_launch_terminal) return;
  impl_->level_launch_terminal = Impl::LevelLaunchTerminal{
      ingress_bound, ingress_closed, pending, capture, ingress, prebind};
}

void HookTraceRecorder::LevelLaunchFollowupBatchObserved(
    LevelLaunchRecordProvenance provenance,
    std::span<const level_launch_followup::Evidence> evidence,
    level_launch_followup::IngressCounters counters,
    level_launch_followup::PrebindCounters prebind_counters) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->level_launch_followup_terminal) return;
  impl_->level_launch_followup_ingress_counters = counters;
  impl_->level_launch_followup_prebind_counters = prebind_counters;
  for (const auto& item : evidence) {
    ++impl_->level_launch_followup_observations;
    if (provenance == LevelLaunchRecordProvenance::BoundaryOwnerDrain)
      ++impl_->level_launch_followup_boundary_records;
    else
      ++impl_->level_launch_followup_terminal_drain_records;
    if (item.usable)
      ++impl_->level_launch_followup_usable;
    else
      ++impl_->level_launch_followup_unusable;

    const auto operation_match =
        ExpectedLevelLaunchFollowupOperationMatch(item.observation);
    const auto structural_match =
        ExpectedLevelLaunchFollowupStructuralMatch(item.observation);
    const auto usable = ExpectedLevelLaunchFollowupUsable(item);
    if (!operation_match)
      ++impl_->level_launch_followup_derived_operation_mismatches;
    if (!structural_match)
      ++impl_->level_launch_followup_derived_structural_mismatches;
    if (operation_match != item.operation_match ||
        structural_match != item.structural_match || usable != item.usable)
      ++impl_->level_launch_followup_contract_mismatches;

    switch (item.observation.manager_relation) {
      case level_launch_followup::ManagerRelation::Same:
        ++impl_->level_launch_followup_relation_same;
        break;
      case level_launch_followup::ManagerRelation::Changed:
        ++impl_->level_launch_followup_relation_changed;
        break;
      case level_launch_followup::ManagerRelation::Unavailable:
        ++impl_->level_launch_followup_relation_unavailable;
        break;
      default:
        ++impl_->level_launch_followup_relation_unavailable;
        break;
    }
    const auto coherent =
        item.observation.pre.coherent_state ==
            level_launch_followup::ReadState::Stable &&
        item.observation.post.coherent_state ==
            level_launch_followup::ReadState::Stable;
    const auto tokens_correlate = item.observation.pre.TokensCorrelate() &&
                                  item.observation.post.TokensCorrelate() &&
                                  item.observation.pre.request_token != 0 &&
                                  item.observation.pre.request_token ==
                                      item.observation.post.request_token;
    const auto canonical_flags =
        item.observation.pre.launch_flag_state ==
            level_launch_followup::ReadState::Stable &&
        item.observation.post.launch_flag_state ==
            level_launch_followup::ReadState::Stable &&
        item.observation.pre.launch_flag_byte <= 1 &&
        item.observation.post.launch_flag_byte <= 1;
    if (!coherent) ++impl_->level_launch_followup_coherence_failures;
    if (!tokens_correlate) ++impl_->level_launch_followup_token_failures;
    if (!canonical_flags)
      ++impl_->level_launch_followup_canonical_flag_failures;

    if (item.sequence == 0) {
      ++impl_->level_launch_followup_zero_sequences;
    } else {
      if (impl_->level_launch_followup_first_sequence == 0) {
        impl_->level_launch_followup_first_sequence = item.sequence;
        impl_->level_launch_followup_sequence_gaps += item.sequence - 1;
      } else if (item.sequence <= impl_->level_launch_followup_last_sequence) {
        ++impl_->level_launch_followup_nonmonotonic_sequences;
      } else if (item.sequence - impl_->level_launch_followup_last_sequence >
                 1) {
        impl_->level_launch_followup_sequence_gaps +=
            item.sequence - impl_->level_launch_followup_last_sequence - 1;
      }
      impl_->level_launch_followup_last_sequence = std::max(
          impl_->level_launch_followup_last_sequence, item.sequence);
    }

    std::string line =
        "{\"record\":\"level_launch_followup_evidence\",\"provenance\":";
    AppendQuoted(line, StableName(provenance));
    line += ",\"sequence\":" + std::to_string(item.sequence) +
            ",\"operation\":";
    AppendQuoted(line, StableName(item.observation.operation));
    const auto append_snapshot = [&](std::string_view prefix,
                                     const level_launch_followup::Snapshot& s) {
      line += ",\"" + std::string(prefix) + "_coherent_state\":";
      AppendQuoted(line, StableName(s.coherent_state));
      line += ",\"" + std::string(prefix) + "_manager_global_state\":";
      AppendQuoted(line, StableName(s.manager_global_state));
      line += ",\"" + std::string(prefix) + "_manager_class\":";
      AppendQuoted(line, StableName(s.manager_class));
      line += ",\"" + std::string(prefix) + "_request_token_state\":";
      AppendQuoted(line, StableName(s.request_token_state));
      line += ",\"" + std::string(prefix) + "_stored_request_state\":";
      AppendQuoted(line, StableName(s.stored_request_state));
      line += ",\"" + std::string(prefix) + "_launch_flag_state\":";
      AppendQuoted(line, StableName(s.launch_flag_state));
      line += ",\"" + std::string(prefix) + "_request_token\":" +
              std::to_string(s.request_token) + ",\"" +
              std::string(prefix) + "_stored_request\":" +
              std::to_string(s.stored_request) + ",\"" +
              std::string(prefix) + "_launch_flag_byte\":" +
              std::to_string(s.launch_flag_byte);
    };
    append_snapshot("pre", item.observation.pre);
    append_snapshot("post", item.observation.post);
    line += ",\"manager_relation\":";
    AppendQuoted(line, StableName(item.observation.manager_relation));
    line += ",\"producer_owner_match\":";
    AppendBool(line, item.producer_owner_match);
    line += ",\"operation_match\":";
    AppendBool(line, operation_match);
    line += ",\"structural_match\":";
    AppendBool(line, structural_match);
    line += ",\"coherent\":";
    AppendBool(line, coherent);
    line += ",\"tokens_correlate\":";
    AppendBool(line, tokens_correlate);
    line += ",\"canonical_launch_flags\":";
    AppendBool(line, canonical_flags);
    line += ",\"usable\":";
    AppendBool(line, usable);
    line += "}\n";
    if (impl_->level_launch_followup_record_lines.size() <
        impl_->config.max_level_launch_followup_records) {
      impl_->level_launch_followup_record_lines.push_back(std::move(line));
      ++impl_->level_launch_followup_records;
    } else {
      ++impl_->level_launch_followup_record_cap_losses;
    }
  }
}

void HookTraceRecorder::LevelLaunchFollowupTerminalObserved(
    bool ingress_bound, bool ingress_closed, std::size_t pending,
    level_launch_followup::CaptureCounterSnapshot capture,
    level_launch_followup::IngressCounters ingress,
    level_launch_followup::PrebindCounters prebind) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->level_launch_followup_terminal) return;
  impl_->level_launch_followup_terminal = Impl::LevelLaunchFollowupTerminal{
      ingress_bound, ingress_closed, pending, capture, ingress, prebind};
}

void HookTraceRecorder::LevelLaunchCoreBatchObserved(
    LevelLaunchRecordProvenance provenance,
    std::span<const level_launch_core::Evidence> evidence,
    level_launch_core::IngressCounters counters,
    level_launch_core::PrebindCounters prebind_counters) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->level_launch_core_terminal) return;
  impl_->level_launch_core_ingress_counters = counters;
  impl_->level_launch_core_prebind_counters = prebind_counters;
  for (const auto& item : evidence) {
    ++impl_->level_launch_core_observations;
    if (provenance == LevelLaunchRecordProvenance::BoundaryOwnerDrain)
      ++impl_->level_launch_core_boundary_records;
    else
      ++impl_->level_launch_core_terminal_drain_records;

    const bool caller_known =
        ExpectedLevelLaunchCoreCallerKnown(item.observation);
    const bool usable = ExpectedLevelLaunchCoreUsable(item);
    if (usable)
      ++impl_->level_launch_core_usable;
    else
      ++impl_->level_launch_core_unusable;
    if (caller_known != item.caller_known || usable != item.usable)
      ++impl_->level_launch_core_contract_mismatches;
    const auto caller_index = [&]() -> std::size_t {
      using C = level_launch_core::CallerClass;
      switch (item.observation.caller) {
        case C::Unnamed: return 0;
        case C::Retry: return 1;
        case C::LaunchGame: return 2;
        case C::DoneJoinLevelCleanup: return 3;
        case C::Unknown: return 4;
      }
      return 4;
    }();
    ++impl_->level_launch_core_by_caller[caller_index];

    if (item.sequence == 0) {
      ++impl_->level_launch_core_zero_sequences;
    } else {
      if (impl_->level_launch_core_first_sequence == 0) {
        impl_->level_launch_core_first_sequence = item.sequence;
        impl_->level_launch_core_sequence_gaps += item.sequence - 1;
      } else if (item.sequence <= impl_->level_launch_core_last_sequence) {
        ++impl_->level_launch_core_nonmonotonic_sequences;
      } else if (item.sequence - impl_->level_launch_core_last_sequence > 1) {
        impl_->level_launch_core_sequence_gaps +=
            item.sequence - impl_->level_launch_core_last_sequence - 1;
      }
      impl_->level_launch_core_last_sequence =
          std::max(impl_->level_launch_core_last_sequence, item.sequence);
    }

    std::string line =
        "{\"record\":\"level_launch_core_evidence\",\"provenance\":";
    AppendQuoted(line, StableName(provenance));
    line += ",\"sequence\":" + std::to_string(item.sequence) +
            ",\"caller\":";
    AppendQuoted(line, StableName(item.observation.caller));
    line += ",\"producer_owner_match\":";
    AppendBool(line, item.producer_owner_match);
    line += ",\"caller_known\":";
    AppendBool(line, caller_known);
    line += ",\"usable\":";
    AppendBool(line, usable);
    line += "}\n";
    if (impl_->level_launch_core_record_lines.size() <
        impl_->config.max_level_launch_core_records) {
      impl_->level_launch_core_record_lines.push_back(std::move(line));
      ++impl_->level_launch_core_records;
    } else {
      ++impl_->level_launch_core_record_cap_losses;
    }
  }
}

void HookTraceRecorder::LevelLaunchCoreTerminalObserved(
    bool ingress_bound, bool ingress_closed, std::size_t pending,
    level_launch_core::CaptureCounterSnapshot capture,
    level_launch_core::IngressCounters ingress,
    level_launch_core::PrebindCounters prebind) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->level_launch_core_terminal) return;
  impl_->level_launch_core_terminal = Impl::LevelLaunchCoreTerminal{
      ingress_bound, ingress_closed, pending, capture, ingress, prebind};
}

void HookTraceRecorder::LevelLaunchPredicateShapeBatchObserved(
    std::span<const level_launch_v55_branch::Evidence> evidence,
    level_launch_v55_branch::IngressCounters,
    level_launch_v55_branch::PrebindCounters) noexcept {
  namespace branch = level_launch_v55_branch;
  std::lock_guard lock(impl_->mutex);
  if (impl_->level_launch_predicate_shape_terminal) return;
  for (const auto& item : evidence) {
    ++impl_->level_launch_predicate_shape_observations;
    const auto& observation = item.observation;
    const auto path_index = static_cast<std::size_t>(observation.path);
    const auto early_index = static_cast<std::size_t>(observation.early.shape);
    const auto post_index = static_cast<std::size_t>(observation.post.shape);
    const bool path_valid = path_index < 2;
    const bool early_shape_valid = early_index < 5;
    const bool post_shape_valid = post_index < 5;
    const bool early_valid = observation.early.reach == branch::Reach::Returned &&
                             early_shape_valid;
    const bool post_valid =
        path_valid &&
        ((observation.path == branch::Path::EarlyOnly &&
          observation.post.reach == branch::Reach::NotReached) ||
         (observation.path == branch::Path::EarlyThenPost &&
          observation.post.reach == branch::Reach::Returned &&
          post_shape_valid));
    const bool shape_valid = early_valid && post_valid;
    const bool usable = shape_valid && item.producer_match &&
                        !observation.poisoned;
    if (!shape_valid || usable != item.usable)
      ++impl_->level_launch_predicate_shape_contract_mismatches;
    if (observation.poisoned)
      ++impl_->level_launch_predicate_shape_poisoned;
    if (!item.producer_match)
      ++impl_->level_launch_predicate_shape_producer_mismatches;
    if (path_valid) ++impl_->level_launch_predicate_shape_paths[path_index];
    if (early_shape_valid)
      ++impl_->level_launch_predicate_shape_early_shapes[early_index];
    if (observation.post.reach == branch::Reach::Returned && post_shape_valid)
      ++impl_->level_launch_predicate_shape_post_shapes[post_index];
    if (item.sequence == 0) {
      ++impl_->level_launch_predicate_shape_zero_sequences;
    } else {
      if (impl_->level_launch_predicate_shape_first_sequence == 0) {
        impl_->level_launch_predicate_shape_first_sequence = item.sequence;
        impl_->level_launch_predicate_shape_sequence_gaps += item.sequence - 1;
      } else if (item.sequence <=
                 impl_->level_launch_predicate_shape_last_sequence) {
        ++impl_->level_launch_predicate_shape_nonmonotonic_sequences;
      } else if (item.sequence -
                     impl_->level_launch_predicate_shape_last_sequence >
                 1) {
        impl_->level_launch_predicate_shape_sequence_gaps +=
            item.sequence - impl_->level_launch_predicate_shape_last_sequence - 1;
      }
      impl_->level_launch_predicate_shape_last_sequence =
          std::max(impl_->level_launch_predicate_shape_last_sequence,
                   item.sequence);
    }
    std::string line =
        "{\"record\":\"level_launch_predicate_shape\",\"sequence\":" +
        std::to_string(item.sequence) + ",\"path\":";
    AppendQuoted(line, StableName(observation.path));
    line += ",\"early_reach\":";
    AppendQuoted(line, StableName(observation.early.reach));
    line += ",\"early_shape\":";
    AppendQuoted(line, StableName(observation.early.shape));
    line += ",\"post_reach\":";
    AppendQuoted(line, StableName(observation.post.reach));
    line += ",\"post_shape\":";
    if (observation.post.reach == branch::Reach::Returned)
      AppendQuoted(line, StableName(observation.post.shape));
    else
      line += "null";
    line += ",\"poisoned\":";
    AppendBool(line, observation.poisoned);
    line += ",\"producer_match\":";
    AppendBool(line, item.producer_match);
    line += ",\"shape_valid\":";
    AppendBool(line, shape_valid);
    line += ",\"usable\":";
    AppendBool(line, usable);
    line += "}\n";
    if (impl_->level_launch_predicate_shape_record_lines.size() <
        impl_->config.max_level_launch_predicate_shape_records) {
      impl_->level_launch_predicate_shape_record_lines.push_back(
          std::move(line));
      ++impl_->level_launch_predicate_shape_records;
    } else {
      ++impl_->level_launch_predicate_shape_record_cap_losses;
    }
  }
}

void HookTraceRecorder::LevelLaunchPredicateShapeTerminalObserved(
    bool ingress_bound, bool ingress_closed, std::size_t capture_active_depth,
    level_launch_v55_branch::CaptureCounters capture,
    level_launch_v55_branch::IngressCounters ingress,
    level_launch_v55_branch::PrebindCounters prebind) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->level_launch_predicate_shape_terminal) return;
  impl_->level_launch_predicate_shape_terminal =
      Impl::LevelLaunchPredicateShapeTerminal{ingress_bound, ingress_closed,
                                               capture_active_depth, capture,
                                               ingress, prebind};
}

void HookTraceRecorder::ManagerSlotTransferBatchObserved(
    std::span<const manager_slot_transfer_v56::Evidence> evidence,
    manager_slot_transfer_v56::IngressCounters,
    manager_slot_transfer_v56::PrebindCounters) noexcept {
  namespace transfer = manager_slot_transfer_v56;
  std::lock_guard lock(impl_->mutex);
  if (impl_->manager_slot_transfer_terminal) return;
  for (const auto& item : evidence) {
    ++impl_->manager_slot_transfer_observations;
    const auto& observation = item.observation;
    const auto caller = static_cast<std::size_t>(observation.caller);
    const auto manager = static_cast<std::size_t>(observation.manager);
    const auto pre = static_cast<std::size_t>(observation.pre_state);
    const auto post = static_cast<std::size_t>(observation.post_state);
    const auto relation = static_cast<std::size_t>(observation.post_current_to_proposed);
    const bool vocabulary_valid = caller < 4 && manager < 4 && pre < 3 &&
                                  post < 3 && relation < 3;
    const bool computed_usable =
        vocabulary_valid && item.producer_match && !observation.poisoned &&
        observation.manager == transfer::ManagerClass::Usable &&
        observation.post_state == transfer::ReadState::Stable &&
        observation.post_current_to_proposed == transfer::Relation::Equal;
    if (!vocabulary_valid || item.usable != computed_usable)
      ++impl_->manager_slot_transfer_contract_mismatches;
    computed_usable ? ++impl_->manager_slot_transfer_usable
                    : ++impl_->manager_slot_transfer_unusable;
    if (caller < 4) ++impl_->manager_slot_transfer_callers[caller];
    if (manager < 4) ++impl_->manager_slot_transfer_managers[manager];
    if (pre < 3) ++impl_->manager_slot_transfer_pre_reads[pre];
    if (post < 3) ++impl_->manager_slot_transfer_post_reads[post];
    if (relation < 3) ++impl_->manager_slot_transfer_relations[relation];
    if (observation.poisoned) ++impl_->manager_slot_transfer_poisoned;
    if (!item.producer_match)
      ++impl_->manager_slot_transfer_producer_mismatches;
    if (item.sequence == 0) {
      ++impl_->manager_slot_transfer_zero_sequences;
    } else {
      if (impl_->manager_slot_transfer_first_sequence == 0) {
        impl_->manager_slot_transfer_first_sequence = item.sequence;
        impl_->manager_slot_transfer_sequence_gaps += item.sequence - 1;
      } else if (item.sequence <= impl_->manager_slot_transfer_last_sequence) {
        ++impl_->manager_slot_transfer_nonmonotonic_sequences;
      } else if (item.sequence - impl_->manager_slot_transfer_last_sequence > 1) {
        impl_->manager_slot_transfer_sequence_gaps +=
            item.sequence - impl_->manager_slot_transfer_last_sequence - 1;
      }
      impl_->manager_slot_transfer_last_sequence =
          std::max(impl_->manager_slot_transfer_last_sequence, item.sequence);
    }
    std::string line =
        "{\"record\":\"manager_slot_transfer\",\"sequence\":" +
        std::to_string(item.sequence) + ",\"caller\":";
    if (caller < 4) AppendQuoted(line, StableName(observation.caller)); else line += "null";
    line += ",\"manager\":";
    if (manager < 4) AppendQuoted(line, StableName(observation.manager)); else line += "null";
    line += ",\"pre_read\":";
    if (pre < 3) AppendQuoted(line, StableName(observation.pre_state)); else line += "null";
    line += ",\"post_read\":";
    if (post < 3) AppendQuoted(line, StableName(observation.post_state)); else line += "null";
    line += ",\"post_current_to_proposed\":";
    if (relation < 3) AppendQuoted(line, StableName(observation.post_current_to_proposed)); else line += "null";
    line += ",\"poisoned\":"; AppendBool(line, observation.poisoned);
    line += ",\"producer_match\":"; AppendBool(line, item.producer_match);
    line += ",\"usable\":"; AppendBool(line, computed_usable);
    line += "}\n";
    if (impl_->manager_slot_transfer_record_lines.size() <
        impl_->config.max_manager_slot_transfer_records) {
      impl_->manager_slot_transfer_record_lines.push_back(std::move(line));
      ++impl_->manager_slot_transfer_records;
    } else {
      ++impl_->manager_slot_transfer_record_cap_losses;
    }
  }
}

void HookTraceRecorder::ManagerSlotTransferTerminalObserved(
    bool ingress_bound, manager_slot_transfer_v56::CaptureCounters capture,
    manager_slot_transfer_v56::IngressCounters ingress,
    manager_slot_transfer_v56::PrebindCounters prebind) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->manager_slot_transfer_terminal) return;
  impl_->manager_slot_transfer_terminal =
      Impl::ManagerSlotTransferTerminal{ingress_bound, capture, ingress, prebind};
}

void HookTraceRecorder::RestartLevelV57BatchObserved(
    std::span<const restart_level_v57::Evidence> evidence,
    restart_level_v57::IngressCounters,
    restart_level_v57::PrebindCounters) noexcept {
  namespace restart = restart_level_v57;
  std::lock_guard lock(impl_->mutex);
  if (impl_->restart_level_v57_terminal) return;
  for (const auto& item : evidence) {
    ++impl_->restart_level_v57_observations;
    const auto path = static_cast<std::size_t>(item.observation.consumer);
    const bool vocabulary_valid = path < impl_->restart_level_v57_paths.size();
    const bool computed_usable =
        vocabulary_valid && item.producer_match && !item.observation.poisoned;
    if (!vocabulary_valid || item.usable != computed_usable)
      ++impl_->restart_level_v57_contract_mismatches;
    computed_usable ? ++impl_->restart_level_v57_usable
                    : ++impl_->restart_level_v57_unusable;
    if (vocabulary_valid) ++impl_->restart_level_v57_paths[path];
    if (item.observation.poisoned) ++impl_->restart_level_v57_poisoned;
    if (!item.producer_match) ++impl_->restart_level_v57_producer_mismatches;
    if (item.sequence == 0) {
      ++impl_->restart_level_v57_zero_sequences;
    } else {
      if (impl_->restart_level_v57_first_sequence == 0) {
        impl_->restart_level_v57_first_sequence = item.sequence;
        impl_->restart_level_v57_sequence_gaps += item.sequence - 1;
      } else if (item.sequence <= impl_->restart_level_v57_last_sequence) {
        ++impl_->restart_level_v57_nonmonotonic_sequences;
      } else if (item.sequence - impl_->restart_level_v57_last_sequence > 1) {
        impl_->restart_level_v57_sequence_gaps +=
            item.sequence - impl_->restart_level_v57_last_sequence - 1;
      }
      impl_->restart_level_v57_last_sequence =
          std::max(impl_->restart_level_v57_last_sequence, item.sequence);
    }
    std::string line =
        "{\"record\":\"restart_level_v57\",\"sequence\":" +
        std::to_string(item.sequence) + ",\"consumer\":";
    if (vocabulary_valid)
      AppendQuoted(line, StableName(item.observation.consumer));
    else
      line += "null";
    line += ",\"poisoned\":"; AppendBool(line, item.observation.poisoned);
    line += ",\"producer_match\":"; AppendBool(line, item.producer_match);
    line += ",\"usable\":"; AppendBool(line, computed_usable);
    line += "}\n";
    if (impl_->restart_level_v57_record_lines.size() <
        impl_->config.max_restart_level_v57_records) {
      impl_->restart_level_v57_record_lines.push_back(std::move(line));
      ++impl_->restart_level_v57_records;
    } else {
      ++impl_->restart_level_v57_record_cap_losses;
    }
  }
}

void HookTraceRecorder::RestartLevelV57TerminalObserved(
    bool ingress_bound, std::size_t active_depth,
    restart_level_v57::CaptureCounters capture,
    restart_level_v57::IngressCounters ingress,
    restart_level_v57::PrebindCounters prebind) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->restart_level_v57_terminal) return;
  impl_->restart_level_v57_terminal = Impl::RestartLevelV57Terminal{
      ingress_bound, active_depth, capture, ingress, prebind};
}

void HookTraceRecorder::DispatchWindowV73BatchObserved(
    std::span<const dispatch_window_v73::Evidence> evidence,
    dispatch_window_v73::IngressCounters,
    dispatch_window_v73::PrebindCounters) noexcept {
  namespace v73=dispatch_window_v73; std::lock_guard lock(impl_->mutex);
  if(impl_->dispatch_window_v73_terminal)return;
  for(const auto&i:evidence){++impl_->dispatch_window_v73_observations;
    const bool vocab=static_cast<unsigned>(i.observation.target)<=2&&static_cast<unsigned>(i.observation.later)<=2&&static_cast<unsigned>(i.observation.relative_order)<=2&&static_cast<unsigned>(i.observation.window)<=1&&static_cast<unsigned>(i.observation.poison)<=6;
    const bool usable=vocab&&i.producer_match&&i.observation.poison==v73::PoisonReason::None&&i.observation.window==v73::WindowState::Normal&&i.observation.target==v73::DispatchState::Returned&&i.observation.later==v73::DispatchState::Returned&&i.observation.relative_order==v73::RelativeOrder::TargetBeforeLater;
    if(!vocab||usable!=i.usable)++impl_->dispatch_window_v73_contract_mismatches;
    usable?++impl_->dispatch_window_v73_usable:++impl_->dispatch_window_v73_unusable;
    if(i.sequence==0)++impl_->dispatch_window_v73_zero_sequences;
    else if(impl_->dispatch_window_v73_last_sequence==0){impl_->dispatch_window_v73_sequence_gaps+=i.sequence-1;impl_->dispatch_window_v73_last_sequence=i.sequence;}
    else if(i.sequence<=impl_->dispatch_window_v73_last_sequence)++impl_->dispatch_window_v73_nonmonotonic_sequences;
    else {impl_->dispatch_window_v73_sequence_gaps+=i.sequence-impl_->dispatch_window_v73_last_sequence-1;impl_->dispatch_window_v73_last_sequence=i.sequence;}
    std::string line="{\"record\":\"dispatch_window_v73\",\"sequence\":"+std::to_string(i.sequence)+",\"target\":";AppendQuoted(line,StableName(i.observation.target));line+=",\"later\":";AppendQuoted(line,StableName(i.observation.later));line+=",\"relative_order\":";AppendQuoted(line,StableName(i.observation.relative_order));line+=",\"window\":";AppendQuoted(line,StableName(i.observation.window));line+=",\"poison\":";AppendQuoted(line,StableName(i.observation.poison));line+=",\"producer_match\":";AppendBool(line,i.producer_match);line+=",\"usable\":";AppendBool(line,usable);line+="}\n";
    if(impl_->dispatch_window_v73_record_lines.size()<impl_->config.max_dispatch_window_v73_records){impl_->dispatch_window_v73_record_lines.push_back(std::move(line));++impl_->dispatch_window_v73_records;}else ++impl_->dispatch_window_v73_record_cap_losses;
  }
}
void HookTraceRecorder::DispatchWindowV73TerminalObserved(bool ingress_bound,std::size_t active_depth,dispatch_window_v73::CaptureCounters capture,dispatch_window_v73::IngressCounters ingress,dispatch_window_v73::PrebindCounters prebind) noexcept {std::lock_guard lock(impl_->mutex);if(impl_->dispatch_window_v73_terminal)return;impl_->dispatch_window_v73_terminal=Impl::DispatchWindowV73Terminal{ingress_bound,active_depth,capture,ingress,prebind};}

void HookTraceRecorder::NotifyBailDoneV58BatchObserved(
    std::span<const notify_bail_done_v58::Evidence> evidence,
    notify_bail_done_v58::IngressCounters,
    notify_bail_done_v58::PrebindCounters) noexcept {
  namespace bail = notify_bail_done_v58;
  std::lock_guard lock(impl_->mutex);
  if (impl_->notify_bail_done_v58_terminal) return;
  for (const auto& item : evidence) {
    ++impl_->notify_bail_done_v58_observations;
    const auto caller = static_cast<std::size_t>(item.observation.caller);
    const auto input = static_cast<std::size_t>(item.observation.input_r3);
    const auto script = static_cast<std::size_t>(item.observation.script);
    const auto returned = static_cast<std::size_t>(item.observation.normal_return);
    const bool vocabulary_valid = caller < 2 && input < 2 && script < 2 && returned < 2;
    const bool computed_usable = vocabulary_valid && item.producer_match &&
                                 item.observation.normal_return == bail::ReturnClass::ExactOne;
    if (!vocabulary_valid || item.usable != computed_usable)
      ++impl_->notify_bail_done_v58_contract_mismatches;
    computed_usable ? ++impl_->notify_bail_done_v58_usable
                    : ++impl_->notify_bail_done_v58_unusable;
    if (vocabulary_valid) {
      ++impl_->notify_bail_done_v58_callers[caller];
      ++impl_->notify_bail_done_v58_inputs[input];
      ++impl_->notify_bail_done_v58_scripts[script];
      ++impl_->notify_bail_done_v58_returns[returned];
    }
    if (!item.producer_match) ++impl_->notify_bail_done_v58_producer_mismatches;
    if (item.sequence == 0) {
      ++impl_->notify_bail_done_v58_zero_sequences;
    } else {
      if (impl_->notify_bail_done_v58_first_sequence == 0) {
        impl_->notify_bail_done_v58_first_sequence = item.sequence;
        impl_->notify_bail_done_v58_sequence_gaps += item.sequence - 1;
      } else if (item.sequence <= impl_->notify_bail_done_v58_last_sequence) {
        ++impl_->notify_bail_done_v58_nonmonotonic_sequences;
      } else if (item.sequence - impl_->notify_bail_done_v58_last_sequence > 1) {
        impl_->notify_bail_done_v58_sequence_gaps +=
            item.sequence - impl_->notify_bail_done_v58_last_sequence - 1;
      }
      impl_->notify_bail_done_v58_last_sequence =
          std::max(impl_->notify_bail_done_v58_last_sequence, item.sequence);
    }
    std::string line = "{\"record\":\"notify_bail_done_v58\",\"sequence\":" +
                       std::to_string(item.sequence) + ",\"caller\":";
    if (vocabulary_valid) AppendQuoted(line, StableName(item.observation.caller)); else line += "null";
    line += ",\"input_r3\":";
    if (vocabulary_valid) AppendQuoted(line, StableName(item.observation.input_r3)); else line += "null";
    line += ",\"script\":";
    if (vocabulary_valid) AppendQuoted(line, StableName(item.observation.script)); else line += "null";
    line += ",\"normal_return\":";
    if (vocabulary_valid) AppendQuoted(line, StableName(item.observation.normal_return)); else line += "null";
    line += ",\"producer_match\":"; AppendBool(line, item.producer_match);
    line += ",\"usable\":"; AppendBool(line, computed_usable); line += "}\n";
    if (impl_->notify_bail_done_v58_record_lines.size() <
        impl_->config.max_notify_bail_done_v58_records) {
      impl_->notify_bail_done_v58_record_lines.push_back(std::move(line));
      ++impl_->notify_bail_done_v58_records;
    } else {
      ++impl_->notify_bail_done_v58_record_cap_losses;
    }
  }
}

void HookTraceRecorder::NotifyBailDoneV58TerminalObserved(
    bool ingress_bound, notify_bail_done_v58::CaptureCounters capture,
    notify_bail_done_v58::IngressCounters ingress,
    notify_bail_done_v58::PrebindCounters prebind) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->notify_bail_done_v58_terminal) return;
  impl_->notify_bail_done_v58_terminal =
      Impl::NotifyBailDoneV58Terminal{ingress_bound, capture, ingress, prebind};
}

void HookTraceRecorder::ViewportRegistryMembershipV59ObservationObserved(
    viewport_registry_membership_v59::Observation item) noexcept {
  namespace v59 = viewport_registry_membership_v59;
  std::lock_guard lock(impl_->mutex);
  if (impl_->viewport_registry_v59_terminal) return;
  ++impl_->viewport_registry_v59_observations;
  const auto caller = static_cast<std::size_t>(item.caller);
  const auto request = static_cast<std::size_t>(item.request);
  const auto pre_fault = static_cast<std::size_t>(item.pre_fault);
  const auto post_fault = static_cast<std::size_t>(item.post_fault);
  const bool vocabulary_valid = caller < 2 && request < 2 && pre_fault < 9 && post_fault < 9;
  const bool computed_usable = vocabulary_valid && item.caller == v59::CallerClass::Canonical &&
      item.request == v59::RequestClass::Insert && item.original_returned &&
      item.pre_fault == v59::ScanFault::None && item.post_fault == v59::ScanFault::None &&
      item.pre_valid && item.post_valid && item.descriptor_read_valid &&
      item.descriptor_owner_matches && item.count_plus_one &&
      item.exactly_one_new_pair && item.survivors_unchanged_ordered && item.no_reuse;
  if (!vocabulary_valid || item.usable != computed_usable)
    ++impl_->viewport_registry_v59_observation_contract_mismatches;
  computed_usable ? ++impl_->viewport_registry_v59_usable
                  : ++impl_->viewport_registry_v59_unusable;
  if (caller < 2) ++impl_->viewport_registry_v59_callers[caller];
  if (request < 2) ++impl_->viewport_registry_v59_requests[request];
  std::string line = "{\"record\":\"viewport_registry_membership_v59_observation\",\"caller\":";
  if (caller < 2) AppendQuoted(line, StableName(item.caller)); else line += "null";
  line += ",\"request\":";
  if (request < 2) AppendQuoted(line, StableName(item.request)); else line += "null";
  line += ",\"pre_fault\":";
  if (pre_fault < 9) AppendQuoted(line, StableName(item.pre_fault)); else line += "null";
  line += ",\"post_fault\":";
  if (post_fault < 9) AppendQuoted(line, StableName(item.post_fault)); else line += "null";
  line += ",\"original_returned\":"; AppendBool(line, item.original_returned);
  line += ",\"pre_count\":" + std::to_string(item.pre_count) +
          ",\"post_count\":" + std::to_string(item.post_count) + ",\"usable\":";
  AppendBool(line, computed_usable); line += "}\n";
  if (impl_->viewport_registry_v59_observation_lines.size() <
      impl_->config.max_viewport_registry_v59_observation_records)
    impl_->viewport_registry_v59_observation_lines.push_back(std::move(line));
  else
    ++impl_->viewport_registry_v59_observation_cap_losses;
}

void HookTraceRecorder::ViewportRegistryMembershipV59EventsObserved(
    std::span<const viewport_registry_membership_v59::PublicEvent> events,
    viewport_registry_membership_v59::Counters,
    viewport_registry_membership_v59::PrebindCounters) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->viewport_registry_v59_terminal) return;
  for (const auto& event : events) {
    ++impl_->viewport_registry_v59_events;
    const auto kind = static_cast<std::size_t>(event.kind);
    const bool valid = kind < 3 && event.event_sequence != 0 &&
                       event.generation != 0 && event.correlated;
    if (!valid) ++impl_->viewport_registry_v59_event_contract_mismatches;
    if (kind < 3) ++impl_->viewport_registry_v59_event_kinds[kind];
    if (kind < 3 && event.generation != 0) {
      using K = viewport_registry_membership_v59::EventKind;
      if (event.kind == K::Began) {
        if (!impl_->viewport_registry_v59_active_generations
                 .emplace(event.generation, event.kind).second)
          ++impl_->viewport_registry_v59_lifecycle_faults;
      } else {
        const auto found = impl_->viewport_registry_v59_active_generations.find(
            event.generation);
        if (found == impl_->viewport_registry_v59_active_generations.end())
          ++impl_->viewport_registry_v59_lifecycle_faults;
        else
          impl_->viewport_registry_v59_active_generations.erase(found);
      }
    }
    if (event.event_sequence == 0 ||
        (impl_->viewport_registry_v59_last_event_sequence != 0 &&
         event.event_sequence != impl_->viewport_registry_v59_last_event_sequence + 1))
      ++impl_->viewport_registry_v59_sequence_faults;
    if (impl_->viewport_registry_v59_first_event_sequence == 0 && event.event_sequence != 0)
      impl_->viewport_registry_v59_first_event_sequence = event.event_sequence;
    impl_->viewport_registry_v59_last_event_sequence =
        std::max(impl_->viewport_registry_v59_last_event_sequence, event.event_sequence);
    std::string line = "{\"record\":\"viewport_registry_membership_v59_event\",\"event_sequence\":" +
        std::to_string(event.event_sequence) + ",\"generation\":" +
        std::to_string(event.generation) + ",\"kind\":";
    if (kind < 3) AppendQuoted(line, StableName(event.kind)); else line += "null";
    line += ",\"correlated\":"; AppendBool(line, event.correlated); line += "}\n";
    if (impl_->viewport_registry_v59_event_lines.size() <
        impl_->config.max_viewport_registry_v59_event_records)
      impl_->viewport_registry_v59_event_lines.push_back(std::move(line));
    else
      ++impl_->viewport_registry_v59_event_cap_losses;
  }
}

void HookTraceRecorder::ViewportRegistryMembershipV59TerminalObserved(
    bool ingress_bound, ViewportRegistryMembershipV59BridgeCounters bridge,
    viewport_registry_membership_v59::Counters ingress,
    viewport_registry_membership_v59::PrebindCounters prebind,
    viewport_registry_membership_v59::RelationCensusCounters relation_census,
    viewport_registry_membership_v59::GenerationTupleCensusCounters
        generation_tuple_census) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->viewport_registry_v59_terminal) return;
  impl_->viewport_registry_v59_terminal = Impl::ViewportRegistryV59Terminal{
      ingress_bound, bridge, ingress, relation_census, generation_tuple_census,
      prebind};
}

void HookTraceRecorder::AllocatorReuseV63TerminalObserved(
    bool bound, AllocatorReuseV63BridgeCounters bridge,
    allocator_reuse_sidecar_v63::Counters sidecar) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->allocator_reuse_v63_terminal) return;
  impl_->allocator_reuse_v63_terminal =
      Impl::AllocatorReuseV63Terminal{bound, bridge, sidecar};
}

void HookTraceRecorder::CameraAssignmentObserved(
    BoundaryTicket boundary, const camera_assignment::Evidence& evidence) {
  const auto reason = CameraReason(evidence);
  const auto reason_index =
      EnumIndex(kCameraAssignmentReasons, reason, "unknown camera reason");
  const auto caller_index =
      EnumIndex(kCameraAssignmentCallers, evidence.observation.caller,
                "unknown camera caller");
  const auto kind_index =
      EnumIndex(kCameraAssignmentKinds, evidence.observation.kind,
                "unknown camera candidate kind");
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  ++impl_->camera_assignment_observations;
  ++impl_->camera_assignment_by_reason[reason_index];
  ++impl_->camera_assignment_by_caller[caller_index];
  ++impl_->camera_assignment_by_kind[kind_index];
  if (!evidence.usable) ++impl_->camera_assignment_invalid_observations;
  if (ExpectedCameraAssignmentUsable(evidence) != evidence.usable)
    ++impl_->camera_assignment_contract_mismatches;
  if (evidence.sequence == 0) {
    ++impl_->camera_assignment_zero_sequences;
  } else {
    if (impl_->camera_assignment_first_sequence == 0) {
      impl_->camera_assignment_first_sequence = evidence.sequence;
      impl_->camera_assignment_sequence_gaps += evidence.sequence - 1;
    } else if (evidence.sequence <= impl_->camera_assignment_last_sequence) {
      ++impl_->camera_assignment_nonmonotonic_sequences;
    } else if (evidence.sequence - impl_->camera_assignment_last_sequence > 1) {
      impl_->camera_assignment_sequence_gaps +=
          evidence.sequence - impl_->camera_assignment_last_sequence - 1;
    }
    impl_->camera_assignment_last_sequence =
        std::max(impl_->camera_assignment_last_sequence, evidence.sequence);
  }

  const auto& value = evidence.observation;
  std::string key;
  key += StableName(reason);
  key += '|'; key += StableName(value.caller);
  key += '|'; key += StableName(value.kind);
  key += value.owner_present ? "|1" : "|0";
  key += value.requested_present ? "|1" : "|0";
  key += value.pre_read_valid ? "|1" : "|0";
  key += value.post_read_valid ? "|1" : "|0";
  key += value.retail_postcondition_match ? "|1" : "|0";
  key += evidence.producer_owner_match ? "|1" : "|0";
  key += evidence.usable ? "|1" : "|0";
  if (impl_->last_camera_assignment_key == key) return;
  impl_->last_camera_assignment_key = std::move(key);

  std::string line =
      "{\"record\":\"camera_assignment_edge\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"sequence\":" +
      std::to_string(evidence.sequence) + ",\"reason\":";
  AppendQuoted(line, StableName(reason));
  line += ",\"caller_class\":"; AppendQuoted(line, StableName(value.caller));
  line += ",\"candidate_kind\":"; AppendQuoted(line, StableName(value.kind));
  line += ",\"owner_present\":"; AppendBool(line, value.owner_present);
  line += ",\"requested_present\":"; AppendBool(line, value.requested_present);
  line += ",\"pre_read_valid\":"; AppendBool(line, value.pre_read_valid);
  line += ",\"post_read_valid\":"; AppendBool(line, value.post_read_valid);
  line += ",\"retail_postcondition_match\":";
  AppendBool(line, value.retail_postcondition_match);
  line += ",\"producer_owner_match\":";
  AppendBool(line, evidence.producer_owner_match);
  line += ",\"structurally_usable\":"; AppendBool(line, evidence.usable);
  line += "}\n";
  impl_->AddRecord(std::move(line));
  ++impl_->camera_assignment_observation_records;
}

void HookTraceRecorder::CameraAssignmentIngressCountersObserved(
    BoundaryTicket boundary, camera_assignment::Counters counters,
    std::uint64_t unbound_owner_rejections,
    std::uint64_t correlation_losses) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  impl_->camera_assignment_ingress_counters = counters;
  impl_->camera_assignment_unbound_owner_rejections = unbound_owner_rejections;
  impl_->camera_assignment_correlation_losses = correlation_losses;
}

void HookTraceRecorder::CameraAssignmentIngressWrongOwnerObserved(
    BoundaryTicket boundary, camera_assignment::Counters counters,
    std::uint64_t unbound_owner_rejections,
    std::uint64_t correlation_losses) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  impl_->camera_assignment_ingress_counters = counters;
  impl_->camera_assignment_unbound_owner_rejections = unbound_owner_rejections;
  impl_->camera_assignment_correlation_losses = correlation_losses;
  impl_->AddRecord(
      "{\"record\":\"camera_assignment_ingress_unavailable\",\"boundary\":" +
      std::to_string(boundary.ordinal) +
      ",\"reason\":\"wrong_guest_boundary_owner\"}\n");
}

void HookTraceRecorder::CameraAssignmentIngressLifecycleSnapshot(
    camera_assignment::Counters counters,
    std::uint64_t unbound_owner_rejections,
    std::uint64_t correlation_losses) noexcept {
  std::lock_guard lock(impl_->mutex);
  impl_->camera_assignment_ingress_counters = counters;
  impl_->camera_assignment_unbound_owner_rejections = unbound_owner_rejections;
  impl_->camera_assignment_correlation_losses = correlation_losses;
}

void HookTraceRecorder::CameraLifecycleObservedLocked(
    std::uint64_t boundary, std::uint64_t terminal_batch,
    const camera_continuity::Evidence& evidence) {
  const auto kind_index =
      EnumIndex(kCameraLifecycleKinds, evidence.observation.kind,
                "unknown camera lifecycle kind");
  const auto caller_index =
      EnumIndex(kCameraLifecycleCallers, evidence.observation.caller,
                "unknown camera lifecycle caller");
  const auto clear_index =
      EnumIndex(kCameraClearRoles, evidence.observation.clear_role,
                "unknown camera clear role");
  const auto status_index =
      EnumIndex(kCameraCompositionStatuses, evidence.observation.status,
                "unknown camera composition status");
  const auto reason_index =
      EnumIndex(kCameraContinuityReasons, evidence.reason,
                "unknown camera continuity reason");
  const auto disposition_index =
      EnumIndex(kCameraAssignmentDispositions,
                evidence.assignment_disposition,
                "unknown camera assignment disposition");
  if (impl_->camera_collector_expected_removals != 0) {
    ++impl_->camera_collector_batch_order_faults;
    impl_->camera_collector_expected_removals = 0;
  }
  ++impl_->camera_lifecycle_observations;
  ++impl_->camera_lifecycle_by_kind[kind_index];
  ++impl_->camera_lifecycle_by_caller[caller_index];
  ++impl_->camera_lifecycle_by_clear_role[clear_index];
  ++impl_->camera_lifecycle_by_status[status_index];
  ++impl_->camera_lifecycle_by_reason[reason_index];
  if (evidence.observation.kind == camera_lifecycle::OuterKind::Assignment)
    ++impl_->camera_assignment_dispositions_by_caller[caller_index]
                                                      [disposition_index];
  if (!CameraAssignmentDispositionValid(evidence))
    ++impl_->camera_assignment_disposition_contract_mismatches;
  const auto contract_failures = CameraLifecycleContractFailures(evidence);
  impl_->RecordContractFailures(boundary, terminal_batch, evidence,
                                contract_failures);
  impl_->ObserveCameraSequence(evidence);

  const auto& value = evidence.observation;
  const bool contract_valid = std::none_of(
      contract_failures.begin(), contract_failures.end(),
      [](bool failed) { return failed; });
  const bool ordinary_clear =
      value.kind == camera_lifecycle::OuterKind::StandaloneClear &&
      value.status == camera_lifecycle::CompositionStatus::OrphanClear &&
      evidence.reason == camera_continuity::EvidenceReason::StructuralInvalid;
  const bool ordinary_assignment =
      value.kind == camera_lifecycle::OuterKind::Assignment &&
      value.status == camera_lifecycle::CompositionStatus::Complete &&
      (evidence.reason ==
           camera_continuity::EvidenceReason::ContinuityAvailable ||
       evidence.reason ==
           camera_continuity::EvidenceReason::ContinuityUnavailable);
  if (ordinary_clear || (contract_valid && ordinary_assignment)) {
    if (ordinary_clear && !value.owner_present)
      ++impl_->camera_lifecycle_owner_missing_envelopes;
    const Impl::StandaloneKey key{
         .kind = value.kind,
         .caller = value.caller,
         .clear_role = value.clear_role,
         .status = value.status,
         .reason = evidence.reason,
         .owner_present = value.owner_present,
         .nested_clear_seen = value.nested_clear_seen,
         .pre_read_valid = value.pre_read_valid,
         .post_read_valid = value.post_read_valid,
         .post_zero = value.post_zero,
         .postcondition_match = value.postcondition_match,
         .continuity_valid = evidence.continuity_valid,
         .provisional_generation = evidence.provisional_generation};
    if (terminal_batch != 0)
      impl_->AddTerminalStandalone(terminal_batch, key);
    else
      impl_->AddStandalone(boundary, key);
    return;
  }

  std::string line = "{\"record\":\"camera_lifecycle\"";
  Impl::AppendCameraProvenance(line, boundary, terminal_batch);
  line += ",\"sequence\":" + std::to_string(evidence.sequence) +
          ",\"kind\":";
  AppendQuoted(line, StableName(value.kind));
  line += ",\"caller_role\":"; AppendQuoted(line, StableName(value.caller));
  line += ",\"clear_role\":"; AppendQuoted(line, StableName(value.clear_role));
  line += ",\"composition_status\":";
  AppendQuoted(line, StableName(value.status));
  line += ",\"reason\":"; AppendQuoted(line, StableName(evidence.reason));
  line += ",\"owner_present\":"; AppendBool(line, value.owner_present);
  line += ",\"nested_clear_seen\":"; AppendBool(line, value.nested_clear_seen);
  line += ",\"pre_read_valid\":"; AppendBool(line, value.pre_read_valid);
  line += ",\"post_read_valid\":"; AppendBool(line, value.post_read_valid);
  line += ",\"post_zero\":"; AppendBool(line, value.post_zero);
  line += ",\"postcondition_match\":";
  AppendBool(line, value.postcondition_match);
  line += ",\"provisional_generation\":" +
          std::to_string(evidence.provisional_generation);
  line += ",\"continuity_valid\":";
  AppendBool(line, evidence.continuity_valid);
  line += "}\n";
  if (impl_->camera_lifecycle_critical_records.size() <
      impl_->config.max_camera_lifecycle_critical_records) {
    impl_->camera_lifecycle_critical_records.push_back(std::move(line));
    ++impl_->camera_lifecycle_individual_records;
  } else {
    ++impl_->camera_lifecycle_critical_cap_losses;
  }
}

void HookTraceRecorder::CameraLifecycleObserved(
    BoundaryTicket boundary, const camera_continuity::Evidence& evidence) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  if (impl_->camera_lifecycle_sealed) {
    ++impl_->camera_lifecycle_terminal_late_observations;
    return;
  }
  CameraLifecycleObservedLocked(boundary.ordinal, 0, evidence);
}

void HookTraceRecorder::CameraCollectorObservedLocked(
    std::uint64_t boundary, std::uint64_t terminal_batch,
    const camera_continuity::Evidence& evidence) {
  if (evidence.kind == camera_continuity::EvidenceKind::Lifecycle)
    throw std::invalid_argument("lifecycle evidence passed to collector trace");
  ++impl_->camera_collector_observations;
  impl_->ObserveCameraSequence(evidence);

  if (evidence.kind == camera_continuity::EvidenceKind::CollectorSweep) {
    if (impl_->camera_collector_expected_removals != 0)
      ++impl_->camera_collector_batch_order_faults;
    ++impl_->camera_collector_sweeps;
    const auto& value = evidence.collector_sweep;
    impl_->camera_collector_expected_removals = value.envelope_count;
    const bool clean = evidence.continuity_valid &&
        evidence.reason == camera_continuity::EvidenceReason::ContinuityAvailable &&
        value.complete && value.original_returned && value.caller_known &&
        value.pre_scan_valid && value.post_scan_valid && value.pool_read_valid &&
        value.count_delta_matches && value.no_additions &&
        value.no_unexpected_removals && value.no_reuse &&
        value.survivor_order_preserved &&
        value.all_removal_candidates_complete && value.sweep_loss == 0 &&
        value.removal_loss == 0 && value.read_faults == 0 &&
        value.topology_faults == 0 && value.count_faults == 0 &&
        value.cycle_faults == 0 && value.duplicate_faults == 0 &&
        value.capacity_faults == 0 && value.order_faults == 0 &&
        value.overflow_faults == 0 && value.underflow_faults == 0;
    if (clean) {
      ++impl_->camera_collector_clean_sweeps;
      const auto found = std::find_if(
          impl_->camera_collector_clean_shapes.begin(),
          impl_->camera_collector_clean_shapes.end(), [&](const auto& shape) {
            return shape.terminal_batch == terminal_batch &&
                   shape.caller == value.caller &&
                   shape.pre_count == value.pre_count &&
                   shape.post_count == value.post_count &&
                   shape.observed_pre_nodes == value.observed_pre_nodes &&
                   shape.observed_post_nodes == value.observed_post_nodes &&
                   shape.completed_removals == value.completed_removals &&
                   shape.removal_candidates == value.removal_candidates &&
                   shape.envelope_count == value.envelope_count;
          });
      if (found != impl_->camera_collector_clean_shapes.end()) {
        auto* prior = &*found;
        prior->last_boundary = boundary;
        prior->last_sequence = evidence.sequence;
        ++prior->count;
      } else if (impl_->camera_collector_clean_shapes.size() <
                 impl_->config.max_camera_collector_clean_shapes) {
        impl_->camera_collector_clean_shapes.push_back(
            {.first_boundary = boundary,
             .last_boundary = boundary,
             .first_sequence = evidence.sequence,
             .last_sequence = evidence.sequence,
             .count = 1,
             .terminal_batch = terminal_batch,
             .caller = value.caller,
             .pre_count = value.pre_count,
             .post_count = value.post_count,
             .observed_pre_nodes = value.observed_pre_nodes,
             .observed_post_nodes = value.observed_post_nodes,
             .completed_removals = value.completed_removals,
             .removal_candidates = value.removal_candidates,
             .envelope_count = value.envelope_count});
      } else {
        ++impl_->camera_collector_clean_shape_losses;
      }
      return;
    }
    ++impl_->camera_collector_malformed_sweeps;
    std::string line = "{\"record\":\"camera_collector_sweep\"";
    Impl::AppendCameraProvenance(line, boundary, terminal_batch);
    line += ",\"sequence\":" + std::to_string(evidence.sequence) +
            ",\"reason\":";
    AppendQuoted(line, StableName(evidence.reason));
    line += ",\"caller_role\":"; AppendQuoted(line, StableName(value.caller));
    line += ",\"pre_fault\":"; AppendQuoted(line, StableName(value.pre_fault));
    line += ",\"post_fault\":"; AppendQuoted(line, StableName(value.post_fault));
    line += ",\"complete\":"; AppendBool(line, value.complete);
    line += ",\"original_returned\":"; AppendBool(line, value.original_returned);
    line += ",\"caller_known\":"; AppendBool(line, value.caller_known);
    line += ",\"pre_scan_valid\":"; AppendBool(line, value.pre_scan_valid);
    line += ",\"post_scan_valid\":"; AppendBool(line, value.post_scan_valid);
    line += ",\"pool_read_valid\":"; AppendBool(line, value.pool_read_valid);
    line += ",\"count_delta_matches\":"; AppendBool(line, value.count_delta_matches);
    line += ",\"no_additions\":"; AppendBool(line, value.no_additions);
    line += ",\"no_unexpected_removals\":";
    AppendBool(line, value.no_unexpected_removals);
    line += ",\"no_reuse\":"; AppendBool(line, value.no_reuse);
    line += ",\"survivor_order_preserved\":";
    AppendBool(line, value.survivor_order_preserved);
    line += ",\"all_removal_candidates_complete\":";
    AppendBool(line, value.all_removal_candidates_complete);
    line += ",\"pre_count\":" + std::to_string(value.pre_count);
    line += ",\"post_count\":" + std::to_string(value.post_count);
    line += ",\"observed_pre_nodes\":" +
            std::to_string(value.observed_pre_nodes);
    line += ",\"observed_post_nodes\":" +
            std::to_string(value.observed_post_nodes);
    line += ",\"completed_removals\":" +
            std::to_string(value.completed_removals);
    line += ",\"removal_candidates\":" + std::to_string(value.removal_candidates);
    line += ",\"envelope_count\":" + std::to_string(value.envelope_count);
    line += ",\"removal_loss\":" + std::to_string(value.removal_loss);
    line += ",\"sweep_loss\":" + std::to_string(value.sweep_loss);
    line += ",\"read_faults\":" + std::to_string(value.read_faults);
    line += ",\"topology_faults\":" + std::to_string(value.topology_faults);
    line += ",\"count_faults\":" + std::to_string(value.count_faults);
    line += ",\"cycle_faults\":" + std::to_string(value.cycle_faults);
    line += ",\"duplicate_faults\":" + std::to_string(value.duplicate_faults);
    line += ",\"capacity_faults\":" + std::to_string(value.capacity_faults);
    line += ",\"order_faults\":" + std::to_string(value.order_faults);
    line += ",\"overflow_faults\":" + std::to_string(value.overflow_faults);
    line += ",\"underflow_faults\":" + std::to_string(value.underflow_faults) + "}\n";
    if (impl_->camera_collector_critical_records.size() <
        impl_->config.max_camera_collector_critical_records)
      impl_->camera_collector_critical_records.push_back(std::move(line));
    else
      ++impl_->camera_collector_critical_cap_losses;
    return;
  }

  if (impl_->camera_collector_expected_removals == 0) {
    ++impl_->camera_collector_batch_order_faults;
  } else {
    --impl_->camera_collector_expected_removals;
  }
  ++impl_->camera_collector_physical_removals;
  const auto& value = evidence.physical_removal;
  std::string line = "{\"record\":\"camera_collector_physical_removal\"";
  Impl::AppendCameraProvenance(line, boundary, terminal_batch);
  line += ",\"sequence\":" + std::to_string(evidence.sequence) +
          ",\"reason\":";
  AppendQuoted(line, StableName(evidence.reason));
  line += ",\"status\":"; AppendQuoted(line, StableName(value.status));
  line += ",\"clear_returned\":"; AppendBool(line, value.clear_returned);
  line += ",\"teardown_clear_returned\":";
  AppendBool(line, value.teardown_clear_returned);
  line += ",\"teardown_returned\":"; AppendBool(line, value.teardown_returned);
  line += ",\"allocator_returned\":"; AppendBool(line, value.allocator_returned);
  line += ",\"postcondition_known\":"; AppendBool(line, value.postcondition_known);
  line += ",\"node_absent_post\":"; AppendBool(line, value.node_absent_post);
  line += ",\"continuity_valid\":"; AppendBool(line, evidence.continuity_valid);
  line += ",\"provisional_generation\":" +
          std::to_string(evidence.provisional_generation) + "}\n";
  if (impl_->camera_collector_critical_records.size() <
      impl_->config.max_camera_collector_critical_records)
    impl_->camera_collector_critical_records.push_back(std::move(line));
  else
    ++impl_->camera_collector_critical_cap_losses;
}

void HookTraceRecorder::CameraCollectorObserved(
    BoundaryTicket boundary, const camera_continuity::Evidence& evidence) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  if (impl_->camera_lifecycle_sealed) {
    ++impl_->camera_lifecycle_terminal_late_observations;
    return;
  }
  CameraCollectorObservedLocked(boundary.ordinal, 0, evidence);
}

void HookTraceRecorder::CameraContinuityTerminalBatchObserved(
    std::span<const camera_continuity::Evidence> evidence) {
  // Validate the complete batch before taking the recorder lock so a malformed
  // tail cannot leave a partially admitted terminal batch.
  for (const auto& observation : evidence)
    ValidateCameraContinuityEvidence(observation);
  std::lock_guard lock(impl_->mutex);
  if (impl_->camera_lifecycle_sealed) {
    ++impl_->camera_lifecycle_terminal_batches_rejected;
    impl_->camera_lifecycle_terminal_late_observations =
        Impl::SaturatingAdd(impl_->camera_lifecycle_terminal_late_observations,
                            evidence.size(),
                            impl_->camera_lifecycle_aggregation_arithmetic_faults);
    return;
  }
  if (evidence.empty()) return;
  const auto terminal_batch = ++impl_->camera_lifecycle_terminal_batches;
  impl_->camera_lifecycle_terminal_batch_records = Impl::SaturatingAdd(
      impl_->camera_lifecycle_terminal_batch_records, evidence.size(),
      impl_->camera_lifecycle_aggregation_arithmetic_faults);
  for (const auto& observation : evidence) {
    if (observation.kind == camera_continuity::EvidenceKind::Lifecycle)
      CameraLifecycleObservedLocked(0, terminal_batch, observation);
    else
      CameraCollectorObservedLocked(0, terminal_batch, observation);
  }
  const auto terminal_run = std::find_if(
      impl_->camera_lifecycle_spans.begin(),
      impl_->camera_lifecycle_spans.end(), [terminal_batch](const auto& run) {
        return run.terminal_batch == terminal_batch;
      });
  if (terminal_run != impl_->camera_lifecycle_spans.end())
    std::sort(terminal_run->shapes.begin(), terminal_run->shapes.end(),
              [](const auto& left, const auto& right) {
                return left.key < right.key;
              });
}

void HookTraceRecorder::CameraLifecycleIngressCountersObserved(
    BoundaryTicket boundary, camera_continuity::Counters counters,
    std::size_t pending, std::uint64_t correlation_losses) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  if (impl_->guest_exited) {
    ++impl_->camera_lifecycle_terminal_late_snapshots;
    return;
  }
  impl_->camera_lifecycle_ingress_counters = counters;
  impl_->camera_lifecycle_pending = pending;
  impl_->camera_lifecycle_correlation_losses = correlation_losses;
}

void HookTraceRecorder::CameraLifecycleIngressLifecycleSnapshot(
    camera_continuity::Counters counters, std::size_t pending,
    std::uint64_t correlation_losses) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->guest_exited) {
    ++impl_->camera_lifecycle_terminal_late_snapshots;
    return;
  }
  impl_->camera_lifecycle_ingress_counters = counters;
  impl_->camera_lifecycle_pending = pending;
  impl_->camera_lifecycle_correlation_losses = correlation_losses;
}

void HookTraceRecorder::CameraLifecycleIngressTerminalSnapshot(
    camera_continuity::Counters counters, std::size_t pending,
    std::uint64_t correlation_losses) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (!counters.config_bootstrap.ingress_closed ||
      impl_->camera_lifecycle_terminal_ingress_counters)
    return;
  impl_->camera_lifecycle_terminal_ingress_counters = counters;
  impl_->camera_lifecycle_terminal_pending = pending;
  impl_->camera_lifecycle_terminal_correlation_losses = correlation_losses;
}

void HookTraceRecorder::DispatcherWrapperLifecycleSnapshot(
    DispatcherWrapperSnapshot snapshot) noexcept {
  std::lock_guard lock(impl_->mutex);
  impl_->dispatcher_wrapper_snapshot = snapshot;
}

void HookTraceRecorder::MainHandoffObservedLocked(
    std::uint64_t boundary, bool terminal,
    const main_handoff::Evidence& evidence) {
  const auto derived = DeriveMainHandoff(evidence);
  ++impl_->main_handoff_observations;
  if (terminal)
    ++impl_->main_handoff_terminal_drained;
  else {
    ++impl_->main_handoff_boundary_drained;
    ++impl_->main_handoff_boundary_expected_caller;
    ++impl_->main_handoff_boundary_same_owner;
  }
  if (!evidence.usable) {
    ++impl_->main_handoff_invalid_spans;
    if (!terminal) ++impl_->main_handoff_boundary_invalid_spans;
  }
  if (derived.composed_valid) {
    ++impl_->main_handoff_composed;
    if (!terminal) ++impl_->main_handoff_boundary_composed;
  }
  if (!derived.df50_balance_valid || evidence.df50_balanced !=
                                            (derived.df50_balance_valid &&
                                             derived.df50_open == 0))
    ++impl_->main_handoff_df50_balance_faults;
  impl_->main_handoff_df50_open += derived.df50_open;
  if (!derived.producer_equation_valid)
    ++impl_->main_handoff_producer_equation_faults;
  if (!evidence.producer_epoch_stable)
    ++impl_->main_handoff_producer_unstable_snapshots;
  if (derived.producer_caller_sum_wrapped)
    ++impl_->main_handoff_producer_caller_sum_wraps;
  if (!derived.producer_thread_partition_valid)
    ++impl_->main_handoff_producer_thread_partition_faults;
  if (!derived.producer_owner_partition_valid)
    ++impl_->main_handoff_producer_owner_partition_faults;

  if (evidence.sequence == 0) {
    ++impl_->main_handoff_sequence_zero;
  } else if (impl_->main_handoff_sequence_first == 0) {
    impl_->main_handoff_sequence_first = evidence.sequence;
    impl_->main_handoff_sequence_last = evidence.sequence;
  } else {
    if (evidence.sequence <= impl_->main_handoff_sequence_last) {
      ++impl_->main_handoff_sequence_nonmonotonic;
    } else if (evidence.sequence - impl_->main_handoff_sequence_last != 1) {
      ++impl_->main_handoff_sequence_gaps;
    }
    impl_->main_handoff_sequence_last = evidence.sequence;
  }

  if (!terminal && derived.composed_valid) {
    impl_->AddMainHandoffRun(boundary, evidence, derived);
    return;
  }
  if (terminal && derived.composed_valid) {
    impl_->AddTerminalMainHandoffRun(evidence, derived);
    return;
  }

  impl_->main_handoff_critical_observations = Impl::SaturatingAdd(
      impl_->main_handoff_critical_observations, 1,
      impl_->main_handoff_aggregation_arithmetic_faults);
  impl_->FlushMainHandoffRun();
  std::string line =
      "{\"record\":\"main_handoff_span_critical\",\"provenance\":";
  AppendQuoted(line, StableName(terminal
                                    ? MainHandoffProvenance::TerminalIngressDrain
                                    : MainHandoffProvenance::OwnerBoundaryDrain));
  if (!terminal) line += ",\"boundary\":" + std::to_string(boundary);
  line += ",\"sequence\":" + std::to_string(evidence.sequence) +
          ",\"caller\":\"expected_main_loop\",\"owner_relation\":";
  AppendQuoted(line, terminal ? "terminal_censored" : "same_boundary_owner");
  line += ",\"original_returned\":true,\"ack_entries\":" +
          std::to_string(evidence.ack_entries) +
          ",\"ack_returns\":" + std::to_string(evidence.ack_returns) +
          ",\"ack_open\":" + std::to_string(derived.ack_open) +
          ",\"ack_expected\":" + std::to_string(evidence.ack_expected) +
          ",\"ack_unknown\":" + std::to_string(evidence.ack_unknown) +
          ",\"ack_balance_valid\":";
  AppendBool(line, derived.ack_balance_valid);
  line += ",\"ack_caller_partition_valid\":";
  AppendBool(line, derived.ack_caller_partition_valid);
  line += ",\"ack_reported_balanced\":"; AppendBool(line, evidence.ack_balanced);
  line += ",\"ack_caller_stable\":"; AppendBool(line, evidence.ack_caller_stable);
  line += ",\"ack_thread_match\":"; AppendBool(line, evidence.ack_thread_match);
  line += ",\"ack_before_coordinator\":"; AppendBool(line, evidence.ack_before_coordinator);
  line += ",\"ack_reentered\":"; AppendBool(line, evidence.ack_reentered);
  line += ",\"ack_attached\":"; AppendBool(line, evidence.ack_attached);
  line += ",\"df50_entries\":" +
          std::to_string(evidence.df50_entries) +
          ",\"df50_returns\":" + std::to_string(evidence.df50_returns) +
          ",\"df50_open\":" + std::to_string(derived.df50_open) +
          ",\"df50_balance_valid\":";
  AppendBool(line, derived.df50_balance_valid);
  line += ",\"df50_reported_balanced\":";
  AppendBool(line, evidence.df50_balanced);
  line += ",\"coordinator_thread_stable\":";
  AppendBool(line, evidence.coordinator_thread_stable);
  line += ",\"coordinator_exclusive\":";
  AppendBool(line, evidence.coordinator_exclusive);
  line += ",\"df50_thread_match\":";
  AppendBool(line, evidence.df50_thread_match);
  line += ",\"df50_owner_stable\":";
  AppendBool(line, evidence.df50_owner_stable);
  line += ",\"nested_scope\":";
  AppendBool(line, evidence.nested_scope);
  line += ",\"producer_publication_delta\":" +
          std::to_string(evidence.producer_publications) +
          ",\"producer_caller_deltas\":{\"path_a\":" +
          std::to_string(evidence.producer_path_a) +
          ",\"path_b\":" +
          std::to_string(evidence.producer_path_b) +
          ",\"unknown\":" + std::to_string(evidence.producer_unknown) +
          "},\"producer_caller_sum_mod32\":" +
          std::to_string(derived.producer_caller_sum) +
          ",\"producer_caller_sum_wrapped\":";
  AppendBool(line, derived.producer_caller_sum_wrapped);
  line += ",\"producer_equation_valid\":";
  AppendBool(line, derived.producer_equation_valid);
  line += ",\"producer_epoch_stable\":";
  AppendBool(line, evidence.producer_epoch_stable);
  line += ",\"producer_thread_partition\":{\"same\":" +
          std::to_string(evidence.producer_same_thread) +
          ",\"other\":" + std::to_string(evidence.producer_other_thread) +
          "},\"producer_thread_partition_valid\":";
  AppendBool(line, derived.producer_thread_partition_valid);
  line += ",\"producer_owner_partition\":{\"same\":" +
          std::to_string(evidence.producer_same_owner) +
          ",\"other\":" + std::to_string(evidence.producer_other_owner) +
          "},\"producer_owner_partition_valid\":";
  AppendBool(line, derived.producer_owner_partition_valid);
  line += ",\"composed_valid\":";
  AppendBool(line, derived.composed_valid);
  line += ",\"before_next_boundary\":";
  AppendBool(line, !terminal);
  line += ",\"terminal_censored\":";
  AppendBool(line, terminal);
  line += "}\n";
  if (impl_->main_handoff_critical_records.size() <
      impl_->config.max_main_handoff_critical_records) {
    impl_->main_handoff_record_order.push_back(
        {.run = false,
         .index = impl_->main_handoff_critical_records.size()});
    impl_->main_handoff_critical_records.push_back(std::move(line));
  } else {
    impl_->main_handoff_critical_cap_losses = Impl::SaturatingAdd(
        impl_->main_handoff_critical_cap_losses, 1,
        impl_->main_handoff_aggregation_arithmetic_faults);
  }
}

void HookTraceRecorder::MainHandoffObserved(
    BoundaryTicket boundary, const main_handoff::Evidence& evidence) {
  std::lock_guard lock(impl_->mutex);
  if (impl_->main_handoff_sealed || !impl_->IsPostOriginal(boundary)) return;
  impl_->main_handoff_boundary_sequence =
      std::pair{boundary.ordinal, evidence.sequence};
  MainHandoffObservedLocked(boundary.ordinal, false, evidence);
}

void HookTraceRecorder::MainHandoffIngressCountersObserved(
    BoundaryTicket boundary, main_handoff::Counters counters) {
  std::lock_guard lock(impl_->mutex);
  if (impl_->main_handoff_sealed || !impl_->IsPostOriginal(boundary)) return;
  impl_->main_handoff_ingress_counters = counters;
}

void HookTraceRecorder::MainHandoffTerminalBatchObserved(
    std::span<const main_handoff::Evidence> evidence) {
  std::lock_guard lock(impl_->mutex);
  if (impl_->main_handoff_sealed) return;
  if (evidence.empty()) return;
  ++impl_->main_handoff_terminal_batches;
  for (const auto& observation : evidence)
    MainHandoffObservedLocked(0, true, observation);
}

void HookTraceRecorder::MainHandoffIngressLifecycleSnapshot(
    main_handoff::Counters counters) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->main_handoff_sealed) return;
  impl_->main_handoff_ingress_counters = counters;
}

void HookTraceRecorder::MainHandoffIngressTerminalSnapshot(
    main_handoff::Counters counters,
    main_handoff::CaptureCounters capture_delta) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->main_handoff_sealed || !counters.closed) return;
  impl_->FlushMainHandoffRun();
  impl_->main_handoff_ingress_counters = counters;
  impl_->main_handoff_terminal_counters = counters;
  impl_->main_handoff_terminal_capture_delta = capture_delta;
  impl_->main_handoff_sealed = true;
}

void HookTraceRecorder::MainTailTaskVisitObservedLocked(
    std::uint64_t boundary, bool terminal,
    const main_tail_task_visit::Evidence& evidence) {
  const auto derived = DeriveMainTailTaskVisit(evidence);
  impl_->main_tail_task_visit_observations = Impl::SaturatingAdd(
      impl_->main_tail_task_visit_observations, 1,
      impl_->main_tail_task_visit_arithmetic_faults);
  if (terminal)
    impl_->main_tail_task_visit_terminal_observations = Impl::SaturatingAdd(
        impl_->main_tail_task_visit_terminal_observations, 1,
        impl_->main_tail_task_visit_arithmetic_faults);
  else
    impl_->main_tail_task_visit_boundary_observations = Impl::SaturatingAdd(
        impl_->main_tail_task_visit_boundary_observations, 1,
        impl_->main_tail_task_visit_arithmetic_faults);
  std::uint64_t handoff_sequence = 0;
  const bool paired = terminal ||
      (impl_->main_handoff_boundary_sequence &&
       impl_->main_handoff_boundary_sequence->first == boundary);
  if (!terminal && paired)
    handoff_sequence = impl_->main_handoff_boundary_sequence->second;
  if (!terminal && paired) impl_->main_handoff_boundary_sequence.reset();
  if (!paired) impl_->main_tail_task_visit_pairing_faults = Impl::SaturatingAdd(
      impl_->main_tail_task_visit_pairing_faults, 1,
      impl_->main_tail_task_visit_arithmetic_faults);
  if (derived.composed_valid && paired) {
    impl_->AddMainTailTaskVisitRun(boundary, handoff_sequence, terminal,
                                   evidence, derived);
    return;
  }
  impl_->FlushMainTailTaskVisitRun();
  impl_->main_tail_task_visit_critical_observations = Impl::SaturatingAdd(
      impl_->main_tail_task_visit_critical_observations, 1,
      impl_->main_tail_task_visit_arithmetic_faults);
  auto& provenance_critical = terminal
      ? impl_->main_tail_task_visit_terminal_critical_observations
      : impl_->main_tail_task_visit_boundary_critical_observations;
  provenance_critical = Impl::SaturatingAdd(
      provenance_critical, 1,
      impl_->main_tail_task_visit_arithmetic_faults);
  std::string line =
      "{\"record\":\"main_tail_task_visit_critical\",\"provenance\":";
  AppendQuoted(line, terminal ? "terminal_ingress_drain"
                              : "owner_boundary_drain");
  if (!terminal) line += ",\"boundary\":" + std::to_string(boundary);
  line += ",\"sequence\":" + std::to_string(evidence.sequence) +
          ",\"interval_ordinal\":" +
          std::to_string(evidence.interval_ordinal) +
          ",\"paired_handoff_sequence\":" +
          std::to_string(handoff_sequence) +
          ",\"same_boundary_handoff_paired\":";
  AppendBool(line, paired);
  line += ",\"task_entries\":" + std::to_string(evidence.task_entries) +
          ",\"task_returns\":" + std::to_string(evidence.task_returns) +
          ",\"task_open\":" + std::to_string(derived.task_open) +
          ",\"expected_caller_entries\":" +
          std::to_string(evidence.expected_caller_entries) +
          ",\"unknown_caller_entries\":" +
          std::to_string(evidence.unknown_caller_entries) +
          ",\"opaque_entries\":" + std::to_string(evidence.opaque_entries) +
          ",\"opaque_returns\":" + std::to_string(evidence.opaque_returns) +
          ",\"opaque_open\":" + std::to_string(derived.opaque_open) +
          ",\"expected_opaque_caller_entries\":" +
          std::to_string(evidence.expected_opaque_caller_entries) +
          ",\"unknown_opaque_caller_entries\":" +
          std::to_string(evidence.unknown_opaque_caller_entries) +
          ",\"interval_thread_stable\":";
  AppendBool(line, evidence.interval_thread_stable);
  line += ",\"task_thread_match\":"; AppendBool(line, evidence.task_thread_match);
  line += ",\"task_caller_stable\":"; AppendBool(line, evidence.task_caller_stable);
  line += ",\"task_balanced\":"; AppendBool(line, evidence.task_balanced);
  line += ",\"reentered\":"; AppendBool(line, evidence.reentered);
  line += ",\"opaque_thread_match\":"; AppendBool(line, evidence.opaque_thread_match);
  line += ",\"opaque_caller_stable\":"; AppendBool(line, evidence.opaque_caller_stable);
  line += ",\"opaque_balanced\":"; AppendBool(line, evidence.opaque_balanced);
  line += ",\"opaque_reentered\":"; AppendBool(line, evidence.opaque_reentered);
  line += ",\"task_before_opaque\":"; AppendBool(line, evidence.task_before_opaque);
  line += ",\"boundary_thread_match\":"; AppendBool(line, evidence.boundary_thread_match);
  line += ",\"balance_valid\":"; AppendBool(line, derived.balance_valid);
  line += ",\"caller_partition_valid\":"; AppendBool(line, derived.caller_partition_valid);
  line += ",\"opaque_balance_valid\":"; AppendBool(line, derived.opaque_balance_valid);
  line += ",\"opaque_caller_partition_valid\":"; AppendBool(line, derived.opaque_caller_partition_valid);
  line += ",\"task_opaque_order_valid\":"; AppendBool(line, derived.order_valid);
  line += ",\"composed_valid\":"; AppendBool(line, derived.composed_valid);
  line += ",\"terminal_censored\":"; AppendBool(line, terminal);
  line += "}\n";
  if (impl_->main_tail_task_visit_critical_records.size() <
      impl_->config.max_main_tail_task_visit_critical_records) {
    impl_->main_tail_task_visit_record_order.push_back(
        {.run = false,
         .index = impl_->main_tail_task_visit_critical_records.size()});
    impl_->main_tail_task_visit_critical_records.push_back(std::move(line));
  } else
    impl_->main_tail_task_visit_critical_losses = Impl::SaturatingAdd(
        impl_->main_tail_task_visit_critical_losses, 1,
        impl_->main_tail_task_visit_arithmetic_faults);
}

void HookTraceRecorder::MainTailTaskVisitObserved(
    BoundaryTicket boundary,
    const main_tail_task_visit::Evidence& evidence) {
  std::lock_guard lock(impl_->mutex);
  if (impl_->main_tail_task_visit_sealed || !impl_->IsPostOriginal(boundary))
    return;
  MainTailTaskVisitObservedLocked(boundary.ordinal, false, evidence);
}

void HookTraceRecorder::MainTailTaskVisitIngressCountersObserved(
    BoundaryTicket boundary,
    main_tail_task_visit::IngressCounters counters) {
  std::lock_guard lock(impl_->mutex);
  if (impl_->main_tail_task_visit_sealed || !impl_->IsPostOriginal(boundary))
    return;
  impl_->main_tail_task_visit_ingress = counters;
}

void HookTraceRecorder::MainTailTaskVisitTerminalBatchObserved(
    std::span<const main_tail_task_visit::Evidence> evidence) {
  std::lock_guard lock(impl_->mutex);
  if (impl_->main_tail_task_visit_sealed) return;
  for (const auto& item : evidence)
    MainTailTaskVisitObservedLocked(0, true, item);
}

void HookTraceRecorder::MainTailTaskVisitIngressLifecycleSnapshot(
    main_tail_task_visit::IngressCounters counters) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->main_tail_task_visit_sealed)
    impl_->main_tail_task_visit_ingress = counters;
}

void HookTraceRecorder::MainTailTaskVisitIngressTerminalSnapshot(
    main_tail_task_visit::IngressCounters counters,
    main_tail_task_visit::Counters capture_delta) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->main_tail_task_visit_sealed || !counters.closed) return;
  impl_->FlushMainTailTaskVisitRun();
  impl_->main_tail_task_visit_ingress = counters;
  impl_->main_tail_task_visit_terminal_ingress = counters;
  impl_->main_tail_task_visit_terminal_capture = capture_delta;
  impl_->main_tail_task_visit_sealed = true;
}

void HookTraceRecorder::PhaseClaimObserved(
    BoundaryTicket boundary, const PhaseClaimObservation& observation) {
  const auto reason_index = ReasonIndex(observation.reason);
  const auto source_index = SourceIndex(observation.source);
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  auto& source_stats = impl_->phase_claim_by_source[source_index];
  const auto increment = [&](std::uint64_t& value) {
    value = Impl::SaturatingAdd(value, 1,
                                impl_->phase_claim_arithmetic_faults);
  };

  increment(impl_->phase_claim_evaluated);
  increment(source_stats.evaluated);
  increment(impl_->phase_claim_by_reason[reason_index]);
  increment(source_stats.by_reason[reason_index]);
  if (!PhaseReasonCompatible(observation.source, observation.reason))
    increment(impl_->phase_claim_source_reason_violations);
  if (observation.claim_submitted) {
    increment(impl_->phase_claim_submitted);
    increment(source_stats.submitted);
    if (observation.claim_accepted) {
      increment(impl_->phase_claim_accepted);
      increment(source_stats.accepted);
    } else {
      increment(impl_->phase_claim_rejected);
      increment(source_stats.rejected);
    }
  }
  if (observation.reset_requested) {
    increment(impl_->phase_claim_resets_requested);
    increment(source_stats.resets_requested);
  }
  const bool reduction_failure =
      observation.claim_state_changed &&
      ((observation.reset_requested && !observation.reset_reduce_accepted) ||
       !observation.phase_reduce_accepted);
  if (reduction_failure) {
    increment(impl_->phase_claim_reduce_failures);
    increment(source_stats.reduce_failures);
  }

  const bool first_observation = !source_stats.last_reason.has_value();
  const bool reason_changed =
      source_stats.last_reason != observation.reason;
  const bool state_edge =
      source_stats.last_asserted.has_value() &&
      *source_stats.last_asserted != observation.asserted;
  const bool transaction_failure =
      observation.claim_submitted && !observation.transaction_committed;
  const bool claim_rejected =
      observation.claim_submitted && !observation.claim_accepted;
  const bool retain = first_observation || reason_changed ||
                      observation.claim_submitted || state_edge ||
                      observation.claim_state_changed ||
                      observation.reset_requested || claim_rejected ||
                      reduction_failure || transaction_failure;
  source_stats.last_reason = observation.reason;
  source_stats.last_asserted = observation.asserted;
  if (!retain) return;

  std::string line =
      "{\"record\":\"phase_claim\",\"boundary\":" +
      std::to_string(boundary.ordinal) +
      ",\"source\":";
  AppendQuoted(line, StableName(observation.source));
  line += ",\"source_sequence\":" +
          std::to_string(observation.source_sequence) + ",\"reason\":";
  AppendQuoted(line, StableName(observation.reason));
  line += ",\"asserted\":";
  AppendBool(line, observation.asserted);
  line += ",\"claim_submitted\":";
  AppendBool(line, observation.claim_submitted);
  line += ",\"claim_accepted\":";
  AppendBool(line, observation.claim_accepted);
  line += ",\"claim_state_changed\":";
  AppendBool(line, observation.claim_state_changed);
  line += ",\"transaction_committed\":";
  AppendBool(line, observation.transaction_committed);
  line += ",\"claim_diagnostic\":";
  AppendQuoted(line, StableName(observation.claim_diagnostic));
  line += ",\"resolution\":";
  AppendQuoted(line, StableName(observation.resolution));
  line += ",\"reset_requested\":";
  AppendBool(line, observation.reset_requested);
  line += ",\"reset_reason\":";
  if (observation.reset_reason) {
    AppendQuoted(line, StableName(*observation.reset_reason));
  } else {
    line += "null";
  }
  line += ",\"reset_reduce_accepted\":";
  AppendBool(line, observation.reset_reduce_accepted);
  line += ",\"reset_reduce_changed\":";
  AppendBool(line, observation.reset_reduce_changed);
  line += ",\"phase_reduce_accepted\":";
  AppendBool(line, observation.phase_reduce_accepted);
  line += ",\"phase_reduce_changed\":";
  AppendBool(line, observation.phase_reduce_changed);
  line += ",\"snapshot_generation_before\":" +
          std::to_string(observation.generation_before) +
          ",\"snapshot_generation_after\":" +
          std::to_string(observation.generation_after) + "}\n";
  impl_->AddRecord(std::move(line));
  increment(impl_->phase_claim_records);
  increment(source_stats.records);
}

void HookTraceRecorder::QueueObserved(
    BoundaryTicket boundary, std::size_t drained, std::size_t outstanding,
    std::span<const CompletionObservation> completions) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  if (drained == 0 && completions.empty()) return;
  if (drained != 0) ++impl_->nonzero_drains;
  impl_->completed_total += completions.size();
  impl_->AddRecord("{\"record\":\"queue_drain\",\"boundary\":" +
                   std::to_string(boundary.ordinal) +
                   ",\"drained\":" + std::to_string(drained) +
                   ",\"completion_count\":" +
                   std::to_string(completions.size()) +
                   ",\"outstanding\":" + std::to_string(outstanding) +
                   "}\n");
  for (const auto& completion : completions) {
    const auto command = impl_->IdentityOrdinal(impl_->command_ordinals,
                                                 completion.command_identity);
    std::string line =
        "{\"record\":\"command_completed\",\"boundary\":" +
        std::to_string(boundary.ordinal) + ",\"command_ordinal\":" +
        std::to_string(command) + ",\"status\":";
    AppendQuoted(line, StableName(completion.status));
    line += ",\"execution_mode\":";
    AppendQuoted(line, StableName(completion.execution_mode));
    line += ",\"predicate_result\":";
    if (completion.predicate_result) {
      AppendBool(line, *completion.predicate_result);
    } else {
      line += "null";
    }
    line += "}\n";
    impl_->AddRecord(std::move(line));
  }
}

void HookTraceRecorder::FrontendWitnessObserved(
    BoundaryTicket boundary,
    const frontend_readiness::DrainedWitness &witness) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary) ||
      impl_->frontend_witness_terminal_sealed)
    return;
  ++impl_->frontend_witness_boundary_observations;
  if (impl_->frontend_witness_winner) {
    ++impl_->frontend_witness_duplicate_observations;
  } else {
    impl_->frontend_witness_winner = witness;
  }
  const auto &evidence = witness.evidence;
  std::string line =
      "{\"record\":\"frontend_readiness_witness_delivery\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"sequence\":" +
      std::to_string(witness.sequence) + ",\"producer_relation\":";
  AppendQuoted(line, StableName(witness.producer_class));
  line += ",\"disposition\":";
  AppendQuoted(line, StableName(evidence.disposition));
  line += ",\"exact_candidate\":";
  AppendBool(line, evidence.exact_candidate);
  line += ",\"stable_owner_state\":";
  AppendBool(line, evidence.stable_owner_state);
  line += ",\"receiver_matches_state\":";
  AppendBool(line, evidence.receiver_matches_state);
  line += ",\"canonical_result\":";
  AppendBool(line, evidence.canonical_result);
  line += ",\"result\":";
  AppendBool(line, evidence.value);
  line += "}\n";
  impl_->AddRecord(std::move(line));
}

void HookTraceRecorder::FrontendWitnessTerminalSnapshot(
    frontend_readiness::CaptureSnapshot capture, bool ingress_bound,
    frontend_readiness::IngressCounters ingress,
    FrontendWitnessPrebindCounters prebind) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->frontend_witness_terminal_sealed)
    return;
  impl_->frontend_witness_terminal_capture = capture;
  impl_->frontend_witness_terminal_ingress_bound = ingress_bound;
  impl_->frontend_witness_terminal_ingress = ingress;
  impl_->frontend_witness_terminal_prebind = prebind;
  impl_->frontend_witness_terminal_seen = true;
  impl_->frontend_witness_terminal_sealed = true;
}

void HookTraceRecorder::GuestQueueOwnerBindObserved(
    BoundaryTicket boundary, guest::OwnerBindStatus status,
    guest::QueueSnapshot snapshot) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary) || impl_->guest_queue_terminal_sealed)
    return;
  impl_->guest_queue_snapshot = snapshot;
  impl_->guest_queue_snapshot_seen = true;
  if (impl_->guest_queue_last_bind_status == status) return;
  impl_->guest_queue_last_bind_status = status;
  std::string line =
      "{\"record\":\"guest_queue_owner_bind\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"status\":";
  AppendQuoted(line, StableName(status));
  line += ",\"owner_bound\":";
  AppendBool(line, snapshot.owner_bound);
  line += "}\n";
  impl_->AddRecord(std::move(line));
}

void HookTraceRecorder::GuestQueueAdmissionObserved(
    BoundaryTicket boundary, guest::AdmissionStatus status,
    guest::QueueSnapshot snapshot) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary) || impl_->guest_queue_terminal_sealed)
    return;
  impl_->guest_queue_snapshot = snapshot;
  impl_->guest_queue_snapshot_seen = true;
  if (impl_->guest_queue_last_admission_status == status) return;
  impl_->guest_queue_last_admission_status = status;
  std::string line =
      "{\"record\":\"guest_queue_admission\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"status\":";
  AppendQuoted(line, StableName(status));
  line += ",\"outstanding\":" + std::to_string(snapshot.outstanding) +
          "}\n";
  impl_->AddRecord(std::move(line));
}

void HookTraceRecorder::QueueObserved(
    BoundaryTicket boundary, guest::DrainResult drain,
    guest::QueueSnapshot snapshot,
    std::span<const CompletionObservation> completions) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary) || impl_->guest_queue_terminal_sealed)
    return;
  impl_->guest_queue_snapshot = snapshot;
  impl_->guest_queue_snapshot_seen = true;
  if (drain.status == guest::DrainStatus::Drained && drain.completed == 0 &&
      completions.empty()) {
    impl_->guest_queue_last_drain_status = drain.status;
    return;
  }
  if (drain.completed == 0 && completions.empty() &&
      impl_->guest_queue_last_drain_status == drain.status)
    return;
  impl_->guest_queue_last_drain_status = drain.status;
  if (drain.completed != 0) ++impl_->nonzero_drains;
  impl_->completed_total += completions.size();
  std::string line =
      "{\"record\":\"guest_queue_drain\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"status\":";
  AppendQuoted(line, StableName(drain.status));
  line += ",\"completed\":" + std::to_string(drain.completed) +
          ",\"completion_count\":" + std::to_string(completions.size()) +
          ",\"outstanding\":" + std::to_string(snapshot.outstanding) +
          "}\n";
  impl_->AddRecord(std::move(line));
  for (const auto& completion : completions) {
    const auto command = impl_->IdentityOrdinal(impl_->command_ordinals,
                                                 completion.command_identity);
    std::string completion_line =
        "{\"record\":\"command_completed\",\"boundary\":" +
        std::to_string(boundary.ordinal) + ",\"command_ordinal\":" +
        std::to_string(command) + ",\"status\":";
    AppendQuoted(completion_line, StableName(completion.status));
    completion_line += ",\"execution_mode\":";
    AppendQuoted(completion_line, StableName(completion.execution_mode));
    completion_line += ",\"predicate_result\":";
    if (completion.predicate_result)
      AppendBool(completion_line, *completion.predicate_result);
    else
      completion_line += "null";
    completion_line += "}\n";
    impl_->AddRecord(std::move(completion_line));
  }
}

void HookTraceRecorder::GuestQueueLifecycleSnapshot(
    guest::QueueSnapshot snapshot) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->guest_queue_terminal_sealed) return;
  impl_->guest_queue_snapshot = snapshot;
  impl_->guest_queue_snapshot_seen = true;
}

void HookTraceRecorder::GuestQueueTerminalSnapshot(
    guest::QueueSnapshot snapshot,
    std::size_t shutdown_cancellations) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->guest_queue_terminal_sealed) return;
  impl_->guest_queue_snapshot = snapshot;
  impl_->guest_queue_snapshot_seen = true;
  impl_->guest_queue_terminal_snapshot = snapshot;
  impl_->guest_queue_shutdown_cancellations = shutdown_cancellations;
  impl_->guest_queue_terminal_sealed = true;
}

void HookTraceRecorder::CommandAdmitted(
    BoundaryTicket boundary, std::uint64_t command_identity,
    std::uint64_t enqueue_sequence, std::size_t outstanding) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->IsPostOriginal(boundary)) return;
  const auto command = impl_->IdentityOrdinal(impl_->command_ordinals,
                                               command_identity);
  impl_->AddRecord(
      "{\"record\":\"command_admitted\",\"boundary\":" +
      std::to_string(boundary.ordinal) + ",\"command_ordinal\":" +
      std::to_string(command) + ",\"enqueue_sequence\":" +
      std::to_string(enqueue_sequence) + ",\"outstanding\":" +
      std::to_string(outstanding) + "}\n");
}

void HookTraceRecorder::EndBoundary(BoundaryTicket boundary) {
  std::lock_guard lock(impl_->mutex);
  const auto found = impl_->active_boundaries.find(boundary.ordinal);
  if (found == impl_->active_boundaries.end()) {
    ++impl_->order_violations;
    return;
  }
  if (found->second.stage != Impl::BoundaryStage::OriginalReturned) {
    ++impl_->order_violations;
  }
  if (impl_->camera_lifecycle_sealed) {
    ++impl_->camera_lifecycle_terminal_late_boundary_ends;
    const auto late =
        impl_->lifecycle_boundaries_awaiting_late_end.find(boundary.ordinal);
    if (late != impl_->lifecycle_boundaries_awaiting_late_end.end()) {
      impl_->lifecycle_boundaries_awaiting_late_end.erase(late);
    }
  } else {
    impl_->FinishStandaloneBoundary(boundary.ordinal);
  }
  impl_->active_boundaries.erase(found);
}

void HookTraceRecorder::BeginShutdown(std::size_t outstanding) {
  std::lock_guard lock(impl_->mutex);
  if (impl_->shutdown_started) {
    ++impl_->order_violations;
    return;
  }
  impl_->shutdown_started = true;
  impl_->shutdown_outstanding = outstanding;
  impl_->SealCameraLifecycle();
  impl_->AddRecord(
      "{\"record\":\"shutdown_begin\",\"admissions_closed\":true,"
      "\"outstanding\":" +
      std::to_string(outstanding) + "}\n");
}

void HookTraceRecorder::GuestThreadExited(const ThreadObservation& thread,
                                          std::size_t outstanding) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->shutdown_started || impl_->guest_exited) {
    ++impl_->order_violations;
    return;
  }
  impl_->guest_exited = true;
  impl_->exit_outstanding = outstanding;
  impl_->FinishStandaloneRun();
  const auto guest = impl_->IdentityOrdinal(impl_->guest_ordinals,
                                             thread.guest_identity);
  const auto host = impl_->IdentityOrdinal(impl_->host_ordinals,
                                            thread.host_identity);
  std::string line =
      "{\"record\":\"guest_thread_exit\",\"guest_thread_matches\":";
  AppendBool(line, guest != 0 && guest == impl_->first_guest_ordinal);
  line += ",\"host_thread_matches\":";
  AppendBool(line, host != 0 && host == impl_->first_host_ordinal);
  line += ",\"is_guest_thread\":";
  AppendBool(line, thread.is_guest_thread);
  line += ",\"is_main_thread\":";
  AppendBool(line, thread.is_main_thread);
  line += ",\"outstanding\":" + std::to_string(outstanding) + "}\n";
  impl_->AddRecord(std::move(line));
}

void HookTraceRecorder::ShutdownLifecycleObserved(
    const ShutdownLifecycleObservation& observation) noexcept {
  std::lock_guard lock(impl_->mutex);
  if (impl_->shutdown_lifecycle_sealed) return;
  const auto stage_index = ShutdownStageIndex(observation.stage);
  if (!stage_index || !ValidShutdownActor(observation.actor) ||
      !ValidShutdownOwnerRelation(observation.owner_relation)) {
    ++impl_->shutdown_lifecycle_invalid_enums;
    return;
  }
  const auto seen = [this](ShutdownLifecycleStage stage) {
    const auto index = ShutdownStageIndex(stage);
    return index && impl_->shutdown_lifecycle_stage_counts[*index] != 0;
  };
  const auto owner_relation_index = [](ShutdownOwnerRelation relation) {
    return static_cast<std::size_t>(relation);
  };
  bool actor_valid = false;
  switch (observation.stage) {
    case ShutdownLifecycleStage::RequestObserved:
    case ShutdownLifecycleStage::UiQueueAttempted:
    case ShutdownLifecycleStage::UiQueueRejected:
    case ShutdownLifecycleStage::UiQueueAccepted:
      actor_valid = observation.actor == ShutdownLifecycleActor::RuntimeWatcher;
      break;
    case ShutdownLifecycleStage::UiCallbackClaimed:
      actor_valid = observation.actor == ShutdownLifecycleActor::UiThread;
      break;
    case ShutdownLifecycleStage::PublicationRequested:
      actor_valid = observation.actor == ShutdownLifecycleActor::UiThread ||
                    observation.actor == ShutdownLifecycleActor::GuestExitCallback ||
                    observation.actor == ShutdownLifecycleActor::TerminalPublisher;
      break;
    case ShutdownLifecycleStage::ShutdownClaimWon:
    case ShutdownLifecycleStage::ProducerGateSealed:
    case ShutdownLifecycleStage::TerminalIngressDrained:
    case ShutdownLifecycleStage::IngressesClosed:
    case ShutdownLifecycleStage::GuestQueueDrained:
    case ShutdownLifecycleStage::ShutdownStateClosed:
      actor_valid = observation.actor == ShutdownLifecycleActor::HooksShutdown;
      break;
    case ShutdownLifecycleStage::PublicationClaimWon:
    case ShutdownLifecycleStage::TerminalSnapshotReady:
      actor_valid = observation.actor == ShutdownLifecycleActor::TerminalPublisher;
      break;
    case ShutdownLifecycleStage::GuestOwnerExitObserved:
      actor_valid = observation.actor == ShutdownLifecycleActor::GuestExitCallback;
      break;
  }
  const bool owner_valid =
      observation.stage == ShutdownLifecycleStage::GuestOwnerExitObserved
          ? observation.owner_relation != ShutdownOwnerRelation::NotApplicable
      : observation.stage == ShutdownLifecycleStage::PublicationRequested
          ? (observation.owner_relation == ShutdownOwnerRelation::NotApplicable ||
             observation.owner_relation == ShutdownOwnerRelation::BoundaryOwner)
          : observation.owner_relation == ShutdownOwnerRelation::NotApplicable;

  // Auxiliary and zero-identity exit callbacks are classified, but cannot
  // become the genuine owner-exit DAG stage or steal its unique first slot.
  if (observation.stage == ShutdownLifecycleStage::GuestOwnerExitObserved) {
    ++impl_->shutdown_guest_exits_by_owner_relation[
        owner_relation_index(observation.owner_relation)];
    // A real owner callback which loses a race with an already-requested
    // direct publication is still useful relation evidence, but it did not
    // initiate this shutdown and must not replace the winning branch.
    if (observation.owner_relation != ShutdownOwnerRelation::BoundaryOwner ||
        seen(ShutdownLifecycleStage::PublicationRequested)) {
      if (!actor_valid || !owner_valid)
        ++impl_->shutdown_lifecycle_invalid_transitions;
      return;
    }
  }

  bool predecessor_valid = true;
  switch (observation.stage) {
    case ShutdownLifecycleStage::RequestObserved: break;
    case ShutdownLifecycleStage::UiQueueAttempted:
      predecessor_valid = seen(ShutdownLifecycleStage::RequestObserved); break;
    case ShutdownLifecycleStage::UiQueueRejected:
      predecessor_valid = seen(ShutdownLifecycleStage::UiQueueAttempted) &&
                          !seen(ShutdownLifecycleStage::UiQueueAccepted); break;
    case ShutdownLifecycleStage::UiQueueAccepted:
      predecessor_valid = seen(ShutdownLifecycleStage::UiQueueAttempted) &&
                          !seen(ShutdownLifecycleStage::UiQueueRejected); break;
    case ShutdownLifecycleStage::UiCallbackClaimed:
      // RunOnUIThread may execute inline before its caller can record the
      // accepted return. Callback ownership is itself the stronger proof.
      predecessor_valid = seen(ShutdownLifecycleStage::UiQueueAttempted) &&
                          !seen(ShutdownLifecycleStage::UiQueueRejected); break;
    case ShutdownLifecycleStage::GuestOwnerExitObserved:
      predecessor_valid = !seen(ShutdownLifecycleStage::PublicationRequested); break;
    case ShutdownLifecycleStage::PublicationRequested:
      predecessor_valid = seen(ShutdownLifecycleStage::UiCallbackClaimed) ||
                          seen(ShutdownLifecycleStage::GuestOwnerExitObserved) ||
                          observation.actor ==
                              ShutdownLifecycleActor::TerminalPublisher; break;
    case ShutdownLifecycleStage::ShutdownClaimWon:
      // Dispatcher restoration may close hooks before any terminal publisher
      // exists. A later destructor legitimately requests publication from the
      // already-closed state.
      predecessor_valid = seen(ShutdownLifecycleStage::PublicationRequested) ||
                          !seen(ShutdownLifecycleStage::ShutdownClaimWon); break;
    case ShutdownLifecycleStage::ProducerGateSealed:
      predecessor_valid = seen(ShutdownLifecycleStage::ShutdownClaimWon); break;
    case ShutdownLifecycleStage::TerminalIngressDrained:
      predecessor_valid = seen(ShutdownLifecycleStage::ProducerGateSealed); break;
    case ShutdownLifecycleStage::IngressesClosed:
      predecessor_valid = seen(ShutdownLifecycleStage::TerminalIngressDrained); break;
    case ShutdownLifecycleStage::GuestQueueDrained:
      predecessor_valid = seen(ShutdownLifecycleStage::IngressesClosed); break;
    case ShutdownLifecycleStage::ShutdownStateClosed:
      predecessor_valid = seen(ShutdownLifecycleStage::GuestQueueDrained); break;
    case ShutdownLifecycleStage::PublicationClaimWon:
      predecessor_valid = seen(ShutdownLifecycleStage::ShutdownStateClosed); break;
    case ShutdownLifecycleStage::TerminalSnapshotReady:
      predecessor_valid = seen(ShutdownLifecycleStage::PublicationClaimWon); break;
  }

  ++impl_->shutdown_lifecycle_observations;
  auto& count = impl_->shutdown_lifecycle_stage_counts[*stage_index];
  ++count;
  if (count != 1) {
    ++impl_->shutdown_lifecycle_duplicates;
  } else {
    impl_->shutdown_lifecycle_first_ordinals[*stage_index] =
        impl_->shutdown_lifecycle_observations;
    impl_->shutdown_lifecycle_first_actors[*stage_index] = observation.actor;
    impl_->shutdown_lifecycle_first_owner_relations[*stage_index] =
        observation.owner_relation;
    impl_->shutdown_lifecycle_unique_sequence[
        impl_->shutdown_lifecycle_unique_size++] = observation.stage;
  }
  if (!actor_valid || !owner_valid || !predecessor_valid)
    ++impl_->shutdown_lifecycle_invalid_transitions;
  if (observation.stage == ShutdownLifecycleStage::TerminalSnapshotReady)
    impl_->shutdown_lifecycle_sealed = true;
}

std::string HookTraceRecorder::Serialize() const {
  std::lock_guard lock(impl_->mutex);
  const auto exact_partition = [](std::uint64_t total,
                                  std::initializer_list<std::uint64_t> parts) {
    for (const auto part : parts) {
      if (part > total) return false;
      total -= part;
    }
    return total == 0;
  };
  const auto& queue = impl_->guest_queue_terminal_snapshot
                          ? *impl_->guest_queue_terminal_snapshot
                          : impl_->guest_queue_snapshot;
  const auto& qc = queue.counters;
  const bool guest_queue_admission_partition_valid = exact_partition(
      qc.admission_attempts,
      {qc.admitted, qc.rejected_full, qc.rejected_shutdown,
       qc.rejected_target, qc.rejected_revision,
       qc.rejected_guest_unavailable});
  const bool guest_queue_bind_partition_valid = exact_partition(
      qc.bind_attempts,
      {qc.bind_successes, qc.bind_repeats, qc.bind_zero, qc.bind_conflicts});
  const bool guest_queue_drain_partition_valid = exact_partition(
      qc.drain_attempts,
      {qc.drain_successes, qc.drain_unbound, qc.drain_zero,
       qc.drain_wrong_owner, qc.drain_missing_frame, qc.drain_sealed});
  const bool guest_queue_executor_partition_valid = exact_partition(
      qc.executor_attempts, {qc.executor_returns, qc.executor_faults});
  const bool guest_queue_admitted_balance_valid =
      queue.outstanding <= qc.admitted &&
      qc.completed == qc.admitted - queue.outstanding;
  const bool guest_queue_completion_status_partition_valid = exact_partition(
      qc.completed,
      {qc.completed_success, qc.completed_rejected, qc.completed_cancelled,
       qc.completed_expired, qc.completed_unavailable,
       qc.completed_wrong_thread, qc.completed_guest_fault});
  const bool guest_queue_execution_mode_partition_valid = exact_partition(
      qc.completed,
      {qc.completed_mode_none, qc.completed_mode_guest_call_frame,
       qc.completed_mode_host_diagnostic});
  const bool guest_queue_shutdown_cancellation_valid =
      impl_->guest_queue_shutdown_cancellations <= qc.completed_cancelled;
  const bool guest_queue_terminal_delivery_valid =
      queue.outstanding == 0 && queue.completions_pending == 0;
  // Boundary completion observations and shutdown-only cancellations are
  // disjoint. Subtraction avoids overflow and makes omitted or duplicate
  // command_completed records fail closed.
  const bool guest_queue_observation_equation_valid =
      impl_->completed_total <= qc.completed &&
      impl_->guest_queue_shutdown_cancellations ==
          qc.completed - impl_->completed_total;
  const bool guest_queue_terminal_gate_valid =
      impl_->guest_queue_snapshot_seen &&
      impl_->guest_queue_terminal_snapshot.has_value() &&
       queue.owner_bound && queue.sealed && guest_queue_terminal_delivery_valid &&
       guest_queue_shutdown_cancellation_valid &&
       guest_queue_observation_equation_valid &&
       guest_queue_admission_partition_valid &&
       guest_queue_bind_partition_valid && guest_queue_drain_partition_valid &&
       guest_queue_executor_partition_valid &&
       guest_queue_admitted_balance_valid &&
       guest_queue_completion_status_partition_valid &&
       guest_queue_execution_mode_partition_valid;
  const auto witness_capture =
      impl_->frontend_witness_terminal_capture.value_or(
          frontend_readiness::CaptureSnapshot{});
  const auto &wc = witness_capture.counters;
  const auto &wi = impl_->frontend_witness_terminal_ingress;
  const auto &wp = impl_->frontend_witness_terminal_prebind;
  const bool frontend_witness_engaged =
      wc.calls != 0 || wp.observed != 0 || wi.submissions != 0 ||
      impl_->frontend_witness_boundary_observations != 0;
  const bool frontend_witness_capture_equations_valid =
      wc.calls == wc.non_candidates + wc.capture_attempts + wc.reentries +
                      wc.overlaps + wc.repeats &&
      wc.repeats == wc.captured_terminal_passthroughs +
                        wc.failed_terminal_passthroughs &&
      wc.capture_attempts == wc.captured + wc.failed &&
      wc.originals == wc.calls &&
      wc.originals ==
          wc.original_returns + wc.original_faults + wc.original_inflight &&
      wc.observations == wc.capture_attempts;
  const bool frontend_witness_capture_cardinality_valid =
      wc.capture_attempts == 1 && wc.captured == 1 && wc.failed == 0 &&
      wc.observations == 1;
  const bool frontend_witness_passthrough_balance_valid =
      wc.calls == wc.capture_attempts + wc.captured_terminal_passthroughs &&
      wc.failed_terminal_passthroughs == 0 && wc.originals == wc.calls &&
      wc.original_returns == wc.originals && wc.original_faults == 0 &&
      wc.original_inflight == 0;
  const bool frontend_witness_ingress_equations_valid =
      wi.submission_partition_valid && wi.retention_balance_valid &&
      wi.producer_partition_valid &&
      wi.submissions == wi.accepted + wi.full_losses + wi.rejected_closed &&
      wi.accepted == wi.drained + wi.shutdown_censored + wi.pending &&
      wi.drain_calls ==
          wi.drained + wi.empty_drains + wi.wrong_owner_drains &&
      wi.drained == wi.producer_same + wi.producer_other + wi.producer_zero &&
      wi.transport_losses == wi.full_losses + wi.rejected_closed &&
      wi.losses == wi.transport_losses + wi.shutdown_censored;
  const bool frontend_witness_prebind_equations_valid =
      wp.observation_partition_valid && wp.retention_balance_valid &&
      wp.observed == wp.retained + wp.overflow &&
      wp.retained == wp.replayed + wp.shutdown_censored + wp.pending;
  const bool frontend_witness_result_valid =
      impl_->frontend_witness_winner &&
      (impl_->frontend_witness_winner->evidence.disposition ==
           frontend_readiness::WitnessDisposition::CapturedTrue ||
       impl_->frontend_witness_winner->evidence.disposition ==
           frontend_readiness::WitnessDisposition::CapturedFalse) &&
      impl_->frontend_witness_winner->evidence.exact_candidate &&
      impl_->frontend_witness_winner->evidence.stable_owner_state &&
      impl_->frontend_witness_winner->evidence.receiver_matches_state &&
      impl_->frontend_witness_winner->evidence.canonical_result;
  const bool frontend_witness_gate_valid =
      frontend_witness_engaged && impl_->frontend_witness_terminal_seen &&
      impl_->frontend_witness_terminal_ingress_bound &&
      witness_capture.phase == frontend_readiness::CapturePhase::Captured &&
      wc.non_candidates == 0 && wc.reentries == 0 && wc.overlaps == 0 &&
      frontend_witness_capture_cardinality_valid &&
      frontend_witness_passthrough_balance_valid &&
      impl_->frontend_witness_boundary_observations == 1 &&
      impl_->frontend_witness_duplicate_observations == 0 &&
      frontend_witness_result_valid &&
      impl_->frontend_witness_winner->sequence == 1 &&
      impl_->frontend_witness_winner->producer_class ==
          frontend_readiness::ProducerClass::SameOwner &&
      wp.observed == 1 && wp.retained == 1 && wp.replayed == 1 &&
      wp.overflow == 0 && wp.shutdown_censored == 0 && wp.pending == 0 &&
      wi.submissions == 1 && wi.accepted == 1 && wi.drained == 1 &&
      wi.full_losses == 0 && wi.rejected_closed == 0 &&
      wi.wrong_owner_drains == 0 && wi.producer_same == 1 &&
      wi.producer_other == 0 && wi.producer_zero == 0 &&
      wi.shutdown_censored == 0 && wi.pending == 0 &&
      wi.transport_losses == 0 && wi.losses == 0 &&
      frontend_witness_capture_equations_valid &&
      frontend_witness_ingress_equations_valid &&
      frontend_witness_prebind_equations_valid;
  const bool frontend_witness_evidence_complete =
      !frontend_witness_engaged || frontend_witness_gate_valid;
  auto camera_lifecycle_aggregation_arithmetic_faults =
      impl_->camera_lifecycle_aggregation_arithmetic_faults;
  const auto standalone_run_observations = [&](const auto& run) {
    return Impl::SaturatingMultiply(
        run.observations_per_boundary, run.boundary_count,
        camera_lifecycle_aggregation_arithmetic_faults);
  };
  const auto pending_span_observations = impl_->pending_standalone_run
      ? standalone_run_observations(*impl_->pending_standalone_run)
      : 0;
  const auto camera_lifecycle_aggregated_observations = Impl::SaturatingAdd(
      impl_->camera_lifecycle_span_observations, pending_span_observations,
      camera_lifecycle_aggregation_arithmetic_faults);
  auto camera_lifecycle_retained_records = Impl::SaturatingAdd(
      impl_->camera_lifecycle_individual_records,
      static_cast<std::uint64_t>(impl_->camera_lifecycle_spans.size()),
      camera_lifecycle_aggregation_arithmetic_faults);
  camera_lifecycle_retained_records = Impl::SaturatingAdd(
      camera_lifecycle_retained_records,
      impl_->pending_standalone_run ? 1U : 0U,
      camera_lifecycle_aggregation_arithmetic_faults);
  const auto camera_lifecycle_covered_observations = Impl::SaturatingAdd(
      impl_->camera_lifecycle_individual_records,
      camera_lifecycle_aggregated_observations,
      camera_lifecycle_aggregation_arithmetic_faults);
  auto camera_lifecycle_represented_or_lost_observations = Impl::SaturatingAdd(
      camera_lifecycle_covered_observations,
      impl_->camera_lifecycle_critical_cap_losses,
      camera_lifecycle_aggregation_arithmetic_faults);
  camera_lifecycle_represented_or_lost_observations = Impl::SaturatingAdd(
      camera_lifecycle_represented_or_lost_observations,
      impl_->camera_lifecycle_span_observations_lost,
      camera_lifecycle_aggregation_arithmetic_faults);
  camera_lifecycle_represented_or_lost_observations = Impl::SaturatingAdd(
      camera_lifecycle_represented_or_lost_observations,
      impl_->camera_lifecycle_shared_cap_losses,
      camera_lifecycle_aggregation_arithmetic_faults);
  camera_lifecycle_represented_or_lost_observations = Impl::SaturatingAdd(
      camera_lifecycle_represented_or_lost_observations,
      impl_->camera_lifecycle_terminal_observations_lost,
      camera_lifecycle_aggregation_arithmetic_faults);
  const bool camera_lifecycle_representation_equation_valid =
      camera_lifecycle_represented_or_lost_observations ==
      impl_->camera_lifecycle_observations;
  std::uint64_t camera_collector_aggregated_clean_sweeps = 0;
  for (const auto& shape : impl_->camera_collector_clean_shapes)
    camera_collector_aggregated_clean_sweeps += shape.count;
  const auto camera_collector_critical_records =
      static_cast<std::uint64_t>(impl_->camera_collector_critical_records.size());
  const auto camera_collector_represented =
      camera_collector_aggregated_clean_sweeps +
      camera_collector_critical_records;
  const auto camera_collector_represented_or_lost =
      camera_collector_represented + impl_->camera_collector_clean_shape_losses +
      impl_->camera_collector_critical_cap_losses;
  const bool camera_collector_representation_equation_valid =
      camera_collector_represented_or_lost ==
      impl_->camera_collector_observations;
  const bool camera_collector_batch_order_valid =
      impl_->camera_collector_batch_order_faults == 0 &&
      impl_->camera_collector_expected_removals == 0;
  const auto run_invariant_valid = [&](const auto& run) {
    std::uint64_t shape_total = 0;
    for (const auto& shape : run.shapes)
      shape_total = Impl::SaturatingAdd(
          shape_total, shape.count,
          camera_lifecycle_aggregation_arithmetic_faults);
    if (run.terminal_batch != 0)
      return run.first_boundary == 0 && run.last_boundary == 0 &&
             run.boundary_count == 1 &&
             shape_total == run.observations_per_boundary;
    return run.boundary_count != 0 &&
           run.last_boundary >= run.first_boundary &&
           run.last_boundary - run.first_boundary == run.boundary_count - 1 &&
           shape_total == run.observations_per_boundary;
  };
  std::uint64_t camera_lifecycle_span_invariant_faults = 0;
  for (const auto& run : impl_->camera_lifecycle_spans)
    if (!run_invariant_valid(run)) ++camera_lifecycle_span_invariant_faults;
  if (impl_->pending_standalone_run &&
      !run_invariant_valid(*impl_->pending_standalone_run))
    ++camera_lifecycle_span_invariant_faults;
  const bool original_first =
      impl_->order_violations == 0 && impl_->active_boundaries.empty() &&
      impl_->boundary_entries == impl_->original_returns;
  const auto &dispatcher_wrapper = impl_->dispatcher_wrapper_snapshot;
  const bool dispatcher_wrapper_engagement_observed =
      dispatcher_wrapper.entries != 0;
  const bool dispatcher_wrapper_class_equation_valid =
      dispatcher_wrapper.entries ==
      dispatcher_wrapper.expected_collector_entries +
          dispatcher_wrapper.known_direct_entries +
          dispatcher_wrapper.other_entries;
  const bool dispatcher_wrapper_balance_valid =
      dispatcher_wrapper.entries == dispatcher_wrapper.returns;
  const auto pause_pending =
      impl_->pause_ingress_counters.accepted >=
              impl_->pause_ingress_counters.drained
          ? impl_->pause_ingress_counters.accepted -
                impl_->pause_ingress_counters.drained
          : 0;
  const auto movie_pending =
      impl_->movie_ingress_counters.accepted >=
              impl_->movie_ingress_counters.drained
          ? impl_->movie_ingress_counters.accepted -
                impl_->movie_ingress_counters.drained
          : 0;
  const auto skater_logical_records =
      impl_->skater_ingress_counters.accepted >=
              impl_->skater_ingress_counters.completed_rekeys
          ? impl_->skater_ingress_counters.accepted -
                impl_->skater_ingress_counters.completed_rekeys
          : 0;
  const auto skater_pending =
      skater_logical_records >= impl_->skater_ingress_counters.drained
          ? skater_logical_records - impl_->skater_ingress_counters.drained
          : 0;
  const auto loading_screen_pending =
      impl_->loading_screen_ingress_counters.accepted >=
              impl_->loading_screen_ingress_counters.drained
          ? impl_->loading_screen_ingress_counters.accepted -
                impl_->loading_screen_ingress_counters.drained
          : 0;
  const auto& loading_prebind = impl_->loading_screen_prebind_counters;
  const bool loading_prebind_observation_equation_valid =
      loading_prebind.observed ==
      loading_prebind.replayed + loading_prebind.lost + loading_prebind.pending;
  const bool loading_prebind_retention_equation_valid =
      loading_prebind.retained ==
      loading_prebind.replayed + loading_prebind.replay_failures +
          loading_prebind.shutdown_discards + loading_prebind.pending;
  const bool loading_prebind_loss_equation_valid =
      loading_prebind.lost == loading_prebind.overflow +
                                  loading_prebind.replay_failures +
                                  loading_prebind.shutdown_discards;
  const bool loading_prebind_integrity_expected =
      loading_prebind.lost == 0 && loading_prebind_observation_equation_valid &&
      loading_prebind_retention_equation_valid &&
      loading_prebind_loss_equation_valid;
  const bool loading_prebind_integrity_report_valid =
      loading_prebind.integrity == loading_prebind_integrity_expected;
  const bool loading_prebind_complete =
      loading_prebind.integrity && loading_prebind_integrity_report_valid &&
      loading_prebind_observation_equation_valid &&
      loading_prebind_retention_equation_valid &&
      loading_prebind_loss_equation_valid && loading_prebind.lost == 0 &&
      loading_prebind.overflow == 0 && loading_prebind.pending == 0 &&
      loading_prebind.replay_failures == 0 &&
      loading_prebind.shutdown_discards == 0;
  const auto level_launch_terminal = impl_->level_launch_terminal.value_or(
      Impl::LevelLaunchTerminal{});
  const auto& launch_capture = level_launch_terminal.capture;
  const auto& launch_ingress = level_launch_terminal.ingress;
  const auto& launch_prebind = level_launch_terminal.prebind;
  const bool level_launch_engaged =
      launch_capture.entries != 0 || launch_prebind.observed != 0 ||
      launch_ingress.accepted != 0 || impl_->level_launch_records != 0;
  const bool level_launch_capture_equation_valid =
      launch_capture.Balanced() && launch_capture.inflight == 0;
  const bool level_launch_prebind_observation_equation_valid =
      exact_partition(launch_prebind.observed,
                      {launch_prebind.retained, launch_prebind.overflow,
                       launch_prebind.rejected_closed});
  const bool level_launch_prebind_retention_equation_valid =
      exact_partition(launch_prebind.retained,
                      {launch_prebind.replayed,
                       launch_prebind.replay_failures,
                       launch_prebind.shutdown_discards,
                       launch_prebind.pending});
  const bool level_launch_prebind_integrity_expected =
      level_launch_prebind_observation_equation_valid &&
      level_launch_prebind_retention_equation_valid &&
      launch_prebind.overflow == 0 && launch_prebind.rejected_closed == 0 &&
      launch_prebind.replay_failures == 0 &&
      launch_prebind.shutdown_discards == 0;
  const bool level_launch_prebind_integrity_report_valid =
      launch_prebind.integrity == level_launch_prebind_integrity_expected;
  const bool level_launch_ingress_equation_valid =
      launch_ingress.accepted >= launch_ingress.drained &&
      launch_ingress.accepted - launch_ingress.drained ==
          level_launch_terminal.pending;
  const bool level_launch_record_equation_valid =
      impl_->level_launch_records <= impl_->level_launch_observations &&
      impl_->level_launch_record_cap_losses ==
          impl_->level_launch_observations - impl_->level_launch_records &&
      impl_->level_launch_observations == launch_ingress.drained;
  const auto& launch_derived = impl_->level_launch_record_derived_counters;
  const bool level_launch_record_ingress_alignment_valid =
      launch_derived.producer_owner_mismatches ==
          launch_ingress.producer_owner_mismatches &&
      launch_derived.unknown_callers == launch_ingress.unknown_callers &&
      launch_derived.null_managers == launch_ingress.null_managers &&
      launch_derived.misaligned_managers == launch_ingress.misaligned_managers &&
      launch_derived.overflowing_managers == launch_ingress.overflowing_managers &&
      launch_derived.unavailable_manager_globals ==
          launch_ingress.unavailable_manager_globals &&
      launch_derived.torn_manager_globals ==
          launch_ingress.torn_manager_globals &&
      launch_derived.manager_mismatches == launch_ingress.manager_mismatches &&
      launch_derived.unavailable_pre_level_ids ==
          launch_ingress.unavailable_pre_level_ids &&
      launch_derived.torn_pre_level_ids == launch_ingress.torn_pre_level_ids &&
      launch_derived.pre_level_id_mismatches ==
          launch_ingress.pre_level_id_mismatches &&
      launch_derived.unavailable_post_level_ids ==
          launch_ingress.unavailable_post_level_ids &&
      launch_derived.torn_post_level_ids == launch_ingress.torn_post_level_ids &&
      launch_derived.post_level_id_mismatches ==
          launch_ingress.post_level_id_mismatches &&
      launch_derived.unavailable_post_launch_flags ==
          launch_ingress.unavailable_post_launch_flags &&
      launch_derived.torn_post_launch_flags ==
          launch_ingress.torn_post_launch_flags &&
      launch_derived.post_launch_flag_mismatches ==
          launch_ingress.post_launch_flag_mismatches;
  const bool level_launch_provenance_equation_valid =
      impl_->level_launch_boundary_records <=
          impl_->level_launch_observations &&
      impl_->level_launch_terminal_drain_records ==
          impl_->level_launch_observations -
              impl_->level_launch_boundary_records;
  const bool level_launch_sequence_equation_valid =
      impl_->level_launch_observations == 0
          ? impl_->level_launch_first_sequence == 0 &&
                impl_->level_launch_last_sequence == 0
          : impl_->level_launch_first_sequence == 1 &&
                impl_->level_launch_last_sequence ==
                    impl_->level_launch_observations &&
                impl_->level_launch_zero_sequences == 0 &&
                impl_->level_launch_nonmonotonic_sequences == 0 &&
                impl_->level_launch_sequence_gaps == 0;
  const bool level_launch_attempt_arithmetic_valid =
      launch_prebind.replayed <=
          std::numeric_limits<std::uint64_t>::max() -
              launch_prebind.replay_failures &&
      launch_ingress.accepted <=
          std::numeric_limits<std::uint64_t>::max() -
              launch_ingress.dropped &&
      launch_ingress.accepted + launch_ingress.dropped <=
          std::numeric_limits<std::uint64_t>::max() -
              launch_ingress.rejected_closed;
  const std::uint64_t level_launch_replay_attempts =
      level_launch_attempt_arithmetic_valid
          ? launch_prebind.replayed + launch_prebind.replay_failures
          : std::numeric_limits<std::uint64_t>::max();
  const std::uint64_t level_launch_ingress_attempts =
      level_launch_attempt_arithmetic_valid
          ? launch_ingress.accepted + launch_ingress.dropped +
                launch_ingress.rejected_closed
          : 0;
  const bool level_launch_capture_ingress_equation_valid =
      level_launch_attempt_arithmetic_valid &&
      level_launch_ingress_attempts >= level_launch_replay_attempts &&
      exact_partition(
          launch_capture.returns,
          {launch_prebind.observed,
           level_launch_ingress_attempts - level_launch_replay_attempts,
           launch_capture.sink_faults});
  const bool level_launch_evidence_complete =
      level_launch_engaged && impl_->level_launch_terminal.has_value() &&
      level_launch_terminal.ingress_bound &&
      level_launch_terminal.ingress_closed &&
      level_launch_terminal.pending == 0 &&
      level_launch_capture_equation_valid &&
      level_launch_capture_ingress_equation_valid &&
      level_launch_prebind_observation_equation_valid &&
      level_launch_prebind_retention_equation_valid &&
      level_launch_prebind_integrity_report_valid &&
      level_launch_ingress_equation_valid &&
      level_launch_record_equation_valid &&
      level_launch_record_ingress_alignment_valid &&
      level_launch_provenance_equation_valid &&
      level_launch_sequence_equation_valid;
  const bool level_launch_evidence_clean =
      level_launch_evidence_complete && launch_capture.faults == 0 &&
      launch_capture.diagnostic_read_faults == 0 &&
      launch_capture.sink_faults == 0 && launch_ingress.dropped == 0 &&
      launch_ingress.rejected_closed == 0 &&
      launch_ingress.wrong_owner_drains == 0 &&
      launch_ingress.producer_owner_mismatches == 0 &&
      launch_ingress.unknown_callers == 0 &&
      launch_ingress.null_managers == 0 &&
      launch_ingress.misaligned_managers == 0 &&
      launch_ingress.overflowing_managers == 0 &&
      launch_ingress.unavailable_manager_globals == 0 &&
      launch_ingress.torn_manager_globals == 0 &&
      launch_ingress.manager_mismatches == 0 &&
      launch_ingress.unavailable_pre_level_ids == 0 &&
      launch_ingress.torn_pre_level_ids == 0 &&
      launch_ingress.pre_level_id_mismatches == 0 &&
      launch_ingress.unavailable_post_level_ids == 0 &&
      launch_ingress.torn_post_level_ids == 0 &&
      launch_ingress.post_level_id_mismatches == 0 &&
      launch_ingress.unavailable_post_launch_flags == 0 &&
      launch_ingress.torn_post_launch_flags == 0 &&
      launch_ingress.post_launch_flag_mismatches == 0 &&
      launch_prebind.overflow == 0 && launch_prebind.rejected_closed == 0 &&
      launch_prebind.replay_failures == 0 &&
      launch_prebind.shutdown_discards == 0 &&
      impl_->level_launch_record_cap_losses == 0 &&
      impl_->level_launch_unusable == 0 &&
      impl_->level_launch_contract_mismatches == 0;
  const auto followup_terminal =
      impl_->level_launch_followup_terminal.value_or(
          Impl::LevelLaunchFollowupTerminal{});
  const auto& followup_capture = followup_terminal.capture;
  const auto& followup_ingress = followup_terminal.ingress;
  const auto& followup_prebind = followup_terminal.prebind;
  const bool level_launch_followup_engaged =
      followup_capture.entries != 0 || followup_prebind.observed != 0 ||
      followup_ingress.submitted != 0 ||
      impl_->level_launch_followup_observations != 0;
  const bool level_launch_followup_capture_equation_valid =
      exact_partition(followup_capture.entries,
                      {followup_capture.returns, followup_capture.faults,
                       followup_capture.inflight}) &&
      exact_partition(followup_capture.original_calls,
                      {followup_capture.returns, followup_capture.faults,
                       followup_capture.inflight}) &&
      followup_capture.inflight == 0;
  const bool level_launch_followup_prebind_observation_equation_valid =
      exact_partition(followup_prebind.observed,
                      {followup_prebind.retained, followup_prebind.overflow,
                       followup_prebind.rejected_closed});
  const bool level_launch_followup_prebind_retention_equation_valid =
      exact_partition(followup_prebind.retained,
                      {followup_prebind.replayed,
                       followup_prebind.replay_failures,
                       followup_prebind.shutdown_discards,
                       followup_prebind.pending});
  const bool level_launch_followup_prebind_integrity_expected =
      level_launch_followup_prebind_observation_equation_valid &&
      level_launch_followup_prebind_retention_equation_valid &&
      followup_prebind.overflow == 0 &&
      followup_prebind.rejected_closed == 0 &&
      followup_prebind.replay_failures == 0 &&
      followup_prebind.shutdown_discards == 0;
  const bool level_launch_followup_prebind_integrity_report_valid =
      followup_prebind.integrity ==
      level_launch_followup_prebind_integrity_expected;
  const bool level_launch_followup_ingress_submitted_equation_valid =
      exact_partition(followup_ingress.submitted,
                      {followup_ingress.accepted, followup_ingress.dropped,
                       followup_ingress.rejected_closed});
  const bool level_launch_followup_ingress_retention_equation_valid =
      exact_partition(followup_ingress.accepted,
                      {followup_ingress.drained, followup_ingress.pending}) &&
      followup_terminal.pending == followup_ingress.pending;
  const bool level_launch_followup_ingress_integrity_expected =
      level_launch_followup_ingress_submitted_equation_valid &&
      level_launch_followup_ingress_retention_equation_valid &&
      followup_ingress.dropped == 0 &&
      followup_ingress.rejected_closed == 0;
  const bool level_launch_followup_ingress_integrity_report_valid =
      followup_ingress.integrity ==
      level_launch_followup_ingress_integrity_expected;
  const bool level_launch_followup_record_equation_valid =
      impl_->level_launch_followup_records <=
          impl_->level_launch_followup_observations &&
      impl_->level_launch_followup_record_cap_losses ==
          impl_->level_launch_followup_observations -
              impl_->level_launch_followup_records &&
      impl_->level_launch_followup_observations == followup_ingress.drained;
  const bool level_launch_followup_provenance_equation_valid =
      impl_->level_launch_followup_boundary_records <=
          impl_->level_launch_followup_observations &&
      impl_->level_launch_followup_terminal_drain_records ==
          impl_->level_launch_followup_observations -
              impl_->level_launch_followup_boundary_records;
  const bool level_launch_followup_sequence_equation_valid =
      impl_->level_launch_followup_observations == 0
          ? impl_->level_launch_followup_first_sequence == 0 &&
                impl_->level_launch_followup_last_sequence == 0
          : impl_->level_launch_followup_first_sequence == 1 &&
                impl_->level_launch_followup_last_sequence ==
                    impl_->level_launch_followup_observations &&
                impl_->level_launch_followup_zero_sequences == 0 &&
                impl_->level_launch_followup_nonmonotonic_sequences == 0 &&
                impl_->level_launch_followup_sequence_gaps == 0;
  const bool level_launch_followup_classification_alignment_valid =
      impl_->level_launch_followup_derived_operation_mismatches ==
          followup_ingress.operation_mismatches &&
      impl_->level_launch_followup_derived_structural_mismatches ==
          followup_ingress.structural_mismatches;
  const bool level_launch_followup_classification_equations_valid =
      exact_partition(impl_->level_launch_followup_observations,
                      {impl_->level_launch_followup_usable,
                       impl_->level_launch_followup_unusable}) &&
      exact_partition(impl_->level_launch_followup_observations,
                      {impl_->level_launch_followup_relation_same,
                       impl_->level_launch_followup_relation_changed,
                       impl_->level_launch_followup_relation_unavailable}) &&
      impl_->level_launch_followup_coherence_failures <=
          impl_->level_launch_followup_observations &&
      impl_->level_launch_followup_token_failures <=
          impl_->level_launch_followup_observations &&
      impl_->level_launch_followup_canonical_flag_failures <=
          impl_->level_launch_followup_observations;
  const bool level_launch_followup_attempt_arithmetic_valid =
      followup_prebind.replayed <=
      std::numeric_limits<std::uint64_t>::max() -
          followup_prebind.replay_failures;
  const auto level_launch_followup_replay_attempts =
      level_launch_followup_attempt_arithmetic_valid
          ? followup_prebind.replayed + followup_prebind.replay_failures
          : std::numeric_limits<std::uint64_t>::max();
  const bool level_launch_followup_capture_ingress_equation_valid =
      level_launch_followup_attempt_arithmetic_valid &&
      followup_ingress.submitted >= level_launch_followup_replay_attempts &&
      exact_partition(
          followup_capture.returns,
          {followup_prebind.observed,
           followup_ingress.submitted -
               level_launch_followup_replay_attempts,
           followup_capture.sink_faults});
  const bool level_launch_followup_evidence_complete =
      level_launch_followup_engaged &&
      impl_->level_launch_followup_terminal.has_value() &&
      followup_terminal.ingress_bound && followup_terminal.ingress_closed &&
      followup_terminal.pending == 0 &&
      level_launch_followup_capture_equation_valid &&
      level_launch_followup_capture_ingress_equation_valid &&
      level_launch_followup_prebind_observation_equation_valid &&
      level_launch_followup_prebind_retention_equation_valid &&
      level_launch_followup_prebind_integrity_report_valid &&
      level_launch_followup_ingress_submitted_equation_valid &&
      level_launch_followup_ingress_retention_equation_valid &&
      level_launch_followup_ingress_integrity_report_valid &&
      level_launch_followup_record_equation_valid &&
      level_launch_followup_provenance_equation_valid &&
      level_launch_followup_sequence_equation_valid &&
      level_launch_followup_classification_alignment_valid &&
      level_launch_followup_classification_equations_valid;
  const bool level_launch_followup_evidence_clean =
      level_launch_followup_evidence_complete &&
      followup_capture.faults == 0 &&
      followup_capture.diagnostic_read_faults == 0 &&
      followup_capture.sink_faults == 0 && followup_ingress.dropped == 0 &&
      followup_ingress.rejected_closed == 0 &&
      followup_ingress.wrong_owner_drains == 0 &&
      followup_ingress.producer_owner_mismatches == 0 &&
      followup_ingress.operation_mismatches == 0 &&
      followup_ingress.structural_mismatches == 0 &&
      followup_prebind.overflow == 0 &&
      followup_prebind.rejected_closed == 0 &&
      followup_prebind.replay_failures == 0 &&
      followup_prebind.shutdown_discards == 0 &&
      impl_->level_launch_followup_record_cap_losses == 0 &&
      impl_->level_launch_followup_unusable == 0 &&
      impl_->level_launch_followup_contract_mismatches == 0 &&
      impl_->level_launch_followup_relation_changed == 0 &&
      impl_->level_launch_followup_relation_unavailable == 0 &&
      impl_->level_launch_followup_coherence_failures == 0 &&
      impl_->level_launch_followup_token_failures == 0 &&
      impl_->level_launch_followup_canonical_flag_failures == 0;
  const auto core_terminal = impl_->level_launch_core_terminal.value_or(
      Impl::LevelLaunchCoreTerminal{});
  const auto& core_capture = core_terminal.capture;
  const auto& core_ingress = core_terminal.ingress;
  const auto& core_prebind = core_terminal.prebind;
  const bool level_launch_core_engaged =
      core_capture.entries != 0 || core_prebind.observed != 0 ||
      core_ingress.submitted != 0 || impl_->level_launch_core_observations != 0;
  const bool level_launch_core_capture_equation_valid =
      exact_partition(core_capture.entries,
                      {core_capture.returns, core_capture.faults,
                       core_capture.inflight}) &&
      exact_partition(core_capture.original_calls,
                      {core_capture.returns, core_capture.faults,
                       core_capture.inflight}) &&
      core_capture.inflight == 0;
  const bool level_launch_core_prebind_observation_equation_valid =
      exact_partition(core_prebind.observed,
                      {core_prebind.retained, core_prebind.overflow,
                       core_prebind.rejected_closed});
  const bool level_launch_core_prebind_retention_equation_valid =
      exact_partition(core_prebind.retained,
                      {core_prebind.replayed, core_prebind.replay_failures,
                       core_prebind.shutdown_discards,
                       core_prebind.pending});
  const bool level_launch_core_prebind_integrity_expected =
      level_launch_core_prebind_observation_equation_valid &&
      level_launch_core_prebind_retention_equation_valid &&
      core_prebind.overflow == 0 && core_prebind.rejected_closed == 0 &&
      core_prebind.replay_failures == 0 &&
      core_prebind.shutdown_discards == 0 &&
      core_prebind.unknown_callers == 0;
  const bool level_launch_core_prebind_integrity_report_valid =
      core_prebind.integrity == level_launch_core_prebind_integrity_expected;
  const bool level_launch_core_ingress_submitted_equation_valid =
      exact_partition(core_ingress.submitted,
                      {core_ingress.accepted, core_ingress.dropped,
                       core_ingress.rejected_closed});
  const bool level_launch_core_ingress_retention_equation_valid =
      exact_partition(core_ingress.accepted,
                      {core_ingress.drained, core_ingress.pending}) &&
      core_terminal.pending == core_ingress.pending;
  const bool level_launch_core_ingress_integrity_expected =
      level_launch_core_ingress_submitted_equation_valid &&
      level_launch_core_ingress_retention_equation_valid &&
      core_ingress.dropped == 0 && core_ingress.rejected_closed == 0 &&
      core_ingress.producer_owner_mismatches == 0 &&
      core_ingress.unknown_callers == 0;
  const bool level_launch_core_ingress_integrity_report_valid =
      core_ingress.integrity == level_launch_core_ingress_integrity_expected;
  const bool level_launch_core_record_equation_valid =
      impl_->level_launch_core_records <=
          impl_->level_launch_core_observations &&
      impl_->level_launch_core_record_cap_losses ==
          impl_->level_launch_core_observations -
              impl_->level_launch_core_records &&
      impl_->level_launch_core_observations == core_ingress.drained;
  const bool level_launch_core_provenance_equation_valid =
      impl_->level_launch_core_boundary_records <=
          impl_->level_launch_core_observations &&
      impl_->level_launch_core_terminal_drain_records ==
          impl_->level_launch_core_observations -
              impl_->level_launch_core_boundary_records;
  const bool level_launch_core_sequence_equation_valid =
      impl_->level_launch_core_observations == 0
          ? impl_->level_launch_core_first_sequence == 0 &&
                impl_->level_launch_core_last_sequence == 0
          : impl_->level_launch_core_first_sequence == 1 &&
                impl_->level_launch_core_last_sequence ==
                    impl_->level_launch_core_observations &&
                impl_->level_launch_core_zero_sequences == 0 &&
                impl_->level_launch_core_nonmonotonic_sequences == 0 &&
                impl_->level_launch_core_sequence_gaps == 0;
  std::uint64_t level_launch_core_caller_sum = 0;
  for (const auto count : impl_->level_launch_core_by_caller)
    level_launch_core_caller_sum += count;
  const bool level_launch_core_classification_equations_valid =
      level_launch_core_caller_sum == impl_->level_launch_core_observations &&
      exact_partition(impl_->level_launch_core_observations,
                      {impl_->level_launch_core_usable,
                       impl_->level_launch_core_unusable}) &&
      impl_->level_launch_core_by_caller[4] == core_ingress.unknown_callers;
  const bool level_launch_core_attempt_arithmetic_valid =
      core_prebind.replayed <=
      std::numeric_limits<std::uint64_t>::max() -
          core_prebind.replay_failures;
  const auto level_launch_core_replay_attempts =
      level_launch_core_attempt_arithmetic_valid
          ? core_prebind.replayed + core_prebind.replay_failures
          : std::numeric_limits<std::uint64_t>::max();
  const bool level_launch_core_capture_ingress_equation_valid =
      level_launch_core_attempt_arithmetic_valid &&
      core_ingress.submitted >= level_launch_core_replay_attempts &&
      exact_partition(
          core_capture.returns,
          {core_prebind.observed,
           core_ingress.submitted - level_launch_core_replay_attempts,
           core_capture.sink_faults});
  const bool level_launch_core_evidence_complete =
      level_launch_core_engaged &&
      impl_->level_launch_core_terminal.has_value() &&
      core_terminal.ingress_bound && core_terminal.ingress_closed &&
      core_terminal.pending == 0 &&
      level_launch_core_capture_equation_valid &&
      level_launch_core_capture_ingress_equation_valid &&
      level_launch_core_prebind_observation_equation_valid &&
      level_launch_core_prebind_retention_equation_valid &&
      level_launch_core_prebind_integrity_report_valid &&
      level_launch_core_ingress_submitted_equation_valid &&
      level_launch_core_ingress_retention_equation_valid &&
      level_launch_core_ingress_integrity_report_valid &&
      level_launch_core_record_equation_valid &&
      level_launch_core_provenance_equation_valid &&
      level_launch_core_sequence_equation_valid &&
      level_launch_core_classification_equations_valid;
  const bool level_launch_core_evidence_clean =
      level_launch_core_evidence_complete && core_capture.faults == 0 &&
      core_capture.sink_faults == 0 && core_ingress.dropped == 0 &&
      core_ingress.rejected_closed == 0 &&
      core_ingress.wrong_owner_drains == 0 &&
      core_ingress.producer_owner_mismatches == 0 &&
      core_ingress.unknown_callers == 0 && core_prebind.overflow == 0 &&
      core_prebind.rejected_closed == 0 &&
      core_prebind.replay_failures == 0 &&
      core_prebind.shutdown_discards == 0 &&
      core_prebind.unknown_callers == 0 &&
      impl_->level_launch_core_record_cap_losses == 0 &&
      impl_->level_launch_core_unusable == 0 &&
      impl_->level_launch_core_contract_mismatches == 0;
  const auto predicate_terminal =
      impl_->level_launch_predicate_shape_terminal.value_or(
          Impl::LevelLaunchPredicateShapeTerminal{});
  const auto& predicate_capture = predicate_terminal.capture;
  const auto& predicate_ingress = predicate_terminal.ingress;
  const auto& predicate_prebind = predicate_terminal.prebind;
  const bool level_launch_predicate_shape_engaged =
      predicate_capture.scopes_admitted != 0 ||
      predicate_prebind.observed != 0 || predicate_ingress.submitted != 0 ||
      impl_->level_launch_predicate_shape_observations != 0;
  const bool level_launch_predicate_shape_capture_equation_valid =
      predicate_capture.scopes_admitted ==
          predicate_capture.scopes_closed_normal +
              predicate_capture.scopes_discarded_fault +
              predicate_terminal.capture_active_depth &&
      predicate_capture.scopes_closed_normal ==
          predicate_capture.records_published +
              predicate_capture.records_rejected;
  const bool level_launch_predicate_shape_ingress_submitted_equation_valid =
      predicate_ingress.submitted == predicate_ingress.accepted +
                                         predicate_ingress.full +
                                         predicate_ingress.rejected_closed;
  const bool level_launch_predicate_shape_ingress_retention_equation_valid =
      predicate_ingress.accepted ==
      predicate_ingress.drained + predicate_ingress.pending;
  const bool level_launch_predicate_shape_ingress_integrity_report_valid =
      predicate_ingress.integrity ==
      level_launch_predicate_shape_ingress_retention_equation_valid;
  const bool level_launch_predicate_shape_prebind_observation_equation_valid =
      predicate_prebind.observed == predicate_prebind.retained +
                                        predicate_prebind.full +
                                        predicate_prebind.rejected_closed;
  const bool level_launch_predicate_shape_prebind_retention_equation_valid =
      predicate_prebind.retained == predicate_prebind.replayed +
                                        predicate_prebind.replay_failures +
                                        predicate_prebind.pending;
  const bool level_launch_predicate_shape_prebind_integrity_report_valid =
      predicate_prebind.integrity ==
      (predicate_prebind.observed == predicate_prebind.retained +
                                         predicate_prebind.full +
                                         predicate_prebind.rejected_closed) &&
      predicate_prebind.integrity ==
          (predicate_prebind.retained == predicate_prebind.replayed +
                                             predicate_prebind.replay_failures +
                                             predicate_prebind.pending);
  const bool level_launch_predicate_shape_record_equation_valid =
      impl_->level_launch_predicate_shape_records +
              impl_->level_launch_predicate_shape_record_cap_losses ==
          predicate_ingress.drained &&
      impl_->level_launch_predicate_shape_observations ==
          predicate_ingress.drained;
  const bool level_launch_predicate_shape_transport_alignment_valid =
      impl_->level_launch_predicate_shape_poisoned ==
          predicate_ingress.poisoned &&
      impl_->level_launch_predicate_shape_producer_mismatches ==
          predicate_ingress.producer_mismatches;
  const bool level_launch_predicate_shape_path_equation_valid =
      exact_partition(impl_->level_launch_predicate_shape_observations,
                      {impl_->level_launch_predicate_shape_paths[0],
                       impl_->level_launch_predicate_shape_paths[1]});
  const bool level_launch_predicate_shape_early_shape_equation_valid =
      exact_partition(impl_->level_launch_predicate_shape_observations,
                      {impl_->level_launch_predicate_shape_early_shapes[0],
                       impl_->level_launch_predicate_shape_early_shapes[1],
                       impl_->level_launch_predicate_shape_early_shapes[2],
                       impl_->level_launch_predicate_shape_early_shapes[3],
                       impl_->level_launch_predicate_shape_early_shapes[4]});
  const auto predicate_post_returned =
      impl_->level_launch_predicate_shape_post_shapes[0] +
      impl_->level_launch_predicate_shape_post_shapes[1] +
      impl_->level_launch_predicate_shape_post_shapes[2] +
      impl_->level_launch_predicate_shape_post_shapes[3] +
      impl_->level_launch_predicate_shape_post_shapes[4];
  const bool level_launch_predicate_shape_post_shape_equation_valid =
      predicate_post_returned ==
      impl_->level_launch_predicate_shape_paths[1];
  const bool level_launch_predicate_shape_sequence_equation_valid =
      impl_->level_launch_predicate_shape_observations == 0
          ? impl_->level_launch_predicate_shape_first_sequence == 0 &&
                impl_->level_launch_predicate_shape_last_sequence == 0
          : impl_->level_launch_predicate_shape_first_sequence == 1 &&
                impl_->level_launch_predicate_shape_last_sequence ==
                    impl_->level_launch_predicate_shape_observations &&
                impl_->level_launch_predicate_shape_zero_sequences == 0 &&
                impl_->level_launch_predicate_shape_nonmonotonic_sequences == 0 &&
                impl_->level_launch_predicate_shape_sequence_gaps == 0;
  // In a fault-free capture each normally closed transaction contributes one
  // early call and EarlyThenPost contributes exactly one additional call.
  // Unrelated calls are deliberately excluded by the capture contract.
  const bool level_launch_predicate_shape_calls_observed_equation_valid =
      predicate_capture.calls_observed ==
      predicate_capture.scopes_closed_normal +
          impl_->level_launch_predicate_shape_paths[1];
  const bool level_launch_predicate_shape_evidence_complete =
      level_launch_predicate_shape_engaged &&
      impl_->level_launch_predicate_shape_terminal.has_value() &&
      predicate_terminal.ingress_bound && predicate_terminal.ingress_closed &&
      predicate_terminal.capture_active_depth == 0 &&
      predicate_ingress.pending == 0 &&
      predicate_prebind.pending == 0 &&
      level_launch_predicate_shape_capture_equation_valid &&
      level_launch_predicate_shape_ingress_submitted_equation_valid &&
      level_launch_predicate_shape_ingress_retention_equation_valid &&
      level_launch_predicate_shape_ingress_integrity_report_valid &&
      level_launch_predicate_shape_prebind_observation_equation_valid &&
      level_launch_predicate_shape_prebind_retention_equation_valid &&
      level_launch_predicate_shape_prebind_integrity_report_valid &&
      level_launch_predicate_shape_record_equation_valid &&
      level_launch_predicate_shape_transport_alignment_valid &&
      level_launch_predicate_shape_path_equation_valid &&
      level_launch_predicate_shape_early_shape_equation_valid &&
      level_launch_predicate_shape_post_shape_equation_valid &&
      level_launch_predicate_shape_sequence_equation_valid;
  const bool level_launch_predicate_shape_evidence_clean =
      level_launch_predicate_shape_evidence_complete &&
      predicate_capture.scopes_rejected_capacity == 0 &&
      predicate_capture.scopes_discarded_fault == 0 &&
      predicate_capture.duplicate_faults == 0 &&
      predicate_capture.order_faults == 0 &&
      predicate_capture.records_rejected == 0 && predicate_ingress.full == 0 &&
      predicate_ingress.rejected_closed == 0 &&
      predicate_ingress.wrong_owner_drains == 0 &&
      predicate_ingress.producer_mismatches == 0 &&
      predicate_ingress.poisoned == 0 && predicate_prebind.full == 0 &&
      predicate_prebind.rejected_closed == 0 &&
      predicate_prebind.replay_failures == 0 &&
      impl_->level_launch_predicate_shape_record_cap_losses == 0 &&
      impl_->level_launch_predicate_shape_contract_mismatches == 0 &&
      impl_->level_launch_predicate_shape_poisoned == 0 &&
      impl_->level_launch_predicate_shape_early_shapes[4] == 0 &&
      impl_->level_launch_predicate_shape_post_shapes[4] == 0 &&
      level_launch_predicate_shape_calls_observed_equation_valid;
  const auto transfer_terminal =
      impl_->manager_slot_transfer_terminal.value_or(
          Impl::ManagerSlotTransferTerminal{});
  const auto& transfer_capture = transfer_terminal.capture;
  const auto& transfer_ingress = transfer_terminal.ingress;
  const auto& transfer_prebind = transfer_terminal.prebind;
  const bool manager_slot_transfer_engaged =
      transfer_capture.calls != 0 || transfer_prebind.observed != 0 ||
      transfer_ingress.submitted != 0 ||
      impl_->manager_slot_transfer_observations != 0;
  const bool manager_slot_transfer_capture_lifecycle_equation_valid =
      transfer_capture.calls == transfer_capture.original_attempts &&
      transfer_capture.original_attempts ==
          transfer_capture.original_returns + transfer_capture.original_faults &&
      transfer_capture.original_returns ==
          transfer_capture.records_published + transfer_capture.records_rejected;
  const bool manager_slot_transfer_capture_bucket_equations_valid =
      exact_partition(transfer_capture.calls,
                      {transfer_capture.known_callers,
                       transfer_capture.unknown_callers}) &&
      exact_partition(transfer_capture.calls,
                      {transfer_capture.pre_coherent,
                       transfer_capture.pre_unavailable,
                       transfer_capture.pre_torn}) &&
      exact_partition(transfer_capture.original_returns,
                      {transfer_capture.post_coherent,
                       transfer_capture.post_unavailable,
                       transfer_capture.post_torn});
  const bool manager_slot_transfer_ingress_admission_equation_valid =
      exact_partition(transfer_ingress.submitted,
                      {transfer_ingress.accepted, transfer_ingress.full,
                       transfer_ingress.rejected_closed});
  const bool manager_slot_transfer_ingress_retention_equation_valid =
      transfer_ingress.accepted ==
      transfer_ingress.drained + transfer_ingress.pending;
  const bool manager_slot_transfer_ingress_integrity_report_valid =
      transfer_ingress.admission_integrity ==
          manager_slot_transfer_ingress_admission_equation_valid &&
      transfer_ingress.retention_integrity ==
          manager_slot_transfer_ingress_retention_equation_valid;
  const bool manager_slot_transfer_prebind_admission_equation_valid =
      exact_partition(transfer_prebind.observed,
                      {transfer_prebind.retained, transfer_prebind.full,
                       transfer_prebind.rejected_closed});
  const bool manager_slot_transfer_prebind_retention_equation_valid =
      transfer_prebind.retained ==
      transfer_prebind.replayed + transfer_prebind.replay_failures +
          transfer_prebind.shutdown_discards + transfer_prebind.pending;
  const bool manager_slot_transfer_prebind_integrity_report_valid =
      transfer_prebind.admission_integrity ==
          manager_slot_transfer_prebind_admission_equation_valid &&
      transfer_prebind.retention_integrity ==
          manager_slot_transfer_prebind_retention_equation_valid;
  const bool manager_slot_transfer_record_equation_valid =
      impl_->manager_slot_transfer_observations == transfer_ingress.drained &&
      impl_->manager_slot_transfer_records +
              impl_->manager_slot_transfer_record_cap_losses ==
          impl_->manager_slot_transfer_observations;
  const bool manager_slot_transfer_classification_equations_valid =
      exact_partition(impl_->manager_slot_transfer_observations,
                      {impl_->manager_slot_transfer_callers[0],
                       impl_->manager_slot_transfer_callers[1],
                       impl_->manager_slot_transfer_callers[2],
                       impl_->manager_slot_transfer_callers[3]}) &&
      exact_partition(impl_->manager_slot_transfer_observations,
                      {impl_->manager_slot_transfer_managers[0],
                       impl_->manager_slot_transfer_managers[1],
                       impl_->manager_slot_transfer_managers[2],
                       impl_->manager_slot_transfer_managers[3]}) &&
      exact_partition(impl_->manager_slot_transfer_observations,
                      {impl_->manager_slot_transfer_pre_reads[0],
                       impl_->manager_slot_transfer_pre_reads[1],
                       impl_->manager_slot_transfer_pre_reads[2]}) &&
      exact_partition(impl_->manager_slot_transfer_observations,
                      {impl_->manager_slot_transfer_post_reads[0],
                       impl_->manager_slot_transfer_post_reads[1],
                       impl_->manager_slot_transfer_post_reads[2]}) &&
      exact_partition(impl_->manager_slot_transfer_observations,
                      {impl_->manager_slot_transfer_relations[0],
                       impl_->manager_slot_transfer_relations[1],
                       impl_->manager_slot_transfer_relations[2]}) &&
      exact_partition(impl_->manager_slot_transfer_observations,
                      {impl_->manager_slot_transfer_usable,
                       impl_->manager_slot_transfer_unusable});
  const bool manager_slot_transfer_transport_alignment_valid =
      impl_->manager_slot_transfer_poisoned == transfer_ingress.poisoned &&
      impl_->manager_slot_transfer_producer_mismatches ==
          transfer_ingress.producer_mismatches &&
      impl_->manager_slot_transfer_unusable == transfer_ingress.unusable;
  const bool manager_slot_transfer_sequence_equation_valid =
      impl_->manager_slot_transfer_observations == 0
          ? impl_->manager_slot_transfer_first_sequence == 0 &&
                impl_->manager_slot_transfer_last_sequence == 0 &&
                impl_->manager_slot_transfer_zero_sequences == 0 &&
                impl_->manager_slot_transfer_nonmonotonic_sequences == 0 &&
                impl_->manager_slot_transfer_sequence_gaps == 0
          : impl_->manager_slot_transfer_first_sequence == 1 &&
                impl_->manager_slot_transfer_last_sequence ==
                    impl_->manager_slot_transfer_observations &&
                impl_->manager_slot_transfer_zero_sequences == 0 &&
                impl_->manager_slot_transfer_nonmonotonic_sequences == 0 &&
                impl_->manager_slot_transfer_sequence_gaps == 0;
  const bool manager_slot_transfer_lifecycle_equation_valid =
      transfer_prebind.replayed <= transfer_ingress.accepted &&
      transfer_capture.records_published ==
          transfer_prebind.retained + transfer_ingress.accepted -
              transfer_prebind.replayed;
  const bool manager_slot_transfer_evidence_complete =
      manager_slot_transfer_engaged &&
      impl_->manager_slot_transfer_terminal.has_value() &&
      transfer_terminal.ingress_bound && transfer_ingress.closed &&
      transfer_prebind.closed && transfer_capture.original_inflight == 0 &&
      transfer_ingress.pending == 0 && transfer_prebind.pending == 0 &&
      manager_slot_transfer_capture_lifecycle_equation_valid &&
      manager_slot_transfer_capture_bucket_equations_valid &&
      manager_slot_transfer_ingress_admission_equation_valid &&
      manager_slot_transfer_ingress_retention_equation_valid &&
      manager_slot_transfer_ingress_integrity_report_valid &&
      manager_slot_transfer_prebind_admission_equation_valid &&
      manager_slot_transfer_prebind_retention_equation_valid &&
      manager_slot_transfer_prebind_integrity_report_valid &&
      manager_slot_transfer_record_equation_valid &&
      manager_slot_transfer_classification_equations_valid &&
      manager_slot_transfer_transport_alignment_valid &&
      manager_slot_transfer_sequence_equation_valid &&
      manager_slot_transfer_lifecycle_equation_valid;
  const bool manager_slot_transfer_evidence_clean =
      manager_slot_transfer_evidence_complete &&
      transfer_capture.original_faults == 0 &&
      transfer_capture.sink_faults == 0 &&
      transfer_capture.records_rejected == 0 &&
      transfer_capture.unknown_callers == 0 && transfer_ingress.full == 0 &&
      transfer_ingress.rejected_closed == 0 &&
      transfer_ingress.wrong_owner_drains == 0 &&
      transfer_ingress.producer_mismatches == 0 &&
      transfer_ingress.poisoned == 0 && transfer_ingress.unusable == 0 &&
      transfer_prebind.full == 0 && transfer_prebind.rejected_closed == 0 &&
      transfer_prebind.replay_failures == 0 &&
      transfer_prebind.shutdown_discards == 0 &&
      impl_->manager_slot_transfer_record_cap_losses == 0 &&
      impl_->manager_slot_transfer_contract_mismatches == 0;
  const bool manager_slot_transfer_capture_equation_valid =
      manager_slot_transfer_capture_lifecycle_equation_valid &&
      manager_slot_transfer_capture_bucket_equations_valid;
  const bool manager_slot_transfer_prebind_observation_equation_valid =
      manager_slot_transfer_prebind_admission_equation_valid;
  const bool manager_slot_transfer_ingress_submitted_equation_valid =
      manager_slot_transfer_ingress_admission_equation_valid;
  const bool manager_slot_transfer_bucket_equations_valid =
      manager_slot_transfer_classification_equations_valid;
  const auto restart_terminal = impl_->restart_level_v57_terminal.value_or(
      Impl::RestartLevelV57Terminal{});
  const auto& restart_capture = restart_terminal.capture;
  const auto& restart_ingress = restart_terminal.ingress;
  const auto& restart_prebind = restart_terminal.prebind;
  const bool restart_level_v57_engaged =
      restart_capture.outer_calls != 0 || restart_capture.scopes_requested != 0 ||
      restart_capture.consumer_calls != 0 || restart_prebind.observed != 0 ||
      restart_ingress.submitted != 0 ||
      impl_->restart_level_v57_observations != 0;
  const bool restart_level_v57_outer_equation_valid =
      exact_partition(restart_capture.outer_calls,
                      {restart_capture.outer_qualified,
                       restart_capture.outer_unqualified}) &&
      restart_capture.outer_calls == restart_capture.outer_original_attempts &&
      restart_capture.outer_original_attempts ==
          restart_capture.outer_original_returns +
              restart_capture.outer_original_faults &&
      restart_capture.outer_original_inflight == 0;
  const bool restart_level_v57_scope_equation_valid =
      restart_capture.outer_qualified == restart_capture.scopes_requested &&
      restart_capture.scopes_requested ==
          restart_capture.scopes_admitted +
              restart_capture.scopes_rejected_capacity &&
      restart_capture.scopes_admitted ==
          restart_capture.scopes_closed_normal +
              restart_capture.scopes_discarded_fault +
              restart_terminal.active_depth &&
      restart_capture.scopes_closed_normal ==
          restart_capture.records_published +
              restart_capture.records_rejected;
  const bool restart_level_v57_barrier_equation_valid =
      restart_capture.correlation_barriers_entered ==
          restart_capture.correlation_barriers_exited &&
      restart_capture.correlation_overflow_entered ==
          restart_capture.correlation_overflow_exited &&
      restart_capture.correlation_overflow_depth == 0;
  const bool restart_level_v57_consumer_equation_valid =
      restart_capture.consumer_original_attempts ==
          restart_capture.consumer_original_returns +
              restart_capture.consumer_original_faults &&
      restart_capture.consumer_original_returns ==
          restart_capture.consumer_calls &&
      restart_capture.consumer_original_inflight == 0 &&
      exact_partition(restart_capture.consumer_calls,
                      {restart_capture.consumer_observed,
                       restart_capture.consumer_unrelated_lr_ignored,
                       restart_capture.consumer_outside_scope_ignored,
                       restart_capture.consumer_foreign_ignored,
                       restart_capture.consumer_calls_suppressed});
  const bool restart_level_v57_ingress_admission_equation_valid =
      exact_partition(restart_ingress.submitted,
                      {restart_ingress.accepted, restart_ingress.full,
                       restart_ingress.rejected_closed});
  const bool restart_level_v57_ingress_retention_equation_valid =
      restart_ingress.accepted ==
          restart_ingress.drained + restart_ingress.pending;
  const bool restart_level_v57_ingress_integrity_report_valid =
      restart_ingress.admission_integrity ==
          restart_level_v57_ingress_admission_equation_valid &&
      restart_ingress.retention_integrity ==
          restart_level_v57_ingress_retention_equation_valid;
  const bool restart_level_v57_prebind_admission_equation_valid =
      exact_partition(restart_prebind.observed,
                      {restart_prebind.retained, restart_prebind.full,
                       restart_prebind.rejected_closed});
  const bool restart_level_v57_prebind_retention_equation_valid =
      restart_prebind.retained ==
          restart_prebind.replayed + restart_prebind.replay_failures +
              restart_prebind.shutdown_discards + restart_prebind.pending;
  const bool restart_level_v57_prebind_integrity_report_valid =
      restart_prebind.admission_integrity ==
          restart_level_v57_prebind_admission_equation_valid &&
      restart_prebind.retention_integrity ==
          restart_level_v57_prebind_retention_equation_valid;
  const bool restart_level_v57_record_equation_valid =
      impl_->restart_level_v57_observations == restart_ingress.drained &&
      impl_->restart_level_v57_records +
              impl_->restart_level_v57_record_cap_losses ==
          impl_->restart_level_v57_observations;
  const bool restart_level_v57_path_equation_valid =
      exact_partition(impl_->restart_level_v57_observations,
                      {impl_->restart_level_v57_paths[0],
                       impl_->restart_level_v57_paths[1]}) &&
      exact_partition(impl_->restart_level_v57_observations,
                      {impl_->restart_level_v57_usable,
                       impl_->restart_level_v57_unusable});
  const bool restart_level_v57_transport_alignment_valid =
      impl_->restart_level_v57_poisoned == restart_ingress.poisoned &&
      impl_->restart_level_v57_producer_mismatches ==
          restart_ingress.producer_mismatches &&
      impl_->restart_level_v57_unusable == restart_ingress.unusable;
  const bool restart_level_v57_sequence_equation_valid =
      impl_->restart_level_v57_observations == 0
          ? impl_->restart_level_v57_first_sequence == 0 &&
                impl_->restart_level_v57_last_sequence == 0 &&
                impl_->restart_level_v57_zero_sequences == 0 &&
                impl_->restart_level_v57_nonmonotonic_sequences == 0 &&
                impl_->restart_level_v57_sequence_gaps == 0
          : impl_->restart_level_v57_first_sequence == 1 &&
                impl_->restart_level_v57_last_sequence ==
                    impl_->restart_level_v57_observations &&
                impl_->restart_level_v57_zero_sequences == 0 &&
                impl_->restart_level_v57_nonmonotonic_sequences == 0 &&
                impl_->restart_level_v57_sequence_gaps == 0;
  const bool restart_level_v57_lifecycle_equation_valid =
      restart_prebind.replayed <= restart_ingress.accepted &&
      restart_capture.records_published ==
          restart_prebind.retained + restart_ingress.accepted -
              restart_prebind.replayed &&
      restart_capture.records_rejected ==
          restart_prebind.full + restart_prebind.rejected_closed +
              restart_ingress.full + restart_ingress.rejected_closed;
  const bool restart_level_v57_evidence_complete =
      restart_level_v57_engaged &&
      impl_->restart_level_v57_terminal.has_value() &&
      restart_terminal.ingress_bound && restart_ingress.closed &&
      restart_prebind.closed && restart_terminal.active_depth == 0 &&
      restart_ingress.pending == 0 && restart_prebind.pending == 0 &&
      restart_level_v57_outer_equation_valid &&
      restart_level_v57_scope_equation_valid &&
      restart_level_v57_barrier_equation_valid &&
      restart_level_v57_consumer_equation_valid &&
      restart_level_v57_ingress_admission_equation_valid &&
      restart_level_v57_ingress_retention_equation_valid &&
      restart_level_v57_ingress_integrity_report_valid &&
      restart_level_v57_prebind_admission_equation_valid &&
      restart_level_v57_prebind_retention_equation_valid &&
      restart_level_v57_prebind_integrity_report_valid &&
      restart_level_v57_record_equation_valid &&
      restart_level_v57_path_equation_valid &&
      restart_level_v57_transport_alignment_valid &&
      restart_level_v57_sequence_equation_valid &&
      restart_level_v57_lifecycle_equation_valid;
  const bool restart_level_v57_evidence_clean =
      restart_level_v57_evidence_complete &&
      restart_capture.scopes_rejected_capacity == 0 &&
      restart_capture.scopes_discarded_fault == 0 &&
      restart_capture.correlation_overflow_entered == 0 &&
      restart_capture.duplicate_faults == 0 &&
      restart_capture.outer_original_faults == 0 &&
      restart_capture.consumer_original_faults == 0 &&
      restart_capture.records_rejected == 0 && restart_ingress.full == 0 &&
      restart_ingress.rejected_closed == 0 &&
      restart_ingress.wrong_owner_drains == 0 &&
      restart_ingress.producer_mismatches == 0 &&
      restart_ingress.poisoned == 0 && restart_ingress.unusable == 0 &&
      restart_prebind.full == 0 && restart_prebind.rejected_closed == 0 &&
      restart_prebind.replay_failures == 0 &&
      restart_prebind.shutdown_discards == 0 &&
      impl_->restart_level_v57_record_cap_losses == 0 &&
      impl_->restart_level_v57_contract_mismatches == 0;
  const auto bail_terminal = impl_->notify_bail_done_v58_terminal.value_or(
      Impl::NotifyBailDoneV58Terminal{});
  const auto& bail_capture = bail_terminal.capture;
  const auto& bail_ingress = bail_terminal.ingress;
  const auto& bail_prebind = bail_terminal.prebind;
  const bool notify_bail_done_v58_engaged =
      bail_capture.calls != 0 || bail_prebind.observed != 0 ||
      bail_ingress.submitted != 0 || impl_->notify_bail_done_v58_observations != 0;
  const bool notify_bail_done_v58_capture_equation_valid =
      bail_capture.calls == bail_capture.original_attempts &&
      exact_partition(bail_capture.calls,
                      {bail_capture.expected_direct, bail_capture.other_callers}) &&
      exact_partition(bail_capture.calls,
                      {bail_capture.input_r3_zero, bail_capture.input_r3_nonzero}) &&
      exact_partition(bail_capture.calls,
                      {bail_capture.script_zero, bail_capture.script_nonzero}) &&
      bail_capture.original_attempts ==
          bail_capture.original_returns + bail_capture.original_faults &&
      bail_capture.original_inflight == 0 &&
      exact_partition(bail_capture.original_returns,
                      {bail_capture.return_exact_one, bail_capture.return_other}) &&
      bail_capture.original_returns ==
          bail_capture.records_published + bail_capture.records_rejected;
  const bool notify_bail_done_v58_ingress_admission_equation_valid =
      exact_partition(bail_ingress.submitted,
                      {bail_ingress.accepted, bail_ingress.full,
                       bail_ingress.rejected_closed});
  const bool notify_bail_done_v58_ingress_retention_equation_valid =
      bail_ingress.accepted == bail_ingress.drained + bail_ingress.pending;
  const bool notify_bail_done_v58_ingress_integrity_report_valid =
      bail_ingress.admission_integrity ==
          notify_bail_done_v58_ingress_admission_equation_valid &&
      bail_ingress.retention_integrity ==
          notify_bail_done_v58_ingress_retention_equation_valid;
  const bool notify_bail_done_v58_prebind_admission_equation_valid =
      exact_partition(bail_prebind.observed,
                      {bail_prebind.retained, bail_prebind.full,
                       bail_prebind.rejected_closed});
  const bool notify_bail_done_v58_prebind_retention_equation_valid =
      bail_prebind.retained == bail_prebind.replayed +
          bail_prebind.replay_failures + bail_prebind.shutdown_discards +
          bail_prebind.pending;
  const bool notify_bail_done_v58_prebind_integrity_report_valid =
      bail_prebind.admission_integrity ==
          notify_bail_done_v58_prebind_admission_equation_valid &&
      bail_prebind.retention_integrity ==
          notify_bail_done_v58_prebind_retention_equation_valid;
  const bool notify_bail_done_v58_record_equation_valid =
      impl_->notify_bail_done_v58_observations == bail_ingress.drained &&
      impl_->notify_bail_done_v58_records +
              impl_->notify_bail_done_v58_record_cap_losses ==
          impl_->notify_bail_done_v58_observations;
  const bool notify_bail_done_v58_bucket_equations_valid =
      exact_partition(impl_->notify_bail_done_v58_observations,
                      {impl_->notify_bail_done_v58_callers[0], impl_->notify_bail_done_v58_callers[1]}) &&
      exact_partition(impl_->notify_bail_done_v58_observations,
                      {impl_->notify_bail_done_v58_inputs[0], impl_->notify_bail_done_v58_inputs[1]}) &&
      exact_partition(impl_->notify_bail_done_v58_observations,
                      {impl_->notify_bail_done_v58_scripts[0], impl_->notify_bail_done_v58_scripts[1]}) &&
      exact_partition(impl_->notify_bail_done_v58_observations,
                      {impl_->notify_bail_done_v58_returns[0], impl_->notify_bail_done_v58_returns[1]}) &&
      exact_partition(impl_->notify_bail_done_v58_observations,
                      {impl_->notify_bail_done_v58_usable, impl_->notify_bail_done_v58_unusable});
  const bool notify_bail_done_v58_transport_alignment_valid =
      impl_->notify_bail_done_v58_producer_mismatches ==
          bail_ingress.producer_mismatches &&
      impl_->notify_bail_done_v58_unusable == bail_ingress.unusable;
  const bool notify_bail_done_v58_sequence_equation_valid =
      impl_->notify_bail_done_v58_observations == 0
          ? impl_->notify_bail_done_v58_first_sequence == 0 &&
                impl_->notify_bail_done_v58_last_sequence == 0 &&
                impl_->notify_bail_done_v58_zero_sequences == 0 &&
                impl_->notify_bail_done_v58_nonmonotonic_sequences == 0 &&
                impl_->notify_bail_done_v58_sequence_gaps == 0
          : impl_->notify_bail_done_v58_first_sequence == 1 &&
                impl_->notify_bail_done_v58_last_sequence ==
                    impl_->notify_bail_done_v58_observations &&
                impl_->notify_bail_done_v58_zero_sequences == 0 &&
                impl_->notify_bail_done_v58_nonmonotonic_sequences == 0 &&
                impl_->notify_bail_done_v58_sequence_gaps == 0;
  const bool notify_bail_done_v58_lifecycle_equation_valid =
      bail_prebind.replayed <= bail_ingress.accepted &&
      bail_capture.records_published == bail_prebind.retained +
          bail_ingress.accepted - bail_prebind.replayed &&
      bail_capture.records_rejected == bail_prebind.full +
          bail_prebind.rejected_closed + bail_ingress.full +
          bail_ingress.rejected_closed;
  const bool notify_bail_done_v58_evidence_complete =
      notify_bail_done_v58_engaged &&
      impl_->notify_bail_done_v58_terminal.has_value() &&
      bail_terminal.ingress_bound && bail_ingress.closed && bail_prebind.closed &&
      bail_ingress.pending == 0 && bail_prebind.pending == 0 &&
      notify_bail_done_v58_capture_equation_valid &&
      notify_bail_done_v58_ingress_admission_equation_valid &&
      notify_bail_done_v58_ingress_retention_equation_valid &&
      notify_bail_done_v58_ingress_integrity_report_valid &&
      notify_bail_done_v58_prebind_admission_equation_valid &&
      notify_bail_done_v58_prebind_retention_equation_valid &&
      notify_bail_done_v58_prebind_integrity_report_valid &&
      notify_bail_done_v58_record_equation_valid &&
      notify_bail_done_v58_bucket_equations_valid &&
      notify_bail_done_v58_transport_alignment_valid &&
      notify_bail_done_v58_sequence_equation_valid &&
      notify_bail_done_v58_lifecycle_equation_valid;
  const bool notify_bail_done_v58_evidence_clean =
      notify_bail_done_v58_evidence_complete &&
      bail_capture.original_faults == 0 && bail_capture.sink_faults == 0 &&
      bail_capture.records_rejected == 0 && bail_ingress.full == 0 &&
      bail_ingress.rejected_closed == 0 && bail_ingress.wrong_owner_drains == 0 &&
      bail_ingress.producer_mismatches == 0 && bail_ingress.unusable == 0 &&
      bail_prebind.full == 0 && bail_prebind.rejected_closed == 0 &&
      bail_prebind.replay_failures == 0 && bail_prebind.shutdown_discards == 0 &&
      impl_->notify_bail_done_v58_record_cap_losses == 0 &&
      impl_->notify_bail_done_v58_contract_mismatches == 0;
  const auto allocator_terminal = impl_->allocator_reuse_v63_terminal.value_or(
      Impl::AllocatorReuseV63Terminal{});
  const auto &allocator_bridge = allocator_terminal.bridge;
  const auto &allocator_sidecar = allocator_terminal.sidecar;
  const auto registry_terminal = impl_->viewport_registry_v59_terminal.value_or(
      Impl::ViewportRegistryV59Terminal{});
  const auto& registry_bridge = registry_terminal.bridge;
  const auto& registry_ingress = registry_terminal.ingress;
  const auto& registry_relation = registry_terminal.relation_census;
  const auto& registry_generation_tuple =
      registry_terminal.generation_tuple_census;
  const auto& registry_prebind = registry_terminal.prebind;
  const bool viewport_registry_v59_engaged =
      registry_bridge.observations != 0 || registry_bridge.usable_insertions != 0 ||
      registry_bridge.unusable_observations != 0 || registry_bridge.prebind_attempts != 0 ||
      registry_bridge.direct_ingress_attempts != 0 || registry_bridge.transport_accepts != 0 ||
      registry_bridge.transport_rejections != 0 || registry_bridge.collector_batches != 0 ||
      registry_bridge.collector_candidates != 0 || registry_prebind.observed_batches != 0 ||
      registry_prebind.observed != 0 || registry_prebind.retained != 0 ||
      registry_prebind.replayed != 0 || registry_prebind.replay_failures != 0 ||
      registry_prebind.replay_in_flight != 0 || registry_prebind.overflow != 0 ||
      registry_prebind.invalid != 0 || registry_prebind.rejected_closed != 0 ||
      registry_prebind.shutdown_discards != 0 || registry_prebind.pending != 0 ||
      registry_ingress.insertion_batches != 0 || registry_ingress.removal_batches != 0 ||
      registry_ingress.submitted_insertions != 0 || registry_ingress.admitted != 0 ||
      registry_ingress.submitted_removals != 0 || registry_ingress.rejected_insertions != 0 ||
      registry_ingress.rejected_removals != 0 || registry_ingress.removed != 0 ||
      registry_ingress.terminal_censored != 0 || registry_ingress.active != 0 ||
      registry_ingress.events_published != 0 || registry_ingress.events_drained != 0 ||
      registry_ingress.events_pending != 0 || registry_ingress.reuse != 0 ||
      registry_ingress.collisions != 0 || registry_ingress.incomplete != 0 ||
      registry_ingress.unmatched_removals != 0 || registry_ingress.active_capacity_loss != 0 ||
      registry_ingress.tombstone_capacity_loss != 0 || registry_ingress.event_capacity_loss != 0 ||
      registry_ingress.rejected_closed != 0 || registry_ingress.insertion_producer_mismatches != 0 ||
      registry_ingress.removal_producer_mismatches != 0 || registry_ingress.wrong_owner_drains != 0 ||
      impl_->viewport_registry_v59_observations != 0 || impl_->viewport_registry_v59_events != 0;
  const bool viewport_registry_v59_observation_equation_valid =
      registry_bridge.observations == impl_->viewport_registry_v59_observations &&
      registry_bridge.observations == registry_bridge.usable_insertions +
          registry_bridge.unusable_observations &&
      registry_bridge.usable_insertions == impl_->viewport_registry_v59_usable &&
      registry_bridge.unusable_observations == impl_->viewport_registry_v59_unusable &&
      impl_->viewport_registry_v59_observation_lines.size() +
          impl_->viewport_registry_v59_observation_cap_losses ==
          impl_->viewport_registry_v59_observations;
  const bool viewport_registry_v59_bridge_equation_valid =
      registry_bridge.usable_insertions == registry_bridge.prebind_attempts +
          registry_bridge.direct_ingress_attempts &&
      registry_bridge.prebind_attempts + registry_bridge.direct_ingress_attempts ==
          registry_bridge.transport_accepts + registry_bridge.transport_rejections &&
      registry_bridge.transport_accepts == registry_ingress.submitted_insertions &&
      registry_bridge.collector_batches == registry_ingress.removal_batches &&
      registry_bridge.collector_candidates == registry_ingress.submitted_removals;
  const bool viewport_registry_v59_ingress_equation_valid =
      registry_ingress.submitted_insertions == registry_ingress.admitted +
          registry_ingress.rejected_insertions &&
      registry_ingress.submitted_removals == registry_ingress.removed +
          registry_ingress.rejected_removals &&
      registry_ingress.rejected_insertions ==
          registry_ingress.insertion_rejected_closed +
              registry_ingress.insertion_rejected_incomplete +
              registry_ingress.insertion_rejected_producer +
              registry_ingress.insertion_rejected_collision +
              registry_ingress.insertion_rejected_reuse +
              registry_ingress.insertion_rejected_active_capacity +
              registry_ingress.insertion_rejected_event_capacity &&
      registry_ingress.rejected_removals ==
          registry_ingress.removal_rejected_closed +
              registry_ingress.removal_rejected_incomplete +
              registry_ingress.removal_rejected_producer +
              registry_ingress.removal_rejected_unmatched +
              registry_ingress.removal_rejected_collision +
              registry_ingress.removal_rejected_batch_capacity +
              registry_ingress.removal_rejected_tombstone_capacity +
              registry_ingress.removal_rejected_event_capacity &&
      registry_ingress.admitted == registry_ingress.removed +
          registry_ingress.terminal_censored + registry_ingress.active &&
      registry_ingress.events_published == registry_ingress.admitted +
          registry_ingress.removed + registry_ingress.terminal_censored &&
      registry_ingress.events_published == registry_ingress.events_drained +
          registry_ingress.events_pending &&
      registry_ingress.admitted == registry_ingress.first_use_admitted +
          registry_ingress.exact_pair_reuse_admitted +
          registry_ingress.allocator_owner_restart_admitted;
  const bool viewport_registry_v59_exact_pair_restart_policy_valid =
      registry_ingress.admitted == registry_ingress.first_use_admitted +
          registry_ingress.exact_pair_reuse_admitted;
  const bool viewport_registry_v66_allocator_owner_restart_policy_valid =
      registry_ingress.admitted == registry_ingress.first_use_admitted +
          registry_ingress.exact_pair_reuse_admitted +
          registry_ingress.allocator_owner_restart_admitted;
  const bool viewport_registry_v66_allocator_authority_bound_valid =
      registry_ingress.allocator_owner_restart_admitted <=
      allocator_sidecar.reuse_from_fresh + allocator_sidecar.reuse_from_reused;
  const bool viewport_registry_v59_insertion_rejection_partition_valid =
      registry_ingress.rejected_insertions ==
      registry_ingress.insertion_rejected_closed +
          registry_ingress.insertion_rejected_incomplete +
          registry_ingress.insertion_rejected_producer +
          registry_ingress.insertion_rejected_collision +
          registry_ingress.insertion_rejected_reuse +
          registry_ingress.insertion_rejected_active_capacity +
          registry_ingress.insertion_rejected_event_capacity;
  const bool viewport_registry_v59_removal_rejection_partition_valid =
      registry_ingress.rejected_removals ==
      registry_ingress.removal_rejected_closed +
          registry_ingress.removal_rejected_incomplete +
          registry_ingress.removal_rejected_producer +
          registry_ingress.removal_rejected_unmatched +
          registry_ingress.removal_rejected_collision +
          registry_ingress.removal_rejected_batch_capacity +
          registry_ingress.removal_rejected_tombstone_capacity +
          registry_ingress.removal_rejected_event_capacity;
  const bool viewport_registry_v59_ingress_clean_recomputed =
      viewport_registry_v59_ingress_equation_valid && registry_ingress.collisions == 0 &&
      registry_ingress.incomplete == 0 && registry_ingress.unmatched_removals == 0 &&
      registry_ingress.active_capacity_loss == 0 && registry_ingress.tombstone_capacity_loss == 0 &&
      registry_ingress.event_capacity_loss == 0 && registry_ingress.rejected_closed == 0 &&
      registry_ingress.reuse == 0 && registry_ingress.insertion_producer_mismatches == 0 &&
      registry_ingress.removal_producer_mismatches == 0 && registry_ingress.wrong_owner_drains == 0;
  const bool viewport_registry_v59_ingress_report_valid =
      registry_ingress.equations == viewport_registry_v59_ingress_equation_valid &&
      registry_ingress.clean == viewport_registry_v59_ingress_clean_recomputed;
  const bool viewport_registry_v59_prebind_equation_valid =
      registry_prebind.observed == registry_prebind.retained + registry_prebind.overflow +
          registry_prebind.invalid + registry_prebind.rejected_closed &&
      registry_prebind.retained == registry_prebind.replayed +
          registry_prebind.replay_failures + registry_prebind.shutdown_discards +
          registry_prebind.pending + registry_prebind.replay_in_flight;
  const bool viewport_registry_v59_prebind_clean_recomputed =
      viewport_registry_v59_prebind_equation_valid && registry_prebind.overflow == 0 &&
      registry_prebind.invalid == 0 && registry_prebind.rejected_closed == 0 &&
      registry_prebind.replay_failures == 0 && registry_prebind.shutdown_discards == 0;
  const bool viewport_registry_v59_prebind_report_valid =
      registry_prebind.equations == viewport_registry_v59_prebind_equation_valid &&
      registry_prebind.clean == viewport_registry_v59_prebind_clean_recomputed;
  const bool viewport_registry_v59_event_equation_valid =
      impl_->viewport_registry_v59_events == registry_ingress.events_drained &&
      impl_->viewport_registry_v59_event_kinds[0] == registry_ingress.admitted &&
      impl_->viewport_registry_v59_event_kinds[1] == registry_ingress.removed &&
      impl_->viewport_registry_v59_event_kinds[2] == registry_ingress.terminal_censored &&
      impl_->viewport_registry_v59_event_lines.size() +
          impl_->viewport_registry_v59_event_cap_losses == impl_->viewport_registry_v59_events;
  const bool viewport_registry_v59_sequence_equation_valid =
      impl_->viewport_registry_v59_events == 0
          ? impl_->viewport_registry_v59_first_event_sequence == 0 &&
                impl_->viewport_registry_v59_last_event_sequence == 0
          : impl_->viewport_registry_v59_first_event_sequence == 1 &&
                impl_->viewport_registry_v59_last_event_sequence ==
                    impl_->viewport_registry_v59_events &&
                impl_->viewport_registry_v59_sequence_faults == 0;
  const bool viewport_registry_v59_lifecycle_equation_valid =
      impl_->viewport_registry_v59_lifecycle_faults == 0 &&
      impl_->viewport_registry_v59_active_generations.empty();
  const bool viewport_registry_v59_evidence_complete = viewport_registry_v59_engaged &&
      impl_->viewport_registry_v59_terminal.has_value() && registry_terminal.ingress_bound &&
      registry_ingress.closed && registry_prebind.bound && registry_prebind.closed &&
      registry_ingress.active == 0 && registry_ingress.events_pending == 0 &&
      registry_prebind.pending == 0 && registry_prebind.replay_in_flight == 0 &&
      registry_ingress.removed >= 1 && viewport_registry_v59_observation_equation_valid &&
      viewport_registry_v59_bridge_equation_valid && viewport_registry_v59_ingress_equation_valid &&
      viewport_registry_v59_ingress_report_valid && viewport_registry_v59_prebind_equation_valid &&
      viewport_registry_v59_prebind_report_valid && viewport_registry_v59_event_equation_valid &&
      viewport_registry_v59_sequence_equation_valid &&
      viewport_registry_v59_lifecycle_equation_valid &&
      viewport_registry_v66_allocator_owner_restart_policy_valid &&
      viewport_registry_v66_allocator_authority_bound_valid;
  const bool viewport_registry_v59_evidence_clean = viewport_registry_v59_evidence_complete &&
      registry_bridge.transport_rejections == 0 && registry_ingress.rejected_insertions == 0 &&
      registry_ingress.rejected_removals == 0 && registry_ingress.reuse == 0 &&
      registry_ingress.collisions == 0 && registry_ingress.incomplete == 0 &&
      registry_ingress.unmatched_removals == 0 && registry_ingress.active_capacity_loss == 0 &&
      registry_ingress.tombstone_capacity_loss == 0 && registry_ingress.event_capacity_loss == 0 &&
      registry_ingress.rejected_closed == 0 && registry_ingress.insertion_producer_mismatches == 0 &&
      registry_ingress.removal_producer_mismatches == 0 && registry_ingress.wrong_owner_drains == 0 &&
      registry_prebind.overflow == 0 && registry_prebind.invalid == 0 &&
      registry_prebind.rejected_closed == 0 && registry_prebind.replay_failures == 0 &&
      registry_prebind.shutdown_discards == 0 && impl_->viewport_registry_v59_observation_cap_losses == 0 &&
      impl_->viewport_registry_v59_event_cap_losses == 0 &&
      impl_->viewport_registry_v59_observation_contract_mismatches == 0 &&
      impl_->viewport_registry_v59_event_contract_mismatches == 0;
  const auto sum_generation_tuple_masks = [](const auto& masks) {
    std::uint64_t total = 0;
    for (const auto count : masks) total += count;
    return total;
  };
  const auto viewport_registry_v67_insertion_zero_sum =
      sum_generation_tuple_masks(
          registry_generation_tuple.insertion_zero_masks);
  const auto viewport_registry_v67_removal_equality_sum =
      sum_generation_tuple_masks(
          registry_generation_tuple.removal_equality_masks);
  const auto viewport_registry_v67_removal_zero_sum =
      sum_generation_tuple_masks(registry_generation_tuple.removal_zero_masks);
  const auto viewport_registry_v67_allocator_owner_restart_equality_sum =
      sum_generation_tuple_masks(
          registry_generation_tuple.allocator_owner_restart_equality_masks);
  const bool viewport_registry_v67_generation_tuple_equations_valid =
      registry_ingress.admitted ==
          registry_generation_tuple.insertion_complete +
              registry_generation_tuple.insertion_incomplete &&
      viewport_registry_v67_insertion_zero_sum ==
          registry_generation_tuple.insertion_complete &&
      registry_ingress.removed ==
          viewport_registry_v67_removal_equality_sum +
              registry_generation_tuple.removal_incomplete &&
      viewport_registry_v67_removal_equality_sum ==
          registry_generation_tuple.removal_complete &&
      viewport_registry_v67_removal_zero_sum ==
          registry_generation_tuple.removal_complete &&
      registry_ingress.allocator_owner_restart_admitted ==
          viewport_registry_v67_allocator_owner_restart_equality_sum +
              registry_generation_tuple.allocator_owner_restart_incomplete;
  const bool viewport_registry_v67_generation_tuple_diagnostic_clean =
      viewport_registry_v67_generation_tuple_equations_valid &&
      registry_generation_tuple.closed && registry_ingress.active == 0 &&
      registry_generation_tuple.insertion_incomplete == 0 &&
      registry_generation_tuple.removal_incomplete == 0 &&
      registry_generation_tuple.allocator_owner_restart_incomplete == 0 &&
      viewport_registry_v67_removal_equality_sum ==
          registry_generation_tuple.removal_equality_masks[7];
  const bool viewport_registry_v67_generation_tuple_report_valid =
      registry_generation_tuple.equations ==
          viewport_registry_v67_generation_tuple_equations_valid &&
      registry_generation_tuple.clean ==
          viewport_registry_v67_generation_tuple_diagnostic_clean;
  const auto checked_status_sum = [](const auto& counts)
      -> std::optional<std::uint64_t> {
    std::uint64_t total = 0;
    for (const auto count : counts) {
      if (count > std::numeric_limits<std::uint64_t>::max() - total)
        return std::nullopt;
      total += count;
    }
    return total;
  };
  const auto checked_status_add = [](std::uint64_t left, std::uint64_t right)
      -> std::optional<std::uint64_t> {
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
      return std::nullopt;
    return left + right;
  };
  const auto viewport_registry_v68_insertion_producer_status_sum =
      checked_status_sum(registry_generation_tuple.insertion_producer_statuses);
  const auto viewport_registry_v68_removal_producer_status_sum =
      checked_status_sum(registry_generation_tuple.removal_producer_statuses);
  const auto viewport_registry_v68_removal_collector_status_sum =
      checked_status_sum(registry_generation_tuple.removal_collector_statuses);
  constexpr std::size_t kProducerCompleteStatus = static_cast<std::size_t>(
      viewport_registry_generation_tuple_v67::ProducerTupleStatus::Complete);
  constexpr std::size_t kCollectorCompleteStatus = static_cast<std::size_t>(
      viewport_registry_generation_tuple_v67::CollectorTupleStatus::Complete);
  const auto viewport_registry_v68_insertion_status_total =
      viewport_registry_v68_insertion_producer_status_sum.has_value()
          ? checked_status_add(
                *viewport_registry_v68_insertion_producer_status_sum,
                registry_generation_tuple.insertion_producer_status_invalid)
          : std::optional<std::uint64_t>{};
  const auto viewport_registry_v68_removal_producer_status_total =
      viewport_registry_v68_removal_producer_status_sum.has_value()
          ? checked_status_add(
                *viewport_registry_v68_removal_producer_status_sum,
                registry_generation_tuple.removal_producer_status_invalid)
          : std::optional<std::uint64_t>{};
  const auto viewport_registry_v68_removal_collector_status_total =
      viewport_registry_v68_removal_collector_status_sum.has_value()
          ? checked_status_add(
                *viewport_registry_v68_removal_collector_status_sum,
                registry_generation_tuple.removal_collector_status_invalid)
          : std::optional<std::uint64_t>{};
  const auto viewport_registry_v68_insertion_completion_total =
      checked_status_add(registry_generation_tuple.insertion_complete,
                         registry_generation_tuple.insertion_incomplete);
  const auto viewport_registry_v68_removal_completion_total =
      checked_status_add(registry_generation_tuple.removal_complete,
                         registry_generation_tuple.removal_incomplete);
  const bool viewport_registry_v68_status_arithmetic_valid =
      viewport_registry_v68_insertion_producer_status_sum.has_value() &&
      viewport_registry_v68_removal_producer_status_sum.has_value() &&
      viewport_registry_v68_removal_collector_status_sum.has_value() &&
      viewport_registry_v68_insertion_status_total.has_value() &&
      viewport_registry_v68_removal_producer_status_total.has_value() &&
      viewport_registry_v68_removal_collector_status_total.has_value() &&
      viewport_registry_v68_insertion_completion_total.has_value() &&
      viewport_registry_v68_removal_completion_total.has_value();
  const bool viewport_registry_v68_status_equations_valid =
      viewport_registry_v68_status_arithmetic_valid &&
      registry_ingress.admitted ==
          *viewport_registry_v68_insertion_status_total &&
      viewport_registry_v68_removal_producer_status_total.has_value() &&
      registry_ingress.removed ==
          *viewport_registry_v68_removal_producer_status_total &&
      viewport_registry_v68_removal_collector_status_total.has_value() &&
      registry_generation_tuple
              .removal_producer_statuses[kProducerCompleteStatus] ==
          *viewport_registry_v68_removal_collector_status_total &&
      registry_generation_tuple.insertion_complete ==
          registry_generation_tuple
              .insertion_producer_statuses[kProducerCompleteStatus] &&
      viewport_registry_v68_insertion_completion_total.has_value() &&
      registry_ingress.admitted ==
          *viewport_registry_v68_insertion_completion_total &&
      registry_generation_tuple.removal_complete ==
          registry_generation_tuple
              .removal_collector_statuses[kCollectorCompleteStatus] &&
      viewport_registry_v68_removal_completion_total.has_value() &&
      registry_ingress.removed ==
          *viewport_registry_v68_removal_completion_total;
  const bool viewport_registry_v68_status_valid =
      viewport_registry_v68_status_equations_valid &&
      registry_generation_tuple.insertion_producer_status_invalid == 0 &&
      registry_generation_tuple.removal_producer_status_invalid == 0 &&
      registry_generation_tuple.removal_collector_status_invalid == 0;
  const bool viewport_registry_v68_status_report_valid =
      viewport_registry_v68_status_arithmetic_valid &&
      registry_generation_tuple.status_equations ==
          viewport_registry_v68_status_equations_valid &&
      registry_generation_tuple.status_valid ==
          viewport_registry_v68_status_valid;
  std::uint64_t viewport_registry_v62_orientation_sum = 0;
  for (const auto count : registry_relation.orientations)
    viewport_registry_v62_orientation_sum += count;
  const bool viewport_registry_v62_orientation_equation_valid =
      viewport_registry_v62_orientation_sum ==
      registry_relation.singleton_partial_rejections;
  const bool viewport_registry_v62_retention_equation_valid =
      registry_relation.rejected_entries_retained +
              registry_relation.rejected_entry_capacity_loss ==
          registry_relation.singleton_partial_rejections;
  const bool viewport_registry_v62_resolution_equation_valid =
      registry_relation.rejected_entries_retained ==
          registry_relation.unique_exact_triple_correlations +
              registry_relation.unresolved_rejected_entries;
  const bool viewport_registry_v62_bridge_equation_valid =
      registry_bridge.producer_relation_usable +
              registry_bridge.producer_relation_unusable ==
          registry_bridge.usable_insertions &&
      registry_bridge.collector_relation_complete +
              registry_bridge.collector_relation_incomplete ==
          registry_bridge.collector_candidates;
  const bool viewport_registry_v62_terminal_valid =
      impl_->viewport_registry_v59_terminal.has_value() &&
      registry_relation.closed == registry_ingress.closed &&
      registry_relation.closed;
  const bool viewport_registry_v62_census_equation_valid =
      viewport_registry_v62_orientation_equation_valid &&
      viewport_registry_v62_retention_equation_valid &&
      viewport_registry_v62_resolution_equation_valid &&
      viewport_registry_v62_bridge_equation_valid &&
      viewport_registry_v62_terminal_valid;
  const bool viewport_registry_v62_private_equations_recomputed =
      viewport_registry_v62_orientation_equation_valid &&
      viewport_registry_v62_retention_equation_valid &&
      viewport_registry_v62_resolution_equation_valid;
  const bool viewport_registry_v62_private_clean_recomputed =
      viewport_registry_v62_private_equations_recomputed &&
      registry_relation.rejected_entry_capacity_loss == 0 &&
      registry_relation.insertion_relation_invalid == 0 &&
      registry_relation.removal_relation_invalid == 0 &&
      registry_relation.ambiguous_exact_triple_correlations == 0;
  const bool viewport_registry_v62_report_valid =
      registry_relation.equations ==
          viewport_registry_v62_private_equations_recomputed &&
      registry_relation.clean == viewport_registry_v62_private_clean_recomputed;
  const bool viewport_registry_v62_census_clean_recomputed =
      viewport_registry_v62_census_equation_valid &&
      viewport_registry_v62_report_valid &&
      viewport_registry_v62_private_clean_recomputed &&
      registry_bridge.producer_relation_unusable == 0 &&
      registry_bridge.collector_relation_incomplete == 0 &&
      registry_bridge.unbound_nonempty_collector_batches == 0 &&
      viewport_registry_v59_evidence_clean;
  const bool allocator_v63_capture_partition_valid =
      allocator_bridge.producer_calls ==
      allocator_bridge.producer_complete + allocator_bridge.producer_null_results +
          allocator_bridge.producer_foreign + allocator_bridge.producer_missing_scope +
          allocator_bridge.producer_nested + allocator_bridge.producer_duplicate +
          allocator_bridge.producer_overflow + allocator_bridge.producer_order +
          allocator_bridge.producer_original_threw;
  std::uint64_t allocator_collector_partition = 0;
  for (auto value : allocator_bridge.collector_status)
    allocator_collector_partition += value;
  const bool allocator_v63_collector_partition_valid =
      allocator_bridge.collector_candidates == allocator_collector_partition &&
      allocator_bridge.collector_complete == allocator_bridge.collector_status[2];
  const bool allocator_v63_sidecar_equations =
      allocator_sidecar.free_observations ==
          allocator_sidecar.accepted_frees + allocator_sidecar.rejected_frees &&
      allocator_sidecar.allocation_observations ==
          allocator_sidecar.fresh_allocations + allocator_sidecar.reuse_correlations +
              allocator_sidecar.rejected_allocations &&
      allocator_sidecar.rejected_frees ==
          allocator_sidecar.free_rejected_invalid + allocator_sidecar.free_rejected_producer +
              allocator_sidecar.free_rejected_capacity + allocator_sidecar.free_rejected_closed &&
      allocator_sidecar.rejected_allocations ==
              allocator_sidecar.allocation_rejected_invalid +
              allocator_sidecar.allocation_rejected_producer +
              allocator_sidecar.allocation_rejected_ambiguous +
              allocator_sidecar.allocation_rejected_active_collision +
              allocator_sidecar.allocation_rejected_active_capacity +
              allocator_sidecar.allocation_rejected_closed &&
      allocator_sidecar.accepted_frees == allocator_sidecar.reuse_correlations +
              allocator_sidecar.outstanding_tombstones &&
      allocator_sidecar.rejected_closed == allocator_sidecar.late_frees +
              allocator_sidecar.late_allocations &&
      allocator_sidecar.duplicate_frees <= allocator_sidecar.accepted_frees &&
      (allocator_sidecar.ambiguous_allocations == 0 ||
       allocator_sidecar.duplicate_frees != 0) &&
      allocator_sidecar.invalid_observations ==
          allocator_sidecar.free_rejected_invalid +
              allocator_sidecar.allocation_rejected_invalid &&
      allocator_sidecar.producer_mismatches ==
          allocator_sidecar.free_rejected_producer +
              allocator_sidecar.allocation_rejected_producer &&
      allocator_sidecar.capacity_losses == allocator_sidecar.free_rejected_capacity +
              allocator_sidecar.allocation_rejected_active_capacity &&
      allocator_sidecar.ambiguous_allocations ==
          allocator_sidecar.allocation_rejected_ambiguous &&
      (!allocator_sidecar.closed || allocator_sidecar.unmatched_frees ==
                                       allocator_sidecar.outstanding_tombstones);
  const bool allocator_v63_diagnostic_clean =
      allocator_v63_sidecar_equations && allocator_sidecar.invalid_observations == 0 &&
      allocator_sidecar.duplicate_frees == 0 && allocator_sidecar.ambiguous_allocations == 0 &&
      allocator_sidecar.capacity_losses == 0 && allocator_sidecar.active_collisions == 0 &&
      allocator_sidecar.producer_mismatches == 0 &&
      allocator_sidecar.rejected_closed == 0 &&
      (!allocator_sidecar.closed || allocator_sidecar.unmatched_frees == 0);
  const bool allocator_v63_report_valid =
      allocator_sidecar.equations == allocator_v63_sidecar_equations &&
      allocator_sidecar.clean == allocator_v63_diagnostic_clean;
  const bool allocator_v65_active_partition =
      allocator_sidecar.active_allocations ==
      allocator_sidecar.active_fresh + allocator_sidecar.active_reused;
  const bool allocator_v65_tombstone_partition =
      allocator_sidecar.outstanding_tombstones ==
      allocator_sidecar.tombstones_from_fresh +
          allocator_sidecar.tombstones_from_reused +
          allocator_sidecar.tombstones_from_unknown;
  const bool allocator_v65_allocation_balance =
      allocator_sidecar.fresh_allocations +
          allocator_sidecar.reuse_correlations ==
      allocator_sidecar.frees_closed_fresh +
          allocator_sidecar.frees_closed_reused +
          allocator_sidecar.active_allocations;
  const bool allocator_v65_free_partition =
      allocator_sidecar.accepted_frees ==
      allocator_sidecar.frees_closed_fresh +
          allocator_sidecar.frees_closed_reused +
          allocator_sidecar.orphan_frees;
  const bool allocator_v65_fresh_balance =
      allocator_sidecar.frees_closed_fresh ==
      allocator_sidecar.reuse_from_fresh +
          allocator_sidecar.tombstones_from_fresh;
  const bool allocator_v65_reused_balance =
      allocator_sidecar.frees_closed_reused ==
      allocator_sidecar.reuse_from_reused +
          allocator_sidecar.tombstones_from_reused;
  const bool allocator_v65_unknown_balance =
      allocator_sidecar.orphan_frees ==
      allocator_sidecar.reuse_from_unknown +
          allocator_sidecar.tombstones_from_unknown;
  const bool allocator_v65_reuse_partition =
      allocator_sidecar.reuse_correlations ==
      allocator_sidecar.reuse_from_fresh +
          allocator_sidecar.reuse_from_reused +
          allocator_sidecar.reuse_from_unknown;
  const bool allocator_v65_lineage_equations =
      allocator_v65_active_partition && allocator_v65_tombstone_partition &&
      allocator_v65_allocation_balance && allocator_v65_free_partition &&
      allocator_v65_fresh_balance && allocator_v65_reused_balance &&
      allocator_v65_unknown_balance && allocator_v65_reuse_partition;
  const bool allocator_v65_lineage_clean =
      allocator_v63_sidecar_equations && allocator_v65_lineage_equations &&
      allocator_sidecar.active_collisions == 0 &&
      allocator_sidecar.active_capacity_losses == 0 &&
      allocator_sidecar.orphan_frees == 0 &&
      allocator_sidecar.reuse_from_unknown == 0 &&
      allocator_sidecar.tombstones_from_unknown == 0 &&
      allocator_sidecar.invalid_observations == 0 &&
      allocator_sidecar.duplicate_frees == 0 &&
      allocator_sidecar.ambiguous_allocations == 0 &&
      allocator_sidecar.capacity_losses == 0 &&
      allocator_sidecar.producer_mismatches == 0 &&
      allocator_sidecar.rejected_closed == 0 &&
      (!allocator_sidecar.closed || allocator_sidecar.active_allocations == 0);
  const bool allocator_v65_lineage_report_valid =
      allocator_sidecar.lineage_equations == allocator_v65_lineage_equations &&
      allocator_sidecar.lineage_clean == allocator_v65_lineage_clean;
  const bool allocator_v63_integrity_clean = allocator_terminal.bound && allocator_sidecar.closed &&
      allocator_v63_capture_partition_valid && allocator_v63_collector_partition_valid &&
      allocator_v63_report_valid && allocator_v63_diagnostic_clean;
  const bool allocator_v63_evidence_clean = allocator_v63_integrity_clean &&
      viewport_registry_v59_evidence_clean && viewport_registry_v62_census_clean_recomputed;
  const bool allocator_v65_integrity_clean = allocator_terminal.bound &&
      allocator_sidecar.closed && allocator_v63_capture_partition_valid &&
      allocator_v63_collector_partition_valid && allocator_v63_report_valid &&
      allocator_v65_lineage_report_valid && allocator_v65_lineage_clean;
  const bool viewport_registry_v67_generation_tuple_evidence_clean =
      viewport_registry_v59_evidence_clean && allocator_v65_integrity_clean &&
      viewport_registry_v67_generation_tuple_report_valid &&
      viewport_registry_v67_generation_tuple_diagnostic_clean;
  const bool allocator_v65_evidence_clean = allocator_v65_integrity_clean &&
      viewport_registry_v59_evidence_clean &&
      viewport_registry_v62_census_clean_recomputed;
  const auto camera_assignment_pending =
      impl_->camera_assignment_ingress_counters.accepted >=
              impl_->camera_assignment_ingress_counters.drained
          ? impl_->camera_assignment_ingress_counters.accepted -
                impl_->camera_assignment_ingress_counters.drained
          : 0;
  const auto camera_lifecycle_accounted =
      impl_->camera_lifecycle_ingress_counters.drained +
      impl_->camera_lifecycle_pending;
  const auto camera_ingress_accepted_records =
      impl_->camera_lifecycle_ingress_counters.accepted +
      impl_->camera_lifecycle_ingress_counters.records_accepted;
  const auto camera_observed_records = impl_->camera_lifecycle_observations +
                                       impl_->camera_collector_observations;
  const auto camera_lifecycle_pending_by_kind =
      impl_->camera_lifecycle_ingress_counters.accepted >=
              impl_->camera_lifecycle_observations
          ? impl_->camera_lifecycle_ingress_counters.accepted -
                impl_->camera_lifecycle_observations
          : 0;
  const auto camera_collector_pending =
      impl_->camera_lifecycle_pending >= camera_lifecycle_pending_by_kind
          ? impl_->camera_lifecycle_pending - camera_lifecycle_pending_by_kind
          : 0;
  const bool camera_collector_ingress_equation_valid =
      impl_->camera_lifecycle_ingress_counters.records_accepted ==
      impl_->camera_collector_observations + camera_collector_pending;
  const bool camera_ingress_terminal_equation_valid =
      camera_ingress_accepted_records == camera_lifecycle_accounted &&
      camera_observed_records == impl_->camera_lifecycle_ingress_counters.drained;
  const auto camera_collector_records_offered =
      impl_->camera_lifecycle_ingress_counters.records_accepted +
      impl_->camera_lifecycle_ingress_counters.records_lost;
  const bool movie_evidence_complete =
      impl_->movie_ingress_counters.accepted != 0 && movie_pending == 0 &&
      impl_->movie_observations == impl_->movie_ingress_counters.drained;
  const bool movie_evidence_clean =
      movie_evidence_complete && impl_->movie_invalid_observations == 0 &&
      impl_->movie_ingress_counters.dropped == 0 &&
      impl_->movie_ingress_counters.wrong_owner_drains == 0 &&
      impl_->movie_ingress_counters.rejected_closed == 0 &&
      impl_->movie_ingress_counters.producer_owner_mismatches == 0 &&
      impl_->movie_contract_mismatches == 0 &&
      impl_->movie_zero_sequences == 0 &&
      impl_->movie_nonmonotonic_sequences == 0 &&
      impl_->movie_sequence_gaps == 0;
  const bool skater_evidence_complete =
      skater_logical_records != 0 && skater_pending == 0 &&
      impl_->skater_observations == impl_->skater_ingress_counters.drained &&
      impl_->skater_ingress_counters.unbound_owner_rejections == 0;
  const bool skater_evidence_clean =
      skater_evidence_complete && impl_->skater_invalid_observations == 0 &&
      impl_->skater_contract_mismatches == 0 &&
      impl_->skater_ingress_counters.dropped == 0 &&
      impl_->skater_ingress_counters.rejected_closed == 0 &&
      impl_->skater_ingress_counters.unbound_owner_rejections == 0 &&
      impl_->skater_ingress_counters.manager_mismatches == 0 &&
      impl_->skater_ingress_counters.key_mismatches == 0 &&
      impl_->skater_ingress_counters.rekey_orphans == 0 &&
      impl_->skater_ingress_counters.incomplete_rekeys == 0 &&
      impl_->skater_ingress_counters.producer_owner_mismatches == 0 &&
      impl_->skater_ingress_counters.wrong_owner_drains == 0 &&
      impl_->skater_ingress_counters.structural_failures == 0 &&
      impl_->skater_ingress_counters.unknown_callers == 0 &&
      impl_->skater_zero_sequences == 0 &&
      impl_->skater_nonmonotonic_sequences == 0 &&
      impl_->skater_sequence_gaps == 0;
  const bool loading_screen_evidence_complete =
      loading_screen_pending == 0 && loading_prebind_complete &&
      impl_->loading_screen_observations ==
          impl_->loading_screen_ingress_counters.drained;
  const bool loading_screen_evidence_clean =
      loading_screen_evidence_complete &&
      impl_->loading_screen_invalid_observations == 0 &&
      impl_->loading_screen_contract_mismatches == 0 &&
      impl_->loading_screen_ingress_counters.dropped == 0 &&
      impl_->loading_screen_ingress_counters.rejected_closed == 0 &&
      impl_->loading_screen_ingress_counters.wrong_owner_drains == 0 &&
      impl_->loading_screen_ingress_counters.producer_owner_mismatches == 0 &&
      impl_->loading_screen_ingress_counters.unknown_callers == 0 &&
      impl_->loading_screen_ingress_counters.caller_operation_mismatches == 0 &&
      impl_->loading_screen_ingress_counters.invalid_active_reads == 0 &&
      impl_->loading_screen_ingress_counters.postcondition_mismatches == 0 &&
      impl_->loading_screen_zero_sequences == 0 &&
      impl_->loading_screen_nonmonotonic_sequences == 0 &&
      impl_->loading_screen_sequence_gaps == 0;
  const auto normalizer_terminal =
      impl_->loading_screen_normalizer_terminal.value_or(
          Impl::LoadingScreenNormalizerTerminal{});
  const auto& normalizer = normalizer_terminal.counters;
  const bool loading_screen_normalizer_engaged =
      impl_->loading_screen_observations != 0 ||
      impl_->loading_screen_ingress_counters.drained != 0 ||
      normalizer.observations != 0 || normalizer.invalid_batches != 0 ||
      normalizer.errors != 0 || normalizer.unusable != 0 ||
      normalizer.closed_rejections != 0 ||
      normalizer.sequence_zero_batches != 0 ||
      normalizer.noncontiguous_sequence_batches != 0 ||
      normalizer.state_invalidations != 0 ||
      normalizer.state_reestablishments != 0 ||
      !normalizer.EquationsValid() ||
      (impl_->loading_screen_normalizer_terminal.has_value() &&
       !normalizer_terminal.closed);
  const bool loading_screen_normalizer_batch_equation_valid =
      normalizer.BatchEquationValid();
  const bool loading_screen_normalizer_input_output_error_equation_valid =
      normalizer.InputOutputErrorEquationValid();
  const bool loading_screen_normalizer_observation_equation_valid =
      normalizer.ObservationEquationValid();
  const bool loading_screen_normalizer_operation_equation_valid =
      normalizer.OperationEquationValid();
  const bool loading_screen_normalizer_transition_equation_valid =
      normalizer.TransitionEquationValid();
  const bool loading_screen_normalizer_equations_valid =
      normalizer.EquationsValid();
  const bool loading_screen_normalizer_raw_alignment_valid =
      normalizer.observations == impl_->loading_screen_observations;
  const bool loading_screen_normalizer_ingress_alignment_valid =
      normalizer.observations ==
      impl_->loading_screen_ingress_counters.drained;
  const bool loading_screen_normalizer_record_equation_valid =
      normalizer.batches == impl_->loading_screen_normalization_records;
  const bool loading_screen_normalizer_clean =
      normalizer.invalid_batches == 0 && normalizer.errors == 0 &&
      normalizer.unusable == 0 && normalizer.closed_rejections == 0 &&
      normalizer.sequence_zero_batches == 0 &&
      normalizer.noncontiguous_sequence_batches == 0 &&
      normalizer.state_invalidations == 0 &&
      normalizer.state_reestablishments == 0;
  const bool loading_screen_normalizer_gate_valid =
      loading_screen_normalizer_engaged &&
      impl_->loading_screen_normalizer_terminal.has_value() &&
      normalizer_terminal.closed && normalizer_terminal.has_state &&
      loading_screen_evidence_complete && loading_screen_evidence_clean &&
      loading_screen_normalizer_equations_valid &&
      loading_screen_normalizer_raw_alignment_valid &&
      loading_screen_normalizer_ingress_alignment_valid &&
      loading_screen_normalizer_record_equation_valid &&
      loading_screen_normalizer_clean;
  const bool loading_screen_normalizer_evidence_complete =
      !loading_screen_normalizer_engaged ||
      loading_screen_normalizer_gate_valid;
  const bool loading_screen_normalizer_evidence_clean =
      loading_screen_normalizer_evidence_complete;
  const bool camera_assignment_evidence_complete =
      impl_->camera_assignment_ingress_counters.accepted != 0 &&
      camera_assignment_pending == 0 &&
      impl_->camera_assignment_observations ==
          impl_->camera_assignment_ingress_counters.drained &&
      impl_->camera_assignment_unbound_owner_rejections == 0 &&
      impl_->camera_assignment_correlation_losses == 0;
  const bool camera_assignment_evidence_clean =
      camera_assignment_evidence_complete &&
      impl_->camera_assignment_invalid_observations == 0 &&
      impl_->camera_assignment_contract_mismatches == 0 &&
      impl_->camera_assignment_ingress_counters.dropped == 0 &&
      impl_->camera_assignment_ingress_counters.rejected_closed == 0 &&
      impl_->camera_assignment_ingress_counters.wrong_owner_drains == 0 &&
      impl_->camera_assignment_ingress_counters.producer_owner_mismatches == 0 &&
      impl_->camera_assignment_ingress_counters.unknown_callers == 0 &&
      impl_->camera_assignment_ingress_counters.unavailable_intervals == 0 &&
      impl_->camera_assignment_ingress_counters.invalid_pre_reads == 0 &&
      impl_->camera_assignment_ingress_counters.invalid_post_reads == 0 &&
      impl_->camera_assignment_ingress_counters
              .retail_postcondition_mismatches == 0 &&
      impl_->camera_assignment_zero_sequences == 0 &&
      impl_->camera_assignment_nonmonotonic_sequences == 0 &&
      impl_->camera_assignment_sequence_gaps == 0;
  std::uint64_t camera_assignment_disposition_count = 0;
  for (const auto& caller_counts :
       impl_->camera_assignment_dispositions_by_caller) {
    for (const auto count : caller_counts)
      camera_assignment_disposition_count += count;
  }
  const bool camera_assignment_disposition_equation_valid =
      camera_assignment_disposition_count ==
      impl_->camera_lifecycle_by_kind[kCameraLifecycleAssignmentKindIndex];
  const auto& camera_private_owner_cohorts =
      impl_->camera_lifecycle_ingress_counters.private_owner_cohorts;
  std::uint64_t camera_private_owner_temporal_classified = 0;
  for (const auto& caller_counts :
       camera_private_owner_cohorts.missing_assignments_by_caller_and_temporal) {
    for (const auto count : caller_counts)
      camera_private_owner_temporal_classified += count;
  }
  std::uint64_t camera_private_owner_missing_entry_disposition_count = 0;
  for (const auto& caller_counts :
       impl_->camera_assignment_dispositions_by_caller) {
    camera_private_owner_missing_entry_disposition_count +=
        caller_counts[kCameraMissingEntryDispositionIndex];
  }
  const bool camera_private_owner_temporal_equation_valid =
      camera_private_owner_temporal_classified ==
          camera_private_owner_cohorts.missing_assignment_observations &&
      camera_private_owner_cohorts.missing_assignment_observations ==
          camera_private_owner_missing_entry_disposition_count;
  std::uint64_t camera_private_owner_unavailable_from_matrix = 0;
  constexpr auto kCameraPrivateOwnerUnavailableIndex =
      static_cast<std::size_t>(
          camera_continuity::MissingOwnerTemporal::InvalidatedUnavailable);
  for (const auto& caller_counts :
       camera_private_owner_cohorts.missing_assignments_by_caller_and_temporal) {
    camera_private_owner_unavailable_from_matrix +=
        caller_counts[kCameraPrivateOwnerUnavailableIndex];
  }
  bool camera_private_owner_bounds_valid =
      camera_private_owner_unavailable_from_matrix ==
          camera_private_owner_cohorts.temporal_classification_unavailable &&
      camera_private_owner_cohorts.terminal_intersection <=
          camera_private_owner_cohorts.distinct_missing_owners &&
      camera_private_owner_cohorts.terminal_intersection <=
          camera_private_owner_cohorts.distinct_role_h_owners;
  for (std::size_t caller = 0;
       caller < camera_continuity::PrivateOwnerCohortCounters::kCallerRoleCount;
       ++caller) {
    camera_private_owner_bounds_valid =
        camera_private_owner_bounds_valid &&
        camera_private_owner_cohorts.distinct_missing_owners_by_caller[caller] <=
            camera_private_owner_cohorts.distinct_missing_owners &&
        camera_private_owner_cohorts.terminal_intersection_by_caller[caller] <=
            camera_private_owner_cohorts
                .distinct_missing_owners_by_caller[caller] &&
        camera_private_owner_cohorts.terminal_intersection_by_caller[caller] <=
            camera_private_owner_cohorts.distinct_role_h_owners;
  }
  const bool camera_private_owner_cohort_evidence_complete =
      camera_private_owner_cohorts.complete &&
      camera_private_owner_cohorts.invalidations == 0 &&
      camera_private_owner_cohorts.owner_set_overflows == 0 &&
      camera_private_owner_cohorts.temporal_classification_unavailable == 0 &&
      camera_private_owner_temporal_equation_valid &&
      camera_private_owner_bounds_valid;
  const auto& camera_registry_producer_correlation =
      impl_->camera_lifecycle_ingress_counters.registry_producer_correlation;
  std::uint64_t camera_registry_producer_classified_count = 0;
  for (const auto& caller_counts :
       camera_registry_producer_correlation
           .registry_observations_by_caller_and_disposition) {
    for (const auto count : caller_counts)
      camera_registry_producer_classified_count += count;
  }
  const bool camera_registry_producer_observation_equation_valid =
      camera_registry_producer_classified_count ==
      camera_registry_producer_correlation.registry_observations;
  std::uint64_t camera_registry_producer_nonavailable_count = 0;
  for (const auto& caller_counts :
       camera_registry_producer_correlation
           .registry_observations_by_caller_and_disposition) {
    for (std::size_t disposition = 0; disposition < caller_counts.size();
         ++disposition) {
      if (disposition != kCameraRegistryProducerAvailableDispositionIndex)
        camera_registry_producer_nonavailable_count += caller_counts[disposition];
    }
  }
  const bool camera_registry_producer_all_observations_available =
      camera_registry_producer_nonavailable_count == 0;
  bool camera_registry_producer_bounds_valid = true;
  for (std::size_t registry_caller = 0;
       registry_caller < kCameraRegistryProducerCallers.size();
       ++registry_caller) {
    camera_registry_producer_bounds_valid =
        camera_registry_producer_bounds_valid &&
        camera_registry_producer_correlation
                .distinct_registry_owners_by_caller[registry_caller] <=
            camera_continuity::Ingress::kRegistryCorrelationCapacity &&
        camera_registry_producer_correlation
                .distinct_registry_owners_by_caller[registry_caller] <=
            camera_registry_producer_correlation
                .registry_observations_by_caller_and_disposition
                    [registry_caller]
                    [kCameraRegistryProducerAvailableDispositionIndex];
    for (std::size_t assignment_caller = 0;
         assignment_caller < kCameraLifecycleCallers.size();
         ++assignment_caller) {
      const auto intersection =
          camera_registry_producer_correlation
              .terminal_intersection_by_registry_and_assignment_caller
                  [registry_caller][assignment_caller];
      camera_registry_producer_bounds_valid =
          camera_registry_producer_bounds_valid &&
          intersection <= camera_registry_producer_correlation
                              .distinct_registry_owners_by_caller
                                  [registry_caller] &&
          intersection <= camera_registry_producer_correlation
                              .distinct_missing_owners_by_assignment_caller
                                  [assignment_caller];
    }
  }
  for (std::size_t assignment_caller = 0;
       assignment_caller < kCameraLifecycleCallers.size();
       ++assignment_caller) {
    camera_registry_producer_bounds_valid =
        camera_registry_producer_bounds_valid &&
        camera_registry_producer_correlation
                .distinct_missing_owners_by_assignment_caller
                    [assignment_caller] <=
            camera_continuity::Ingress::kRegistryCorrelationCapacity &&
        camera_registry_producer_correlation
                .distinct_missing_owners_by_assignment_caller
                    [assignment_caller] <=
            impl_->camera_assignment_dispositions_by_caller
                [assignment_caller][kCameraMissingEntryDispositionIndex];
  }
  const bool camera_registry_producer_evidence_complete =
      camera_registry_producer_correlation.registry_observations != 0 &&
      camera_registry_producer_correlation.complete &&
      camera_registry_producer_correlation.owner_set_overflows == 0 &&
      camera_registry_producer_correlation.invalidations == 0 &&
      camera_registry_producer_correlation.unavailable == 0 &&
      camera_registry_producer_all_observations_available &&
      camera_registry_producer_observation_equation_valid &&
      camera_registry_producer_bounds_valid;
  const auto& camera_registry_prebind =
      impl_->camera_lifecycle_ingress_counters.prebind_buffer;
  const bool camera_registry_prebind_observation_equation_valid =
      camera_registry_prebind.observed >= camera_registry_prebind.drained &&
      camera_registry_prebind.observed - camera_registry_prebind.drained >=
          camera_registry_prebind.lost &&
      camera_registry_prebind.observed - camera_registry_prebind.drained -
              camera_registry_prebind.lost ==
          camera_registry_prebind.pending;
  const bool camera_registry_prebind_retention_equation_valid =
      camera_registry_prebind.retained >= camera_registry_prebind.drained &&
      camera_registry_prebind.retained - camera_registry_prebind.drained ==
          camera_registry_prebind.pending;
  const bool camera_registry_prebind_evidence_complete =
      camera_registry_prebind.observed != 0 &&
      camera_registry_prebind.lost == 0 &&
      camera_registry_prebind.pending == 0 &&
      camera_registry_prebind.overflow == 0 &&
      camera_registry_prebind.integrity &&
      camera_registry_prebind_observation_equation_valid &&
      camera_registry_prebind_retention_equation_valid;
  const bool camera_registry_producer_evidence_closed =
      camera_registry_producer_evidence_complete &&
      camera_registry_prebind_evidence_complete;
  const auto& camera_config_bootstrap =
      impl_->camera_lifecycle_ingress_counters.config_bootstrap;
  const bool camera_config_bootstrap_observation_equation_valid =
      camera_config_bootstrap.candidates_observed >=
          camera_config_bootstrap.candidates_eligible &&
      camera_config_bootstrap.candidates_observed -
              camera_config_bootstrap.candidates_eligible ==
          camera_config_bootstrap.candidates_rejected;
  const bool camera_config_bootstrap_retention_equation_valid =
      camera_config_bootstrap.candidates_retained >=
          camera_config_bootstrap.candidates_consumed &&
      camera_config_bootstrap.candidates_retained -
              camera_config_bootstrap.candidates_consumed >=
          camera_config_bootstrap.canonical_supersessions &&
      camera_config_bootstrap.candidates_retained -
              camera_config_bootstrap.candidates_consumed -
              camera_config_bootstrap.canonical_supersessions >=
          camera_config_bootstrap.candidate_losses &&
      camera_config_bootstrap.candidates_retained -
              camera_config_bootstrap.candidates_consumed -
              camera_config_bootstrap.canonical_supersessions -
              camera_config_bootstrap.candidate_losses >=
          camera_config_bootstrap.candidates_unmatched &&
      camera_config_bootstrap.candidates_retained -
              camera_config_bootstrap.candidates_consumed -
              camera_config_bootstrap.canonical_supersessions -
              camera_config_bootstrap.candidate_losses -
              camera_config_bootstrap.candidates_unmatched ==
          camera_config_bootstrap.candidates_pending &&
      camera_config_bootstrap.candidates_eligible >=
          camera_config_bootstrap.candidates_retained &&
      camera_config_bootstrap.candidates_eligible -
              camera_config_bootstrap.candidates_retained ==
          camera_config_bootstrap.candidate_duplicates &&
      camera_config_bootstrap.candidates_pending <=
          camera_continuity::Ingress::kConfigCandidateCapacity;
  const bool camera_config_bootstrap_ordered_contract_valid =
      camera_config_bootstrap.bootstrap_admissions ==
          camera_config_bootstrap.bootstrap_assignment_available &&
      camera_config_bootstrap.bootstrap_admissions ==
          camera_config_bootstrap.config_generations &&
      camera_config_bootstrap.candidates_consumed ==
          camera_config_bootstrap.bootstrap_admissions;
  const bool camera_config_bootstrap_closure_equation_valid =
      camera_config_bootstrap.config_generations >=
          camera_config_bootstrap.physical_removal_closures &&
      camera_config_bootstrap.config_generations -
              camera_config_bootstrap.physical_removal_closures >=
          camera_config_bootstrap.terminal_config_losses;
  const std::uint64_t camera_config_bootstrap_outstanding_generations =
      camera_config_bootstrap_closure_equation_valid
          ? camera_config_bootstrap.config_generations -
                camera_config_bootstrap.physical_removal_closures -
                camera_config_bootstrap.terminal_config_losses
          : 0;
  const bool camera_config_bootstrap_closure_order_valid =
      camera_config_bootstrap.logical_retire_closures <=
          camera_config_bootstrap.config_generations &&
      camera_config_bootstrap.physical_removal_closures <=
          camera_config_bootstrap.config_generations &&
      camera_config_bootstrap.terminal_config_losses <=
          camera_config_bootstrap.config_generations &&
      camera_config_bootstrap.active_removal_losses <=
          camera_config_bootstrap.terminal_config_losses;
  std::uint64_t camera_config_loss_census_classified_losses = 0;
  std::uint64_t camera_config_loss_census_witness_classified_losses = 0;
  std::uint64_t camera_config_loss_census_later_assignment_correlations = 0;
  bool camera_config_loss_census_witness_equation_valid = true;
  bool camera_config_loss_census_bounds_valid = true;
  for (std::size_t cause = 0; cause < kCameraConfigLossCauses.size();
       ++cause) {
    camera_config_loss_census_classified_losses +=
        camera_config_bootstrap.loss_by_cause[cause];
    std::uint64_t witness_row_sum = 0;
    for (const auto count :
         camera_config_bootstrap.loss_by_cause_and_witness[cause]) {
      witness_row_sum += count;
      camera_config_loss_census_witness_classified_losses += count;
    }
    camera_config_loss_census_witness_equation_valid =
        camera_config_loss_census_witness_equation_valid &&
        witness_row_sum == camera_config_bootstrap.loss_by_cause[cause];
    std::uint64_t correlation_row_sum = 0;
    for (const auto count :
         camera_config_bootstrap
             .lost_candidate_correlations_by_cause_and_assignment_caller
                 [cause]) {
      correlation_row_sum += count;
      camera_config_loss_census_later_assignment_correlations += count;
    }
    camera_config_loss_census_bounds_valid =
        camera_config_loss_census_bounds_valid &&
        correlation_row_sum <= camera_config_bootstrap.loss_by_cause[cause];
  }
  const bool camera_config_loss_census_loss_equation_valid =
      camera_config_loss_census_classified_losses ==
      camera_config_bootstrap.candidate_losses;
  const bool camera_config_loss_census_correlation_equation_valid =
      camera_config_loss_census_later_assignment_correlations ==
      camera_config_bootstrap.lost_candidate_correlations;
  camera_config_loss_census_bounds_valid =
      camera_config_loss_census_bounds_valid &&
      camera_config_bootstrap.lost_candidate_correlations <=
          camera_config_bootstrap.candidate_losses &&
      camera_config_bootstrap.lost_candidate_unresolved_terminal <=
          camera_config_bootstrap.candidate_losses;
  const bool camera_config_loss_census_distance_valid =
      camera_config_bootstrap.lost_candidate_correlations == 0
          ? camera_config_bootstrap.loss_to_assignment_distance_min == 0 &&
                camera_config_bootstrap.loss_to_assignment_distance_max == 0 &&
                camera_config_bootstrap.loss_to_assignment_distance_sum == 0
          : camera_config_bootstrap.loss_to_assignment_distance_min != 0 &&
                camera_config_bootstrap.loss_to_assignment_distance_max >=
                    camera_config_bootstrap.loss_to_assignment_distance_min &&
                camera_config_bootstrap.loss_to_assignment_distance_min <=
                    camera_config_bootstrap.loss_to_assignment_distance_sum /
                        camera_config_bootstrap.lost_candidate_correlations &&
                camera_config_bootstrap.loss_to_assignment_distance_max >=
                    camera_config_bootstrap.loss_to_assignment_distance_sum /
                            camera_config_bootstrap
                                .lost_candidate_correlations +
                        (camera_config_bootstrap.loss_to_assignment_distance_sum %
                                 camera_config_bootstrap
                                     .lost_candidate_correlations !=
                             0
                         ? 1
                         : 0);
  camera_config_loss_census_bounds_valid =
      camera_config_loss_census_bounds_valid &&
      camera_config_loss_census_distance_valid;
  // Correlations observed so far can prove strict ordering before shutdown;
  // the still-live cohort cannot yet prove how every loss terminates.  Keep
  // those claims separate so an honest live snapshot is not reported as an
  // ordering contradiction merely because Close() has not terminalized its
  // unresolved members.
  const bool camera_config_loss_census_observed_strict_order_valid =
      camera_config_bootstrap.lost_candidate_correlation_complete &&
      camera_config_bootstrap.lost_candidate_unsequenced == 0 &&
      camera_config_bootstrap.lost_candidate_owner_reuse_ambiguities == 0 &&
      camera_config_bootstrap.lost_candidate_cohort_overflows == 0 &&
      camera_config_bootstrap.lost_candidate_invalidations == 0 &&
      camera_config_loss_census_correlation_equation_valid &&
      camera_config_loss_census_bounds_valid;
  // Terminal accounting is only assertable after admissions have closed.
  // At that point every classified loss must be either correlated to its
  // first strictly-later assignment or explicitly terminalized unresolved.
  const bool camera_config_loss_census_terminal_accounting_valid =
      camera_config_bootstrap.ingress_closed &&
      camera_config_bootstrap.lost_candidate_correlations <=
          camera_config_bootstrap.candidate_losses &&
      camera_config_bootstrap.candidate_losses -
              camera_config_bootstrap.lost_candidate_correlations ==
          camera_config_bootstrap.lost_candidate_unresolved_terminal;
  const bool camera_config_loss_census_terminal_cohort_complete =
      camera_config_loss_census_observed_strict_order_valid &&
      camera_config_loss_census_terminal_accounting_valid;
  const bool camera_config_loss_census_evidence_complete =
      camera_config_bootstrap.candidate_losses != 0 &&
      camera_config_loss_census_loss_equation_valid &&
      camera_config_loss_census_witness_equation_valid &&
      camera_config_loss_census_terminal_cohort_complete;
  // This gate deliberately remains independent of the broad camera lifecycle
  // result.  Bootstrap creation is not semantically closed until every
  // admitted generation has a paired physical removal, and any lossy or
  // ambiguous path keeps this focused evidence incomplete.
  const bool camera_config_bootstrap_evidence_complete =
      camera_config_bootstrap.candidates_observed != 0 &&
      camera_config_bootstrap.bootstrap_admissions != 0 &&
      camera_config_bootstrap.complete &&
      camera_config_bootstrap_observation_equation_valid &&
      camera_config_bootstrap_retention_equation_valid &&
      camera_config_bootstrap_ordered_contract_valid &&
      camera_config_bootstrap_closure_equation_valid &&
      camera_config_bootstrap_closure_order_valid &&
      camera_config_bootstrap_outstanding_generations == 0 &&
      camera_config_bootstrap.candidates_pending == 0 &&
      camera_config_bootstrap.candidate_invalidations == 0 &&
      camera_config_bootstrap.candidate_losses == 0 &&
      camera_config_bootstrap.candidate_overflows == 0 &&
      camera_config_bootstrap.terminal_config_losses == 0 &&
      camera_config_bootstrap.active_removal_losses == 0 &&
      camera_config_bootstrap.canonical_bootstrap_collisions == 0 &&
      camera_config_bootstrap.closed_rejections == 0;
  const bool camera_lifecycle_evidence_complete =
      impl_->camera_lifecycle_ingress_counters.accepted != 0 &&
      impl_->camera_lifecycle_pending == 0 &&
      camera_ingress_terminal_equation_valid &&
      impl_->camera_lifecycle_observations ==
          impl_->camera_lifecycle_ingress_counters.accepted &&
      camera_lifecycle_covered_observations ==
          impl_->camera_lifecycle_observations &&
      camera_lifecycle_representation_equation_valid &&
      impl_->camera_lifecycle_contract_mismatches == 0 &&
      impl_->camera_assignment_disposition_contract_mismatches == 0 &&
      camera_assignment_disposition_equation_valid &&
      impl_->camera_lifecycle_shared_cap_losses == 0 &&
      impl_->camera_lifecycle_critical_cap_losses == 0 &&
      impl_->camera_lifecycle_terminal_late_observations == 0 &&
      impl_->camera_lifecycle_terminal_late_snapshots == 0 &&
      impl_->camera_lifecycle_terminal_late_boundary_ends == 0 &&
      impl_->camera_lifecycle_terminal_unfinalized_boundaries == 0 &&
      impl_->camera_lifecycle_terminal_observations_lost == 0 &&
      impl_->camera_lifecycle_span_overflows == 0 &&
      impl_->camera_lifecycle_span_observations_lost == 0 &&
      impl_->camera_lifecycle_aggregation_order_faults == 0 &&
      camera_lifecycle_aggregation_arithmetic_faults == 0 &&
      camera_lifecycle_span_invariant_faults == 0 &&
      impl_->standalone_histograms.empty() &&
      impl_->completed_standalone_histograms.empty() &&
      impl_->camera_lifecycle_ingress_counters.unbound_owner_rejections == 0 &&
      impl_->camera_lifecycle_zero_sequences == 0 &&
      impl_->camera_lifecycle_nonmonotonic_sequences == 0 &&
      impl_->camera_lifecycle_sequence_gaps == 0;
  const bool camera_lifecycle_evidence_clean =
      camera_lifecycle_evidence_complete &&
      impl_->camera_lifecycle_ingress_counters.dropped == 0 &&
      impl_->camera_lifecycle_ingress_counters.closed == 0 &&
      impl_->camera_lifecycle_ingress_counters.wrong_owner == 0 &&
      impl_->camera_lifecycle_ingress_counters.producer_owner_mismatches == 0 &&
      impl_->camera_lifecycle_ingress_counters.structural_invalid == 0 &&
      impl_->camera_lifecycle_ingress_counters.continuity_losses == 0 &&
      impl_->camera_lifecycle_ingress_counters.epoch_resets == 0 &&
      impl_->camera_lifecycle_ingress_counters.prior_disagreements == 0 &&
      impl_->camera_lifecycle_ingress_counters.table_full == 0 &&
      impl_->camera_lifecycle_contract_mismatches == 0 &&
      impl_->camera_assignment_disposition_contract_mismatches == 0 &&
      camera_assignment_disposition_equation_valid &&
      impl_->camera_lifecycle_by_reason[kCameraContinuityAvailableReasonIndex] ==
          impl_->camera_lifecycle_observations &&
      impl_->camera_lifecycle_by_reason[kCameraStructuralInvalidReasonIndex] ==
          0 &&
      impl_->camera_lifecycle_owner_missing_envelopes == 0 &&
      impl_->camera_lifecycle_correlation_losses == 0;
  const bool camera_collector_evidence_complete =
      impl_->camera_lifecycle_ingress_counters.records_accepted != 0 &&
      impl_->camera_lifecycle_pending == 0 &&
      camera_ingress_terminal_equation_valid &&
      impl_->camera_collector_observations ==
          impl_->camera_lifecycle_ingress_counters.records_accepted &&
      camera_collector_ingress_equation_valid &&
      impl_->camera_lifecycle_ingress_counters.records_lost == 0 &&
      camera_collector_representation_equation_valid &&
      camera_collector_batch_order_valid &&
      impl_->camera_collector_clean_shape_losses == 0 &&
      impl_->camera_collector_critical_cap_losses == 0;
  const bool camera_collector_evidence_clean =
      camera_collector_evidence_complete &&
      impl_->camera_collector_malformed_sweeps == 0 &&
      impl_->camera_lifecycle_ingress_counters.batch_dropped == 0 &&
      impl_->camera_lifecycle_ingress_counters.batch_closed == 0 &&
      impl_->camera_lifecycle_ingress_counters.records_lost == 0 &&
      impl_->camera_lifecycle_ingress_counters.incomplete_sweeps == 0 &&
      impl_->camera_lifecycle_ingress_counters.withheld_removals == 0 &&
      impl_->camera_lifecycle_ingress_counters.uncorrelated_removals == 0 &&
      impl_->camera_lifecycle_ingress_counters
              .removals_after_invalid_logical_retire == 0 &&
      impl_->camera_lifecycle_ingress_counters.collector_producer_mismatches ==
          0;
  const auto checked_sum = [](auto values, std::uint64_t& total) {
    total = 0;
    for (const auto value : values) {
      if (value > std::numeric_limits<std::uint64_t>::max() - total)
        return false;
      total += value;
    }
    return true;
  };
  std::uint64_t phase_reason_total = 0;
  bool phase_claim_equations_valid =
      checked_sum(impl_->phase_claim_by_reason, phase_reason_total) &&
      phase_reason_total == impl_->phase_claim_evaluated &&
      impl_->phase_claim_source_reason_violations == 0 &&
      impl_->phase_claim_arithmetic_faults == 0;
  std::array<std::uint64_t, 7> phase_source_totals{};
  for (std::size_t source_index = 0;
       source_index < impl_->phase_claim_by_source.size(); ++source_index) {
    const auto& stats = impl_->phase_claim_by_source[source_index];
    std::uint64_t source_reason_total = 0;
    phase_claim_equations_valid =
        checked_sum(stats.by_reason, source_reason_total) &&
        source_reason_total == stats.evaluated &&
        stats.records <= stats.evaluated &&
        stats.accepted <= stats.submitted &&
        stats.rejected == stats.submitted - stats.accepted &&
        stats.resets_requested <= stats.submitted &&
        stats.reduce_failures <= stats.accepted &&
        phase_claim_equations_valid;
    for (std::size_t reason_index = 0;
         reason_index < kPhaseProjectionReasons.size(); ++reason_index) {
      if (stats.by_reason[reason_index] != 0 &&
          !PhaseReasonCompatible(
              static_cast<state::SourceId>(source_index),
              kPhaseProjectionReasons[reason_index])) {
        phase_claim_equations_valid = false;
      }
    }
    const std::array<std::uint64_t, 7> values = {
        stats.evaluated, stats.records, stats.submitted, stats.accepted,
        stats.rejected, stats.resets_requested, stats.reduce_failures};
    for (std::size_t index = 0; index < values.size(); ++index) {
      if (values[index] > std::numeric_limits<std::uint64_t>::max() -
                              phase_source_totals[index]) {
        phase_claim_equations_valid = false;
      } else {
        phase_source_totals[index] += values[index];
      }
    }
  }
  phase_claim_equations_valid =
      phase_source_totals ==
          std::array<std::uint64_t, 7>{
              impl_->phase_claim_evaluated, impl_->phase_claim_records,
              impl_->phase_claim_submitted, impl_->phase_claim_accepted,
              impl_->phase_claim_rejected,
              impl_->phase_claim_resets_requested,
              impl_->phase_claim_reduce_failures} &&
      phase_claim_equations_valid;
  const bool shutdown_clean =
      impl_->shutdown_started && impl_->guest_exited &&
      impl_->exit_outstanding == 0 && pause_pending == 0 && movie_pending == 0 &&
      skater_pending == 0 && loading_screen_pending == 0 &&
      camera_assignment_pending == 0 &&
      impl_->camera_lifecycle_pending == 0 &&
      original_first &&
      impl_->pause_ingress_counters.dropped == 0 &&
      impl_->pause_ingress_counters.mismatches == 0 &&
      impl_->pause_ingress_counters.wrong_owner_drains == 0 &&
      impl_->pause_ingress_counters.rejected_closed == 0 &&
      impl_->movie_ingress_counters.dropped == 0 &&
      impl_->movie_ingress_counters.wrong_owner_drains == 0 &&
      impl_->movie_ingress_counters.producer_owner_mismatches == 0 &&
      impl_->movie_ingress_counters.rejected_closed == 0 &&
      impl_->skater_ingress_counters.dropped == 0 &&
      impl_->skater_ingress_counters.rejected_closed == 0 &&
      impl_->skater_ingress_counters.unbound_owner_rejections == 0 &&
      impl_->skater_ingress_counters.manager_mismatches == 0 &&
      impl_->skater_ingress_counters.key_mismatches == 0 &&
      impl_->skater_ingress_counters.rekey_orphans == 0 &&
      impl_->skater_ingress_counters.incomplete_rekeys == 0 &&
      impl_->skater_ingress_counters.producer_owner_mismatches == 0 &&
      impl_->skater_ingress_counters.wrong_owner_drains == 0 &&
      impl_->skater_ingress_counters.structural_failures == 0 &&
      impl_->skater_ingress_counters.unknown_callers == 0 &&
      impl_->loading_screen_ingress_counters.dropped == 0 &&
      impl_->loading_screen_ingress_counters.rejected_closed == 0 &&
      loading_prebind_complete &&
      impl_->loading_screen_ingress_counters.wrong_owner_drains == 0 &&
      impl_->loading_screen_ingress_counters.producer_owner_mismatches == 0 &&
      impl_->loading_screen_ingress_counters.unknown_callers == 0 &&
      impl_->loading_screen_ingress_counters.caller_operation_mismatches == 0 &&
      impl_->loading_screen_ingress_counters.invalid_active_reads == 0 &&
      impl_->loading_screen_ingress_counters.postcondition_mismatches == 0 &&
      impl_->loading_screen_contract_mismatches == 0 &&
      loading_screen_normalizer_evidence_clean &&
      (!level_launch_engaged || level_launch_evidence_clean) &&
      (!level_launch_followup_engaged ||
       level_launch_followup_evidence_clean) &&
      (!level_launch_core_engaged || level_launch_core_evidence_clean) &&
      (!level_launch_predicate_shape_engaged ||
       level_launch_predicate_shape_evidence_clean) &&
      (!manager_slot_transfer_engaged ||
       manager_slot_transfer_evidence_clean) &&
      (!restart_level_v57_engaged || restart_level_v57_evidence_clean) &&
      (!notify_bail_done_v58_engaged || notify_bail_done_v58_evidence_clean) &&
      (!viewport_registry_v59_engaged || viewport_registry_v59_evidence_clean) &&
      impl_->camera_assignment_ingress_counters.dropped == 0 &&
      impl_->camera_assignment_ingress_counters.rejected_closed == 0 &&
      impl_->camera_assignment_ingress_counters.wrong_owner_drains == 0 &&
      impl_->camera_assignment_ingress_counters.producer_owner_mismatches == 0 &&
      impl_->camera_assignment_ingress_counters.unknown_callers == 0 &&
      impl_->camera_assignment_ingress_counters.unavailable_intervals == 0 &&
      impl_->camera_assignment_ingress_counters.invalid_pre_reads == 0 &&
      impl_->camera_assignment_ingress_counters.invalid_post_reads == 0 &&
      impl_->camera_assignment_ingress_counters
              .retail_postcondition_mismatches == 0 &&
      impl_->camera_assignment_unbound_owner_rejections == 0 &&
      impl_->camera_assignment_correlation_losses == 0 &&
      impl_->camera_assignment_contract_mismatches == 0 &&
      impl_->camera_lifecycle_ingress_counters.dropped == 0 &&
      impl_->camera_lifecycle_ingress_counters.closed == 0 &&
      impl_->camera_lifecycle_ingress_counters.wrong_owner == 0 &&
      impl_->camera_lifecycle_ingress_counters.producer_owner_mismatches == 0 &&
      impl_->camera_lifecycle_ingress_counters.structural_invalid == 0 &&
      impl_->camera_lifecycle_ingress_counters.continuity_losses == 0 &&
      impl_->camera_lifecycle_ingress_counters.epoch_resets == 0 &&
      impl_->camera_lifecycle_ingress_counters.prior_disagreements == 0 &&
      impl_->camera_lifecycle_ingress_counters.table_full == 0 &&
      impl_->camera_lifecycle_ingress_counters.unbound_owner_rejections == 0 &&
      impl_->camera_lifecycle_correlation_losses == 0 &&
      impl_->camera_lifecycle_contract_mismatches == 0 &&
      impl_->camera_assignment_disposition_contract_mismatches == 0 &&
      camera_assignment_disposition_equation_valid &&
      impl_->camera_lifecycle_by_reason[kCameraContinuityAvailableReasonIndex] ==
          impl_->camera_lifecycle_observations &&
      impl_->camera_lifecycle_by_reason[kCameraStructuralInvalidReasonIndex] ==
          0 &&
      impl_->camera_lifecycle_owner_missing_envelopes == 0 &&
      impl_->camera_lifecycle_shared_cap_losses == 0 &&
      impl_->camera_lifecycle_critical_cap_losses == 0 &&
      impl_->camera_lifecycle_terminal_late_observations == 0 &&
      impl_->camera_lifecycle_terminal_late_snapshots == 0 &&
      impl_->camera_lifecycle_terminal_late_boundary_ends == 0 &&
      impl_->camera_lifecycle_terminal_unfinalized_boundaries == 0 &&
      impl_->camera_lifecycle_terminal_observations_lost == 0 &&
      impl_->camera_lifecycle_span_overflows == 0 &&
      impl_->camera_lifecycle_span_observations_lost == 0 &&
      impl_->camera_lifecycle_aggregation_order_faults == 0 &&
      camera_lifecycle_aggregation_arithmetic_faults == 0 &&
      camera_lifecycle_span_invariant_faults == 0 &&
      impl_->standalone_histograms.empty() &&
      impl_->completed_standalone_histograms.empty() &&
      camera_lifecycle_representation_equation_valid &&
      camera_lifecycle_covered_observations ==
          impl_->camera_lifecycle_observations &&
      camera_ingress_terminal_equation_valid &&
      impl_->camera_lifecycle_zero_sequences == 0 &&
      impl_->camera_lifecycle_nonmonotonic_sequences == 0 &&
      impl_->camera_lifecycle_sequence_gaps == 0 &&
      camera_collector_representation_equation_valid &&
      camera_collector_batch_order_valid &&
      impl_->camera_collector_clean_shape_losses == 0 &&
      impl_->camera_collector_critical_cap_losses == 0 &&
      impl_->phase_claim_reduce_failures == 0 &&
      phase_claim_equations_valid &&
      frontend_witness_evidence_complete &&
      guest_queue_terminal_gate_valid && impl_->dropped_records == 0 &&
      impl_->guest_owner_mismatches == 0;
  std::string out =
      "{\"record\":\"header\",\"format\":\"thps8-title-state-hook-trace\","
      "\"version\":" +
      std::to_string(kHookTraceVersion) + ",\"build_id\":";
  AppendQuoted(out, impl_->identity.build_id);
  out += ",\"media_id\":";
  AppendQuoted(out, impl_->identity.media_id);
  out += ",\"evidence_id\":";
  AppendQuoted(out, impl_->identity.evidence_id);
  out +=
      ",\"hook\":\"frame_delta_update\",\"predicate\":\"is_frontend\","
      "\"producer_cutoff\":\"producer_gate_seal\"}\n";
  for (const auto& record : impl_->records) out += record;
  for (const auto& record : impl_->level_launch_record_lines) out += record;
  for (const auto& record : impl_->level_launch_followup_record_lines)
    out += record;
  for (const auto& record : impl_->level_launch_core_record_lines)
    out += record;
  for (const auto& record : impl_->level_launch_predicate_shape_record_lines)
    out += record;
  for (const auto& record : impl_->manager_slot_transfer_record_lines)
    out += record;
  for (const auto& record : impl_->restart_level_v57_record_lines)
    out += record;
  for (const auto& record : impl_->dispatch_window_v73_record_lines)
    out += record;
  for (const auto& record : impl_->notify_bail_done_v58_record_lines)
    out += record;
  for (const auto& record : impl_->viewport_registry_v59_observation_lines)
    out += record;
  for (const auto& record : impl_->viewport_registry_v59_event_lines)
    out += record;
  {
    out += "{\"record\":\"guest_queue_terminal\",\"snapshot_seen\":";
    AppendBool(out, impl_->guest_queue_snapshot_seen);
    out += ",\"terminal_snapshot\":";
    AppendBool(out, impl_->guest_queue_terminal_snapshot.has_value());
    out += ",\"owner_bound\":";
    AppendBool(out, queue.owner_bound);
    out += ",\"sealed\":";
    AppendBool(out, queue.sealed);
    out += ",\"admission_attempts\":" +
           std::to_string(qc.admission_attempts) + ",\"admitted\":" +
           std::to_string(qc.admitted) + ",\"rejected_full\":" +
           std::to_string(qc.rejected_full) + ",\"rejected_shutdown\":" +
           std::to_string(qc.rejected_shutdown) +
           ",\"rejected_target\":" + std::to_string(qc.rejected_target) +
           ",\"rejected_revision\":" +
           std::to_string(qc.rejected_revision) +
           ",\"rejected_guest_unavailable\":" +
           std::to_string(qc.rejected_guest_unavailable) +
           ",\"admission_partition_valid\":";
    AppendBool(out, guest_queue_admission_partition_valid);
    out += ",\"bind_attempts\":" + std::to_string(qc.bind_attempts) +
           ",\"bind_successes\":" + std::to_string(qc.bind_successes) +
           ",\"bind_repeats\":" + std::to_string(qc.bind_repeats) +
           ",\"bind_zero\":" + std::to_string(qc.bind_zero) +
           ",\"bind_conflicts\":" + std::to_string(qc.bind_conflicts) +
           ",\"bind_partition_valid\":";
    AppendBool(out, guest_queue_bind_partition_valid);
    out += ",\"drain_attempts\":" + std::to_string(qc.drain_attempts) +
           ",\"drain_successes\":" + std::to_string(qc.drain_successes) +
           ",\"drain_unbound\":" + std::to_string(qc.drain_unbound) +
           ",\"drain_zero\":" + std::to_string(qc.drain_zero) +
           ",\"drain_wrong_owner\":" +
           std::to_string(qc.drain_wrong_owner) +
           ",\"drain_missing_frame\":" +
           std::to_string(qc.drain_missing_frame) +
           ",\"drain_sealed\":" + std::to_string(qc.drain_sealed) +
           ",\"drain_partition_valid\":";
    AppendBool(out, guest_queue_drain_partition_valid);
    out += ",\"executor_attempts\":" +
           std::to_string(qc.executor_attempts) +
           ",\"executor_returns\":" + std::to_string(qc.executor_returns) +
           ",\"executor_faults\":" + std::to_string(qc.executor_faults) +
           ",\"executor_attempts_equation_valid\":";
    AppendBool(out, guest_queue_executor_partition_valid);
    out += ",\"completed\":" + std::to_string(qc.completed) +
           ",\"completed_success\":" +
           std::to_string(qc.completed_success) +
           ",\"completed_rejected\":" +
           std::to_string(qc.completed_rejected) +
           ",\"completed_cancelled\":" +
           std::to_string(qc.completed_cancelled) +
           ",\"completed_expired\":" +
           std::to_string(qc.completed_expired) +
           ",\"completed_unavailable\":" +
           std::to_string(qc.completed_unavailable) +
           ",\"completed_wrong_thread\":" +
           std::to_string(qc.completed_wrong_thread) +
           ",\"completed_guest_fault\":" +
           std::to_string(qc.completed_guest_fault) +
           ",\"completion_status_partition_valid\":";
    AppendBool(out, guest_queue_completion_status_partition_valid);
    out += ",\"completed_mode_none\":" +
           std::to_string(qc.completed_mode_none) +
           ",\"completed_mode_guest_call_frame\":" +
           std::to_string(qc.completed_mode_guest_call_frame) +
           ",\"completed_mode_host_diagnostic\":" +
           std::to_string(qc.completed_mode_host_diagnostic) +
           ",\"execution_mode_partition_valid\":";
    AppendBool(out, guest_queue_execution_mode_partition_valid);
    out += ",\"outstanding\":" + std::to_string(queue.outstanding) +
           ",\"completions_pending\":" +
           std::to_string(queue.completions_pending) +
           ",\"shutdown_cancellations\":" +
           std::to_string(impl_->guest_queue_shutdown_cancellations) +
           ",\"shutdown_cancellation_valid\":";
    AppendBool(out, guest_queue_shutdown_cancellation_valid);
    out += ",\"terminal_delivery_valid\":";
    AppendBool(out, guest_queue_terminal_delivery_valid);
    out += ",\"completion_observations\":" +
           std::to_string(impl_->completed_total) +
           ",\"observation_equation_valid\":";
    AppendBool(out, guest_queue_observation_equation_valid);
    out += ",\"admitted_balance_valid\":";
    AppendBool(out, guest_queue_admitted_balance_valid);
    out += ",\"terminal_gate_valid\":";
    AppendBool(out, guest_queue_terminal_gate_valid);
    out += ",\"evidence_complete\":";
    AppendBool(out, guest_queue_terminal_gate_valid);
    out += "}\n";
  }
  {
    out +=
        "{\"record\":\"frontend_readiness_witness_terminal\",\"engaged\":";
    AppendBool(out, frontend_witness_engaged);
    out += ",\"terminal_snapshot\":";
    AppendBool(out, impl_->frontend_witness_terminal_seen);
    out += ",\"capture_phase\":";
    AppendQuoted(out, StableName(witness_capture.phase));
    out += ",\"capture_calls\":" + std::to_string(wc.calls) +
           ",\"capture_non_candidates\":" +
           std::to_string(wc.non_candidates) +
           ",\"capture_attempts\":" + std::to_string(wc.capture_attempts) +
           ",\"capture_captured\":" + std::to_string(wc.captured) +
           ",\"capture_failed\":" + std::to_string(wc.failed) +
           ",\"capture_reentries\":" + std::to_string(wc.reentries) +
           ",\"capture_overlaps\":" + std::to_string(wc.overlaps) +
           ",\"capture_repeats\":" + std::to_string(wc.repeats) +
           ",\"capture_captured_terminal_passthroughs\":" +
           std::to_string(wc.captured_terminal_passthroughs) +
           ",\"capture_failed_terminal_passthroughs\":" +
           std::to_string(wc.failed_terminal_passthroughs) +
           ",\"capture_originals\":" + std::to_string(wc.originals) +
           ",\"capture_original_returns\":" +
           std::to_string(wc.original_returns) +
           ",\"capture_original_faults\":" +
           std::to_string(wc.original_faults) +
           ",\"capture_original_inflight\":" +
           std::to_string(wc.original_inflight) +
           ",\"capture_observations\":" +
           std::to_string(wc.observations) +
           ",\"capture_equations_valid\":";
    AppendBool(out, frontend_witness_capture_equations_valid);
    out += ",\"ingress_bound\":";
    AppendBool(out, impl_->frontend_witness_terminal_ingress_bound);
    out += ",\"ingress_submissions\":" + std::to_string(wi.submissions) +
           ",\"ingress_accepted\":" + std::to_string(wi.accepted) +
           ",\"ingress_full_losses\":" + std::to_string(wi.full_losses) +
           ",\"ingress_rejected_closed\":" +
           std::to_string(wi.rejected_closed) +
           ",\"ingress_drain_calls\":" + std::to_string(wi.drain_calls) +
           ",\"ingress_wrong_owner_drains\":" +
           std::to_string(wi.wrong_owner_drains) +
           ",\"ingress_empty_drains\":" +
           std::to_string(wi.empty_drains) +
           ",\"ingress_drained\":" + std::to_string(wi.drained) +
           ",\"ingress_producer_same\":" +
           std::to_string(wi.producer_same) +
           ",\"ingress_producer_other\":" +
           std::to_string(wi.producer_other) +
           ",\"ingress_producer_zero\":" +
           std::to_string(wi.producer_zero) +
           ",\"ingress_shutdown_censored\":" +
           std::to_string(wi.shutdown_censored) +
           ",\"ingress_pending\":" + std::to_string(wi.pending) +
           ",\"ingress_transport_losses\":" +
           std::to_string(wi.transport_losses) +
           ",\"ingress_losses\":" + std::to_string(wi.losses) +
           ",\"ingress_equations_valid\":";
    AppendBool(out, frontend_witness_ingress_equations_valid);
    out += ",\"prebind_observed\":" + std::to_string(wp.observed) +
           ",\"prebind_retained\":" + std::to_string(wp.retained) +
           ",\"prebind_replayed\":" + std::to_string(wp.replayed) +
           ",\"prebind_overflow\":" + std::to_string(wp.overflow) +
           ",\"prebind_shutdown_censored\":" +
           std::to_string(wp.shutdown_censored) +
           ",\"prebind_pending\":" + std::to_string(wp.pending) +
           ",\"prebind_equations_valid\":";
    AppendBool(out, frontend_witness_prebind_equations_valid);
    out += ",\"boundary_observations\":" +
           std::to_string(impl_->frontend_witness_boundary_observations) +
           ",\"duplicate_observations\":" +
           std::to_string(impl_->frontend_witness_duplicate_observations) +
           ",\"winner_present\":";
    AppendBool(out, impl_->frontend_witness_winner.has_value());
    out += ",\"result_valid\":";
    AppendBool(out, frontend_witness_result_valid);
    out += ",\"witness_gate_valid\":";
    AppendBool(out, frontend_witness_gate_valid);
    out += ",\"evidence_complete\":";
    AppendBool(out, frontend_witness_evidence_complete);
    out += "}\n";
  }
  const auto append_main_handoff_run = [&](const MainHandoffRun& run) {
    const auto& evidence = run.shape.evidence;
    const auto& derived = run.shape.derived;
    out += "{\"record\":\"main_handoff_span_run\",\"provenance\":";
    AppendQuoted(out, StableName(run.provenance));
    if (run.provenance == MainHandoffProvenance::OwnerBoundaryDrain) {
      out += ",\"first_boundary\":" + std::to_string(run.first_boundary) +
             ",\"last_boundary\":" + std::to_string(run.last_boundary) +
             ",\"boundary_count\":" + std::to_string(run.count);
    }
    out += ",\"first_sequence\":" + std::to_string(run.first_sequence) +
           ",\"last_sequence\":" + std::to_string(run.last_sequence) +
           ",\"count\":" + std::to_string(run.count) +
           ",\"caller\":\"expected_main_loop\",\"owner_relation\":";
    AppendQuoted(out, run.provenance == MainHandoffProvenance::OwnerBoundaryDrain
                          ? "same_boundary_owner"
                          : "terminal_censored");
    out += ",\"original_returned\":true,\"ack_entries\":" +
           std::to_string(evidence.ack_entries) +
           ",\"ack_returns\":" + std::to_string(evidence.ack_returns) +
           ",\"ack_open\":" + std::to_string(derived.ack_open) +
           ",\"ack_expected\":" + std::to_string(evidence.ack_expected) +
           ",\"ack_unknown\":" + std::to_string(evidence.ack_unknown) +
           ",\"ack_balance_valid\":";
    AppendBool(out, derived.ack_balance_valid);
    out += ",\"ack_caller_partition_valid\":";
    AppendBool(out, derived.ack_caller_partition_valid);
    out += ",\"ack_reported_balanced\":"; AppendBool(out, evidence.ack_balanced);
    out += ",\"ack_caller_stable\":"; AppendBool(out, evidence.ack_caller_stable);
    out += ",\"ack_thread_match\":"; AppendBool(out, evidence.ack_thread_match);
    out += ",\"ack_before_coordinator\":"; AppendBool(out, evidence.ack_before_coordinator);
    out += ",\"ack_reentered\":"; AppendBool(out, evidence.ack_reentered);
    out += ",\"ack_attached\":"; AppendBool(out, evidence.ack_attached);
    out += ",\"df50_entries\":" +
           std::to_string(evidence.df50_entries) +
           ",\"df50_returns\":" + std::to_string(evidence.df50_returns) +
           ",\"df50_open\":" + std::to_string(derived.df50_open) +
           ",\"df50_balance_valid\":";
    AppendBool(out, derived.df50_balance_valid);
    out += ",\"df50_reported_balanced\":";
    AppendBool(out, evidence.df50_balanced);
    out += ",\"coordinator_thread_stable\":";
    AppendBool(out, evidence.coordinator_thread_stable);
    out += ",\"coordinator_exclusive\":";
    AppendBool(out, evidence.coordinator_exclusive);
    out += ",\"df50_thread_match\":";
    AppendBool(out, evidence.df50_thread_match);
    out += ",\"df50_owner_stable\":";
    AppendBool(out, evidence.df50_owner_stable);
    out += ",\"nested_scope\":";
    AppendBool(out, evidence.nested_scope);
    out += ",\"producer_publication_delta\":" +
           std::to_string(evidence.producer_publications) +
           ",\"producer_caller_deltas\":{\"path_a\":" +
           std::to_string(evidence.producer_path_a) + ",\"path_b\":" +
           std::to_string(evidence.producer_path_b) + ",\"unknown\":" +
           std::to_string(evidence.producer_unknown) +
           "},\"producer_caller_sum_mod32\":" +
           std::to_string(derived.producer_caller_sum) +
           ",\"producer_caller_sum_wrapped\":";
    AppendBool(out, derived.producer_caller_sum_wrapped);
    out += ",\"producer_equation_valid\":";
    AppendBool(out, derived.producer_equation_valid);
    out += ",\"producer_epoch_stable\":";
    AppendBool(out, evidence.producer_epoch_stable);
    out += ",\"producer_thread_partition\":{\"same\":" +
           std::to_string(evidence.producer_same_thread) + ",\"other\":" +
           std::to_string(evidence.producer_other_thread) +
           "},\"producer_thread_partition_valid\":";
    AppendBool(out, derived.producer_thread_partition_valid);
    out += ",\"producer_owner_partition\":{\"same\":" +
           std::to_string(evidence.producer_same_owner) + ",\"other\":" +
           std::to_string(evidence.producer_other_owner) +
           "},\"producer_owner_partition_valid\":";
    AppendBool(out, derived.producer_owner_partition_valid);
    out += ",\"composed_valid\":";
    AppendBool(out, derived.composed_valid);
    out += ",\"before_next_boundary\":";
    AppendBool(out,
               run.provenance == MainHandoffProvenance::OwnerBoundaryDrain);
    out += ",\"terminal_censored\":";
    AppendBool(out,
               run.provenance == MainHandoffProvenance::TerminalIngressDrain);
    out += "}\n";
  };
  for (const auto& ref : impl_->main_handoff_record_order) {
    if (ref.run)
      append_main_handoff_run(impl_->main_handoff_runs[ref.index]);
    else
      out += impl_->main_handoff_critical_records[ref.index];
  }
  const auto append_main_tail_task_visit_run =
      [&](const MainTailTaskVisitRun& run) {
    const auto& e = run.shape.evidence;
    const auto& d = run.shape.derived;
    out += "{\"record\":\"main_tail_task_visit_run\",\"provenance\":";
    AppendQuoted(out, run.terminal ? "terminal_ingress_drain"
                                   : "owner_boundary_drain");
    if (!run.terminal) {
      out += ",\"first_boundary\":" + std::to_string(run.first_boundary) +
             ",\"last_boundary\":" + std::to_string(run.last_boundary) +
             ",\"first_handoff_sequence\":" +
             std::to_string(run.first_handoff_sequence) +
             ",\"last_handoff_sequence\":" +
             std::to_string(run.last_handoff_sequence);
    }
    out += ",\"first_sequence\":" + std::to_string(run.first_sequence) +
           ",\"last_sequence\":" + std::to_string(run.last_sequence) +
           ",\"first_interval_ordinal\":" +
           std::to_string(run.first_interval_ordinal) +
           ",\"last_interval_ordinal\":" +
           std::to_string(run.last_interval_ordinal) +
           ",\"count\":" + std::to_string(run.count) +
           ",\"task_entries\":" + std::to_string(e.task_entries) +
           ",\"task_returns\":" + std::to_string(e.task_returns) +
           ",\"task_open\":" + std::to_string(d.task_open) +
           ",\"expected_caller_entries\":" +
           std::to_string(e.expected_caller_entries) +
           ",\"unknown_caller_entries\":" +
           std::to_string(e.unknown_caller_entries) +
           ",\"opaque_entries\":" + std::to_string(e.opaque_entries) +
           ",\"opaque_returns\":" + std::to_string(e.opaque_returns) +
           ",\"opaque_open\":" + std::to_string(d.opaque_open) +
           ",\"expected_opaque_caller_entries\":" +
           std::to_string(e.expected_opaque_caller_entries) +
           ",\"unknown_opaque_caller_entries\":" +
           std::to_string(e.unknown_opaque_caller_entries) +
           ",\"interval_thread_stable\":";
    AppendBool(out, e.interval_thread_stable);
    out += ",\"task_thread_match\":"; AppendBool(out, e.task_thread_match);
    out += ",\"task_caller_stable\":"; AppendBool(out, e.task_caller_stable);
    out += ",\"task_balanced\":"; AppendBool(out, e.task_balanced);
    out += ",\"reentered\":"; AppendBool(out, e.reentered);
    out += ",\"opaque_thread_match\":"; AppendBool(out, e.opaque_thread_match);
    out += ",\"opaque_caller_stable\":"; AppendBool(out, e.opaque_caller_stable);
    out += ",\"opaque_balanced\":"; AppendBool(out, e.opaque_balanced);
    out += ",\"opaque_reentered\":"; AppendBool(out, e.opaque_reentered);
    out += ",\"task_before_opaque\":"; AppendBool(out, e.task_before_opaque);
    out += ",\"boundary_thread_match\":"; AppendBool(out, e.boundary_thread_match);
    out += ",\"balance_valid\":"; AppendBool(out, d.balance_valid);
    out += ",\"caller_partition_valid\":"; AppendBool(out, d.caller_partition_valid);
    out += ",\"opaque_balance_valid\":"; AppendBool(out, d.opaque_balance_valid);
    out += ",\"opaque_caller_partition_valid\":"; AppendBool(out, d.opaque_caller_partition_valid);
    out += ",\"task_opaque_order_valid\":"; AppendBool(out, d.order_valid);
    out += ",\"composed_valid\":"; AppendBool(out, d.composed_valid);
    out += ",\"same_boundary_handoff_paired\":"; AppendBool(out, !run.terminal);
    out += ",\"terminal_censored\":"; AppendBool(out, run.terminal);
    out += "}\n";
  };
  for (const auto& ref : impl_->main_tail_task_visit_record_order) {
    if (ref.run)
      append_main_tail_task_visit_run(
          impl_->main_tail_task_visit_runs[ref.index]);
    else
      out += impl_->main_tail_task_visit_critical_records[ref.index];
  }
  for (const auto& record : impl_->camera_lifecycle_critical_records)
    out += record;
  for (const auto& record : impl_->camera_collector_critical_records)
    out += record;
  for (const auto& span : impl_->camera_collector_clean_shapes) {
    out += "{\"record\":\"camera_collector_clean_sweep_shape\"";
    if (span.terminal_batch != 0) {
      out += ",\"provenance\":\"terminal_ingress_drain\",\"terminal_batch\":" +
             std::to_string(span.terminal_batch);
    } else {
      out += ",\"first_boundary\":" +
             std::to_string(span.first_boundary) + ",\"last_boundary\":" +
             std::to_string(span.last_boundary);
    }
    out += ",\"first_sequence\":" +
           std::to_string(span.first_sequence) + ",\"last_sequence\":" +
           std::to_string(span.last_sequence) + ",\"count\":" +
           std::to_string(span.count) + ",\"caller_role\":";
    AppendQuoted(out, StableName(span.caller));
    out += ",\"pre_count\":" + std::to_string(span.pre_count) +
           ",\"post_count\":" + std::to_string(span.post_count) +
           ",\"observed_pre_nodes\":" +
           std::to_string(span.observed_pre_nodes) +
           ",\"observed_post_nodes\":" +
           std::to_string(span.observed_post_nodes) +
           ",\"completed_removals\":" +
           std::to_string(span.completed_removals) +
           ",\"removal_candidates\":" +
           std::to_string(span.removal_candidates) +
           ",\"envelope_count\":" + std::to_string(span.envelope_count) +
           "}\n";
  }
  const auto append_standalone_run = [&out](const auto& run) {
    out += "{\"record\":\"camera_lifecycle_span\"";
    if (run.terminal_batch != 0) {
      out += ",\"provenance\":\"terminal_ingress_drain\",\"terminal_batch\":" +
             std::to_string(run.terminal_batch);
    } else {
      out += ",\"first_boundary\":" +
             std::to_string(run.first_boundary) + ",\"last_boundary\":" +
             std::to_string(run.last_boundary);
    }
    out += ",\"boundary_count\":" +
           std::to_string(run.boundary_count) +
           ",\"observations_per_boundary\":" +
           std::to_string(run.observations_per_boundary) + ",\"shapes\":[";
    for (std::size_t index = 0; index < run.shapes.size(); ++index) {
      if (index != 0) out += ',';
      const auto& shape = run.shapes[index];
      out += "{\"count_per_boundary\":" + std::to_string(shape.count) +
             ",\"kind\":";
      AppendQuoted(out, StableName(shape.key.kind));
      out += ",\"caller_role\":";
      AppendQuoted(out, StableName(shape.key.caller));
      out += ",\"clear_role\":"; AppendQuoted(out, StableName(shape.key.clear_role));
      out += ",\"composition_status\":"; AppendQuoted(out, StableName(shape.key.status));
      out += ",\"reason\":"; AppendQuoted(out, StableName(shape.key.reason));
      out += ",\"owner_present\":"; AppendBool(out, shape.key.owner_present);
      out += ",\"nested_clear_seen\":"; AppendBool(out, shape.key.nested_clear_seen);
      out += ",\"pre_read_valid\":"; AppendBool(out, shape.key.pre_read_valid);
      out += ",\"post_read_valid\":"; AppendBool(out, shape.key.post_read_valid);
      out += ",\"post_zero\":"; AppendBool(out, shape.key.post_zero);
      out += ",\"postcondition_match\":"; AppendBool(out, shape.key.postcondition_match);
      out += ",\"provisional_generation\":" +
             std::to_string(shape.key.provisional_generation) +
             ",\"continuity_valid\":";
      AppendBool(out, shape.key.continuity_valid);
      out += '}';
    }
    out += "]}\n";
  };
  for (const auto& run : impl_->camera_lifecycle_spans)
    append_standalone_run(run);
  if (impl_->pending_standalone_run)
    append_standalone_run(*impl_->pending_standalone_run);
  for (const auto& exemplar : impl_->camera_lifecycle_contract_exemplars) {
    out += "{\"record\":\"camera_lifecycle_contract_exemplar\",\"clause\":";
    AppendQuoted(out, StableName(exemplar.clause));
    if (exemplar.terminal_batch != 0) {
      out += ",\"provenance\":\"terminal_ingress_drain\",\"terminal_batch\":" +
             std::to_string(exemplar.terminal_batch);
    } else {
      out += ",\"boundary\":" +
             std::to_string(exemplar.boundary);
    }
    out += ",\"sequence\":" + std::to_string(exemplar.sequence) +
           ",\"kind\":";
    AppendQuoted(out, StableName(exemplar.kind));
    out += ",\"caller_role\":"; AppendQuoted(out, StableName(exemplar.caller));
    out += ",\"clear_role\":"; AppendQuoted(out, StableName(exemplar.clear_role));
    out += ",\"composition_status\":"; AppendQuoted(out, StableName(exemplar.status));
    out += ",\"reason\":"; AppendQuoted(out, StableName(exemplar.reason));
    out += ",\"owner_present\":"; AppendBool(out, exemplar.owner_present);
    out += ",\"nested_clear_seen\":"; AppendBool(out, exemplar.nested_clear_seen);
    out += ",\"pre_read_valid\":"; AppendBool(out, exemplar.pre_read_valid);
    out += ",\"post_read_valid\":"; AppendBool(out, exemplar.post_read_valid);
    out += ",\"post_zero\":"; AppendBool(out, exemplar.post_zero);
    out += ",\"postcondition_match\":"; AppendBool(out, exemplar.postcondition_match);
    out += ",\"provisional_generation\":" +
           std::to_string(exemplar.provisional_generation) +
           ",\"continuity_valid\":";
    AppendBool(out, exemplar.continuity_valid);
    out += "}\n";
  }

  out += "{\"record\":\"summary\",\"boundary_entries\":" +
         std::to_string(impl_->boundary_entries) +
         ",\"original_returns\":" + std::to_string(impl_->original_returns) +
         ",\"post_original_operations\":" +
         std::to_string(impl_->post_original_operations) +
         ",\"original_first\":";
  AppendBool(out, original_first);
  out += ",\"dispatcher_wrapper_engagement_observed\":";
  AppendBool(out, dispatcher_wrapper_engagement_observed);
  out += ",\"dispatcher_wrapper_entries\":" +
         std::to_string(dispatcher_wrapper.entries) +
         ",\"dispatcher_wrapper_returns\":" +
         std::to_string(dispatcher_wrapper.returns) +
         ",\"dispatcher_wrapper_expected_collector_entries\":" +
         std::to_string(dispatcher_wrapper.expected_collector_entries) +
         ",\"dispatcher_wrapper_known_direct_entries\":" +
         std::to_string(dispatcher_wrapper.known_direct_entries) +
         ",\"dispatcher_wrapper_other_entries\":" +
         std::to_string(dispatcher_wrapper.other_entries) +
         ",\"dispatcher_wrapper_class_equation_valid\":";
  AppendBool(out, dispatcher_wrapper_class_equation_valid);
  out += ",\"dispatcher_wrapper_balance_valid\":";
  AppendBool(out, dispatcher_wrapper_balance_valid);
  out +=
         ",\"order_violations\":" + std::to_string(impl_->order_violations) +
         ",\"open_boundaries\":" +
         std::to_string(impl_->active_boundaries.size()) +
         ",\"predicate_edges\":" + std::to_string(impl_->predicate_edges) +
         ",\"frontend_unavailable_total\":" +
         std::to_string(impl_->frontend_unavailable_total) +
         ",\"frontend_unavailable_edges\":" +
         std::to_string(impl_->frontend_unavailable_edges) +
         ",\"frontend_unavailable_by_reason\":{";
  for (std::size_t index = 0; index < kFrontendUnavailableReasons.size();
       ++index) {
    if (index != 0) out += ',';
    AppendQuoted(out, StableName(kFrontendUnavailableReasons[index]));
    out += ':' + std::to_string(impl_->frontend_unavailable_by_reason[index]);
  }
  out += "}";
  out += ",\"pause_setter_records\":" +
         std::to_string(impl_->pause_setter_records) +
         ",\"pause_ingress_accepted\":" +
         std::to_string(impl_->pause_ingress_counters.accepted) +
         ",\"pause_ingress_dropped\":" +
         std::to_string(impl_->pause_ingress_counters.dropped) +
         ",\"pause_ingress_mismatches\":" +
         std::to_string(impl_->pause_ingress_counters.mismatches) +
         ",\"pause_ingress_drained\":" +
         std::to_string(impl_->pause_ingress_counters.drained) +
         ",\"pause_ingress_pending\":" + std::to_string(pause_pending) +
         ",\"pause_ingress_wrong_owner_drains\":" +
         std::to_string(impl_->pause_ingress_counters.wrong_owner_drains) +
         ",\"pause_ingress_rejected_closed\":" +
         std::to_string(impl_->pause_ingress_counters.rejected_closed);
  out += ",\"movie_observations\":" +
         std::to_string(impl_->movie_observations) +
         ",\"movie_observation_records\":" +
         std::to_string(impl_->movie_observation_records) +
         ",\"movie_invalid_observations\":" +
         std::to_string(impl_->movie_invalid_observations) +
         ",\"movie_contract_mismatches\":" +
         std::to_string(impl_->movie_contract_mismatches) +
         ",\"movie_observations_by_reason\":{";
  for (std::size_t index = 0; index < kMovieObservationReasons.size();
       ++index) {
    if (index != 0) out += ',';
    AppendQuoted(out, StableName(kMovieObservationReasons[index]));
    out += ':' + std::to_string(impl_->movie_observations_by_reason[index]);
  }
  out += "}";
  out += ",\"movie_sequence_first\":" +
         std::to_string(impl_->movie_first_sequence) +
         ",\"movie_sequence_last\":" +
         std::to_string(impl_->movie_last_sequence) +
         ",\"movie_sequence_zero\":" +
         std::to_string(impl_->movie_zero_sequences) +
         ",\"movie_sequence_nonmonotonic\":" +
         std::to_string(impl_->movie_nonmonotonic_sequences) +
         ",\"movie_sequence_gaps\":" +
         std::to_string(impl_->movie_sequence_gaps) +
         ",\"movie_ingress_accepted\":" +
         std::to_string(impl_->movie_ingress_counters.accepted) +
         ",\"movie_ingress_dropped\":" +
         std::to_string(impl_->movie_ingress_counters.dropped) +
         ",\"movie_ingress_drained\":" +
         std::to_string(impl_->movie_ingress_counters.drained) +
         ",\"movie_ingress_pending\":" + std::to_string(movie_pending) +
         ",\"movie_ingress_wrong_owner_drains\":" +
         std::to_string(impl_->movie_ingress_counters.wrong_owner_drains) +
         ",\"movie_ingress_producer_owner_mismatches\":" +
         std::to_string(
             impl_->movie_ingress_counters.producer_owner_mismatches) +
         ",\"movie_ingress_rejected_closed\":" +
         std::to_string(impl_->movie_ingress_counters.rejected_closed);
  out += ",\"movie_evidence_complete\":";
  AppendBool(out, movie_evidence_complete);
  out += ",\"movie_evidence_clean\":";
  AppendBool(out, movie_evidence_clean);
  out += ",\"skater_observations\":" +
         std::to_string(impl_->skater_observations) +
         ",\"skater_observation_records\":" +
         std::to_string(impl_->skater_observation_records) +
         ",\"skater_invalid_observations\":" +
         std::to_string(impl_->skater_invalid_observations) +
         ",\"skater_contract_mismatches\":" +
         std::to_string(impl_->skater_contract_mismatches);
  auto append_skater_counts = [&out](std::string_view name, const auto& values,
                                     const auto& counts) {
    out += ",\""; out += name; out += "\":{";
    for (std::size_t index = 0; index < values.size(); ++index) {
      if (index != 0) out += ',';
      AppendQuoted(out, StableName(values[index]));
      out += ':' + std::to_string(counts[index]);
    }
    out += '}';
  };
  append_skater_counts("skater_observations_by_reason", kSkaterReasons,
                       impl_->skater_by_reason);
  append_skater_counts("skater_observations_by_caller", kSkaterCallers,
                       impl_->skater_by_caller);
  append_skater_counts("skater_observations_by_kind", kSkaterKinds,
                       impl_->skater_by_kind);
  append_skater_counts("skater_observations_by_shape", kSkaterShapes,
                       impl_->skater_by_shape);
  out += ",\"skater_sequence_first\":" +
         std::to_string(impl_->skater_first_sequence) +
         ",\"skater_sequence_last\":" +
         std::to_string(impl_->skater_last_sequence) +
         ",\"skater_sequence_zero\":" +
         std::to_string(impl_->skater_zero_sequences) +
         ",\"skater_sequence_nonmonotonic\":" +
         std::to_string(impl_->skater_nonmonotonic_sequences) +
         ",\"skater_sequence_gaps\":" +
         std::to_string(impl_->skater_sequence_gaps) +
         ",\"skater_ingress_accepted\":" +
         std::to_string(impl_->skater_ingress_counters.accepted) +
         ",\"skater_ingress_completed_rekeys\":" +
         std::to_string(impl_->skater_ingress_counters.completed_rekeys) +
         ",\"skater_ingress_logical_records\":" +
         std::to_string(skater_logical_records) +
         ",\"skater_ingress_drained\":" +
         std::to_string(impl_->skater_ingress_counters.drained) +
         ",\"skater_ingress_pending\":" + std::to_string(skater_pending) +
         ",\"skater_ingress_dropped\":" +
         std::to_string(impl_->skater_ingress_counters.dropped) +
         ",\"skater_ingress_rejected_closed\":" +
         std::to_string(impl_->skater_ingress_counters.rejected_closed) +
         ",\"skater_ingress_unbound_owner_rejections\":" +
         std::to_string(
             impl_->skater_ingress_counters.unbound_owner_rejections) +
         ",\"skater_ingress_manager_mismatches\":" +
         std::to_string(impl_->skater_ingress_counters.manager_mismatches) +
         ",\"skater_ingress_key_mismatches\":" +
         std::to_string(impl_->skater_ingress_counters.key_mismatches) +
         ",\"skater_ingress_rekey_orphans\":" +
         std::to_string(impl_->skater_ingress_counters.rekey_orphans) +
         ",\"skater_ingress_incomplete_rekeys\":" +
         std::to_string(impl_->skater_ingress_counters.incomplete_rekeys) +
         ",\"skater_ingress_producer_owner_mismatches\":" +
         std::to_string(impl_->skater_ingress_counters.producer_owner_mismatches) +
         ",\"skater_ingress_wrong_owner_drains\":" +
         std::to_string(impl_->skater_ingress_counters.wrong_owner_drains) +
         ",\"skater_ingress_structural_failures\":" +
         std::to_string(impl_->skater_ingress_counters.structural_failures) +
         ",\"skater_ingress_unknown_callers\":" +
         std::to_string(impl_->skater_ingress_counters.unknown_callers) +
         ",\"skater_evidence_complete\":";
  AppendBool(out, skater_evidence_complete);
  out += ",\"skater_evidence_clean\":";
  AppendBool(out, skater_evidence_clean);
  out += ",\"loading_screen_observations\":" +
         std::to_string(impl_->loading_screen_observations) +
         ",\"loading_screen_observation_records\":" +
         std::to_string(impl_->loading_screen_observation_records) +
         ",\"loading_screen_invalid_observations\":" +
         std::to_string(impl_->loading_screen_invalid_observations) +
         ",\"loading_screen_contract_mismatches\":" +
         std::to_string(impl_->loading_screen_contract_mismatches);
  append_skater_counts("loading_screen_observations_by_reason",
                       kLoadingScreenReasons,
                       impl_->loading_screen_by_reason);
  append_skater_counts("loading_screen_observations_by_operation",
                       kLoadingScreenOperations,
                       impl_->loading_screen_by_operation);
  append_skater_counts("loading_screen_observations_by_caller",
                       kLoadingScreenCallers,
                       impl_->loading_screen_by_caller);
  out += ",\"loading_screen_sequence_first\":" +
         std::to_string(impl_->loading_screen_first_sequence) +
         ",\"loading_screen_sequence_last\":" +
         std::to_string(impl_->loading_screen_last_sequence) +
         ",\"loading_screen_sequence_zero\":" +
         std::to_string(impl_->loading_screen_zero_sequences) +
         ",\"loading_screen_sequence_nonmonotonic\":" +
         std::to_string(impl_->loading_screen_nonmonotonic_sequences) +
         ",\"loading_screen_sequence_gaps\":" +
         std::to_string(impl_->loading_screen_sequence_gaps) +
         ",\"loading_screen_ingress_accepted\":" +
         std::to_string(impl_->loading_screen_ingress_counters.accepted) +
         ",\"loading_screen_ingress_dropped\":" +
         std::to_string(impl_->loading_screen_ingress_counters.dropped) +
         ",\"loading_screen_ingress_rejected_closed\":" +
         std::to_string(impl_->loading_screen_ingress_counters.rejected_closed) +
         ",\"loading_screen_ingress_wrong_owner_drains\":" +
         std::to_string(
             impl_->loading_screen_ingress_counters.wrong_owner_drains) +
         ",\"loading_screen_ingress_producer_owner_mismatches\":" +
         std::to_string(impl_->loading_screen_ingress_counters
                            .producer_owner_mismatches) +
         ",\"loading_screen_ingress_unknown_callers\":" +
         std::to_string(impl_->loading_screen_ingress_counters.unknown_callers) +
         ",\"loading_screen_ingress_caller_operation_mismatches\":" +
         std::to_string(impl_->loading_screen_ingress_counters
                            .caller_operation_mismatches) +
         ",\"loading_screen_ingress_invalid_active_reads\":" +
         std::to_string(
             impl_->loading_screen_ingress_counters.invalid_active_reads) +
         ",\"loading_screen_ingress_postcondition_mismatches\":" +
         std::to_string(impl_->loading_screen_ingress_counters
                            .postcondition_mismatches) +
         ",\"loading_screen_ingress_drained\":" +
         std::to_string(impl_->loading_screen_ingress_counters.drained) +
         ",\"loading_screen_ingress_pending\":" +
         std::to_string(loading_screen_pending) +
         ",\"loading_screen_prebind_observed\":" +
         std::to_string(loading_prebind.observed) +
         ",\"loading_screen_prebind_retained\":" +
         std::to_string(loading_prebind.retained) +
         ",\"loading_screen_prebind_replayed\":" +
         std::to_string(loading_prebind.replayed) +
         ",\"loading_screen_prebind_lost\":" +
         std::to_string(loading_prebind.lost) +
         ",\"loading_screen_prebind_pending\":" +
         std::to_string(loading_prebind.pending) +
         ",\"loading_screen_prebind_overflow\":" +
         std::to_string(loading_prebind.overflow) +
         ",\"loading_screen_prebind_replay_failures\":" +
         std::to_string(loading_prebind.replay_failures) +
         ",\"loading_screen_prebind_shutdown_discards\":" +
         std::to_string(loading_prebind.shutdown_discards) +
         ",\"loading_screen_prebind_integrity\":";
  AppendBool(out, loading_prebind.integrity);
  out += ",\"loading_screen_prebind_integrity_report_valid\":";
  AppendBool(out, loading_prebind_integrity_report_valid);
  out += ",\"loading_screen_prebind_observation_equation_valid\":";
  AppendBool(out, loading_prebind_observation_equation_valid);
  out += ",\"loading_screen_prebind_retention_equation_valid\":";
  AppendBool(out, loading_prebind_retention_equation_valid);
  out += ",\"loading_screen_prebind_loss_equation_valid\":";
  AppendBool(out, loading_prebind_loss_equation_valid);
  out += ",\"loading_screen_prebind_complete\":";
  AppendBool(out, loading_prebind_complete);
  out +=
         ",\"loading_screen_evidence_complete\":";
  AppendBool(out, loading_screen_evidence_complete);
  out += ",\"loading_screen_evidence_clean\":";
  AppendBool(out, loading_screen_evidence_clean);
  out += ",\"loading_screen_normalizer_engaged\":";
  AppendBool(out, loading_screen_normalizer_engaged);
  out += ",\"loading_screen_normalizer_terminal_seen\":";
  AppendBool(out, impl_->loading_screen_normalizer_terminal.has_value());
  out += ",\"loading_screen_normalizer_records\":" +
         std::to_string(impl_->loading_screen_normalization_records) +
         ",\"loading_screen_normalizer_batches\":" +
         std::to_string(normalizer.batches) +
         ",\"loading_screen_normalizer_normalized_batches\":" +
         std::to_string(normalizer.normalized_batches) +
         ",\"loading_screen_normalizer_empty_batches\":" +
         std::to_string(normalizer.empty_batches) +
         ",\"loading_screen_normalizer_observations\":" +
         std::to_string(normalizer.observations) +
         ",\"loading_screen_normalizer_outputs\":" +
         std::to_string(normalizer.outputs) +
         ",\"loading_screen_normalizer_errors\":" +
         std::to_string(normalizer.errors) +
         ",\"loading_screen_normalizer_usable\":" +
         std::to_string(normalizer.usable) +
         ",\"loading_screen_normalizer_unusable\":" +
         std::to_string(normalizer.unusable) +
         ",\"loading_screen_normalizer_show\":" +
         std::to_string(normalizer.show) +
         ",\"loading_screen_normalizer_hide\":" +
         std::to_string(normalizer.hide) +
         ",\"loading_screen_normalizer_establishments\":" +
         std::to_string(normalizer.establishments) +
         ",\"loading_screen_normalizer_assertions\":" +
         std::to_string(normalizer.assertions) +
         ",\"loading_screen_normalizer_withdrawals\":" +
         std::to_string(normalizer.withdrawals) +
         ",\"loading_screen_normalizer_idempotent_repeats\":" +
         std::to_string(normalizer.idempotent_repeats) +
         ",\"loading_screen_normalizer_transient_batches\":" +
         std::to_string(normalizer.transient_batches) +
         ",\"loading_screen_normalizer_invalid_batches\":" +
         std::to_string(normalizer.invalid_batches) +
         ",\"loading_screen_normalizer_closed_rejections\":" +
         std::to_string(normalizer.closed_rejections) +
         ",\"loading_screen_normalizer_sequence_zero_batches\":" +
         std::to_string(normalizer.sequence_zero_batches) +
         ",\"loading_screen_normalizer_noncontiguous_sequence_batches\":" +
         std::to_string(normalizer.noncontiguous_sequence_batches) +
         ",\"loading_screen_normalizer_state_invalidations\":" +
         std::to_string(normalizer.state_invalidations) +
         ",\"loading_screen_normalizer_state_reestablishments\":" +
         std::to_string(normalizer.state_reestablishments) +
         ",\"loading_screen_normalizer_has_state\":";
  AppendBool(out, normalizer_terminal.has_state);
  out += ",\"loading_screen_normalizer_active\":";
  AppendBool(out, normalizer_terminal.active);
  out += ",\"loading_screen_normalizer_expected_sequence\":" +
         std::to_string(normalizer_terminal.expected_sequence) +
         ",\"loading_screen_normalizer_closed\":";
  AppendBool(out, normalizer_terminal.closed);
  out += ",\"loading_screen_normalizer_batch_equation_valid\":";
  AppendBool(out, loading_screen_normalizer_batch_equation_valid);
  out += ",\"loading_screen_normalizer_input_output_error_equation_valid\":";
  AppendBool(out, loading_screen_normalizer_input_output_error_equation_valid);
  out += ",\"loading_screen_normalizer_observation_equation_valid\":";
  AppendBool(out, loading_screen_normalizer_observation_equation_valid);
  out += ",\"loading_screen_normalizer_operation_equation_valid\":";
  AppendBool(out, loading_screen_normalizer_operation_equation_valid);
  out += ",\"loading_screen_normalizer_transition_equation_valid\":";
  AppendBool(out, loading_screen_normalizer_transition_equation_valid);
  out += ",\"loading_screen_normalizer_equations_valid\":";
  AppendBool(out, loading_screen_normalizer_equations_valid);
  out += ",\"loading_screen_normalizer_raw_alignment_valid\":";
  AppendBool(out, loading_screen_normalizer_raw_alignment_valid);
  out += ",\"loading_screen_normalizer_ingress_alignment_valid\":";
  AppendBool(out, loading_screen_normalizer_ingress_alignment_valid);
  out += ",\"loading_screen_normalizer_record_equation_valid\":";
  AppendBool(out, loading_screen_normalizer_record_equation_valid);
  out += ",\"loading_screen_normalizer_gate_valid\":";
  AppendBool(out, loading_screen_normalizer_gate_valid);
  out += ",\"loading_screen_normalizer_evidence_complete\":";
  AppendBool(out, loading_screen_normalizer_evidence_complete);
  out += ",\"loading_screen_normalizer_evidence_clean\":";
  AppendBool(out, loading_screen_normalizer_evidence_clean);
  out += ",\"level_launch_engaged\":";
  AppendBool(out, level_launch_engaged);
  out += ",\"level_launch_terminal_seen\":";
  AppendBool(out, impl_->level_launch_terminal.has_value());
  out += ",\"level_launch_ingress_bound\":";
  AppendBool(out, level_launch_terminal.ingress_bound);
  out += ",\"level_launch_ingress_closed\":";
  AppendBool(out, level_launch_terminal.ingress_closed);
  out += ",\"level_launch_pending\":" +
         std::to_string(level_launch_terminal.pending) +
         ",\"level_launch_observations\":" +
         std::to_string(impl_->level_launch_observations) +
         ",\"level_launch_records\":" +
         std::to_string(impl_->level_launch_records) +
         ",\"level_launch_record_cap_losses\":" +
         std::to_string(impl_->level_launch_record_cap_losses) +
         ",\"level_launch_boundary_records\":" +
         std::to_string(impl_->level_launch_boundary_records) +
         ",\"level_launch_terminal_drain_records\":" +
         std::to_string(impl_->level_launch_terminal_drain_records) +
         ",\"level_launch_usable\":" +
         std::to_string(impl_->level_launch_usable) +
         ",\"level_launch_unusable\":" +
         std::to_string(impl_->level_launch_unusable) +
         ",\"level_launch_contract_mismatches\":" +
         std::to_string(impl_->level_launch_contract_mismatches) +
         ",\"level_launch_sequence_first\":" +
         std::to_string(impl_->level_launch_first_sequence) +
         ",\"level_launch_sequence_last\":" +
         std::to_string(impl_->level_launch_last_sequence) +
         ",\"level_launch_sequence_zero\":" +
         std::to_string(impl_->level_launch_zero_sequences) +
         ",\"level_launch_sequence_nonmonotonic\":" +
         std::to_string(impl_->level_launch_nonmonotonic_sequences) +
         ",\"level_launch_sequence_gaps\":" +
         std::to_string(impl_->level_launch_sequence_gaps) +
         ",\"level_launch_capture_entries\":" +
         std::to_string(launch_capture.entries) +
         ",\"level_launch_capture_original_calls\":" +
         std::to_string(launch_capture.original_calls) +
         ",\"level_launch_capture_returns\":" +
         std::to_string(launch_capture.returns) +
         ",\"level_launch_capture_faults\":" +
         std::to_string(launch_capture.faults) +
         ",\"level_launch_capture_inflight\":" +
         std::to_string(launch_capture.inflight) +
         ",\"level_launch_capture_diagnostic_read_faults\":" +
         std::to_string(launch_capture.diagnostic_read_faults) +
         ",\"level_launch_capture_sink_faults\":" +
         std::to_string(launch_capture.sink_faults) +
         ",\"level_launch_ingress_accepted\":" +
         std::to_string(launch_ingress.accepted) +
         ",\"level_launch_ingress_dropped\":" +
         std::to_string(launch_ingress.dropped) +
         ",\"level_launch_ingress_rejected_closed\":" +
         std::to_string(launch_ingress.rejected_closed) +
         ",\"level_launch_ingress_wrong_owner_drains\":" +
         std::to_string(launch_ingress.wrong_owner_drains) +
         ",\"level_launch_ingress_drained\":" +
         std::to_string(launch_ingress.drained) +
         ",\"level_launch_ingress_producer_owner_mismatches\":" +
         std::to_string(launch_ingress.producer_owner_mismatches) +
         ",\"level_launch_ingress_unknown_callers\":" +
         std::to_string(launch_ingress.unknown_callers) +
         ",\"level_launch_ingress_null_managers\":" +
         std::to_string(launch_ingress.null_managers) +
         ",\"level_launch_ingress_misaligned_managers\":" +
         std::to_string(launch_ingress.misaligned_managers) +
         ",\"level_launch_ingress_overflowing_managers\":" +
         std::to_string(launch_ingress.overflowing_managers) +
         ",\"level_launch_ingress_unavailable_manager_globals\":" +
         std::to_string(launch_ingress.unavailable_manager_globals) +
         ",\"level_launch_ingress_torn_manager_globals\":" +
         std::to_string(launch_ingress.torn_manager_globals) +
         ",\"level_launch_ingress_manager_mismatches\":" +
         std::to_string(launch_ingress.manager_mismatches) +
         ",\"level_launch_ingress_unavailable_pre_level_ids\":" +
         std::to_string(launch_ingress.unavailable_pre_level_ids) +
         ",\"level_launch_ingress_torn_pre_level_ids\":" +
         std::to_string(launch_ingress.torn_pre_level_ids) +
         ",\"level_launch_ingress_pre_level_id_mismatches\":" +
         std::to_string(launch_ingress.pre_level_id_mismatches) +
         ",\"level_launch_ingress_unavailable_post_level_ids\":" +
         std::to_string(launch_ingress.unavailable_post_level_ids) +
         ",\"level_launch_ingress_torn_post_level_ids\":" +
         std::to_string(launch_ingress.torn_post_level_ids) +
         ",\"level_launch_ingress_post_level_id_mismatches\":" +
         std::to_string(launch_ingress.post_level_id_mismatches) +
         ",\"level_launch_ingress_unavailable_post_launch_flags\":" +
         std::to_string(launch_ingress.unavailable_post_launch_flags) +
         ",\"level_launch_ingress_torn_post_launch_flags\":" +
         std::to_string(launch_ingress.torn_post_launch_flags) +
         ",\"level_launch_ingress_post_launch_flag_mismatches\":" +
         std::to_string(launch_ingress.post_launch_flag_mismatches) +
         ",\"level_launch_prebind_observed\":" +
         std::to_string(launch_prebind.observed) +
         ",\"level_launch_prebind_retained\":" +
         std::to_string(launch_prebind.retained) +
         ",\"level_launch_prebind_replayed\":" +
         std::to_string(launch_prebind.replayed) +
         ",\"level_launch_prebind_overflow\":" +
         std::to_string(launch_prebind.overflow) +
         ",\"level_launch_prebind_rejected_closed\":" +
         std::to_string(launch_prebind.rejected_closed) +
         ",\"level_launch_prebind_replay_failures\":" +
         std::to_string(launch_prebind.replay_failures) +
         ",\"level_launch_prebind_shutdown_discards\":" +
         std::to_string(launch_prebind.shutdown_discards) +
         ",\"level_launch_prebind_pending\":" +
         std::to_string(launch_prebind.pending) +
         ",\"level_launch_capture_equation_valid\":";
  AppendBool(out, level_launch_capture_equation_valid);
  out += ",\"level_launch_attempt_arithmetic_valid\":";
  AppendBool(out, level_launch_attempt_arithmetic_valid);
  out += ",\"level_launch_capture_ingress_equation_valid\":";
  AppendBool(out, level_launch_capture_ingress_equation_valid);
  out += ",\"level_launch_prebind_observation_equation_valid\":";
  AppendBool(out, level_launch_prebind_observation_equation_valid);
  out += ",\"level_launch_prebind_retention_equation_valid\":";
  AppendBool(out, level_launch_prebind_retention_equation_valid);
  out += ",\"level_launch_prebind_integrity_report_valid\":";
  AppendBool(out, level_launch_prebind_integrity_report_valid);
  out += ",\"level_launch_ingress_equation_valid\":";
  AppendBool(out, level_launch_ingress_equation_valid);
  out += ",\"level_launch_record_equation_valid\":";
  AppendBool(out, level_launch_record_equation_valid);
  out += ",\"level_launch_record_ingress_alignment_valid\":";
  AppendBool(out, level_launch_record_ingress_alignment_valid);
  out += ",\"level_launch_provenance_equation_valid\":";
  AppendBool(out, level_launch_provenance_equation_valid);
  out += ",\"level_launch_sequence_equation_valid\":";
  AppendBool(out, level_launch_sequence_equation_valid);
  out += ",\"level_launch_evidence_complete\":";
  AppendBool(out, level_launch_evidence_complete);
  out += ",\"level_launch_evidence_clean\":";
  AppendBool(out, level_launch_evidence_clean);
  out += ",\"level_launch_followup_engaged\":";
  AppendBool(out, level_launch_followup_engaged);
  out += ",\"level_launch_followup_terminal_seen\":";
  AppendBool(out, impl_->level_launch_followup_terminal.has_value());
  out += ",\"level_launch_followup_ingress_bound\":";
  AppendBool(out, followup_terminal.ingress_bound);
  out += ",\"level_launch_followup_ingress_closed\":";
  AppendBool(out, followup_terminal.ingress_closed);
  out += ",\"level_launch_followup_pending\":" +
         std::to_string(followup_terminal.pending) +
         ",\"level_launch_followup_observations\":" +
         std::to_string(impl_->level_launch_followup_observations) +
         ",\"level_launch_followup_records\":" +
         std::to_string(impl_->level_launch_followup_records) +
         ",\"level_launch_followup_record_cap_losses\":" +
         std::to_string(impl_->level_launch_followup_record_cap_losses) +
         ",\"level_launch_followup_boundary_records\":" +
         std::to_string(impl_->level_launch_followup_boundary_records) +
         ",\"level_launch_followup_terminal_drain_records\":" +
         std::to_string(impl_->level_launch_followup_terminal_drain_records) +
         ",\"level_launch_followup_usable\":" +
         std::to_string(impl_->level_launch_followup_usable) +
         ",\"level_launch_followup_unusable\":" +
         std::to_string(impl_->level_launch_followup_unusable) +
         ",\"level_launch_followup_contract_mismatches\":" +
         std::to_string(impl_->level_launch_followup_contract_mismatches) +
         ",\"level_launch_followup_sequence_first\":" +
         std::to_string(impl_->level_launch_followup_first_sequence) +
         ",\"level_launch_followup_sequence_last\":" +
         std::to_string(impl_->level_launch_followup_last_sequence) +
         ",\"level_launch_followup_sequence_zero\":" +
         std::to_string(impl_->level_launch_followup_zero_sequences) +
         ",\"level_launch_followup_sequence_nonmonotonic\":" +
         std::to_string(impl_->level_launch_followup_nonmonotonic_sequences) +
         ",\"level_launch_followup_sequence_gaps\":" +
         std::to_string(impl_->level_launch_followup_sequence_gaps) +
         ",\"level_launch_followup_relation_same\":" +
         std::to_string(impl_->level_launch_followup_relation_same) +
         ",\"level_launch_followup_relation_changed\":" +
         std::to_string(impl_->level_launch_followup_relation_changed) +
         ",\"level_launch_followup_relation_unavailable\":" +
         std::to_string(impl_->level_launch_followup_relation_unavailable) +
         ",\"level_launch_followup_coherence_failures\":" +
         std::to_string(impl_->level_launch_followup_coherence_failures) +
         ",\"level_launch_followup_token_failures\":" +
         std::to_string(impl_->level_launch_followup_token_failures) +
         ",\"level_launch_followup_canonical_flag_failures\":" +
         std::to_string(impl_->level_launch_followup_canonical_flag_failures) +
         ",\"level_launch_followup_capture_entries\":" +
         std::to_string(followup_capture.entries) +
         ",\"level_launch_followup_capture_original_calls\":" +
         std::to_string(followup_capture.original_calls) +
         ",\"level_launch_followup_capture_returns\":" +
         std::to_string(followup_capture.returns) +
         ",\"level_launch_followup_capture_faults\":" +
         std::to_string(followup_capture.faults) +
         ",\"level_launch_followup_capture_inflight\":" +
         std::to_string(followup_capture.inflight) +
         ",\"level_launch_followup_capture_diagnostic_read_faults\":" +
         std::to_string(followup_capture.diagnostic_read_faults) +
         ",\"level_launch_followup_capture_sink_faults\":" +
         std::to_string(followup_capture.sink_faults) +
         ",\"level_launch_followup_ingress_submitted\":" +
         std::to_string(followup_ingress.submitted) +
         ",\"level_launch_followup_ingress_accepted\":" +
         std::to_string(followup_ingress.accepted) +
         ",\"level_launch_followup_ingress_dropped\":" +
         std::to_string(followup_ingress.dropped) +
         ",\"level_launch_followup_ingress_rejected_closed\":" +
         std::to_string(followup_ingress.rejected_closed) +
         ",\"level_launch_followup_ingress_drained\":" +
         std::to_string(followup_ingress.drained) +
         ",\"level_launch_followup_ingress_pending\":" +
         std::to_string(followup_ingress.pending) +
         ",\"level_launch_followup_ingress_wrong_owner_drains\":" +
         std::to_string(followup_ingress.wrong_owner_drains) +
         ",\"level_launch_followup_ingress_producer_owner_mismatches\":" +
         std::to_string(followup_ingress.producer_owner_mismatches) +
         ",\"level_launch_followup_ingress_operation_mismatches\":" +
         std::to_string(followup_ingress.operation_mismatches) +
         ",\"level_launch_followup_ingress_structural_mismatches\":" +
         std::to_string(followup_ingress.structural_mismatches) +
         ",\"level_launch_followup_prebind_observed\":" +
         std::to_string(followup_prebind.observed) +
         ",\"level_launch_followup_prebind_retained\":" +
         std::to_string(followup_prebind.retained) +
         ",\"level_launch_followup_prebind_replayed\":" +
         std::to_string(followup_prebind.replayed) +
         ",\"level_launch_followup_prebind_overflow\":" +
         std::to_string(followup_prebind.overflow) +
         ",\"level_launch_followup_prebind_rejected_closed\":" +
         std::to_string(followup_prebind.rejected_closed) +
         ",\"level_launch_followup_prebind_replay_failures\":" +
         std::to_string(followup_prebind.replay_failures) +
         ",\"level_launch_followup_prebind_shutdown_discards\":" +
         std::to_string(followup_prebind.shutdown_discards) +
         ",\"level_launch_followup_prebind_pending\":" +
         std::to_string(followup_prebind.pending) +
         ",\"level_launch_followup_capture_equation_valid\":";
  AppendBool(out, level_launch_followup_capture_equation_valid);
  out += ",\"level_launch_followup_capture_ingress_equation_valid\":";
  AppendBool(out, level_launch_followup_capture_ingress_equation_valid);
  out += ",\"level_launch_followup_prebind_observation_equation_valid\":";
  AppendBool(out, level_launch_followup_prebind_observation_equation_valid);
  out += ",\"level_launch_followup_prebind_retention_equation_valid\":";
  AppendBool(out, level_launch_followup_prebind_retention_equation_valid);
  out += ",\"level_launch_followup_prebind_integrity_report_valid\":";
  AppendBool(out, level_launch_followup_prebind_integrity_report_valid);
  out += ",\"level_launch_followup_ingress_submitted_equation_valid\":";
  AppendBool(out, level_launch_followup_ingress_submitted_equation_valid);
  out += ",\"level_launch_followup_ingress_retention_equation_valid\":";
  AppendBool(out, level_launch_followup_ingress_retention_equation_valid);
  out += ",\"level_launch_followup_ingress_integrity_report_valid\":";
  AppendBool(out, level_launch_followup_ingress_integrity_report_valid);
  out += ",\"level_launch_followup_record_equation_valid\":";
  AppendBool(out, level_launch_followup_record_equation_valid);
  out += ",\"level_launch_followup_provenance_equation_valid\":";
  AppendBool(out, level_launch_followup_provenance_equation_valid);
  out += ",\"level_launch_followup_sequence_equation_valid\":";
  AppendBool(out, level_launch_followup_sequence_equation_valid);
  out += ",\"level_launch_followup_classification_alignment_valid\":";
  AppendBool(out, level_launch_followup_classification_alignment_valid);
  out += ",\"level_launch_followup_classification_equations_valid\":";
  AppendBool(out, level_launch_followup_classification_equations_valid);
  out += ",\"level_launch_followup_evidence_complete\":";
  AppendBool(out, level_launch_followup_evidence_complete);
  out += ",\"level_launch_followup_evidence_clean\":";
  AppendBool(out, level_launch_followup_evidence_clean);
  out += ",\"level_launch_core_engaged\":";
  AppendBool(out, level_launch_core_engaged);
  out += ",\"level_launch_core_terminal_seen\":";
  AppendBool(out, impl_->level_launch_core_terminal.has_value());
  out += ",\"level_launch_core_ingress_bound\":";
  AppendBool(out, core_terminal.ingress_bound);
  out += ",\"level_launch_core_ingress_closed\":";
  AppendBool(out, core_terminal.ingress_closed);
  out += ",\"level_launch_core_pending\":" +
         std::to_string(core_terminal.pending) +
         ",\"level_launch_core_observations\":" +
         std::to_string(impl_->level_launch_core_observations) +
         ",\"level_launch_core_records\":" +
         std::to_string(impl_->level_launch_core_records) +
         ",\"level_launch_core_record_cap_losses\":" +
         std::to_string(impl_->level_launch_core_record_cap_losses) +
         ",\"level_launch_core_boundary_records\":" +
         std::to_string(impl_->level_launch_core_boundary_records) +
         ",\"level_launch_core_terminal_drain_records\":" +
         std::to_string(impl_->level_launch_core_terminal_drain_records) +
         ",\"level_launch_core_usable\":" +
         std::to_string(impl_->level_launch_core_usable) +
         ",\"level_launch_core_unusable\":" +
         std::to_string(impl_->level_launch_core_unusable) +
         ",\"level_launch_core_contract_mismatches\":" +
         std::to_string(impl_->level_launch_core_contract_mismatches) +
         ",\"level_launch_core_caller_unnamed\":" +
         std::to_string(impl_->level_launch_core_by_caller[0]) +
         ",\"level_launch_core_caller_retry\":" +
         std::to_string(impl_->level_launch_core_by_caller[1]) +
         ",\"level_launch_core_caller_launch_game\":" +
         std::to_string(impl_->level_launch_core_by_caller[2]) +
         ",\"level_launch_core_caller_done_join_level_cleanup\":" +
         std::to_string(impl_->level_launch_core_by_caller[3]) +
         ",\"level_launch_core_caller_unknown\":" +
         std::to_string(impl_->level_launch_core_by_caller[4]) +
         ",\"level_launch_core_sequence_first\":" +
         std::to_string(impl_->level_launch_core_first_sequence) +
         ",\"level_launch_core_sequence_last\":" +
         std::to_string(impl_->level_launch_core_last_sequence) +
         ",\"level_launch_core_sequence_zero\":" +
         std::to_string(impl_->level_launch_core_zero_sequences) +
         ",\"level_launch_core_sequence_nonmonotonic\":" +
         std::to_string(impl_->level_launch_core_nonmonotonic_sequences) +
         ",\"level_launch_core_sequence_gaps\":" +
         std::to_string(impl_->level_launch_core_sequence_gaps) +
         ",\"level_launch_core_capture_entries\":" +
         std::to_string(core_capture.entries) +
         ",\"level_launch_core_capture_original_calls\":" +
         std::to_string(core_capture.original_calls) +
         ",\"level_launch_core_capture_returns\":" +
         std::to_string(core_capture.returns) +
         ",\"level_launch_core_capture_faults\":" +
         std::to_string(core_capture.faults) +
         ",\"level_launch_core_capture_inflight\":" +
         std::to_string(core_capture.inflight) +
         ",\"level_launch_core_capture_sink_faults\":" +
         std::to_string(core_capture.sink_faults) +
         ",\"level_launch_core_ingress_submitted\":" +
         std::to_string(core_ingress.submitted) +
         ",\"level_launch_core_ingress_accepted\":" +
         std::to_string(core_ingress.accepted) +
         ",\"level_launch_core_ingress_dropped\":" +
         std::to_string(core_ingress.dropped) +
         ",\"level_launch_core_ingress_rejected_closed\":" +
         std::to_string(core_ingress.rejected_closed) +
         ",\"level_launch_core_ingress_drained\":" +
         std::to_string(core_ingress.drained) +
         ",\"level_launch_core_ingress_pending\":" +
         std::to_string(core_ingress.pending) +
         ",\"level_launch_core_ingress_wrong_owner_drains\":" +
         std::to_string(core_ingress.wrong_owner_drains) +
         ",\"level_launch_core_ingress_producer_owner_mismatches\":" +
         std::to_string(core_ingress.producer_owner_mismatches) +
         ",\"level_launch_core_ingress_unknown_callers\":" +
         std::to_string(core_ingress.unknown_callers) +
         ",\"level_launch_core_prebind_observed\":" +
         std::to_string(core_prebind.observed) +
         ",\"level_launch_core_prebind_retained\":" +
         std::to_string(core_prebind.retained) +
         ",\"level_launch_core_prebind_replayed\":" +
         std::to_string(core_prebind.replayed) +
         ",\"level_launch_core_prebind_overflow\":" +
         std::to_string(core_prebind.overflow) +
         ",\"level_launch_core_prebind_rejected_closed\":" +
         std::to_string(core_prebind.rejected_closed) +
         ",\"level_launch_core_prebind_replay_failures\":" +
         std::to_string(core_prebind.replay_failures) +
         ",\"level_launch_core_prebind_shutdown_discards\":" +
         std::to_string(core_prebind.shutdown_discards) +
         ",\"level_launch_core_prebind_pending\":" +
         std::to_string(core_prebind.pending) +
         ",\"level_launch_core_prebind_unknown_callers\":" +
         std::to_string(core_prebind.unknown_callers) +
         ",\"level_launch_core_capture_equation_valid\":";
  AppendBool(out, level_launch_core_capture_equation_valid);
  out += ",\"level_launch_core_capture_ingress_equation_valid\":";
  AppendBool(out, level_launch_core_capture_ingress_equation_valid);
  out += ",\"level_launch_core_prebind_observation_equation_valid\":";
  AppendBool(out, level_launch_core_prebind_observation_equation_valid);
  out += ",\"level_launch_core_prebind_retention_equation_valid\":";
  AppendBool(out, level_launch_core_prebind_retention_equation_valid);
  out += ",\"level_launch_core_prebind_integrity_report_valid\":";
  AppendBool(out, level_launch_core_prebind_integrity_report_valid);
  out += ",\"level_launch_core_ingress_submitted_equation_valid\":";
  AppendBool(out, level_launch_core_ingress_submitted_equation_valid);
  out += ",\"level_launch_core_ingress_retention_equation_valid\":";
  AppendBool(out, level_launch_core_ingress_retention_equation_valid);
  out += ",\"level_launch_core_ingress_integrity_report_valid\":";
  AppendBool(out, level_launch_core_ingress_integrity_report_valid);
  out += ",\"level_launch_core_record_equation_valid\":";
  AppendBool(out, level_launch_core_record_equation_valid);
  out += ",\"level_launch_core_provenance_equation_valid\":";
  AppendBool(out, level_launch_core_provenance_equation_valid);
  out += ",\"level_launch_core_sequence_equation_valid\":";
  AppendBool(out, level_launch_core_sequence_equation_valid);
  out += ",\"level_launch_core_classification_equations_valid\":";
  AppendBool(out, level_launch_core_classification_equations_valid);
  out += ",\"level_launch_core_evidence_complete\":";
  AppendBool(out, level_launch_core_evidence_complete);
  out += ",\"level_launch_core_evidence_clean\":";
  AppendBool(out, level_launch_core_evidence_clean);
  out += ",\"level_launch_predicate_shape_engaged\":";
  AppendBool(out, level_launch_predicate_shape_engaged);
  out += ",\"level_launch_predicate_shape_terminal_seen\":";
  AppendBool(out, impl_->level_launch_predicate_shape_terminal.has_value());
  out += ",\"level_launch_predicate_shape_ingress_bound\":";
  AppendBool(out, predicate_terminal.ingress_bound);
  out += ",\"level_launch_predicate_shape_ingress_closed\":";
  AppendBool(out, predicate_terminal.ingress_closed);
  out += ",\"level_launch_predicate_shape_capture_active\":";
  AppendBool(out, predicate_terminal.capture_active_depth != 0);
  out += ",\"level_launch_predicate_shape_capture_active_depth\":" +
         std::to_string(predicate_terminal.capture_active_depth);
  out += ",\"level_launch_predicate_shape_observations\":" +
         std::to_string(impl_->level_launch_predicate_shape_observations) +
         ",\"level_launch_predicate_shape_records\":" +
         std::to_string(impl_->level_launch_predicate_shape_records) +
         ",\"level_launch_predicate_shape_record_cap_losses\":" +
         std::to_string(impl_->level_launch_predicate_shape_record_cap_losses) +
         ",\"level_launch_predicate_shape_contract_mismatches\":" +
         std::to_string(impl_->level_launch_predicate_shape_contract_mismatches) +
         ",\"level_launch_predicate_shape_poisoned\":" +
         std::to_string(impl_->level_launch_predicate_shape_poisoned) +
         ",\"level_launch_predicate_shape_producer_mismatches\":" +
         std::to_string(
             impl_->level_launch_predicate_shape_producer_mismatches) +
         ",\"level_launch_predicate_shape_path_early_only\":" +
         std::to_string(impl_->level_launch_predicate_shape_paths[0]) +
         ",\"level_launch_predicate_shape_path_early_then_post\":" +
         std::to_string(impl_->level_launch_predicate_shape_paths[1]);
  static constexpr std::array<std::string_view, 5> predicate_shape_names = {
      "exact_zero_64", "exact_one_64", "low32_zero_upper_nonzero",
      "low32_one_upper_nonzero", "other_noncanonical"};
  for (std::size_t index = 0; index < predicate_shape_names.size(); ++index) {
    out += ",\"level_launch_predicate_shape_early_";
    out += predicate_shape_names[index];
    out += "\":" +
           std::to_string(impl_->level_launch_predicate_shape_early_shapes[index]);
    out += ",\"level_launch_predicate_shape_post_";
    out += predicate_shape_names[index];
    out += "\":" +
           std::to_string(impl_->level_launch_predicate_shape_post_shapes[index]);
  }
  out += ",\"level_launch_predicate_shape_sequence_first\":" +
         std::to_string(impl_->level_launch_predicate_shape_first_sequence) +
         ",\"level_launch_predicate_shape_sequence_last\":" +
         std::to_string(impl_->level_launch_predicate_shape_last_sequence) +
         ",\"level_launch_predicate_shape_sequence_zero\":" +
         std::to_string(impl_->level_launch_predicate_shape_zero_sequences) +
         ",\"level_launch_predicate_shape_sequence_nonmonotonic\":" +
         std::to_string(impl_->level_launch_predicate_shape_nonmonotonic_sequences) +
         ",\"level_launch_predicate_shape_sequence_gaps\":" +
         std::to_string(impl_->level_launch_predicate_shape_sequence_gaps) +
         ",\"level_launch_predicate_shape_capture_scopes_admitted\":" +
         std::to_string(predicate_capture.scopes_admitted) +
         ",\"level_launch_predicate_shape_capture_scopes_rejected_capacity\":" +
         std::to_string(predicate_capture.scopes_rejected_capacity) +
         ",\"level_launch_predicate_shape_capture_scopes_closed_normal\":" +
         std::to_string(predicate_capture.scopes_closed_normal) +
         ",\"level_launch_predicate_shape_capture_scopes_discarded_fault\":" +
         std::to_string(predicate_capture.scopes_discarded_fault) +
         ",\"level_launch_predicate_shape_capture_calls_ignored_outside_scope\":" +
         std::to_string(predicate_capture.calls_ignored_outside_scope) +
         ",\"level_launch_predicate_shape_capture_foreign_calls_ignored\":" +
         std::to_string(predicate_capture.foreign_calls_ignored) +
         ",\"level_launch_predicate_shape_capture_calls_observed\":" +
         std::to_string(predicate_capture.calls_observed) +
         ",\"level_launch_predicate_shape_capture_duplicate_faults\":" +
         std::to_string(predicate_capture.duplicate_faults) +
         ",\"level_launch_predicate_shape_capture_order_faults\":" +
         std::to_string(predicate_capture.order_faults) +
         ",\"level_launch_predicate_shape_capture_unrelated_lr_calls_ignored\":" +
         std::to_string(predicate_capture.unrelated_lr_calls_ignored) +
         ",\"level_launch_predicate_shape_capture_records_published\":" +
         std::to_string(predicate_capture.records_published) +
         ",\"level_launch_predicate_shape_capture_records_rejected\":" +
         std::to_string(predicate_capture.records_rejected) +
         ",\"level_launch_predicate_shape_ingress_submitted\":" +
         std::to_string(predicate_ingress.submitted) +
         ",\"level_launch_predicate_shape_ingress_accepted\":" +
         std::to_string(predicate_ingress.accepted) +
         ",\"level_launch_predicate_shape_ingress_full\":" +
         std::to_string(predicate_ingress.full) +
         ",\"level_launch_predicate_shape_ingress_rejected_closed\":" +
         std::to_string(predicate_ingress.rejected_closed) +
         ",\"level_launch_predicate_shape_ingress_drained\":" +
         std::to_string(predicate_ingress.drained) +
         ",\"level_launch_predicate_shape_ingress_pending\":" +
         std::to_string(predicate_ingress.pending) +
         ",\"level_launch_predicate_shape_ingress_wrong_owner_drains\":" +
         std::to_string(predicate_ingress.wrong_owner_drains) +
         ",\"level_launch_predicate_shape_ingress_producer_mismatches\":" +
         std::to_string(predicate_ingress.producer_mismatches) +
         ",\"level_launch_predicate_shape_ingress_poisoned\":" +
         std::to_string(predicate_ingress.poisoned) +
         ",\"level_launch_predicate_shape_prebind_observed\":" +
         std::to_string(predicate_prebind.observed) +
         ",\"level_launch_predicate_shape_prebind_retained\":" +
         std::to_string(predicate_prebind.retained) +
         ",\"level_launch_predicate_shape_prebind_full\":" +
         std::to_string(predicate_prebind.full) +
         ",\"level_launch_predicate_shape_prebind_rejected_closed\":" +
         std::to_string(predicate_prebind.rejected_closed) +
         ",\"level_launch_predicate_shape_prebind_replayed\":" +
         std::to_string(predicate_prebind.replayed) +
         ",\"level_launch_predicate_shape_prebind_replay_failures\":" +
         std::to_string(predicate_prebind.replay_failures) +
         ",\"level_launch_predicate_shape_prebind_pending\":" +
         std::to_string(predicate_prebind.pending);
  out += ",\"level_launch_predicate_shape_capture_equation_valid\":";
  AppendBool(out, level_launch_predicate_shape_capture_equation_valid);
  out += ",\"level_launch_predicate_shape_ingress_submitted_equation_valid\":";
  AppendBool(out, level_launch_predicate_shape_ingress_submitted_equation_valid);
  out += ",\"level_launch_predicate_shape_ingress_retention_equation_valid\":";
  AppendBool(out, level_launch_predicate_shape_ingress_retention_equation_valid);
  out += ",\"level_launch_predicate_shape_ingress_integrity_report_valid\":";
  AppendBool(out, level_launch_predicate_shape_ingress_integrity_report_valid);
  out += ",\"level_launch_predicate_shape_prebind_observation_equation_valid\":";
  AppendBool(out, level_launch_predicate_shape_prebind_observation_equation_valid);
  out += ",\"level_launch_predicate_shape_prebind_retention_equation_valid\":";
  AppendBool(out, level_launch_predicate_shape_prebind_retention_equation_valid);
  out += ",\"level_launch_predicate_shape_prebind_integrity_report_valid\":";
  AppendBool(out, level_launch_predicate_shape_prebind_integrity_report_valid);
  out += ",\"level_launch_predicate_shape_record_equation_valid\":";
  AppendBool(out, level_launch_predicate_shape_record_equation_valid);
  out += ",\"level_launch_predicate_shape_transport_alignment_valid\":";
  AppendBool(out, level_launch_predicate_shape_transport_alignment_valid);
  out += ",\"level_launch_predicate_shape_path_equation_valid\":";
  AppendBool(out, level_launch_predicate_shape_path_equation_valid);
  out += ",\"level_launch_predicate_shape_early_shape_equation_valid\":";
  AppendBool(out, level_launch_predicate_shape_early_shape_equation_valid);
  out += ",\"level_launch_predicate_shape_post_shape_equation_valid\":";
  AppendBool(out, level_launch_predicate_shape_post_shape_equation_valid);
  out += ",\"level_launch_predicate_shape_sequence_equation_valid\":";
  AppendBool(out, level_launch_predicate_shape_sequence_equation_valid);
  out += ",\"level_launch_predicate_shape_calls_observed_equation_valid\":";
  AppendBool(out, level_launch_predicate_shape_calls_observed_equation_valid);
  out += ",\"level_launch_predicate_shape_evidence_complete\":";
  AppendBool(out, level_launch_predicate_shape_evidence_complete);
  out += ",\"level_launch_predicate_shape_evidence_clean\":";
  AppendBool(out, level_launch_predicate_shape_evidence_clean);
  out += ",\"manager_slot_transfer_engaged\":";
  AppendBool(out, manager_slot_transfer_engaged);
  out += ",\"manager_slot_transfer_terminal_seen\":";
  AppendBool(out, impl_->manager_slot_transfer_terminal.has_value());
  out += ",\"manager_slot_transfer_ingress_bound\":";
  AppendBool(out, transfer_terminal.ingress_bound);
  out += ",\"manager_slot_transfer_ingress_closed\":";
  AppendBool(out, transfer_ingress.closed);
  out += ",\"manager_slot_transfer_prebind_bound\":";
  AppendBool(out, transfer_prebind.bound);
  out += ",\"manager_slot_transfer_prebind_closed\":";
  AppendBool(out, transfer_prebind.closed);
  out += ",\"manager_slot_transfer_observations\":" +
         std::to_string(impl_->manager_slot_transfer_observations) +
         ",\"manager_slot_transfer_records\":" +
         std::to_string(impl_->manager_slot_transfer_records) +
         ",\"manager_slot_transfer_record_cap_losses\":" +
         std::to_string(impl_->manager_slot_transfer_record_cap_losses) +
         ",\"manager_slot_transfer_contract_mismatches\":" +
         std::to_string(impl_->manager_slot_transfer_contract_mismatches) +
         ",\"manager_slot_transfer_usable\":" +
         std::to_string(impl_->manager_slot_transfer_usable) +
         ",\"manager_slot_transfer_unusable\":" +
         std::to_string(impl_->manager_slot_transfer_unusable) +
         ",\"manager_slot_transfer_poisoned\":" +
         std::to_string(impl_->manager_slot_transfer_poisoned) +
         ",\"manager_slot_transfer_producer_mismatches\":" +
         std::to_string(impl_->manager_slot_transfer_producer_mismatches);
  static constexpr std::array<std::string_view, 4> transfer_caller_names =
      {"caller_a", "caller_b", "caller_c", "unknown"};
  static constexpr std::array<std::string_view, 4> transfer_manager_names =
      {"null", "misaligned", "overflow", "usable"};
  static constexpr std::array<std::string_view, 3> transfer_read_names =
      {"unavailable", "stable", "torn"};
  static constexpr std::array<std::string_view, 3> transfer_relation_names =
      {"unavailable", "equal", "different"};
  for (std::size_t i = 0; i < transfer_caller_names.size(); ++i) {
    out += ",\"manager_slot_transfer_caller_";
    out += transfer_caller_names[i];
    out += "\":" + std::to_string(impl_->manager_slot_transfer_callers[i]);
    out += ",\"manager_slot_transfer_manager_";
    out += transfer_manager_names[i];
    out += "\":" + std::to_string(impl_->manager_slot_transfer_managers[i]);
  }
  for (std::size_t i = 0; i < transfer_read_names.size(); ++i) {
    out += ",\"manager_slot_transfer_pre_read_"; out += transfer_read_names[i];
    out += "\":" + std::to_string(impl_->manager_slot_transfer_pre_reads[i]);
    out += ",\"manager_slot_transfer_post_read_"; out += transfer_read_names[i];
    out += "\":" + std::to_string(impl_->manager_slot_transfer_post_reads[i]);
    out += ",\"manager_slot_transfer_relation_"; out += transfer_relation_names[i];
    out += "\":" + std::to_string(impl_->manager_slot_transfer_relations[i]);
  }
  out += ",\"manager_slot_transfer_sequence_first\":" +
         std::to_string(impl_->manager_slot_transfer_first_sequence) +
         ",\"manager_slot_transfer_sequence_last\":" +
         std::to_string(impl_->manager_slot_transfer_last_sequence) +
         ",\"manager_slot_transfer_sequence_zero\":" +
         std::to_string(impl_->manager_slot_transfer_zero_sequences) +
         ",\"manager_slot_transfer_sequence_nonmonotonic\":" +
         std::to_string(impl_->manager_slot_transfer_nonmonotonic_sequences) +
         ",\"manager_slot_transfer_sequence_gaps\":" +
         std::to_string(impl_->manager_slot_transfer_sequence_gaps) +
         ",\"manager_slot_transfer_capture_calls\":" + std::to_string(transfer_capture.calls) +
         ",\"manager_slot_transfer_capture_original_attempts\":" + std::to_string(transfer_capture.original_attempts) +
         ",\"manager_slot_transfer_capture_original_returns\":" + std::to_string(transfer_capture.original_returns) +
         ",\"manager_slot_transfer_capture_original_faults\":" + std::to_string(transfer_capture.original_faults) +
         ",\"manager_slot_transfer_capture_original_inflight\":" + std::to_string(transfer_capture.original_inflight) +
         ",\"manager_slot_transfer_capture_known_callers\":" + std::to_string(transfer_capture.known_callers) +
         ",\"manager_slot_transfer_capture_unknown_callers\":" + std::to_string(transfer_capture.unknown_callers) +
         ",\"manager_slot_transfer_capture_pre_coherent\":" + std::to_string(transfer_capture.pre_coherent) +
         ",\"manager_slot_transfer_capture_pre_unavailable\":" + std::to_string(transfer_capture.pre_unavailable) +
         ",\"manager_slot_transfer_capture_pre_torn\":" + std::to_string(transfer_capture.pre_torn) +
         ",\"manager_slot_transfer_capture_post_coherent\":" + std::to_string(transfer_capture.post_coherent) +
         ",\"manager_slot_transfer_capture_post_unavailable\":" + std::to_string(transfer_capture.post_unavailable) +
         ",\"manager_slot_transfer_capture_post_torn\":" + std::to_string(transfer_capture.post_torn) +
         ",\"manager_slot_transfer_capture_records_published\":" + std::to_string(transfer_capture.records_published) +
         ",\"manager_slot_transfer_capture_records_rejected\":" + std::to_string(transfer_capture.records_rejected) +
         ",\"manager_slot_transfer_capture_sink_faults\":" + std::to_string(transfer_capture.sink_faults) +
         ",\"manager_slot_transfer_ingress_submitted\":" + std::to_string(transfer_ingress.submitted) +
         ",\"manager_slot_transfer_ingress_accepted\":" + std::to_string(transfer_ingress.accepted) +
         ",\"manager_slot_transfer_ingress_full\":" + std::to_string(transfer_ingress.full) +
         ",\"manager_slot_transfer_ingress_rejected_closed\":" + std::to_string(transfer_ingress.rejected_closed) +
         ",\"manager_slot_transfer_ingress_drained\":" + std::to_string(transfer_ingress.drained) +
         ",\"manager_slot_transfer_ingress_pending\":" + std::to_string(transfer_ingress.pending) +
         ",\"manager_slot_transfer_ingress_wrong_owner_drains\":" + std::to_string(transfer_ingress.wrong_owner_drains) +
         ",\"manager_slot_transfer_ingress_producer_mismatches\":" + std::to_string(transfer_ingress.producer_mismatches) +
         ",\"manager_slot_transfer_ingress_poisoned\":" + std::to_string(transfer_ingress.poisoned) +
         ",\"manager_slot_transfer_ingress_unusable\":" + std::to_string(transfer_ingress.unusable) +
         ",\"manager_slot_transfer_prebind_observed\":" + std::to_string(transfer_prebind.observed) +
         ",\"manager_slot_transfer_prebind_retained\":" + std::to_string(transfer_prebind.retained) +
         ",\"manager_slot_transfer_prebind_full\":" + std::to_string(transfer_prebind.full) +
         ",\"manager_slot_transfer_prebind_rejected_closed\":" + std::to_string(transfer_prebind.rejected_closed) +
         ",\"manager_slot_transfer_prebind_replayed\":" + std::to_string(transfer_prebind.replayed) +
         ",\"manager_slot_transfer_prebind_replay_failures\":" + std::to_string(transfer_prebind.replay_failures) +
         ",\"manager_slot_transfer_prebind_shutdown_discards\":" + std::to_string(transfer_prebind.shutdown_discards) +
         ",\"manager_slot_transfer_prebind_pending\":" + std::to_string(transfer_prebind.pending);
  out += ",\"manager_slot_transfer_capture_equation_valid\":"; AppendBool(out, manager_slot_transfer_capture_equation_valid);
  out += ",\"manager_slot_transfer_prebind_observation_equation_valid\":"; AppendBool(out, manager_slot_transfer_prebind_observation_equation_valid);
  out += ",\"manager_slot_transfer_prebind_retention_equation_valid\":"; AppendBool(out, manager_slot_transfer_prebind_retention_equation_valid);
  out += ",\"manager_slot_transfer_prebind_integrity_report_valid\":"; AppendBool(out, manager_slot_transfer_prebind_integrity_report_valid);
  out += ",\"manager_slot_transfer_ingress_submitted_equation_valid\":"; AppendBool(out, manager_slot_transfer_ingress_submitted_equation_valid);
  out += ",\"manager_slot_transfer_ingress_retention_equation_valid\":"; AppendBool(out, manager_slot_transfer_ingress_retention_equation_valid);
  out += ",\"manager_slot_transfer_ingress_integrity_report_valid\":"; AppendBool(out, manager_slot_transfer_ingress_integrity_report_valid);
  out += ",\"manager_slot_transfer_record_equation_valid\":"; AppendBool(out, manager_slot_transfer_record_equation_valid);
  out += ",\"manager_slot_transfer_sequence_equation_valid\":"; AppendBool(out, manager_slot_transfer_sequence_equation_valid);
  out += ",\"manager_slot_transfer_bucket_equations_valid\":"; AppendBool(out, manager_slot_transfer_bucket_equations_valid);
  out += ",\"manager_slot_transfer_transport_alignment_valid\":"; AppendBool(out, manager_slot_transfer_transport_alignment_valid);
  out += ",\"manager_slot_transfer_lifecycle_equation_valid\":"; AppendBool(out, manager_slot_transfer_lifecycle_equation_valid);
  out += ",\"manager_slot_transfer_evidence_complete\":"; AppendBool(out, manager_slot_transfer_evidence_complete);
  out += ",\"manager_slot_transfer_evidence_clean\":"; AppendBool(out, manager_slot_transfer_evidence_clean);
  out += ",\"restart_level_v57_engaged\":"; AppendBool(out, restart_level_v57_engaged);
  out += ",\"restart_level_v57_terminal_seen\":"; AppendBool(out, impl_->restart_level_v57_terminal.has_value());
  out += ",\"restart_level_v57_ingress_bound\":"; AppendBool(out, restart_terminal.ingress_bound);
  out += ",\"restart_level_v57_ingress_closed\":"; AppendBool(out, restart_ingress.closed);
  out += ",\"restart_level_v57_prebind_bound\":"; AppendBool(out, restart_prebind.bound);
  out += ",\"restart_level_v57_prebind_closed\":"; AppendBool(out, restart_prebind.closed);
  out += ",\"restart_level_v57_active_depth\":" + std::to_string(restart_terminal.active_depth) +
         ",\"restart_level_v57_observations\":" + std::to_string(impl_->restart_level_v57_observations) +
         ",\"restart_level_v57_records\":" + std::to_string(impl_->restart_level_v57_records) +
         ",\"restart_level_v57_record_cap_losses\":" + std::to_string(impl_->restart_level_v57_record_cap_losses) +
         ",\"restart_level_v57_contract_mismatches\":" + std::to_string(impl_->restart_level_v57_contract_mismatches) +
         ",\"restart_level_v57_usable\":" + std::to_string(impl_->restart_level_v57_usable) +
         ",\"restart_level_v57_unusable\":" + std::to_string(impl_->restart_level_v57_unusable) +
         ",\"restart_level_v57_path_not_observed\":" + std::to_string(impl_->restart_level_v57_paths[0]) +
         ",\"restart_level_v57_path_observed\":" + std::to_string(impl_->restart_level_v57_paths[1]) +
         ",\"restart_level_v57_poisoned\":" + std::to_string(impl_->restart_level_v57_poisoned) +
         ",\"restart_level_v57_producer_mismatches\":" + std::to_string(impl_->restart_level_v57_producer_mismatches) +
         ",\"restart_level_v57_sequence_first\":" + std::to_string(impl_->restart_level_v57_first_sequence) +
         ",\"restart_level_v57_sequence_last\":" + std::to_string(impl_->restart_level_v57_last_sequence) +
         ",\"restart_level_v57_sequence_zero\":" + std::to_string(impl_->restart_level_v57_zero_sequences) +
         ",\"restart_level_v57_sequence_nonmonotonic\":" + std::to_string(impl_->restart_level_v57_nonmonotonic_sequences) +
         ",\"restart_level_v57_sequence_gaps\":" + std::to_string(impl_->restart_level_v57_sequence_gaps) +
         ",\"restart_level_v57_capture_outer_calls\":" + std::to_string(restart_capture.outer_calls) +
         ",\"restart_level_v57_capture_outer_qualified\":" + std::to_string(restart_capture.outer_qualified) +
         ",\"restart_level_v57_capture_outer_unqualified\":" + std::to_string(restart_capture.outer_unqualified) +
         ",\"restart_level_v57_capture_scopes_requested\":" + std::to_string(restart_capture.scopes_requested) +
         ",\"restart_level_v57_capture_scopes_admitted\":" + std::to_string(restart_capture.scopes_admitted) +
         ",\"restart_level_v57_capture_scopes_rejected_capacity\":" + std::to_string(restart_capture.scopes_rejected_capacity) +
         ",\"restart_level_v57_capture_scopes_closed_normal\":" + std::to_string(restart_capture.scopes_closed_normal) +
         ",\"restart_level_v57_capture_scopes_discarded_fault\":" + std::to_string(restart_capture.scopes_discarded_fault) +
         ",\"restart_level_v57_capture_barriers_entered\":" + std::to_string(restart_capture.correlation_barriers_entered) +
         ",\"restart_level_v57_capture_barriers_exited\":" + std::to_string(restart_capture.correlation_barriers_exited) +
         ",\"restart_level_v57_capture_overflow_entered\":" + std::to_string(restart_capture.correlation_overflow_entered) +
         ",\"restart_level_v57_capture_overflow_exited\":" + std::to_string(restart_capture.correlation_overflow_exited) +
         ",\"restart_level_v57_capture_overflow_depth\":" + std::to_string(restart_capture.correlation_overflow_depth) +
         ",\"restart_level_v57_capture_overflow_peak\":" + std::to_string(restart_capture.correlation_overflow_peak) +
         ",\"restart_level_v57_capture_consumer_calls_suppressed\":" + std::to_string(restart_capture.consumer_calls_suppressed) +
         ",\"restart_level_v57_capture_consumer_calls\":" + std::to_string(restart_capture.consumer_calls) +
         ",\"restart_level_v57_capture_consumer_observed\":" + std::to_string(restart_capture.consumer_observed) +
         ",\"restart_level_v57_capture_consumer_unrelated_lr_ignored\":" + std::to_string(restart_capture.consumer_unrelated_lr_ignored) +
         ",\"restart_level_v57_capture_consumer_outside_scope_ignored\":" + std::to_string(restart_capture.consumer_outside_scope_ignored) +
         ",\"restart_level_v57_capture_consumer_foreign_ignored\":" + std::to_string(restart_capture.consumer_foreign_ignored) +
         ",\"restart_level_v57_capture_duplicate_faults\":" + std::to_string(restart_capture.duplicate_faults) +
         ",\"restart_level_v57_capture_outer_original_attempts\":" + std::to_string(restart_capture.outer_original_attempts) +
         ",\"restart_level_v57_capture_outer_original_returns\":" + std::to_string(restart_capture.outer_original_returns) +
         ",\"restart_level_v57_capture_outer_original_faults\":" + std::to_string(restart_capture.outer_original_faults) +
         ",\"restart_level_v57_capture_outer_original_inflight\":" + std::to_string(restart_capture.outer_original_inflight) +
         ",\"restart_level_v57_capture_consumer_original_attempts\":" + std::to_string(restart_capture.consumer_original_attempts) +
         ",\"restart_level_v57_capture_consumer_original_returns\":" + std::to_string(restart_capture.consumer_original_returns) +
         ",\"restart_level_v57_capture_consumer_original_faults\":" + std::to_string(restart_capture.consumer_original_faults) +
         ",\"restart_level_v57_capture_consumer_original_inflight\":" + std::to_string(restart_capture.consumer_original_inflight) +
         ",\"restart_level_v57_capture_records_published\":" + std::to_string(restart_capture.records_published) +
         ",\"restart_level_v57_capture_records_rejected\":" + std::to_string(restart_capture.records_rejected) +
         ",\"restart_level_v57_ingress_submitted\":" + std::to_string(restart_ingress.submitted) +
         ",\"restart_level_v57_ingress_accepted\":" + std::to_string(restart_ingress.accepted) +
         ",\"restart_level_v57_ingress_full\":" + std::to_string(restart_ingress.full) +
         ",\"restart_level_v57_ingress_rejected_closed\":" + std::to_string(restart_ingress.rejected_closed) +
         ",\"restart_level_v57_ingress_drained\":" + std::to_string(restart_ingress.drained) +
         ",\"restart_level_v57_ingress_pending\":" + std::to_string(restart_ingress.pending) +
         ",\"restart_level_v57_ingress_wrong_owner_drains\":" + std::to_string(restart_ingress.wrong_owner_drains) +
         ",\"restart_level_v57_ingress_producer_mismatches\":" + std::to_string(restart_ingress.producer_mismatches) +
         ",\"restart_level_v57_ingress_poisoned\":" + std::to_string(restart_ingress.poisoned) +
         ",\"restart_level_v57_ingress_unusable\":" + std::to_string(restart_ingress.unusable) +
         ",\"restart_level_v57_prebind_observed\":" + std::to_string(restart_prebind.observed) +
         ",\"restart_level_v57_prebind_retained\":" + std::to_string(restart_prebind.retained) +
         ",\"restart_level_v57_prebind_full\":" + std::to_string(restart_prebind.full) +
         ",\"restart_level_v57_prebind_rejected_closed\":" + std::to_string(restart_prebind.rejected_closed) +
         ",\"restart_level_v57_prebind_replayed\":" + std::to_string(restart_prebind.replayed) +
         ",\"restart_level_v57_prebind_replay_failures\":" + std::to_string(restart_prebind.replay_failures) +
         ",\"restart_level_v57_prebind_shutdown_discards\":" + std::to_string(restart_prebind.shutdown_discards) +
         ",\"restart_level_v57_prebind_pending\":" + std::to_string(restart_prebind.pending);
  out += ",\"restart_level_v57_outer_equation_valid\":"; AppendBool(out, restart_level_v57_outer_equation_valid);
  out += ",\"restart_level_v57_scope_equation_valid\":"; AppendBool(out, restart_level_v57_scope_equation_valid);
  out += ",\"restart_level_v57_barrier_equation_valid\":"; AppendBool(out, restart_level_v57_barrier_equation_valid);
  out += ",\"restart_level_v57_consumer_equation_valid\":"; AppendBool(out, restart_level_v57_consumer_equation_valid);
  out += ",\"restart_level_v57_ingress_submitted_equation_valid\":"; AppendBool(out, restart_level_v57_ingress_admission_equation_valid);
  out += ",\"restart_level_v57_ingress_retention_equation_valid\":"; AppendBool(out, restart_level_v57_ingress_retention_equation_valid);
  out += ",\"restart_level_v57_ingress_integrity_report_valid\":"; AppendBool(out, restart_level_v57_ingress_integrity_report_valid);
  out += ",\"restart_level_v57_prebind_observation_equation_valid\":"; AppendBool(out, restart_level_v57_prebind_admission_equation_valid);
  out += ",\"restart_level_v57_prebind_retention_equation_valid\":"; AppendBool(out, restart_level_v57_prebind_retention_equation_valid);
  out += ",\"restart_level_v57_prebind_integrity_report_valid\":"; AppendBool(out, restart_level_v57_prebind_integrity_report_valid);
  out += ",\"restart_level_v57_record_equation_valid\":"; AppendBool(out, restart_level_v57_record_equation_valid);
  out += ",\"restart_level_v57_path_equation_valid\":"; AppendBool(out, restart_level_v57_path_equation_valid);
  out += ",\"restart_level_v57_transport_alignment_valid\":"; AppendBool(out, restart_level_v57_transport_alignment_valid);
  out += ",\"restart_level_v57_sequence_equation_valid\":"; AppendBool(out, restart_level_v57_sequence_equation_valid);
  out += ",\"restart_level_v57_lifecycle_equation_valid\":"; AppendBool(out, restart_level_v57_lifecycle_equation_valid);
  out += ",\"restart_level_v57_evidence_complete\":"; AppendBool(out, restart_level_v57_evidence_complete);
  out += ",\"restart_level_v57_evidence_clean\":"; AppendBool(out, restart_level_v57_evidence_clean);
  out += ",\"notify_bail_done_v58_engaged\":"; AppendBool(out, notify_bail_done_v58_engaged);
  out += ",\"notify_bail_done_v58_terminal_seen\":"; AppendBool(out, impl_->notify_bail_done_v58_terminal.has_value());
  out += ",\"notify_bail_done_v58_ingress_bound\":"; AppendBool(out, bail_terminal.ingress_bound);
  out += ",\"notify_bail_done_v58_ingress_closed\":"; AppendBool(out, bail_ingress.closed);
  out += ",\"notify_bail_done_v58_prebind_bound\":"; AppendBool(out, bail_prebind.bound);
  out += ",\"notify_bail_done_v58_prebind_closed\":"; AppendBool(out, bail_prebind.closed);
  out += ",\"notify_bail_done_v58_observations\":" + std::to_string(impl_->notify_bail_done_v58_observations) +
         ",\"notify_bail_done_v58_records\":" + std::to_string(impl_->notify_bail_done_v58_records) +
         ",\"notify_bail_done_v58_record_cap_losses\":" + std::to_string(impl_->notify_bail_done_v58_record_cap_losses) +
         ",\"notify_bail_done_v58_contract_mismatches\":" + std::to_string(impl_->notify_bail_done_v58_contract_mismatches) +
         ",\"notify_bail_done_v58_usable\":" + std::to_string(impl_->notify_bail_done_v58_usable) +
         ",\"notify_bail_done_v58_unusable\":" + std::to_string(impl_->notify_bail_done_v58_unusable) +
         ",\"notify_bail_done_v58_caller_expected_direct\":" + std::to_string(impl_->notify_bail_done_v58_callers[0]) +
         ",\"notify_bail_done_v58_caller_other\":" + std::to_string(impl_->notify_bail_done_v58_callers[1]) +
         ",\"notify_bail_done_v58_input_zero\":" + std::to_string(impl_->notify_bail_done_v58_inputs[0]) +
         ",\"notify_bail_done_v58_input_nonzero\":" + std::to_string(impl_->notify_bail_done_v58_inputs[1]) +
         ",\"notify_bail_done_v58_script_zero\":" + std::to_string(impl_->notify_bail_done_v58_scripts[0]) +
         ",\"notify_bail_done_v58_script_nonzero\":" + std::to_string(impl_->notify_bail_done_v58_scripts[1]) +
         ",\"notify_bail_done_v58_return_exact_one\":" + std::to_string(impl_->notify_bail_done_v58_returns[0]) +
         ",\"notify_bail_done_v58_return_other\":" + std::to_string(impl_->notify_bail_done_v58_returns[1]) +
         ",\"notify_bail_done_v58_producer_mismatches\":" + std::to_string(impl_->notify_bail_done_v58_producer_mismatches) +
         ",\"notify_bail_done_v58_sequence_first\":" + std::to_string(impl_->notify_bail_done_v58_first_sequence) +
         ",\"notify_bail_done_v58_sequence_last\":" + std::to_string(impl_->notify_bail_done_v58_last_sequence) +
         ",\"notify_bail_done_v58_sequence_zero\":" + std::to_string(impl_->notify_bail_done_v58_zero_sequences) +
         ",\"notify_bail_done_v58_sequence_nonmonotonic\":" + std::to_string(impl_->notify_bail_done_v58_nonmonotonic_sequences) +
         ",\"notify_bail_done_v58_sequence_gaps\":" + std::to_string(impl_->notify_bail_done_v58_sequence_gaps) +
         ",\"notify_bail_done_v58_capture_calls\":" + std::to_string(bail_capture.calls) +
         ",\"notify_bail_done_v58_capture_expected_direct\":" + std::to_string(bail_capture.expected_direct) +
         ",\"notify_bail_done_v58_capture_other_callers\":" + std::to_string(bail_capture.other_callers) +
         ",\"notify_bail_done_v58_capture_input_zero\":" + std::to_string(bail_capture.input_r3_zero) +
         ",\"notify_bail_done_v58_capture_input_nonzero\":" + std::to_string(bail_capture.input_r3_nonzero) +
         ",\"notify_bail_done_v58_capture_script_zero\":" + std::to_string(bail_capture.script_zero) +
         ",\"notify_bail_done_v58_capture_script_nonzero\":" + std::to_string(bail_capture.script_nonzero) +
         ",\"notify_bail_done_v58_capture_original_attempts\":" + std::to_string(bail_capture.original_attempts) +
         ",\"notify_bail_done_v58_capture_original_returns\":" + std::to_string(bail_capture.original_returns) +
         ",\"notify_bail_done_v58_capture_original_faults\":" + std::to_string(bail_capture.original_faults) +
         ",\"notify_bail_done_v58_capture_original_inflight\":" + std::to_string(bail_capture.original_inflight) +
         ",\"notify_bail_done_v58_capture_return_exact_one\":" + std::to_string(bail_capture.return_exact_one) +
         ",\"notify_bail_done_v58_capture_return_other\":" + std::to_string(bail_capture.return_other) +
         ",\"notify_bail_done_v58_capture_records_published\":" + std::to_string(bail_capture.records_published) +
         ",\"notify_bail_done_v58_capture_records_rejected\":" + std::to_string(bail_capture.records_rejected) +
         ",\"notify_bail_done_v58_capture_sink_faults\":" + std::to_string(bail_capture.sink_faults) +
         ",\"notify_bail_done_v58_ingress_submitted\":" + std::to_string(bail_ingress.submitted) +
         ",\"notify_bail_done_v58_ingress_accepted\":" + std::to_string(bail_ingress.accepted) +
         ",\"notify_bail_done_v58_ingress_full\":" + std::to_string(bail_ingress.full) +
         ",\"notify_bail_done_v58_ingress_rejected_closed\":" + std::to_string(bail_ingress.rejected_closed) +
         ",\"notify_bail_done_v58_ingress_drained\":" + std::to_string(bail_ingress.drained) +
         ",\"notify_bail_done_v58_ingress_pending\":" + std::to_string(bail_ingress.pending) +
         ",\"notify_bail_done_v58_ingress_wrong_owner_drains\":" + std::to_string(bail_ingress.wrong_owner_drains) +
         ",\"notify_bail_done_v58_ingress_producer_mismatches\":" + std::to_string(bail_ingress.producer_mismatches) +
         ",\"notify_bail_done_v58_ingress_unusable\":" + std::to_string(bail_ingress.unusable) +
         ",\"notify_bail_done_v58_prebind_observed\":" + std::to_string(bail_prebind.observed) +
         ",\"notify_bail_done_v58_prebind_retained\":" + std::to_string(bail_prebind.retained) +
         ",\"notify_bail_done_v58_prebind_full\":" + std::to_string(bail_prebind.full) +
         ",\"notify_bail_done_v58_prebind_rejected_closed\":" + std::to_string(bail_prebind.rejected_closed) +
         ",\"notify_bail_done_v58_prebind_replayed\":" + std::to_string(bail_prebind.replayed) +
         ",\"notify_bail_done_v58_prebind_replay_failures\":" + std::to_string(bail_prebind.replay_failures) +
         ",\"notify_bail_done_v58_prebind_shutdown_discards\":" + std::to_string(bail_prebind.shutdown_discards) +
         ",\"notify_bail_done_v58_prebind_pending\":" + std::to_string(bail_prebind.pending);
  out += ",\"notify_bail_done_v58_capture_equation_valid\":"; AppendBool(out, notify_bail_done_v58_capture_equation_valid);
  out += ",\"notify_bail_done_v58_ingress_admission_equation_valid\":"; AppendBool(out, notify_bail_done_v58_ingress_admission_equation_valid);
  out += ",\"notify_bail_done_v58_ingress_retention_equation_valid\":"; AppendBool(out, notify_bail_done_v58_ingress_retention_equation_valid);
  out += ",\"notify_bail_done_v58_ingress_integrity_report_valid\":"; AppendBool(out, notify_bail_done_v58_ingress_integrity_report_valid);
  out += ",\"notify_bail_done_v58_prebind_admission_equation_valid\":"; AppendBool(out, notify_bail_done_v58_prebind_admission_equation_valid);
  out += ",\"notify_bail_done_v58_prebind_retention_equation_valid\":"; AppendBool(out, notify_bail_done_v58_prebind_retention_equation_valid);
  out += ",\"notify_bail_done_v58_prebind_integrity_report_valid\":"; AppendBool(out, notify_bail_done_v58_prebind_integrity_report_valid);
  out += ",\"notify_bail_done_v58_record_equation_valid\":"; AppendBool(out, notify_bail_done_v58_record_equation_valid);
  out += ",\"notify_bail_done_v58_bucket_equations_valid\":"; AppendBool(out, notify_bail_done_v58_bucket_equations_valid);
  out += ",\"notify_bail_done_v58_transport_alignment_valid\":"; AppendBool(out, notify_bail_done_v58_transport_alignment_valid);
  out += ",\"notify_bail_done_v58_sequence_equation_valid\":"; AppendBool(out, notify_bail_done_v58_sequence_equation_valid);
  out += ",\"notify_bail_done_v58_lifecycle_equation_valid\":"; AppendBool(out, notify_bail_done_v58_lifecycle_equation_valid);
  out += ",\"notify_bail_done_v58_evidence_complete\":"; AppendBool(out, notify_bail_done_v58_evidence_complete);
  out += ",\"notify_bail_done_v58_evidence_clean\":"; AppendBool(out, notify_bail_done_v58_evidence_clean);
  out += ",\"viewport_registry_v59_engaged\":"; AppendBool(out, viewport_registry_v59_engaged);
  out += ",\"viewport_registry_v59_terminal_seen\":"; AppendBool(out, impl_->viewport_registry_v59_terminal.has_value());
  out += ",\"viewport_registry_v59_ingress_bound\":"; AppendBool(out, registry_terminal.ingress_bound);
  out += ",\"viewport_registry_v59_observations\":" + std::to_string(impl_->viewport_registry_v59_observations) +
         ",\"viewport_registry_v59_observation_records\":" + std::to_string(impl_->viewport_registry_v59_observation_lines.size()) +
         ",\"viewport_registry_v59_observation_cap_losses\":" + std::to_string(impl_->viewport_registry_v59_observation_cap_losses) +
         ",\"viewport_registry_v59_observation_contract_mismatches\":" + std::to_string(impl_->viewport_registry_v59_observation_contract_mismatches) +
         ",\"viewport_registry_v59_usable\":" + std::to_string(impl_->viewport_registry_v59_usable) +
         ",\"viewport_registry_v59_unusable\":" + std::to_string(impl_->viewport_registry_v59_unusable) +
         ",\"viewport_registry_v59_caller_canonical\":" + std::to_string(impl_->viewport_registry_v59_callers[0]) +
         ",\"viewport_registry_v59_caller_other\":" + std::to_string(impl_->viewport_registry_v59_callers[1]) +
         ",\"viewport_registry_v59_request_skip\":" + std::to_string(impl_->viewport_registry_v59_requests[0]) +
         ",\"viewport_registry_v59_request_insert\":" + std::to_string(impl_->viewport_registry_v59_requests[1]) +
         ",\"viewport_registry_v59_events\":" + std::to_string(impl_->viewport_registry_v59_events) +
         ",\"viewport_registry_v59_event_records\":" + std::to_string(impl_->viewport_registry_v59_event_lines.size()) +
         ",\"viewport_registry_v59_event_cap_losses\":" + std::to_string(impl_->viewport_registry_v59_event_cap_losses) +
         ",\"viewport_registry_v59_event_contract_mismatches\":" + std::to_string(impl_->viewport_registry_v59_event_contract_mismatches) +
         ",\"viewport_registry_v59_events_began\":" + std::to_string(impl_->viewport_registry_v59_event_kinds[0]) +
         ",\"viewport_registry_v59_events_removed\":" + std::to_string(impl_->viewport_registry_v59_event_kinds[1]) +
         ",\"viewport_registry_v59_events_terminal_censored\":" + std::to_string(impl_->viewport_registry_v59_event_kinds[2]) +
         ",\"viewport_registry_v59_event_sequence_first\":" + std::to_string(impl_->viewport_registry_v59_first_event_sequence) +
         ",\"viewport_registry_v59_event_sequence_last\":" + std::to_string(impl_->viewport_registry_v59_last_event_sequence) +
         ",\"viewport_registry_v59_event_sequence_faults\":" + std::to_string(impl_->viewport_registry_v59_sequence_faults) +
         ",\"viewport_registry_v59_lifecycle_faults\":" + std::to_string(impl_->viewport_registry_v59_lifecycle_faults) +
         ",\"viewport_registry_v59_lifecycle_active\":" + std::to_string(impl_->viewport_registry_v59_active_generations.size()) +
         ",\"viewport_registry_v59_bridge_observations\":" + std::to_string(registry_bridge.observations) +
         ",\"viewport_registry_v59_bridge_usable_insertions\":" + std::to_string(registry_bridge.usable_insertions) +
         ",\"viewport_registry_v59_bridge_unusable_observations\":" + std::to_string(registry_bridge.unusable_observations) +
         ",\"viewport_registry_v59_bridge_prebind_attempts\":" + std::to_string(registry_bridge.prebind_attempts) +
         ",\"viewport_registry_v59_bridge_direct_ingress_attempts\":" + std::to_string(registry_bridge.direct_ingress_attempts) +
         ",\"viewport_registry_v59_bridge_transport_accepts\":" + std::to_string(registry_bridge.transport_accepts) +
         ",\"viewport_registry_v59_bridge_transport_rejections\":" + std::to_string(registry_bridge.transport_rejections) +
         ",\"viewport_registry_v59_bridge_collector_batches\":" + std::to_string(registry_bridge.collector_batches) +
         ",\"viewport_registry_v59_bridge_collector_candidates\":" + std::to_string(registry_bridge.collector_candidates) +
         ",\"viewport_registry_v62_producer_relation_usable\":" + std::to_string(registry_bridge.producer_relation_usable) +
         ",\"viewport_registry_v62_producer_relation_unusable\":" + std::to_string(registry_bridge.producer_relation_unusable) +
         ",\"viewport_registry_v62_collector_relation_complete\":" + std::to_string(registry_bridge.collector_relation_complete) +
         ",\"viewport_registry_v62_collector_relation_incomplete\":" + std::to_string(registry_bridge.collector_relation_incomplete) +
         ",\"viewport_registry_v62_unbound_nonempty_collector_batches\":" + std::to_string(registry_bridge.unbound_nonempty_collector_batches) +
         ",\"viewport_registry_v62_orientation_neither\":" + std::to_string(registry_relation.orientations[0]) +
         ",\"viewport_registry_v62_orientation_exact_only\":" + std::to_string(registry_relation.orientations[1]) +
         ",\"viewport_registry_v62_orientation_first_identity_only\":" + std::to_string(registry_relation.orientations[2]) +
         ",\"viewport_registry_v62_orientation_second_identity_only\":" + std::to_string(registry_relation.orientations[3]) +
         ",\"viewport_registry_v62_orientation_exact_plus_partial\":" + std::to_string(registry_relation.orientations[4]) +
         ",\"viewport_registry_v62_orientation_split_partial\":" + std::to_string(registry_relation.orientations[5]) +
         ",\"viewport_registry_v62_orientation_ambiguous_partial\":" + std::to_string(registry_relation.orientations[6]) +
         ",\"viewport_registry_v62_singleton_partial_rejections\":" + std::to_string(registry_relation.singleton_partial_rejections) +
         ",\"viewport_registry_v62_rejected_entries_retained\":" + std::to_string(registry_relation.rejected_entries_retained) +
         ",\"viewport_registry_v62_rejected_entry_capacity_loss\":" + std::to_string(registry_relation.rejected_entry_capacity_loss) +
         ",\"viewport_registry_v62_insertion_relation_invalid\":" + std::to_string(registry_relation.insertion_relation_invalid) +
         ",\"viewport_registry_v62_unmatched_singletons\":" + std::to_string(registry_relation.unmatched_singletons) +
         ",\"viewport_registry_v62_removal_relation_invalid\":" + std::to_string(registry_relation.removal_relation_invalid) +
         ",\"viewport_registry_v62_unique_exact_triple_correlations\":" + std::to_string(registry_relation.unique_exact_triple_correlations) +
         ",\"viewport_registry_v62_ambiguous_exact_triple_correlations\":" + std::to_string(registry_relation.ambiguous_exact_triple_correlations) +
         ",\"viewport_registry_v62_key_only_matches\":" + std::to_string(registry_relation.key_only_matches) +
         ",\"viewport_registry_v62_unresolved_rejected_entries\":" + std::to_string(registry_relation.unresolved_rejected_entries) +
         ",\"viewport_registry_v59_ingress_insertion_batches\":" + std::to_string(registry_ingress.insertion_batches) +
         ",\"viewport_registry_v59_ingress_removal_batches\":" + std::to_string(registry_ingress.removal_batches) +
         ",\"viewport_registry_v59_ingress_submitted_insertions\":" + std::to_string(registry_ingress.submitted_insertions) +
         ",\"viewport_registry_v59_ingress_submitted_removals\":" + std::to_string(registry_ingress.submitted_removals) +
         ",\"viewport_registry_v59_ingress_rejected_insertions\":" + std::to_string(registry_ingress.rejected_insertions) +
         ",\"viewport_registry_v59_ingress_rejected_removals\":" + std::to_string(registry_ingress.rejected_removals) +
         ",\"viewport_registry_v59_ingress_insertion_rejected_closed\":" + std::to_string(registry_ingress.insertion_rejected_closed) +
         ",\"viewport_registry_v59_ingress_insertion_rejected_incomplete\":" + std::to_string(registry_ingress.insertion_rejected_incomplete) +
         ",\"viewport_registry_v59_ingress_insertion_rejected_producer\":" + std::to_string(registry_ingress.insertion_rejected_producer) +
         ",\"viewport_registry_v59_ingress_insertion_rejected_collision\":" + std::to_string(registry_ingress.insertion_rejected_collision) +
         ",\"viewport_registry_v59_ingress_insertion_rejected_reuse\":" + std::to_string(registry_ingress.insertion_rejected_reuse) +
         ",\"viewport_registry_v59_ingress_insertion_rejected_active_capacity\":" + std::to_string(registry_ingress.insertion_rejected_active_capacity) +
         ",\"viewport_registry_v59_ingress_insertion_rejected_event_capacity\":" + std::to_string(registry_ingress.insertion_rejected_event_capacity) +
         ",\"viewport_registry_v59_ingress_removal_rejected_closed\":" + std::to_string(registry_ingress.removal_rejected_closed) +
         ",\"viewport_registry_v59_ingress_removal_rejected_incomplete\":" + std::to_string(registry_ingress.removal_rejected_incomplete) +
         ",\"viewport_registry_v59_ingress_removal_rejected_producer\":" + std::to_string(registry_ingress.removal_rejected_producer) +
         ",\"viewport_registry_v59_ingress_removal_rejected_unmatched\":" + std::to_string(registry_ingress.removal_rejected_unmatched) +
         ",\"viewport_registry_v59_ingress_removal_rejected_collision\":" + std::to_string(registry_ingress.removal_rejected_collision) +
         ",\"viewport_registry_v59_ingress_removal_rejected_batch_capacity\":" + std::to_string(registry_ingress.removal_rejected_batch_capacity) +
         ",\"viewport_registry_v59_ingress_removal_rejected_tombstone_capacity\":" + std::to_string(registry_ingress.removal_rejected_tombstone_capacity) +
         ",\"viewport_registry_v59_ingress_removal_rejected_event_capacity\":" + std::to_string(registry_ingress.removal_rejected_event_capacity) +
         ",\"viewport_registry_v59_ingress_admitted\":" + std::to_string(registry_ingress.admitted) +
         ",\"viewport_registry_v59_ingress_first_use_admitted\":" + std::to_string(registry_ingress.first_use_admitted) +
         ",\"viewport_registry_v59_ingress_exact_pair_reuse_admitted\":" + std::to_string(registry_ingress.exact_pair_reuse_admitted) +
         ",\"viewport_registry_v66_allocator_owner_restart_admitted\":" + std::to_string(registry_ingress.allocator_owner_restart_admitted) +
         ",\"viewport_registry_v59_ingress_removed\":" + std::to_string(registry_ingress.removed) +
         ",\"viewport_registry_v59_ingress_terminal_censored\":" + std::to_string(registry_ingress.terminal_censored) +
         ",\"viewport_registry_v59_ingress_active\":" + std::to_string(registry_ingress.active) +
         ",\"viewport_registry_v59_ingress_events_published\":" + std::to_string(registry_ingress.events_published) +
         ",\"viewport_registry_v59_ingress_events_drained\":" + std::to_string(registry_ingress.events_drained) +
         ",\"viewport_registry_v59_ingress_events_pending\":" + std::to_string(registry_ingress.events_pending) +
         ",\"viewport_registry_v59_ingress_reuse\":" + std::to_string(registry_ingress.reuse) +
         ",\"viewport_registry_v59_ingress_collisions\":" + std::to_string(registry_ingress.collisions) +
         ",\"viewport_registry_v59_ingress_incomplete\":" + std::to_string(registry_ingress.incomplete) +
         ",\"viewport_registry_v59_ingress_unmatched_removals\":" + std::to_string(registry_ingress.unmatched_removals) +
         ",\"viewport_registry_v59_ingress_active_capacity_loss\":" + std::to_string(registry_ingress.active_capacity_loss) +
         ",\"viewport_registry_v59_ingress_tombstone_capacity_loss\":" + std::to_string(registry_ingress.tombstone_capacity_loss) +
         ",\"viewport_registry_v59_ingress_event_capacity_loss\":" + std::to_string(registry_ingress.event_capacity_loss) +
         ",\"viewport_registry_v59_ingress_rejected_closed\":" + std::to_string(registry_ingress.rejected_closed) +
         ",\"viewport_registry_v59_ingress_insertion_producer_mismatches\":" + std::to_string(registry_ingress.insertion_producer_mismatches) +
         ",\"viewport_registry_v59_ingress_removal_producer_mismatches\":" + std::to_string(registry_ingress.removal_producer_mismatches) +
         ",\"viewport_registry_v59_ingress_wrong_owner_drains\":" + std::to_string(registry_ingress.wrong_owner_drains) +
         ",\"viewport_registry_v59_prebind_pending\":" + std::to_string(registry_prebind.pending);
  out += ",\"viewport_registry_v59_observation_equation_valid\":"; AppendBool(out, viewport_registry_v59_observation_equation_valid);
  out += ",\"viewport_registry_v59_bridge_equation_valid\":"; AppendBool(out, viewport_registry_v59_bridge_equation_valid);
  out += ",\"viewport_registry_v59_insertion_rejection_partition_valid\":"; AppendBool(out, viewport_registry_v59_insertion_rejection_partition_valid);
  out += ",\"viewport_registry_v59_removal_rejection_partition_valid\":"; AppendBool(out, viewport_registry_v59_removal_rejection_partition_valid);
  out += ",\"viewport_registry_v59_ingress_equation_valid\":"; AppendBool(out, viewport_registry_v59_ingress_equation_valid);
  out += ",\"viewport_registry_v59_exact_pair_restart_policy_valid\":"; AppendBool(out, viewport_registry_v59_exact_pair_restart_policy_valid);
  out += ",\"viewport_registry_v66_allocator_owner_restart_policy_valid\":"; AppendBool(out, viewport_registry_v66_allocator_owner_restart_policy_valid);
  out += ",\"viewport_registry_v66_allocator_authority_bound_valid\":"; AppendBool(out, viewport_registry_v66_allocator_authority_bound_valid);
  out += ",\"viewport_registry_v59_ingress_report_valid\":"; AppendBool(out, viewport_registry_v59_ingress_report_valid);
  out += ",\"viewport_registry_v59_prebind_equation_valid\":"; AppendBool(out, viewport_registry_v59_prebind_equation_valid);
  out += ",\"viewport_registry_v59_prebind_report_valid\":"; AppendBool(out, viewport_registry_v59_prebind_report_valid);
  out += ",\"viewport_registry_v59_event_equation_valid\":"; AppendBool(out, viewport_registry_v59_event_equation_valid);
  out += ",\"viewport_registry_v59_sequence_equation_valid\":"; AppendBool(out, viewport_registry_v59_sequence_equation_valid);
  out += ",\"viewport_registry_v59_lifecycle_equation_valid\":"; AppendBool(out, viewport_registry_v59_lifecycle_equation_valid);
  out += ",\"viewport_registry_v59_evidence_complete\":"; AppendBool(out, viewport_registry_v59_evidence_complete);
  out += ",\"viewport_registry_v59_evidence_clean\":"; AppendBool(out, viewport_registry_v59_evidence_clean);
  for (std::size_t i = 0;
       i < registry_generation_tuple.insertion_zero_masks.size(); ++i) {
    out += ",\"viewport_registry_v67_insertion_zero_mask_" +
           std::to_string(i) + "\":" +
           std::to_string(registry_generation_tuple.insertion_zero_masks[i]);
    out += ",\"viewport_registry_v67_removal_equality_mask_" +
           std::to_string(i) + "\":" +
           std::to_string(registry_generation_tuple.removal_equality_masks[i]);
    out += ",\"viewport_registry_v67_removal_zero_mask_" +
           std::to_string(i) + "\":" +
           std::to_string(registry_generation_tuple.removal_zero_masks[i]);
    out +=
        ",\"viewport_registry_v67_allocator_owner_restart_equality_mask_" +
        std::to_string(i) + "\":" +
        std::to_string(
            registry_generation_tuple.allocator_owner_restart_equality_masks[i]);
  }
  out += ",\"viewport_registry_v67_insertion_complete\":" +
         std::to_string(registry_generation_tuple.insertion_complete) +
         ",\"viewport_registry_v67_insertion_incomplete\":" +
         std::to_string(registry_generation_tuple.insertion_incomplete) +
         ",\"viewport_registry_v67_removal_complete\":" +
         std::to_string(registry_generation_tuple.removal_complete) +
         ",\"viewport_registry_v67_removal_incomplete\":" +
         std::to_string(registry_generation_tuple.removal_incomplete) +
         ",\"viewport_registry_v67_allocator_owner_restart_incomplete\":" +
         std::to_string(
             registry_generation_tuple.allocator_owner_restart_incomplete);
  out += ",\"viewport_registry_v67_generation_tuple_closed\":";
  AppendBool(out, registry_generation_tuple.closed);
  out += ",\"viewport_registry_v67_generation_tuple_equations\":";
  AppendBool(out, registry_generation_tuple.equations);
  out += ",\"viewport_registry_v67_generation_tuple_clean\":";
  AppendBool(out, registry_generation_tuple.clean);
  out += ",\"viewport_registry_v67_generation_tuple_equations_valid\":";
  AppendBool(out, viewport_registry_v67_generation_tuple_equations_valid);
  out += ",\"viewport_registry_v67_generation_tuple_report_valid\":";
  AppendBool(out, viewport_registry_v67_generation_tuple_report_valid);
  out += ",\"viewport_registry_v67_generation_tuple_diagnostic_clean\":";
  AppendBool(out, viewport_registry_v67_generation_tuple_diagnostic_clean);
  out += ",\"viewport_registry_v67_generation_tuple_evidence_clean\":";
  AppendBool(out, viewport_registry_v67_generation_tuple_evidence_clean);
  constexpr std::array<std::string_view, 6> kV68ProducerStatusNames = {
      "not_observed", "complete", "descriptor_read_failed",
      "node_read_failed", "unstable", "descriptor_mismatch"};
  constexpr std::array<std::string_view, 5> kV68CollectorStatusNames = {
      "not_observed", "complete", "pre_read_failed",
      "teardown_read_failed", "changed"};
  for (std::size_t i = 0; i < kV68ProducerStatusNames.size(); ++i) {
    out += ",\"viewport_registry_v68_insertion_producer_status_" +
           std::string(kV68ProducerStatusNames[i]) + "\":" +
           std::to_string(
               registry_generation_tuple.insertion_producer_statuses[i]);
    out += ",\"viewport_registry_v68_removal_producer_status_" +
           std::string(kV68ProducerStatusNames[i]) + "\":" +
           std::to_string(
               registry_generation_tuple.removal_producer_statuses[i]);
  }
  for (std::size_t i = 0; i < kV68CollectorStatusNames.size(); ++i) {
    out += ",\"viewport_registry_v68_removal_collector_status_" +
           std::string(kV68CollectorStatusNames[i]) + "\":" +
           std::to_string(
               registry_generation_tuple.removal_collector_statuses[i]);
  }
  out += ",\"viewport_registry_v68_insertion_producer_status_invalid\":" +
         std::to_string(
             registry_generation_tuple.insertion_producer_status_invalid) +
         ",\"viewport_registry_v68_removal_producer_status_invalid\":" +
         std::to_string(
             registry_generation_tuple.removal_producer_status_invalid) +
         ",\"viewport_registry_v68_removal_collector_status_invalid\":" +
         std::to_string(
             registry_generation_tuple.removal_collector_status_invalid);
  out += ",\"viewport_registry_v68_status_equations\":";
  AppendBool(out, registry_generation_tuple.status_equations);
  out += ",\"viewport_registry_v68_status_valid\":";
  AppendBool(out, registry_generation_tuple.status_valid);
  out += ",\"viewport_registry_v68_status_equations_valid\":";
  AppendBool(out, viewport_registry_v68_status_equations_valid);
  out += ",\"viewport_registry_v68_status_report_valid\":";
  AppendBool(out, viewport_registry_v68_status_report_valid);
  out += ",\"viewport_registry_v68_status_valid_recomputed\":";
  AppendBool(out, viewport_registry_v68_status_valid);
  out += ",\"viewport_registry_v62_orientation_equation_valid\":"; AppendBool(out, viewport_registry_v62_orientation_equation_valid);
  out += ",\"viewport_registry_v62_retention_equation_valid\":"; AppendBool(out, viewport_registry_v62_retention_equation_valid);
  out += ",\"viewport_registry_v62_resolution_equation_valid\":"; AppendBool(out, viewport_registry_v62_resolution_equation_valid);
  out += ",\"viewport_registry_v62_bridge_equation_valid\":"; AppendBool(out, viewport_registry_v62_bridge_equation_valid);
  out += ",\"viewport_registry_v62_terminal_valid\":"; AppendBool(out, viewport_registry_v62_terminal_valid);
  out += ",\"viewport_registry_v62_census_equation_valid\":"; AppendBool(out, viewport_registry_v62_census_equation_valid);
  out += ",\"viewport_registry_v62_report_valid\":"; AppendBool(out, viewport_registry_v62_report_valid);
  out += ",\"viewport_registry_v62_bridge_bound_valid\":"; AppendBool(out, registry_bridge.unbound_nonempty_collector_batches == 0);
  out += ",\"viewport_registry_v62_census_clean\":"; AppendBool(out, viewport_registry_v62_census_clean_recomputed);
  out += ",\"allocator_reuse_v63_terminal_seen\":"; AppendBool(out, impl_->allocator_reuse_v63_terminal.has_value());
  out += ",\"allocator_reuse_v63_bound\":"; AppendBool(out, allocator_terminal.bound);
#define APPEND_V63(name, value) out += ",\"allocator_reuse_v63_" name "\":" + std::to_string(value)
  APPEND_V63("producer_calls", allocator_bridge.producer_calls);
  APPEND_V63("producer_complete", allocator_bridge.producer_complete);
  APPEND_V63("producer_null_results", allocator_bridge.producer_null_results);
  APPEND_V63("producer_foreign", allocator_bridge.producer_foreign);
  APPEND_V63("producer_missing_scope", allocator_bridge.producer_missing_scope);
  APPEND_V63("producer_nested", allocator_bridge.producer_nested);
  APPEND_V63("producer_duplicate", allocator_bridge.producer_duplicate);
  APPEND_V63("producer_overflow", allocator_bridge.producer_overflow);
  APPEND_V63("producer_order", allocator_bridge.producer_order);
  APPEND_V63("producer_original_threw", allocator_bridge.producer_original_threw);
  APPEND_V63("producer_scopes", allocator_bridge.producer_scopes);
  APPEND_V63("producer_scope_rejected", allocator_bridge.producer_scope_rejected);
  APPEND_V63("producer_v59_unusable", allocator_bridge.producer_v59_unusable);
  APPEND_V63("producer_allocation_mismatch", allocator_bridge.producer_allocation_mismatch);
  APPEND_V63("collector_candidates", allocator_bridge.collector_candidates);
  APPEND_V63("collector_complete", allocator_bridge.collector_complete);
  for (std::size_t i = 0; i < allocator_bridge.collector_status.size(); ++i)
    out += ",\"allocator_reuse_v63_collector_status_" + std::to_string(i) + "\":" +
           std::to_string(allocator_bridge.collector_status[i]);
  APPEND_V63("free_observations", allocator_sidecar.free_observations);
  APPEND_V63("allocation_observations", allocator_sidecar.allocation_observations);
  APPEND_V63("accepted_frees", allocator_sidecar.accepted_frees);
  APPEND_V63("fresh_allocations", allocator_sidecar.fresh_allocations);
  APPEND_V63("reuse_correlations", allocator_sidecar.reuse_correlations);
  APPEND_V63("rejected_frees", allocator_sidecar.rejected_frees);
  APPEND_V63("rejected_allocations", allocator_sidecar.rejected_allocations);
  APPEND_V63("free_rejected_invalid", allocator_sidecar.free_rejected_invalid);
  APPEND_V63("free_rejected_producer", allocator_sidecar.free_rejected_producer);
  APPEND_V63("free_rejected_capacity", allocator_sidecar.free_rejected_capacity);
  APPEND_V63("free_rejected_closed", allocator_sidecar.free_rejected_closed);
  APPEND_V63("allocation_rejected_invalid", allocator_sidecar.allocation_rejected_invalid);
  APPEND_V63("allocation_rejected_producer", allocator_sidecar.allocation_rejected_producer);
  APPEND_V63("allocation_rejected_ambiguous", allocator_sidecar.allocation_rejected_ambiguous);
  APPEND_V63("allocation_rejected_active_collision", allocator_sidecar.allocation_rejected_active_collision);
  APPEND_V63("allocation_rejected_active_capacity", allocator_sidecar.allocation_rejected_active_capacity);
  APPEND_V63("allocation_rejected_closed", allocator_sidecar.allocation_rejected_closed);
  APPEND_V63("invalid_observations", allocator_sidecar.invalid_observations);
  APPEND_V63("duplicate_frees", allocator_sidecar.duplicate_frees);
  APPEND_V63("ambiguous_allocations", allocator_sidecar.ambiguous_allocations);
  APPEND_V63("capacity_losses", allocator_sidecar.capacity_losses);
  APPEND_V63("active_collisions", allocator_sidecar.active_collisions);
  APPEND_V63("active_capacity_losses", allocator_sidecar.active_capacity_losses);
  APPEND_V63("producer_mismatches", allocator_sidecar.producer_mismatches);
  APPEND_V63("rejected_closed", allocator_sidecar.rejected_closed);
  APPEND_V63("late_frees", allocator_sidecar.late_frees);
  APPEND_V63("late_allocations", allocator_sidecar.late_allocations);
  APPEND_V63("outstanding_tombstones", allocator_sidecar.outstanding_tombstones);
  APPEND_V63("unmatched_frees", allocator_sidecar.unmatched_frees);
  APPEND_V63("orphan_frees", allocator_sidecar.orphan_frees);
  APPEND_V63("frees_closed_fresh", allocator_sidecar.frees_closed_fresh);
  APPEND_V63("frees_closed_reused", allocator_sidecar.frees_closed_reused);
  APPEND_V63("reuse_from_fresh", allocator_sidecar.reuse_from_fresh);
  APPEND_V63("reuse_from_reused", allocator_sidecar.reuse_from_reused);
  APPEND_V63("reuse_from_unknown", allocator_sidecar.reuse_from_unknown);
  APPEND_V63("active_allocations", allocator_sidecar.active_allocations);
  APPEND_V63("active_fresh", allocator_sidecar.active_fresh);
  APPEND_V63("active_reused", allocator_sidecar.active_reused);
  APPEND_V63("tombstones_from_fresh", allocator_sidecar.tombstones_from_fresh);
  APPEND_V63("tombstones_from_reused", allocator_sidecar.tombstones_from_reused);
  APPEND_V63("tombstones_from_unknown", allocator_sidecar.tombstones_from_unknown);
#undef APPEND_V63
  out += ",\"allocator_reuse_v63_closed\":"; AppendBool(out, allocator_sidecar.closed);
  out += ",\"allocator_reuse_v63_capture_partition_valid\":"; AppendBool(out, allocator_v63_capture_partition_valid);
  out += ",\"allocator_reuse_v63_collector_partition_valid\":"; AppendBool(out, allocator_v63_collector_partition_valid);
  out += ",\"allocator_reuse_v63_sidecar_equations_valid\":"; AppendBool(out, allocator_v63_sidecar_equations);
  out += ",\"allocator_reuse_v63_report_valid\":"; AppendBool(out, allocator_v63_report_valid);
  out += ",\"allocator_reuse_v63_diagnostic_clean\":"; AppendBool(out, allocator_v63_integrity_clean);
  out += ",\"allocator_reuse_v63_evidence_clean\":"; AppendBool(out, allocator_v63_evidence_clean);
  out += ",\"allocator_lineage_v65_equations_valid\":"; AppendBool(out, allocator_v65_lineage_equations);
  out += ",\"allocator_lineage_v65_report_valid\":"; AppendBool(out, allocator_v65_lineage_report_valid);
  out += ",\"allocator_lineage_v65_diagnostic_clean\":"; AppendBool(out, allocator_v65_integrity_clean);
  out += ",\"allocator_lineage_v65_evidence_clean\":"; AppendBool(out, allocator_v65_evidence_clean);
  out += ",\"camera_assignment_observations\":" +
         std::to_string(impl_->camera_assignment_observations) +
         ",\"camera_assignment_observation_records\":" +
         std::to_string(impl_->camera_assignment_observation_records) +
         ",\"camera_assignment_invalid_observations\":" +
         std::to_string(impl_->camera_assignment_invalid_observations) +
         ",\"camera_assignment_contract_mismatches\":" +
         std::to_string(impl_->camera_assignment_contract_mismatches);
  append_skater_counts("camera_assignment_observations_by_reason",
                       kCameraAssignmentReasons,
                       impl_->camera_assignment_by_reason);
  append_skater_counts("camera_assignment_observations_by_caller",
                       kCameraAssignmentCallers,
                       impl_->camera_assignment_by_caller);
  append_skater_counts("camera_assignment_observations_by_kind",
                       kCameraAssignmentKinds,
                       impl_->camera_assignment_by_kind);
  out += ",\"camera_assignment_sequence_first\":" +
         std::to_string(impl_->camera_assignment_first_sequence) +
         ",\"camera_assignment_sequence_last\":" +
         std::to_string(impl_->camera_assignment_last_sequence) +
         ",\"camera_assignment_sequence_zero\":" +
         std::to_string(impl_->camera_assignment_zero_sequences) +
         ",\"camera_assignment_sequence_nonmonotonic\":" +
         std::to_string(impl_->camera_assignment_nonmonotonic_sequences) +
         ",\"camera_assignment_sequence_gaps\":" +
         std::to_string(impl_->camera_assignment_sequence_gaps) +
         ",\"camera_assignment_ingress_accepted\":" +
         std::to_string(impl_->camera_assignment_ingress_counters.accepted) +
         ",\"camera_assignment_ingress_dropped\":" +
         std::to_string(impl_->camera_assignment_ingress_counters.dropped) +
         ",\"camera_assignment_ingress_rejected_closed\":" +
         std::to_string(
             impl_->camera_assignment_ingress_counters.rejected_closed) +
         ",\"camera_assignment_ingress_wrong_owner_drains\":" +
         std::to_string(
             impl_->camera_assignment_ingress_counters.wrong_owner_drains) +
         ",\"camera_assignment_ingress_producer_owner_mismatches\":" +
         std::to_string(impl_->camera_assignment_ingress_counters
                            .producer_owner_mismatches) +
         ",\"camera_assignment_ingress_unknown_callers\":" +
         std::to_string(
             impl_->camera_assignment_ingress_counters.unknown_callers) +
         ",\"camera_assignment_ingress_unavailable_intervals\":" +
         std::to_string(
             impl_->camera_assignment_ingress_counters.unavailable_intervals) +
         ",\"camera_assignment_ingress_invalid_pre_reads\":" +
         std::to_string(
             impl_->camera_assignment_ingress_counters.invalid_pre_reads) +
         ",\"camera_assignment_ingress_invalid_post_reads\":" +
         std::to_string(
             impl_->camera_assignment_ingress_counters.invalid_post_reads) +
         ",\"camera_assignment_ingress_retail_postcondition_mismatches\":" +
         std::to_string(impl_->camera_assignment_ingress_counters
                            .retail_postcondition_mismatches) +
         ",\"camera_assignment_ingress_drained\":" +
         std::to_string(impl_->camera_assignment_ingress_counters.drained) +
         ",\"camera_assignment_ingress_pending\":" +
         std::to_string(camera_assignment_pending) +
         ",\"camera_assignment_unbound_owner_rejections\":" +
         std::to_string(impl_->camera_assignment_unbound_owner_rejections) +
         ",\"camera_assignment_correlation_losses\":" +
         std::to_string(impl_->camera_assignment_correlation_losses) +
         ",\"camera_assignment_evidence_complete\":";
  AppendBool(out, camera_assignment_evidence_complete);
  out += ",\"camera_assignment_evidence_clean\":";
  AppendBool(out, camera_assignment_evidence_clean);
  out += ",\"camera_lifecycle_observations\":" +
         std::to_string(impl_->camera_lifecycle_observations) +
         ",\"camera_lifecycle_observation_records\":" +
         std::to_string(camera_lifecycle_retained_records) +
         ",\"camera_lifecycle_individual_records\":" +
         std::to_string(impl_->camera_lifecycle_individual_records) +
         ",\"camera_lifecycle_aggregated_observations\":" +
         std::to_string(camera_lifecycle_aggregated_observations) +
         ",\"camera_lifecycle_covered_observations\":" +
         std::to_string(camera_lifecycle_covered_observations) +
         ",\"camera_lifecycle_represented_or_lost_observations\":" +
         std::to_string(camera_lifecycle_represented_or_lost_observations) +
         ",\"camera_lifecycle_representation_equation_valid\":";
  AppendBool(out, camera_lifecycle_representation_equation_valid);
  out +=
         ",\"camera_lifecycle_span_records\":" +
         std::to_string(impl_->camera_lifecycle_spans.size() +
                        (impl_->pending_standalone_run ? 1U : 0U)) +
         ",\"camera_lifecycle_span_overflows\":" +
         std::to_string(impl_->camera_lifecycle_span_overflows) +
         ",\"camera_lifecycle_span_observations_lost\":" +
         std::to_string(impl_->camera_lifecycle_span_observations_lost) +
         ",\"camera_lifecycle_shared_record_cap_losses\":" +
         std::to_string(impl_->camera_lifecycle_shared_cap_losses) +
         ",\"camera_lifecycle_critical_record_cap_losses\":" +
         std::to_string(impl_->camera_lifecycle_critical_cap_losses) +
         ",\"camera_lifecycle_terminal_sealed\":";
  AppendBool(out, impl_->camera_lifecycle_sealed);
  out +=
         ",\"camera_lifecycle_terminal_late_observations\":" +
         std::to_string(impl_->camera_lifecycle_terminal_late_observations) +
         ",\"camera_lifecycle_terminal_late_snapshots\":" +
         std::to_string(impl_->camera_lifecycle_terminal_late_snapshots) +
         ",\"camera_lifecycle_terminal_late_boundary_ends\":" +
         std::to_string(impl_->camera_lifecycle_terminal_late_boundary_ends) +
         ",\"camera_lifecycle_terminal_unfinalized_boundaries\":" +
         std::to_string(
             impl_->camera_lifecycle_terminal_unfinalized_boundaries) +
         ",\"camera_lifecycle_terminal_observations_lost\":" +
         std::to_string(impl_->camera_lifecycle_terminal_observations_lost) +
         ",\"camera_lifecycle_terminal_batches\":" +
         std::to_string(impl_->camera_lifecycle_terminal_batches) +
         ",\"camera_lifecycle_terminal_batch_records\":" +
         std::to_string(impl_->camera_lifecycle_terminal_batch_records) +
         ",\"camera_lifecycle_terminal_batches_rejected\":" +
         std::to_string(impl_->camera_lifecycle_terminal_batches_rejected) +
         ",\"camera_lifecycle_aggregation_order_faults\":" +
         std::to_string(impl_->camera_lifecycle_aggregation_order_faults) +
         ",\"camera_lifecycle_aggregation_arithmetic_faults\":" +
         std::to_string(camera_lifecycle_aggregation_arithmetic_faults) +
         ",\"camera_lifecycle_span_invariant_faults\":" +
         std::to_string(camera_lifecycle_span_invariant_faults) +
         ",\"camera_lifecycle_owner_missing_envelopes\":" +
         std::to_string(impl_->camera_lifecycle_owner_missing_envelopes) +
         ",\"camera_lifecycle_contract_mismatches\":" +
         std::to_string(impl_->camera_lifecycle_contract_mismatches);
  out += ",\"camera_lifecycle_contract_clause_failures\":{";
  for (std::size_t index = 0; index < kCameraContractClauses.size(); ++index) {
    if (index != 0) out += ',';
    AppendQuoted(out, StableName(kCameraContractClauses[index]));
    out += ':' + std::to_string(
                     impl_->camera_lifecycle_contract_clause_failures[index]);
  }
  out += '}';
  append_skater_counts("camera_lifecycle_observations_by_kind",
                       kCameraLifecycleKinds,
                       impl_->camera_lifecycle_by_kind);
  append_skater_counts("camera_lifecycle_observations_by_caller_role",
                       kCameraLifecycleCallers,
                       impl_->camera_lifecycle_by_caller);
  append_skater_counts("camera_lifecycle_observations_by_clear_role",
                       kCameraClearRoles,
                       impl_->camera_lifecycle_by_clear_role);
  append_skater_counts("camera_lifecycle_observations_by_composition_status",
                       kCameraCompositionStatuses,
                       impl_->camera_lifecycle_by_status);
  append_skater_counts("camera_lifecycle_observations_by_reason",
                       kCameraContinuityReasons,
                       impl_->camera_lifecycle_by_reason);
  out += ",\"camera_lifecycle_assignment_dispositions_by_caller_role\":{";
  for (std::size_t caller = 0; caller < kCameraLifecycleCallers.size();
       ++caller) {
    if (caller != 0) out += ',';
    AppendQuoted(out, StableName(kCameraLifecycleCallers[caller]));
    out += ":{";
    for (std::size_t disposition = 0;
         disposition < kCameraAssignmentDispositions.size(); ++disposition) {
      if (disposition != 0) out += ',';
      AppendQuoted(out, StableName(kCameraAssignmentDispositions[disposition]));
      out += ':' + std::to_string(
                       impl_->camera_assignment_dispositions_by_caller[caller]
                                                                          [disposition]);
    }
    out += '}';
  }
  out += "},\"camera_lifecycle_assignment_disposition_count\":" +
         std::to_string(camera_assignment_disposition_count) +
         ",\"camera_lifecycle_assignment_disposition_contract_mismatches\":" +
         std::to_string(
             impl_->camera_assignment_disposition_contract_mismatches) +
         ",\"camera_lifecycle_assignment_disposition_equation_valid\":";
  AppendBool(out, camera_assignment_disposition_equation_valid);
  out +=
      ",\"camera_private_owner_missing_assignments_by_caller_and_temporal\":{";
  for (std::size_t caller = 0; caller < kCameraLifecycleCallers.size();
       ++caller) {
    if (caller != 0) out += ',';
    AppendQuoted(out, StableName(kCameraLifecycleCallers[caller]));
    out += ":{";
    for (std::size_t temporal = 0;
         temporal < kCameraMissingOwnerTemporals.size(); ++temporal) {
      if (temporal != 0) out += ',';
      AppendQuoted(out, StableName(kCameraMissingOwnerTemporals[temporal]));
      out += ':' + std::to_string(
                       camera_private_owner_cohorts
                           .missing_assignments_by_caller_and_temporal[caller]
                                                                     [temporal]);
    }
    out += '}';
  }
  out += "},\"camera_private_owner_missing_assignment_observations\":" +
         std::to_string(
             camera_private_owner_cohorts.missing_assignment_observations) +
         ",\"camera_private_owner_temporal_classified_count\":" +
         std::to_string(camera_private_owner_temporal_classified) +
         ",\"camera_private_owner_missing_entry_disposition_count\":" +
         std::to_string(camera_private_owner_missing_entry_disposition_count) +
         ",\"camera_private_owner_temporal_equation_valid\":";
  AppendBool(out, camera_private_owner_temporal_equation_valid);
  out += ",\"camera_private_owner_census_complete\":";
  AppendBool(out, camera_private_owner_cohorts.complete);
  out += ",\"camera_private_owner_census_invalidations\":" +
         std::to_string(camera_private_owner_cohorts.invalidations) +
         ",\"camera_private_owner_census_owner_set_overflows\":" +
         std::to_string(camera_private_owner_cohorts.owner_set_overflows) +
         ",\"camera_private_owner_temporal_classification_unavailable\":" +
         std::to_string(
             camera_private_owner_cohorts.temporal_classification_unavailable) +
         ",\"camera_private_owner_distinct_missing_owners\":" +
         std::to_string(camera_private_owner_cohorts.distinct_missing_owners) +
         ",\"camera_private_owner_distinct_role_h_owners\":" +
         std::to_string(camera_private_owner_cohorts.distinct_role_h_owners) +
         ",\"camera_private_owner_terminal_intersection\":" +
         std::to_string(camera_private_owner_cohorts.terminal_intersection);
  out += ",\"camera_private_owner_distinct_missing_owners_by_caller\":{";
  for (std::size_t caller = 0; caller < kCameraLifecycleCallers.size();
       ++caller) {
    if (caller != 0) out += ',';
    AppendQuoted(out, StableName(kCameraLifecycleCallers[caller]));
    out += ':' + std::to_string(
                     camera_private_owner_cohorts
                         .distinct_missing_owners_by_caller[caller]);
  }
  out += "},\"camera_private_owner_terminal_intersection_by_caller\":{";
  for (std::size_t caller = 0; caller < kCameraLifecycleCallers.size();
       ++caller) {
    if (caller != 0) out += ',';
    AppendQuoted(out, StableName(kCameraLifecycleCallers[caller]));
    out += ':' + std::to_string(
                     camera_private_owner_cohorts
                         .terminal_intersection_by_caller[caller]);
  }
  out += "},\"camera_private_owner_bounds_valid\":";
  AppendBool(out, camera_private_owner_bounds_valid);
  out += ",\"camera_private_owner_cohort_evidence_complete\":";
  AppendBool(out, camera_private_owner_cohort_evidence_complete);
  out +=
      ",\"camera_registry_producer_observations_by_caller_and_disposition\":{";
  for (std::size_t caller = 0;
       caller < kCameraRegistryProducerCallers.size(); ++caller) {
    if (caller != 0) out += ',';
    AppendQuoted(out, StableName(kCameraRegistryProducerCallers[caller]));
    out += ":{";
    for (std::size_t disposition = 0;
         disposition < kCameraRegistryProducerDispositions.size();
         ++disposition) {
      if (disposition != 0) out += ',';
      AppendQuoted(
          out, StableName(kCameraRegistryProducerDispositions[disposition]));
      out += ':' + std::to_string(
                       camera_registry_producer_correlation
                           .registry_observations_by_caller_and_disposition
                               [caller][disposition]);
    }
    out += '}';
  }
  out += "},\"camera_registry_producer_observations\":" +
         std::to_string(
             camera_registry_producer_correlation.registry_observations) +
         ",\"camera_registry_producer_classified_count\":" +
         std::to_string(camera_registry_producer_classified_count) +
         ",\"camera_registry_producer_observation_equation_valid\":";
  AppendBool(out, camera_registry_producer_observation_equation_valid);
  out += ",\"camera_registry_producer_nonavailable_count\":" +
         std::to_string(camera_registry_producer_nonavailable_count) +
         ",\"camera_registry_producer_all_observations_available\":";
  AppendBool(out, camera_registry_producer_all_observations_available);
  out += ",\"camera_registry_producer_distinct_registry_owners_by_caller\":{";
  for (std::size_t caller = 0;
       caller < kCameraRegistryProducerCallers.size(); ++caller) {
    if (caller != 0) out += ',';
    AppendQuoted(out, StableName(kCameraRegistryProducerCallers[caller]));
    out += ':' + std::to_string(
                     camera_registry_producer_correlation
                         .distinct_registry_owners_by_caller[caller]);
  }
  out +=
      "},\"camera_registry_producer_distinct_missing_owners_by_assignment_caller\":{";
  for (std::size_t caller = 0; caller < kCameraLifecycleCallers.size();
       ++caller) {
    if (caller != 0) out += ',';
    AppendQuoted(out, StableName(kCameraLifecycleCallers[caller]));
    out += ':' + std::to_string(
                     camera_registry_producer_correlation
                         .distinct_missing_owners_by_assignment_caller[caller]);
  }
  out +=
      "},\"camera_registry_producer_terminal_intersection_by_registry_and_assignment_caller\":{";
  for (std::size_t registry_caller = 0;
       registry_caller < kCameraRegistryProducerCallers.size();
       ++registry_caller) {
    if (registry_caller != 0) out += ',';
    AppendQuoted(out,
                 StableName(kCameraRegistryProducerCallers[registry_caller]));
    out += ":{";
    for (std::size_t assignment_caller = 0;
         assignment_caller < kCameraLifecycleCallers.size();
         ++assignment_caller) {
      if (assignment_caller != 0) out += ',';
      AppendQuoted(out, StableName(kCameraLifecycleCallers[assignment_caller]));
      out += ':' + std::to_string(
                       camera_registry_producer_correlation
                           .terminal_intersection_by_registry_and_assignment_caller
                               [registry_caller][assignment_caller]);
    }
    out += '}';
  }
  out += "},\"camera_registry_producer_owner_set_overflows\":" +
         std::to_string(
             camera_registry_producer_correlation.owner_set_overflows) +
         ",\"camera_registry_producer_invalidations\":" +
         std::to_string(camera_registry_producer_correlation.invalidations) +
         ",\"camera_registry_producer_unavailable\":" +
         std::to_string(camera_registry_producer_correlation.unavailable) +
         ",\"camera_registry_producer_census_complete\":";
  AppendBool(out, camera_registry_producer_correlation.complete);
  out += ",\"camera_registry_producer_bounds_valid\":";
  AppendBool(out, camera_registry_producer_bounds_valid);
  out += ",\"camera_registry_producer_evidence_complete\":";
  AppendBool(out, camera_registry_producer_evidence_closed);
  out += ",\"camera_registry_prebind_observed\":" +
         std::to_string(camera_registry_prebind.observed) +
         ",\"camera_registry_prebind_retained\":" +
         std::to_string(camera_registry_prebind.retained) +
         ",\"camera_registry_prebind_drained\":" +
         std::to_string(camera_registry_prebind.drained) +
         ",\"camera_registry_prebind_lost\":" +
         std::to_string(camera_registry_prebind.lost) +
         ",\"camera_registry_prebind_pending\":" +
         std::to_string(camera_registry_prebind.pending) +
         ",\"camera_registry_prebind_overflows\":" +
         std::to_string(camera_registry_prebind.overflow) +
         ",\"camera_registry_prebind_integrity\":";
  AppendBool(out, camera_registry_prebind.integrity);
  out += ",\"camera_registry_prebind_observation_equation_valid\":";
  AppendBool(out, camera_registry_prebind_observation_equation_valid);
  out += ",\"camera_registry_prebind_retention_equation_valid\":";
  AppendBool(out, camera_registry_prebind_retention_equation_valid);
  out += ",\"camera_registry_prebind_evidence_complete\":";
  AppendBool(out, camera_registry_prebind_evidence_complete);
  out += ",\"camera_config_bootstrap_candidates_observed\":" +
         std::to_string(camera_config_bootstrap.candidates_observed) +
         ",\"camera_config_bootstrap_candidates_eligible\":" +
         std::to_string(camera_config_bootstrap.candidates_eligible) +
         ",\"camera_config_bootstrap_candidates_rejected\":" +
         std::to_string(camera_config_bootstrap.candidates_rejected) +
         ",\"camera_config_bootstrap_candidates_retained\":" +
         std::to_string(camera_config_bootstrap.candidates_retained) +
         ",\"camera_config_bootstrap_candidates_pending\":" +
         std::to_string(camera_config_bootstrap.candidates_pending) +
         ",\"camera_config_bootstrap_candidates_consumed\":" +
         std::to_string(camera_config_bootstrap.candidates_consumed) +
         ",\"camera_config_bootstrap_candidate_duplicates\":" +
         std::to_string(camera_config_bootstrap.candidate_duplicates) +
         ",\"camera_config_bootstrap_candidate_role_j_preservations\":" +
         std::to_string(
             camera_config_bootstrap.candidate_role_j_preservations) +
         ",\"camera_config_bootstrap_admissions\":" +
         std::to_string(camera_config_bootstrap.bootstrap_admissions) +
         ",\"camera_config_bootstrap_assignment_available\":" +
         std::to_string(
             camera_config_bootstrap.bootstrap_assignment_available) +
         ",\"camera_config_bootstrap_config_generations\":" +
         std::to_string(camera_config_bootstrap.config_generations) +
         ",\"camera_config_bootstrap_logical_retire_closures\":" +
         std::to_string(camera_config_bootstrap.logical_retire_closures) +
         ",\"camera_config_bootstrap_physical_removal_closures\":" +
         std::to_string(camera_config_bootstrap.physical_removal_closures) +
         ",\"camera_config_bootstrap_terminal_config_losses\":" +
         std::to_string(camera_config_bootstrap.terminal_config_losses) +
         ",\"camera_config_bootstrap_active_removal_losses\":" +
         std::to_string(camera_config_bootstrap.active_removal_losses) +
         ",\"camera_config_bootstrap_outstanding_generations\":" +
         std::to_string(camera_config_bootstrap_outstanding_generations) +
         ",\"camera_config_bootstrap_canonical_supersessions\":" +
         std::to_string(camera_config_bootstrap.canonical_supersessions) +
         ",\"camera_config_bootstrap_candidate_invalidations\":" +
         std::to_string(camera_config_bootstrap.candidate_invalidations) +
         ",\"camera_config_bootstrap_candidate_losses\":" +
         std::to_string(camera_config_bootstrap.candidate_losses) +
         ",\"camera_config_bootstrap_candidate_overflows\":" +
         std::to_string(camera_config_bootstrap.candidate_overflows) +
         ",\"camera_config_bootstrap_terminal_unmatched\":" +
         std::to_string(camera_config_bootstrap.candidates_unmatched) +
         ",\"camera_config_bootstrap_canonical_collisions\":" +
         std::to_string(
             camera_config_bootstrap.canonical_bootstrap_collisions) +
         ",\"camera_config_bootstrap_closed_rejections\":" +
         std::to_string(camera_config_bootstrap.closed_rejections) +
         ",\"camera_config_bootstrap_counter_complete\":";
  AppendBool(out, camera_config_bootstrap.complete);
  out += ",\"camera_config_bootstrap_ingress_closed\":";
  AppendBool(out, camera_config_bootstrap.ingress_closed);
  out += ",\"camera_config_bootstrap_observation_equation_valid\":";
  AppendBool(out, camera_config_bootstrap_observation_equation_valid);
  out += ",\"camera_config_bootstrap_retention_equation_valid\":";
  AppendBool(out, camera_config_bootstrap_retention_equation_valid);
  out += ",\"camera_config_bootstrap_ordered_contract_valid\":";
  AppendBool(out, camera_config_bootstrap_ordered_contract_valid);
  out += ",\"camera_config_bootstrap_closure_equation_valid\":";
  AppendBool(out, camera_config_bootstrap_closure_equation_valid);
  out += ",\"camera_config_bootstrap_closure_order_valid\":";
  AppendBool(out, camera_config_bootstrap_closure_order_valid);
  out += ",\"camera_config_loss_census_by_cause\":{";
  for (std::size_t cause = 0; cause < kCameraConfigLossCauses.size();
       ++cause) {
    if (cause != 0) out.push_back(',');
    AppendQuoted(out, StableName(kCameraConfigLossCauses[cause]));
    out += ":" + std::to_string(camera_config_bootstrap.loss_by_cause[cause]);
  }
  out += "},\"camera_config_loss_census_by_cause_and_witness\":{";
  for (std::size_t cause = 0; cause < kCameraConfigLossCauses.size();
       ++cause) {
    if (cause != 0) out.push_back(',');
    AppendQuoted(out, StableName(kCameraConfigLossCauses[cause]));
    out += ":{";
    for (std::size_t witness = 0;
         witness < kCameraConfigLossWitnesses.size(); ++witness) {
      if (witness != 0) out.push_back(',');
      AppendQuoted(out, StableName(kCameraConfigLossWitnesses[witness]));
      out += ":" + std::to_string(
                       camera_config_bootstrap.loss_by_cause_and_witness
                           [cause][witness]);
    }
    out.push_back('}');
  }
  out += "},\"camera_config_loss_census_later_assignments_by_cause_and_caller\":{";
  for (std::size_t cause = 0; cause < kCameraConfigLossCauses.size();
       ++cause) {
    if (cause != 0) out.push_back(',');
    AppendQuoted(out, StableName(kCameraConfigLossCauses[cause]));
    out += ":{";
    for (std::size_t caller = 0; caller < kCameraLifecycleCallers.size();
         ++caller) {
      if (caller != 0) out.push_back(',');
      AppendQuoted(out, StableName(kCameraLifecycleCallers[caller]));
      out += ":" + std::to_string(
                       camera_config_bootstrap
                           .lost_candidate_correlations_by_cause_and_assignment_caller
                               [cause][caller]);
    }
    out.push_back('}');
  }
  out += "},\"camera_config_loss_census_classified_losses\":" +
         std::to_string(camera_config_loss_census_classified_losses) +
         ",\"camera_config_loss_census_witness_classified_losses\":" +
         std::to_string(camera_config_loss_census_witness_classified_losses) +
         ",\"camera_config_loss_census_later_assignment_correlations\":" +
         std::to_string(
             camera_config_loss_census_later_assignment_correlations) +
         ",\"camera_config_loss_census_unsequenced\":" +
         std::to_string(camera_config_bootstrap.lost_candidate_unsequenced) +
         ",\"camera_config_loss_census_owner_reuse_ambiguities\":" +
         std::to_string(
             camera_config_bootstrap.lost_candidate_owner_reuse_ambiguities) +
         ",\"camera_config_loss_census_cohort_overflows\":" +
         std::to_string(
             camera_config_bootstrap.lost_candidate_cohort_overflows) +
         ",\"camera_config_loss_census_invalidations\":" +
         std::to_string(
             camera_config_bootstrap.lost_candidate_invalidations) +
         ",\"camera_config_loss_census_unresolved_terminal\":" +
         std::to_string(
             camera_config_bootstrap.lost_candidate_unresolved_terminal) +
         ",\"camera_config_loss_census_distance_min\":" +
         std::to_string(
             camera_config_bootstrap.loss_to_assignment_distance_min) +
         ",\"camera_config_loss_census_distance_max\":" +
         std::to_string(
             camera_config_bootstrap.loss_to_assignment_distance_max) +
         ",\"camera_config_loss_census_distance_sum\":" +
         std::to_string(
             camera_config_bootstrap.loss_to_assignment_distance_sum) +
         ",\"camera_config_loss_census_loss_equation_valid\":";
  AppendBool(out, camera_config_loss_census_loss_equation_valid);
  out += ",\"camera_config_loss_census_witness_equation_valid\":";
  AppendBool(out, camera_config_loss_census_witness_equation_valid);
  out += ",\"camera_config_loss_census_correlation_equation_valid\":";
  AppendBool(out, camera_config_loss_census_correlation_equation_valid);
  out += ",\"camera_config_loss_census_bounds_valid\":";
  AppendBool(out, camera_config_loss_census_bounds_valid);
  out += ",\"camera_config_loss_census_observed_strict_order_valid\":";
  AppendBool(out, camera_config_loss_census_observed_strict_order_valid);
  out += ",\"camera_config_loss_census_terminal_accounting_valid\":";
  AppendBool(out, camera_config_loss_census_terminal_accounting_valid);
  out += ",\"camera_config_loss_census_terminal_cohort_complete\":";
  AppendBool(out, camera_config_loss_census_terminal_cohort_complete);
  out += ",\"camera_config_loss_census_counter_complete\":";
  AppendBool(out, camera_config_bootstrap.lost_candidate_correlation_complete);
  out += ",\"camera_config_loss_census_evidence_complete\":";
  AppendBool(out, camera_config_loss_census_evidence_complete);
  out += ",\"camera_config_bootstrap_evidence_complete\":";
  AppendBool(out, camera_config_bootstrap_evidence_complete);
  out += ",\"camera_lifecycle_sequence_first\":" +
         std::to_string(impl_->camera_lifecycle_first_sequence) +
         ",\"camera_lifecycle_sequence_last\":" +
         std::to_string(impl_->camera_lifecycle_last_sequence) +
         ",\"camera_lifecycle_sequence_zero\":" +
         std::to_string(impl_->camera_lifecycle_zero_sequences) +
         ",\"camera_lifecycle_sequence_nonmonotonic\":" +
         std::to_string(impl_->camera_lifecycle_nonmonotonic_sequences) +
         ",\"camera_lifecycle_sequence_gaps\":" +
         std::to_string(impl_->camera_lifecycle_sequence_gaps) +
         ",\"camera_lifecycle_ingress_accepted\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.accepted) +
         ",\"camera_lifecycle_ingress_drained\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.drained) +
         ",\"camera_lifecycle_ingress_pending\":" +
         std::to_string(impl_->camera_lifecycle_pending) +
         ",\"camera_lifecycle_ingress_dropped\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.dropped) +
         ",\"camera_lifecycle_ingress_rejected_closed\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.closed) +
         ",\"camera_lifecycle_ingress_wrong_owner_drains\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.wrong_owner) +
         ",\"camera_lifecycle_ingress_producer_owner_mismatches\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters
                            .producer_owner_mismatches) +
         ",\"camera_lifecycle_ingress_structural_invalid\":" +
         std::to_string(
             impl_->camera_lifecycle_ingress_counters.structural_invalid) +
         ",\"camera_lifecycle_ingress_continuity_losses\":" +
         std::to_string(
             impl_->camera_lifecycle_ingress_counters.continuity_losses) +
         ",\"camera_lifecycle_ingress_epoch_resets\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.epoch_resets) +
         ",\"camera_lifecycle_generation_begins\":" +
         std::to_string(
             impl_->camera_lifecycle_ingress_counters.generation_begins) +
         ",\"camera_lifecycle_retirements\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.retirements) +
         ",\"camera_lifecycle_address_restarts\":" +
         std::to_string(
             impl_->camera_lifecycle_ingress_counters.address_restarts) +
         ",\"camera_lifecycle_prior_disagreements\":" +
         std::to_string(
             impl_->camera_lifecycle_ingress_counters.prior_disagreements) +
         ",\"camera_lifecycle_table_full\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.table_full) +
         ",\"camera_lifecycle_unbound_owner_rejections\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters
                            .unbound_owner_rejections) +
         ",\"camera_lifecycle_correlation_losses\":" +
         std::to_string(impl_->camera_lifecycle_correlation_losses) +
         ",\"camera_lifecycle_evidence_complete\":";
  AppendBool(out, camera_lifecycle_evidence_complete);
  out += ",\"camera_lifecycle_evidence_clean\":";
  AppendBool(out, camera_lifecycle_evidence_clean);
  out += ",\"camera_collector_observations\":" +
         std::to_string(impl_->camera_collector_observations) +
         ",\"camera_collector_sweeps\":" +
         std::to_string(impl_->camera_collector_sweeps) +
         ",\"camera_collector_physical_removals\":" +
         std::to_string(impl_->camera_collector_physical_removals) +
         ",\"camera_collector_clean_sweeps\":" +
         std::to_string(impl_->camera_collector_clean_sweeps) +
         ",\"camera_collector_malformed_sweeps\":" +
         std::to_string(impl_->camera_collector_malformed_sweeps) +
         ",\"camera_collector_clean_shape_records\":" +
         std::to_string(impl_->camera_collector_clean_shapes.size()) +
         ",\"camera_collector_critical_records\":" +
         std::to_string(impl_->camera_collector_critical_records.size()) +
         ",\"camera_collector_represented_observations\":" +
         std::to_string(camera_collector_represented) +
         ",\"camera_collector_represented_or_lost_observations\":" +
         std::to_string(camera_collector_represented_or_lost) +
         ",\"camera_collector_representation_equation_valid\":";
  AppendBool(out, camera_collector_representation_equation_valid);
  out += ",\"camera_collector_batch_order_faults\":" +
         std::to_string(impl_->camera_collector_batch_order_faults) +
         ",\"camera_collector_unfinished_removals\":" +
         std::to_string(impl_->camera_collector_expected_removals) +
         ",\"camera_collector_batch_order_valid\":";
  AppendBool(out, camera_collector_batch_order_valid);
  out += ",\"camera_collector_clean_shape_losses\":" +
         std::to_string(impl_->camera_collector_clean_shape_losses) +
         ",\"camera_collector_critical_record_cap_losses\":" +
         std::to_string(impl_->camera_collector_critical_cap_losses) +
         ",\"camera_collector_ingress_batches_accepted\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.batch_accepted) +
         ",\"camera_collector_ingress_batches_dropped\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.batch_dropped) +
         ",\"camera_collector_ingress_batches_closed\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.batch_closed) +
         ",\"camera_collector_ingress_records_accepted\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.records_accepted) +
         ",\"camera_collector_ingress_records_lost\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.records_lost) +
         ",\"camera_collector_ingress_records_offered\":" +
         std::to_string(camera_collector_records_offered) +
         ",\"camera_collector_ingress_records_drained\":" +
         std::to_string(impl_->camera_collector_observations) +
         ",\"camera_collector_ingress_pending\":" +
         std::to_string(camera_collector_pending) +
         ",\"camera_collector_ingress_equation_valid\":";
  AppendBool(out, camera_collector_ingress_equation_valid);
  out += ",\"camera_continuity_ingress_records_accepted\":" +
         std::to_string(camera_ingress_accepted_records) +
         ",\"camera_continuity_ingress_records_drained\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.drained) +
         ",\"camera_continuity_ingress_records_pending\":" +
         std::to_string(impl_->camera_lifecycle_pending) +
         ",\"camera_continuity_ingress_terminal_equation_valid\":";
  AppendBool(out, camera_ingress_terminal_equation_valid);
  out +=
         ",\"camera_collector_complete_sweeps\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.complete_sweeps) +
         ",\"camera_collector_incomplete_sweeps\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.incomplete_sweeps) +
         ",\"camera_collector_completed_removals\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.completed_removals) +
         ",\"camera_collector_withheld_removals\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.withheld_removals) +
         ",\"camera_collector_uncorrelated_removals\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters.uncorrelated_removals) +
         ",\"camera_collector_removals_after_invalid_logical_retire\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters
                            .removals_after_invalid_logical_retire) +
         ",\"camera_collector_producer_mismatches\":" +
         std::to_string(impl_->camera_lifecycle_ingress_counters
                            .collector_producer_mismatches) +
         ",\"camera_collector_evidence_complete\":";
  AppendBool(out, camera_collector_evidence_complete);
  out += ",\"camera_collector_evidence_clean\":";
  AppendBool(out, camera_collector_evidence_clean);
  out += ",\"phase_claim_evaluated\":" +
         std::to_string(impl_->phase_claim_evaluated) +
         ",\"phase_claim_records\":" +
         std::to_string(impl_->phase_claim_records) +
         ",\"phase_claim_submitted\":" +
         std::to_string(impl_->phase_claim_submitted) +
         ",\"phase_claim_accepted\":" +
         std::to_string(impl_->phase_claim_accepted) +
         ",\"phase_claim_rejected\":" +
         std::to_string(impl_->phase_claim_rejected) +
         ",\"phase_claim_resets_requested\":" +
         std::to_string(impl_->phase_claim_resets_requested) +
         ",\"phase_claim_reduce_failures\":" +
         std::to_string(impl_->phase_claim_reduce_failures) +
         ",\"phase_claim_source_reason_violations\":" +
         std::to_string(impl_->phase_claim_source_reason_violations) +
         ",\"phase_claim_arithmetic_faults\":" +
         std::to_string(impl_->phase_claim_arithmetic_faults) +
         ",\"phase_claim_equations_valid\":";
  AppendBool(out, phase_claim_equations_valid);
  out += ",\"phase_claim_by_reason\":{";
  for (std::size_t index = 0; index < kPhaseProjectionReasons.size(); ++index) {
    if (index != 0) out += ',';
    AppendQuoted(out, StableName(kPhaseProjectionReasons[index]));
    out += ':' + std::to_string(impl_->phase_claim_by_reason[index]);
  }
  out += "},\"phase_claim_by_source\":{";
  for (std::size_t source_index = 0; source_index < state::kSourceCount;
       ++source_index) {
    if (source_index != 0) out += ',';
    const auto source = static_cast<state::SourceId>(source_index);
    const auto& stats = impl_->phase_claim_by_source[source_index];
    AppendQuoted(out, StableName(source));
    out += ":{\"evaluated\":" + std::to_string(stats.evaluated) +
           ",\"records\":" + std::to_string(stats.records) +
           ",\"submitted\":" + std::to_string(stats.submitted) +
           ",\"accepted\":" + std::to_string(stats.accepted) +
           ",\"rejected\":" + std::to_string(stats.rejected) +
           ",\"resets_requested\":" +
           std::to_string(stats.resets_requested) +
           ",\"reduce_failures\":" +
           std::to_string(stats.reduce_failures) + ",\"by_reason\":{";
    for (std::size_t reason_index = 0;
         reason_index < kPhaseProjectionReasons.size(); ++reason_index) {
      if (reason_index != 0) out += ',';
      AppendQuoted(out, StableName(kPhaseProjectionReasons[reason_index]));
      out += ':' + std::to_string(stats.by_reason[reason_index]);
    }
    out += "}}";
  }
  out += "}";
  out += ",\"pause_edges\":" + std::to_string(impl_->pause_edges) +
         ",\"pause_unavailable_total\":" +
         std::to_string(impl_->pause_unavailable_total) +
         ",\"pause_unavailable_edges\":" +
         std::to_string(impl_->pause_unavailable_edges) +
         ",\"pause_unavailable_by_reason\":{";
  for (std::size_t index = 0; index < kPauseUnavailableReasons.size();
       ++index) {
    if (index != 0) out += ',';
    AppendQuoted(out, StableName(kPauseUnavailableReasons[index]));
    out += ':' + std::to_string(impl_->pause_unavailable_by_reason[index]);
  }
  out += "}";
  out +=
         ",\"nonzero_drains\":" + std::to_string(impl_->nonzero_drains) +
         ",\"completed_total\":" + std::to_string(impl_->completed_total) +
         ",\"thread_mismatches\":" +
         std::to_string(impl_->guest_owner_mismatches) +
         ",\"guest_owner_mismatches\":" +
         std::to_string(impl_->guest_owner_mismatches) +
         ",\"host_worker_migrations\":" +
         std::to_string(impl_->host_worker_migrations) +
         ",\"distinct_guest_threads\":" +
         std::to_string(impl_->guest_ordinals.size()) +
         ",\"distinct_host_threads\":" +
         std::to_string(impl_->host_ordinals.size()) +
         ",\"dropped_records\":" + std::to_string(impl_->dropped_records) +
         ",\"shutdown_started\":";
  AppendBool(out, impl_->shutdown_started);
  out += ",\"guest_exited\":";
  AppendBool(out, impl_->guest_exited);
  out += ",\"shutdown_clean\":";
  AppendBool(out, shutdown_clean);
  out += ",\"shutdown_outstanding\":" +
         std::to_string(impl_->shutdown_outstanding) +
         ",\"exit_outstanding\":" +
         std::to_string(impl_->exit_outstanding) + "}\n";
  if (impl_->main_handoff_terminal_counters) {
    const auto& terminal = *impl_->main_handoff_terminal_counters;
    const auto& capture = impl_->main_handoff_terminal_capture_delta;
    const bool capture_epoch_sealed = !capture.epoch_open;
    const bool capture_cutoff_arithmetic_valid =
        capture.active_coordinators <=
            std::numeric_limits<std::uint64_t>::max() -
                capture.active_acknowledgements &&
        capture.active_coordinators + capture.active_acknowledgements <=
            std::numeric_limits<std::uint64_t>::max() -
                capture.pending_acknowledgements;
    const std::uint64_t capture_cutoff_censored =
        capture_cutoff_arithmetic_valid
            ? capture.active_coordinators + capture.active_acknowledgements +
                  capture.pending_acknowledgements
            : std::numeric_limits<std::uint64_t>::max();
    const bool capture_cutoff_cardinality_valid =
        capture_cutoff_censored <= 1;
    const std::string_view capture_ack_cutoff_state =
        capture_cutoff_censored == 0 ? "no_ack_activity" :
        capture.active_acknowledgements == 1 ? "ack_active" :
        capture.pending_acknowledgements == 1 ? "ack_returned_pending" :
        capture.coordinator_without_ack != 0
            ? "coordinator_active_without_ack"
            : "coordinator_active_with_ack";
    const bool submission_equation_valid =
        terminal.coordinator_returns >= terminal.accepted &&
        terminal.coordinator_returns - terminal.accepted >= terminal.invalid &&
        terminal.coordinator_returns - terminal.accepted - terminal.invalid >=
            terminal.overflow &&
        terminal.coordinator_returns - terminal.accepted - terminal.invalid -
                terminal.overflow ==
            terminal.rejected_closed;
    const bool recorder_drain_equation_valid =
        terminal.drained >= impl_->main_handoff_boundary_drained &&
        terminal.drained - impl_->main_handoff_boundary_drained ==
            impl_->main_handoff_terminal_drained;
    const bool acceptance_equation_valid =
        terminal.accepted >= impl_->main_handoff_boundary_drained &&
        terminal.accepted - impl_->main_handoff_boundary_drained >=
            impl_->main_handoff_terminal_drained &&
        terminal.accepted - impl_->main_handoff_boundary_drained -
                impl_->main_handoff_terminal_drained ==
            terminal.pending &&
        recorder_drain_equation_valid && terminal.QueueEquationValid();
    const bool coordinator_balance_valid =
        terminal.coordinator_entries >= terminal.coordinator_returns &&
        terminal.coordinator_entries - terminal.coordinator_returns == 0;
    const bool capture_cutoff_partition_valid =
        capture.coordinator_entries >= capture.coordinator_returns &&
        capture.coordinator_entries - capture.coordinator_returns ==
            capture.active_coordinators;
    const bool capture_ack_entry_equation_valid =
        capture.AckEntryEquationValid();
    const bool capture_ack_pending_equation_valid =
        capture.AckPendingEquationValid();
    const bool capture_ack_coordinator_equation_valid =
        capture.AckCoordinatorEquationValid();
    const bool capture_counter_anomaly_free =
        capture.delta_valid &&
        capture.nested_entries == 0 &&
        capture.orphan_coordinator_returns == 0 &&
        capture.orphan_df50_entries == 0 &&
        capture.orphan_df50_returns == 0 &&
        capture.orphan_ack_returns == 0 && capture.ack_reentries == 0 &&
        capture.ack_cross_thread == 0 &&
        capture.ack_generation_mismatch == 0 &&
        capture.ack_superseded_pending == 0 &&
        capture.coordinator_without_ack == 0 &&
        capture_ack_entry_equation_valid &&
        capture_ack_pending_equation_valid &&
        capture_ack_coordinator_equation_valid;
    const bool capture_producer_partition_valid =
        capture.producer_publications >= capture.producer_path_a &&
        capture.producer_publications - capture.producer_path_a >=
            capture.producer_path_b &&
        capture.producer_publications - capture.producer_path_a -
                capture.producer_path_b ==
            capture.producer_unknown;
    const bool capture_producer_scope_partition_valid =
        capture.producer_publications >=
            capture.producer_inside_active_coordinator &&
        capture.producer_publications -
                capture.producer_inside_active_coordinator ==
            capture.producer_outside_coordinator;
    const bool capture_report_equation_valid =
        capture.coordinator_returns >= capture.report_accepted &&
        capture.coordinator_returns - capture.report_accepted >=
            capture.report_rejected &&
        capture.coordinator_returns - capture.report_accepted -
                capture.report_rejected ==
            capture.report_inflight;
    const bool capture_report_ingress_equation_valid =
        capture.report_accepted == terminal.coordinator_returns;
    const bool capture_cutoff_report_exclusion_valid =
        capture.report_inflight == 0 &&
        capture_report_ingress_equation_valid;
    // A producer-gate rejection is not terminal-drained evidence: it never
    // entered the ingress and therefore cannot prove an exact next-boundary
    // composition. Keep it visible and fail the runtime evidence gate.
    const bool capture_report_terminally_complete =
        capture.report_inflight == 0 && capture.report_rejected == 0 &&
        capture.report_unavailable == 0 &&
        capture.orphan_report_completions == 0;
    const bool df50_balance_valid =
        impl_->main_handoff_df50_balance_faults == 0 &&
        impl_->main_handoff_df50_open == 0 &&
        terminal.orphan_df50_entries == 0 &&
        terminal.orphan_df50_returns == 0;
    const bool producer_equation_valid =
        impl_->main_handoff_producer_equation_faults == 0 &&
        impl_->main_handoff_producer_unstable_snapshots == 0 &&
        impl_->main_handoff_producer_caller_sum_wraps == 0 &&
        impl_->main_handoff_producer_thread_partition_faults == 0 &&
        impl_->main_handoff_producer_owner_partition_faults == 0;
    const bool sequence_valid =
        impl_->main_handoff_sequence_zero == 0 &&
        impl_->main_handoff_sequence_nonmonotonic == 0 &&
        impl_->main_handoff_sequence_gaps == 0;
    std::uint64_t retained_run_observations = 0;
    std::uint64_t retained_boundary_run_observations = 0;
    std::uint64_t retained_terminal_run_observations = 0;
    bool run_representation_equation_valid = true;
    bool run_endpoint_equations_valid = true;
    bool run_provenance_totals_arithmetic_valid = true;
    for (const auto& run : impl_->main_handoff_runs) {
      const bool sequence_endpoints_valid =
          run.count != 0 && run.last_sequence >= run.first_sequence &&
          run.last_sequence - run.first_sequence == run.count - 1;
      const bool boundary_endpoints_valid =
          run.provenance != MainHandoffProvenance::OwnerBoundaryDrain ||
          (run.last_boundary >= run.first_boundary &&
           run.last_boundary - run.first_boundary == run.count - 1);
      run_endpoint_equations_valid =
          run_endpoint_equations_valid && sequence_endpoints_valid &&
          boundary_endpoints_valid;
      if (retained_run_observations >
          std::numeric_limits<std::uint64_t>::max() - run.count) {
        run_representation_equation_valid = false;
        break;
      }
      retained_run_observations += run.count;
      auto& provenance_total =
          run.provenance == MainHandoffProvenance::OwnerBoundaryDrain
              ? retained_boundary_run_observations
              : retained_terminal_run_observations;
      if (provenance_total >
          std::numeric_limits<std::uint64_t>::max() - run.count) {
        run_provenance_totals_arithmetic_valid = false;
      } else {
        provenance_total += run.count;
      }
    }
    const bool run_provenance_totals_valid =
        run_provenance_totals_arithmetic_valid &&
        retained_boundary_run_observations <=
            impl_->main_handoff_boundary_composed &&
        impl_->main_handoff_boundary_composed -
                retained_boundary_run_observations ==
            impl_->main_handoff_boundary_run_cap_losses &&
        retained_terminal_run_observations <=
            impl_->main_handoff_terminal_censored_observations &&
        impl_->main_handoff_terminal_censored_observations -
                retained_terminal_run_observations ==
            impl_->main_handoff_terminal_run_cap_losses &&
        impl_->main_handoff_run_cap_losses >=
            impl_->main_handoff_boundary_run_cap_losses &&
        impl_->main_handoff_run_cap_losses -
                impl_->main_handoff_boundary_run_cap_losses ==
            impl_->main_handoff_terminal_run_cap_losses;
    run_representation_equation_valid =
        run_representation_equation_valid &&
        retained_run_observations <= impl_->main_handoff_run_observations &&
        impl_->main_handoff_run_observations - retained_run_observations ==
            impl_->main_handoff_run_cap_losses;
    const bool critical_representation_equation_valid =
        impl_->main_handoff_critical_observations >=
            impl_->main_handoff_critical_cap_losses &&
        impl_->main_handoff_critical_observations -
                impl_->main_handoff_critical_cap_losses ==
            impl_->main_handoff_critical_records.size();
    const bool observation_partition_valid =
        impl_->main_handoff_observations >=
            impl_->main_handoff_run_observations &&
        impl_->main_handoff_observations -
                impl_->main_handoff_run_observations ==
            impl_->main_handoff_critical_observations;
    const bool representation_equation_valid =
        run_representation_equation_valid &&
        run_endpoint_equations_valid && run_provenance_totals_valid &&
        critical_representation_equation_valid &&
        observation_partition_valid &&
        impl_->main_handoff_terminal_censored_observations <=
            impl_->main_handoff_run_observations &&
        impl_->main_handoff_aggregation_arithmetic_faults == 0;
    const bool capture_cutoff_valid =
        capture_epoch_sealed && capture.delta_valid &&
        capture_cutoff_arithmetic_valid &&
        capture.active_writers == 0 && capture.report_inflight == 0 &&
        capture_cutoff_cardinality_valid && capture_cutoff_partition_valid &&
        capture_cutoff_report_exclusion_valid &&
        capture_counter_anomaly_free;
    // The boundary caller and owner partitions are exact by construction:
    // only the expected coordinator drained by the proven boundary owner can
    // enter MainHandoffObserved. Terminal-drained spans are censored and do
    // not manufacture caller-owner ordering evidence.
    const bool caller_partition_valid =
        impl_->main_handoff_boundary_drained ==
        impl_->main_handoff_boundary_expected_caller;
    const bool owner_partition_valid =
        impl_->main_handoff_boundary_drained ==
        impl_->main_handoff_boundary_same_owner;
    const bool ordered_evidence_complete =
        impl_->main_handoff_boundary_drained != 0 &&
        caller_partition_valid && owner_partition_valid && sequence_valid &&
        run_representation_equation_valid &&
        run_endpoint_equations_valid && run_provenance_totals_valid &&
        impl_->main_handoff_run_cap_losses == 0 &&
        impl_->main_handoff_aggregation_arithmetic_faults == 0 &&
        impl_->main_handoff_boundary_invalid_spans == 0 &&
        impl_->main_handoff_boundary_composed ==
            impl_->main_handoff_boundary_drained;
    const bool terminal_gate_valid =
        terminal.closed && submission_equation_valid &&
        acceptance_equation_valid && coordinator_balance_valid &&
        capture_cutoff_valid &&
        capture_producer_partition_valid &&
        capture_producer_scope_partition_valid &&
        capture_report_equation_valid &&
        capture_report_ingress_equation_valid &&
        capture_report_terminally_complete &&
        df50_balance_valid && producer_equation_valid && sequence_valid &&
        representation_equation_valid &&
        impl_->main_handoff_run_cap_losses == 0 &&
        impl_->main_handoff_critical_cap_losses == 0 &&
        terminal.pending == 0 &&
        impl_->main_handoff_invalid_spans == 0 &&
        impl_->main_handoff_composed == impl_->main_handoff_observations &&
        terminal.invalid == 0 && terminal.overflow == 0 &&
        terminal.nested_entries == 0 &&
        terminal.orphan_coordinator_returns == 0 &&
        terminal.wrong_owner_drains == 0;

    out += "{\"record\":\"main_handoff_ingress_terminal_summary\"";
    out += ",\"ingress_closed\":";
    AppendBool(out, terminal.closed);
    out += ",\"coordinator_entries\":" +
           std::to_string(terminal.coordinator_entries) +
           ",\"coordinator_returns\":" +
           std::to_string(terminal.coordinator_returns) +
           ",\"submitted\":" +
           std::to_string(terminal.coordinator_returns) +
           ",\"accepted\":" + std::to_string(terminal.accepted) +
           ",\"rejected_closed\":" +
           std::to_string(terminal.rejected_closed) +
           ",\"rejected_overflow\":" +
           std::to_string(terminal.overflow) +
           ",\"rejected_invalid\":" +
           std::to_string(terminal.invalid) +
           ",\"boundary_drained\":" +
           std::to_string(impl_->main_handoff_boundary_drained) +
           ",\"terminal_drained\":" +
           std::to_string(impl_->main_handoff_terminal_drained) +
           ",\"pending\":" + std::to_string(terminal.pending) +
           ",\"caller_partition\":{\"expected_main_loop\":" +
           std::to_string(impl_->main_handoff_boundary_expected_caller) +
           ",\"other\":0},\"owner_partition\":{\"same_boundary_owner\":" +
           std::to_string(impl_->main_handoff_boundary_same_owner) +
           ",\"auxiliary_guest\":0,\"zero_identity\":0,"
           "\"invalid_thread_facts\":0},\"terminal_censored\":" +
           std::to_string(impl_->main_handoff_terminal_drained) +
           ",\"nested_entries\":" +
           std::to_string(terminal.nested_entries) +
           ",\"orphan_coordinator_returns\":" +
           std::to_string(terminal.orphan_coordinator_returns) +
           ",\"orphan_df50_entries\":" +
           std::to_string(terminal.orphan_df50_entries) +
           ",\"orphan_df50_returns\":" +
           std::to_string(terminal.orphan_df50_returns) +
           ",\"capture_delta_coordinator_entries\":" +
           std::to_string(capture.coordinator_entries) +
           ",\"capture_epoch_sealed\":" +
           (capture_epoch_sealed ? "true" : "false") +
           ",\"capture_active_coordinators\":" +
           std::to_string(capture.active_coordinators) +
           ",\"capture_active_acknowledgements\":" +
           std::to_string(capture.active_acknowledgements) +
           ",\"capture_pending_acknowledgements\":" +
           std::to_string(capture.pending_acknowledgements) +
           ",\"capture_delta_ack_entries\":" +
           std::to_string(capture.ack_entries) +
           ",\"capture_delta_ack_returns\":" +
           std::to_string(capture.ack_returns) +
           ",\"capture_delta_ack_expected\":" +
           std::to_string(capture.ack_expected) +
           ",\"capture_delta_ack_unknown\":" +
           std::to_string(capture.ack_unknown) +
           ",\"capture_delta_ack_attached\":" +
           std::to_string(capture.ack_attached) +
           ",\"capture_delta_ack_superseded_pending\":" +
           std::to_string(capture.ack_superseded_pending) +
           ",\"capture_delta_coordinator_without_ack\":" +
           std::to_string(capture.coordinator_without_ack) +
           ",\"capture_delta_orphan_ack_returns\":" +
           std::to_string(capture.orphan_ack_returns) +
           ",\"capture_delta_ack_reentries\":" +
           std::to_string(capture.ack_reentries) +
           ",\"capture_delta_ack_cross_thread\":" +
           std::to_string(capture.ack_cross_thread) +
           ",\"capture_delta_ack_generation_mismatch\":" +
           std::to_string(capture.ack_generation_mismatch) +
           ",\"capture_cutoff_censored\":" +
           std::to_string(capture_cutoff_censored) +
           ",\"capture_ack_cutoff_state\":";
    AppendQuoted(out, capture_ack_cutoff_state);
    out +=
           ",\"capture_cutoff_active_coordinators\":" +
           std::to_string(capture.active_coordinators) +
           ",\"capture_active_writers\":" +
           std::to_string(capture.active_writers) +
           ",\"capture_delta_coordinator_returns\":" +
           std::to_string(capture.coordinator_returns) +
           ",\"capture_delta_nested_entries\":" +
           std::to_string(capture.nested_entries) +
           ",\"capture_delta_orphan_coordinator_returns\":" +
           std::to_string(capture.orphan_coordinator_returns) +
           ",\"capture_delta_orphan_df50_entries\":" +
           std::to_string(capture.orphan_df50_entries) +
           ",\"capture_delta_orphan_df50_returns\":" +
           std::to_string(capture.orphan_df50_returns) +
           ",\"capture_delta_producer_publications\":" +
           std::to_string(capture.producer_publications) +
           ",\"capture_delta_producer_path_a\":" +
           std::to_string(capture.producer_path_a) +
           ",\"capture_delta_producer_path_b\":" +
           std::to_string(capture.producer_path_b) +
           ",\"capture_delta_producer_unknown\":" +
           std::to_string(capture.producer_unknown) +
           ",\"capture_delta_producer_inside_active_coordinator\":" +
           std::to_string(capture.producer_inside_active_coordinator) +
           ",\"capture_delta_producer_outside_coordinator\":" +
           std::to_string(capture.producer_outside_coordinator) +
           ",\"capture_delta_report_inflight\":" +
           std::to_string(capture.report_inflight) +
           ",\"capture_delta_report_accepted\":" +
           std::to_string(capture.report_accepted) +
           ",\"capture_delta_report_rejected\":" +
           std::to_string(capture.report_rejected) +
           ",\"capture_delta_report_unavailable\":" +
           std::to_string(capture.report_unavailable) +
           ",\"capture_delta_orphan_report_completions\":" +
           std::to_string(capture.orphan_report_completions) +
           ",\"wrong_owner_drains\":" +
           std::to_string(terminal.wrong_owner_drains) +
           ",\"main_handoff_run_observations\":" +
           std::to_string(impl_->main_handoff_run_observations) +
           ",\"main_handoff_runs_retained\":" +
           std::to_string(impl_->main_handoff_runs.size()) +
           ",\"main_handoff_run_cap_losses\":" +
           std::to_string(impl_->main_handoff_run_cap_losses) +
           ",\"main_handoff_boundary_run_cap_losses\":" +
           std::to_string(impl_->main_handoff_boundary_run_cap_losses) +
           ",\"main_handoff_terminal_run_cap_losses\":" +
           std::to_string(impl_->main_handoff_terminal_run_cap_losses) +
           ",\"main_handoff_critical_observations\":" +
           std::to_string(impl_->main_handoff_critical_observations) +
           ",\"main_handoff_critical_records_retained\":" +
           std::to_string(impl_->main_handoff_critical_records.size()) +
           ",\"main_handoff_critical_cap_losses\":" +
           std::to_string(impl_->main_handoff_critical_cap_losses) +
           ",\"main_handoff_terminal_censored_observations\":" +
           std::to_string(impl_->main_handoff_terminal_censored_observations) +
           ",\"main_handoff_aggregation_arithmetic_faults\":" +
           std::to_string(impl_->main_handoff_aggregation_arithmetic_faults) +
           ",\"invalid_spans\":" +
           std::to_string(impl_->main_handoff_invalid_spans) +
           ",\"df50_open\":" +
           std::to_string(impl_->main_handoff_df50_open) +
           ",\"producer_caller_sum_wraps\":" +
           std::to_string(impl_->main_handoff_producer_caller_sum_wraps) +
           ",\"producer_unstable_snapshots\":" +
           std::to_string(impl_->main_handoff_producer_unstable_snapshots) +
           ",\"sequence_zero\":" +
           std::to_string(impl_->main_handoff_sequence_zero) +
           ",\"sequence_nonmonotonic\":" +
           std::to_string(impl_->main_handoff_sequence_nonmonotonic) +
           ",\"sequence_gaps\":" +
           std::to_string(impl_->main_handoff_sequence_gaps) +
           ",\"terminal_batches\":" +
           std::to_string(impl_->main_handoff_terminal_batches);
    out += ",\"main_handoff_submission_equation_valid\":";
    AppendBool(out, submission_equation_valid);
    out += ",\"main_handoff_acceptance_equation_valid\":";
    AppendBool(out, acceptance_equation_valid);
    out += ",\"main_handoff_recorder_drain_equation_valid\":";
    AppendBool(out, recorder_drain_equation_valid);
    out += ",\"main_handoff_caller_partition_valid\":";
    AppendBool(out, caller_partition_valid);
    out += ",\"main_handoff_owner_partition_valid\":";
    AppendBool(out, owner_partition_valid);
    out += ",\"main_handoff_coordinator_balance_valid\":";
    AppendBool(out, coordinator_balance_valid);
    out += ",\"main_handoff_capture_counter_balance_valid\":";
    AppendBool(out, capture_cutoff_partition_valid);
    out += ",\"main_handoff_capture_epoch_sealed\":";
    AppendBool(out, capture_epoch_sealed);
    out += ",\"main_handoff_capture_active_scopes_clear\":";
    AppendBool(out, capture.active_coordinators == 0 &&
                        capture.active_acknowledgements == 0 &&
                        capture.pending_acknowledgements == 0 &&
                        capture.active_writers == 0 &&
                        capture.report_inflight == 0);
    out += ",\"main_handoff_capture_cutoff_cardinality_valid\":";
    AppendBool(out, capture_cutoff_cardinality_valid);
    out += ",\"main_handoff_capture_cutoff_arithmetic_valid\":";
    AppendBool(out, capture_cutoff_arithmetic_valid);
    out += ",\"main_handoff_capture_cutoff_partition_valid\":";
    AppendBool(out, capture_cutoff_partition_valid);
    out += ",\"main_handoff_capture_cutoff_report_exclusion_valid\":";
    AppendBool(out, capture_cutoff_report_exclusion_valid);
    out += ",\"main_handoff_capture_cutoff_valid\":";
    AppendBool(out, capture_cutoff_valid);
    out += ",\"main_handoff_capture_counter_delta_valid\":";
    AppendBool(out, capture.delta_valid);
    out += ",\"main_handoff_capture_counter_anomaly_free\":";
    AppendBool(out, capture_counter_anomaly_free);
    out += ",\"main_handoff_capture_ack_entry_equation_valid\":";
    AppendBool(out, capture_ack_entry_equation_valid);
    out += ",\"main_handoff_capture_ack_pending_equation_valid\":";
    AppendBool(out, capture_ack_pending_equation_valid);
    out += ",\"main_handoff_capture_ack_coordinator_equation_valid\":";
    AppendBool(out, capture_ack_coordinator_equation_valid);
    out += ",\"main_handoff_capture_producer_partition_valid\":";
    AppendBool(out, capture_producer_partition_valid);
    out += ",\"main_handoff_capture_producer_scope_partition_valid\":";
    AppendBool(out, capture_producer_scope_partition_valid);
    out += ",\"main_handoff_capture_report_equation_valid\":";
    AppendBool(out, capture_report_equation_valid);
    out += ",\"main_handoff_capture_report_ingress_equation_valid\":";
    AppendBool(out, capture_report_ingress_equation_valid);
    out += ",\"main_handoff_capture_report_terminally_complete\":";
    AppendBool(out, capture_report_terminally_complete);
    out += ",\"main_handoff_df50_balance_valid\":";
    AppendBool(out, df50_balance_valid);
    out += ",\"main_handoff_producer_equation_valid\":";
    AppendBool(out, producer_equation_valid);
    out += ",\"main_handoff_sequence_valid\":";
    AppendBool(out, sequence_valid);
    out += ",\"main_handoff_representation_equation_valid\":";
    AppendBool(out, representation_equation_valid);
    out += ",\"main_handoff_run_representation_equation_valid\":";
    AppendBool(out, run_representation_equation_valid);
    out += ",\"main_handoff_run_endpoint_equations_valid\":";
    AppendBool(out, run_endpoint_equations_valid);
    out += ",\"main_handoff_run_provenance_totals_valid\":";
    AppendBool(out, run_provenance_totals_valid);
    out += ",\"main_handoff_critical_representation_equation_valid\":";
    AppendBool(out, critical_representation_equation_valid);
    out += ",\"main_handoff_observation_partition_valid\":";
    AppendBool(out, observation_partition_valid);
    out += ",\"main_handoff_ordered_evidence_complete\":";
    AppendBool(out, ordered_evidence_complete);
    out += ",\"main_handoff_terminal_gate_valid\":";
    AppendBool(out, terminal_gate_valid);
    out += "}\n";
  }
  if (impl_->main_tail_task_visit_terminal_ingress) {
    const auto& ingress = *impl_->main_tail_task_visit_terminal_ingress;
    const auto& capture = impl_->main_tail_task_visit_terminal_capture;
    std::uint64_t retained = 0, retained_boundary = 0, retained_terminal = 0;
    bool endpoints_valid = true, retained_arithmetic_valid = true;
    for (const auto& run : impl_->main_tail_task_visit_runs) {
      const bool seq = run.count != 0 && run.last_sequence >= run.first_sequence &&
          run.last_sequence - run.first_sequence == run.count - 1;
      const bool interval = run.count != 0 &&
          run.last_interval_ordinal >= run.first_interval_ordinal &&
          run.last_interval_ordinal - run.first_interval_ordinal == run.count - 1;
      const bool boundary_axes = run.terminal ||
          (run.last_boundary >= run.first_boundary &&
           run.last_boundary - run.first_boundary == run.count - 1 &&
           run.last_handoff_sequence >= run.first_handoff_sequence &&
           run.last_handoff_sequence - run.first_handoff_sequence ==
               run.count - 1);
      endpoints_valid = endpoints_valid && seq && interval && boundary_axes;
      if (retained > std::numeric_limits<std::uint64_t>::max() - run.count) {
        retained_arithmetic_valid = false;
      } else {
        retained += run.count;
        auto& provenance_total =
            run.terminal ? retained_terminal : retained_boundary;
        if (provenance_total >
            std::numeric_limits<std::uint64_t>::max() - run.count)
          retained_arithmetic_valid = false;
        else
          provenance_total += run.count;
      }
    }
    const bool submission_valid = ingress.submitted >= ingress.accepted &&
        ingress.submitted - ingress.accepted >= ingress.invalid &&
        ingress.submitted - ingress.accepted - ingress.invalid >= ingress.overflow &&
        ingress.submitted - ingress.accepted - ingress.invalid - ingress.overflow ==
            ingress.rejected_closed;
    const bool queue_valid = ingress.accepted >= ingress.drained &&
        ingress.accepted - ingress.drained == ingress.pending &&
        ingress.drained == impl_->main_tail_task_visit_observations;
    const bool capture_report_valid =
        capture.intervals_closed >= capture.report_accepted &&
        capture.intervals_closed - capture.report_accepted >= capture.report_rejected &&
        capture.intervals_closed - capture.report_accepted - capture.report_rejected ==
            capture.report_inflight;
    const bool capture_ingress_valid =
        capture.report_accepted == ingress.submitted;
    const bool cutoff_sum_valid =
        capture.cutoff_pre_task <=
            std::numeric_limits<std::uint64_t>::max() -
                capture.cutoff_task_active &&
        capture.cutoff_pre_task + capture.cutoff_task_active <=
            std::numeric_limits<std::uint64_t>::max() -
                capture.cutoff_between_task_opaque &&
        capture.cutoff_pre_task + capture.cutoff_task_active +
                capture.cutoff_between_task_opaque <=
            std::numeric_limits<std::uint64_t>::max() -
                capture.cutoff_opaque_active &&
        capture.cutoff_pre_task + capture.cutoff_task_active +
                capture.cutoff_between_task_opaque + capture.cutoff_opaque_active <=
            std::numeric_limits<std::uint64_t>::max() -
                capture.cutoff_post_opaque;
    const std::uint64_t cutoff_censored = cutoff_sum_valid
        ? capture.cutoff_pre_task + capture.cutoff_task_active +
              capture.cutoff_between_task_opaque + capture.cutoff_opaque_active +
              capture.cutoff_post_opaque
        : std::numeric_limits<std::uint64_t>::max();
    const bool cutoff_valid = !capture.epoch_open && capture.delta_valid &&
        cutoff_sum_valid && cutoff_censored <= 1 &&
        capture.cutoff_no_interval <= 1 &&
        capture.cutoff_no_interval + cutoff_censored == 1 &&
        capture.intervals_opened >= capture.intervals_closed &&
        capture.intervals_opened - capture.intervals_closed == cutoff_censored &&
        capture.report_inflight == 0;
    const bool anomaly_free = capture.orphan_task_entries == 0 &&
        capture.orphan_task_returns == 0 &&
        capture.orphan_opaque_entries == 0 &&
        capture.orphan_opaque_returns == 0 &&
        capture.orphan_boundary_closes == 0 &&
        capture.report_rejected == 0 && capture.report_unavailable == 0 &&
        capture.orphan_report_completions == 0 &&
        ingress.invalid == 0 && ingress.overflow == 0 &&
        ingress.rejected_closed == 0 && ingress.wrong_owner_drains == 0;
    const bool representation_valid = retained_arithmetic_valid &&
        endpoints_valid && retained <= impl_->main_tail_task_visit_run_observations &&
        impl_->main_tail_task_visit_run_observations - retained ==
            impl_->main_tail_task_visit_run_losses &&
        impl_->main_tail_task_visit_critical_observations >=
            impl_->main_tail_task_visit_critical_losses &&
        impl_->main_tail_task_visit_critical_observations -
                impl_->main_tail_task_visit_critical_losses ==
            impl_->main_tail_task_visit_critical_records.size() &&
        impl_->main_tail_task_visit_observations >=
            impl_->main_tail_task_visit_run_observations &&
        impl_->main_tail_task_visit_observations -
                impl_->main_tail_task_visit_run_observations ==
            impl_->main_tail_task_visit_critical_observations &&
        retained_boundary <= impl_->main_tail_task_visit_boundary_observations &&
        impl_->main_tail_task_visit_boundary_observations - retained_boundary >=
            impl_->main_tail_task_visit_boundary_run_losses &&
        impl_->main_tail_task_visit_boundary_observations - retained_boundary -
                impl_->main_tail_task_visit_boundary_run_losses ==
            impl_->main_tail_task_visit_boundary_critical_observations &&
        retained_terminal <= impl_->main_tail_task_visit_terminal_observations &&
        impl_->main_tail_task_visit_terminal_observations - retained_terminal >=
            impl_->main_tail_task_visit_terminal_run_losses &&
        impl_->main_tail_task_visit_terminal_observations - retained_terminal -
                impl_->main_tail_task_visit_terminal_run_losses ==
            impl_->main_tail_task_visit_terminal_critical_observations &&
        impl_->main_tail_task_visit_run_losses >=
            impl_->main_tail_task_visit_boundary_run_losses &&
        impl_->main_tail_task_visit_run_losses -
                impl_->main_tail_task_visit_boundary_run_losses ==
            impl_->main_tail_task_visit_terminal_run_losses &&
        impl_->main_tail_task_visit_arithmetic_faults == 0;
    const bool gate = ingress.closed && submission_valid && queue_valid &&
        capture_report_valid && capture_ingress_valid && cutoff_valid &&
        anomaly_free && representation_valid && ingress.pending == 0 &&
        impl_->main_tail_task_visit_pairing_faults == 0 &&
        impl_->main_tail_task_visit_run_losses == 0 &&
        impl_->main_tail_task_visit_critical_losses == 0 &&
        impl_->main_tail_task_visit_critical_observations == 0;
    out += "{\"record\":\"main_tail_task_visit_terminal_summary\""
           ",\"ingress_submitted\":" + std::to_string(ingress.submitted) +
           ",\"ingress_accepted\":" + std::to_string(ingress.accepted) +
           ",\"ingress_drained\":" + std::to_string(ingress.drained) +
           ",\"ingress_pending\":" + std::to_string(ingress.pending) +
           ",\"capture_intervals_opened\":" +
           std::to_string(capture.intervals_opened) +
           ",\"capture_intervals_closed\":" +
           std::to_string(capture.intervals_closed) +
           ",\"capture_report_accepted\":" +
           std::to_string(capture.report_accepted) +
           ",\"capture_report_rejected\":" +
           std::to_string(capture.report_rejected) +
           ",\"capture_report_inflight\":" +
           std::to_string(capture.report_inflight) +
           ",\"cutoff_no_interval\":" +
           std::to_string(capture.cutoff_no_interval) +
           ",\"cutoff_pre_visit\":" +
           std::to_string(capture.cutoff_pre_visit) +
           ",\"cutoff_visit_active\":" +
           std::to_string(capture.cutoff_visit_active) +
           ",\"cutoff_post_visit\":" +
           std::to_string(capture.cutoff_post_visit) +
           ",\"cutoff_pre_task\":" +
           std::to_string(capture.cutoff_pre_task) +
           ",\"cutoff_task_active\":" +
           std::to_string(capture.cutoff_task_active) +
           ",\"cutoff_between_task_opaque\":" +
           std::to_string(capture.cutoff_between_task_opaque) +
           ",\"cutoff_opaque_active\":" +
           std::to_string(capture.cutoff_opaque_active) +
           ",\"cutoff_post_opaque\":" +
           std::to_string(capture.cutoff_post_opaque) +
           ",\"orphan_opaque_entries\":" +
           std::to_string(capture.orphan_opaque_entries) +
           ",\"orphan_opaque_returns\":" +
           std::to_string(capture.orphan_opaque_returns) +
           ",\"cutoff_censored\":" + std::to_string(cutoff_censored) +
           ",\"run_observations\":" +
           std::to_string(impl_->main_tail_task_visit_run_observations) +
           ",\"run_losses\":" +
           std::to_string(impl_->main_tail_task_visit_run_losses) +
           ",\"boundary_run_losses\":" +
           std::to_string(impl_->main_tail_task_visit_boundary_run_losses) +
           ",\"terminal_run_losses\":" +
           std::to_string(impl_->main_tail_task_visit_terminal_run_losses) +
           ",\"critical_observations\":" +
           std::to_string(impl_->main_tail_task_visit_critical_observations) +
           ",\"critical_losses\":" +
           std::to_string(impl_->main_tail_task_visit_critical_losses) +
           ",\"pairing_faults\":" +
           std::to_string(impl_->main_tail_task_visit_pairing_faults) +
           ",\"main_tail_task_visit_submission_equation_valid\":";
    AppendBool(out, submission_valid);
    out += ",\"main_tail_task_visit_queue_equation_valid\":"; AppendBool(out, queue_valid);
    out += ",\"main_tail_task_visit_capture_report_equation_valid\":"; AppendBool(out, capture_report_valid);
    out += ",\"main_tail_task_visit_capture_ingress_equation_valid\":"; AppendBool(out, capture_ingress_valid);
    out += ",\"main_tail_task_visit_cutoff_valid\":"; AppendBool(out, cutoff_valid);
    out += ",\"main_tail_task_visit_anomaly_free\":"; AppendBool(out, anomaly_free);
    out += ",\"main_tail_task_visit_run_endpoint_equations_valid\":"; AppendBool(out, endpoints_valid);
    out += ",\"main_tail_task_visit_representation_equation_valid\":"; AppendBool(out, representation_valid);
    out += ",\"main_tail_task_visit_terminal_gate_valid\":"; AppendBool(out, gate);
    out += "}\n";
  }
  if (impl_->camera_lifecycle_terminal_ingress_counters) {
    const auto& terminal = *impl_->camera_lifecycle_terminal_ingress_counters;
    const auto& config = terminal.config_bootstrap;
    const bool observation_equation_valid =
        config.candidates_observed >= config.candidates_eligible &&
        config.candidates_observed - config.candidates_eligible ==
            config.candidates_rejected;
    const bool eligibility_equation_valid =
        config.candidates_eligible >= config.candidates_retained &&
        config.candidates_eligible - config.candidates_retained ==
            config.candidate_duplicates;
    const bool candidate_partition_valid =
        config.candidates_retained >= config.candidates_consumed &&
        config.candidates_retained - config.candidates_consumed >=
            config.canonical_supersessions &&
        config.candidates_retained - config.candidates_consumed -
                config.canonical_supersessions >=
            config.candidate_losses &&
        config.candidates_retained - config.candidates_consumed -
                config.canonical_supersessions - config.candidate_losses ==
            config.candidates_unmatched &&
        config.candidates_pending == 0;
    const bool generation_admission_equation_valid =
        config.config_generations == config.bootstrap_admissions &&
        config.bootstrap_admissions == config.bootstrap_assignment_available &&
        config.bootstrap_admissions == config.candidates_consumed;
    const bool generation_partition_valid =
        config.config_generations >= config.physical_removal_closures &&
        config.config_generations - config.physical_removal_closures >=
            config.terminal_config_losses &&
        config.config_generations - config.physical_removal_closures -
                config.terminal_config_losses ==
            config.terminal_censored_at_close;
    const bool observed_gate_valid =
        config.candidates_observed != 0 && observation_equation_valid &&
        eligibility_equation_valid && config.complete;
    const bool terminal_gate_valid =
        config.ingress_closed && observed_gate_valid &&
        candidate_partition_valid && generation_admission_equation_valid &&
        generation_partition_valid &&
        impl_->camera_lifecycle_terminal_pending == 0 &&
        impl_->camera_lifecycle_terminal_correlation_losses == 0;
    out += "{\"record\":\"camera_continuity_ingress_terminal_summary\"";
    out += ",\"ingress_closed\":";
    AppendBool(out, config.ingress_closed);
    out += ",\"records_pending\":" +
           std::to_string(impl_->camera_lifecycle_terminal_pending) +
           ",\"correlation_losses\":" +
           std::to_string(impl_->camera_lifecycle_terminal_correlation_losses) +
           ",\"config_candidates_observed\":" +
           std::to_string(config.candidates_observed) +
           ",\"config_candidates_eligible\":" +
           std::to_string(config.candidates_eligible) +
           ",\"config_candidates_retained\":" +
           std::to_string(config.candidates_retained) +
           ",\"config_candidates_consumed\":" +
           std::to_string(config.candidates_consumed) +
           ",\"config_candidate_losses\":" +
           std::to_string(config.candidate_losses) +
           ",\"config_candidates_unmatched\":" +
           std::to_string(config.candidates_unmatched) +
           ",\"config_candidates_pending\":" +
           std::to_string(config.candidates_pending) +
           ",\"config_generations\":" +
           std::to_string(config.config_generations) +
           ",\"config_generation_physical_removal_closures\":" +
           std::to_string(config.physical_removal_closures) +
           ",\"config_generation_terminal_losses\":" +
           std::to_string(config.terminal_config_losses) +
           ",\"config_generation_terminal_censored\":" +
           std::to_string(config.terminal_censored_at_close);
    out += ",\"config_observation_equation_valid\":";
    AppendBool(out, observation_equation_valid);
    out += ",\"config_eligibility_equation_valid\":";
    AppendBool(out, eligibility_equation_valid);
    out += ",\"config_terminal_candidate_partition_valid\":";
    AppendBool(out, candidate_partition_valid);
    out += ",\"config_generation_admission_equation_valid\":";
    AppendBool(out, generation_admission_equation_valid);
    out += ",\"config_generation_terminal_partition_valid\":";
    AppendBool(out, generation_partition_valid);
    out += ",\"config_observed_gate_valid\":";
    AppendBool(out, observed_gate_valid);
    out += ",\"config_terminal_gate_valid\":";
    AppendBool(out, terminal_gate_valid);
    out += "}\n";
  }
  if (impl_->shutdown_lifecycle_observations != 0 ||
      impl_->shutdown_lifecycle_invalid_enums != 0 ||
      std::any_of(impl_->shutdown_guest_exits_by_owner_relation.begin(),
                  impl_->shutdown_guest_exits_by_owner_relation.end(),
                  [](std::uint64_t count) { return count != 0; })) {
    enum class ShutdownBranch : std::uint8_t {
      Unclassified,
      CooperativeAccepted,
      CooperativeRejected,
      GuestOwnerExit,
      ExplicitPublication,
      ShutdownFirst,
    };
    const auto observed = [this](ShutdownLifecycleStage stage) {
      const auto index = ShutdownStageIndex(stage);
      return index && impl_->shutdown_lifecycle_stage_counts[*index] != 0;
    };
    ShutdownBranch branch = ShutdownBranch::Unclassified;
    const auto first_ordinal = [this](ShutdownLifecycleStage stage) {
      const auto index = ShutdownStageIndex(stage);
      return index ? impl_->shutdown_lifecycle_first_ordinals[*index] : 0;
    };
    const bool shutdown_first =
        observed(ShutdownLifecycleStage::ShutdownClaimWon) &&
        (!observed(ShutdownLifecycleStage::PublicationRequested) ||
         first_ordinal(ShutdownLifecycleStage::ShutdownClaimWon) <
             first_ordinal(ShutdownLifecycleStage::PublicationRequested));
    if (shutdown_first) {
      branch = ShutdownBranch::ShutdownFirst;
    } else if (observed(ShutdownLifecycleStage::GuestOwnerExitObserved)) {
      branch = ShutdownBranch::GuestOwnerExit;
    } else if (observed(ShutdownLifecycleStage::UiQueueRejected)) {
      branch = ShutdownBranch::CooperativeRejected;
    } else if (observed(ShutdownLifecycleStage::RequestObserved)) {
      branch = ShutdownBranch::CooperativeAccepted;
    } else if (observed(ShutdownLifecycleStage::PublicationRequested)) {
      branch = ShutdownBranch::ExplicitPublication;
    }

    constexpr std::array rejected_stages = {
        ShutdownLifecycleStage::RequestObserved,
        ShutdownLifecycleStage::UiQueueAttempted,
        ShutdownLifecycleStage::UiQueueRejected};
    constexpr std::array accepted_stages = {
        ShutdownLifecycleStage::RequestObserved,
        ShutdownLifecycleStage::UiQueueAttempted,
        ShutdownLifecycleStage::UiCallbackClaimed,
        ShutdownLifecycleStage::PublicationRequested,
        ShutdownLifecycleStage::ShutdownClaimWon,
        ShutdownLifecycleStage::ProducerGateSealed,
        ShutdownLifecycleStage::TerminalIngressDrained,
        ShutdownLifecycleStage::IngressesClosed,
        ShutdownLifecycleStage::GuestQueueDrained,
        ShutdownLifecycleStage::ShutdownStateClosed,
        ShutdownLifecycleStage::PublicationClaimWon,
        ShutdownLifecycleStage::TerminalSnapshotReady};
    constexpr std::array explicit_stages = {
        ShutdownLifecycleStage::PublicationRequested,
        ShutdownLifecycleStage::ShutdownClaimWon,
        ShutdownLifecycleStage::ProducerGateSealed,
        ShutdownLifecycleStage::TerminalIngressDrained,
        ShutdownLifecycleStage::IngressesClosed,
        ShutdownLifecycleStage::GuestQueueDrained,
        ShutdownLifecycleStage::ShutdownStateClosed,
        ShutdownLifecycleStage::PublicationClaimWon,
        ShutdownLifecycleStage::TerminalSnapshotReady};
    constexpr std::array shutdown_first_stages = {
        ShutdownLifecycleStage::ShutdownClaimWon,
        ShutdownLifecycleStage::ProducerGateSealed,
        ShutdownLifecycleStage::TerminalIngressDrained,
        ShutdownLifecycleStage::IngressesClosed,
        ShutdownLifecycleStage::GuestQueueDrained,
        ShutdownLifecycleStage::ShutdownStateClosed,
        ShutdownLifecycleStage::PublicationRequested,
        ShutdownLifecycleStage::PublicationClaimWon,
        ShutdownLifecycleStage::TerminalSnapshotReady};
    constexpr std::array guest_exit_stages = {
        ShutdownLifecycleStage::GuestOwnerExitObserved,
        ShutdownLifecycleStage::PublicationRequested,
        ShutdownLifecycleStage::ShutdownClaimWon,
        ShutdownLifecycleStage::ProducerGateSealed,
        ShutdownLifecycleStage::TerminalIngressDrained,
        ShutdownLifecycleStage::IngressesClosed,
        ShutdownLifecycleStage::GuestQueueDrained,
        ShutdownLifecycleStage::ShutdownStateClosed,
        ShutdownLifecycleStage::PublicationClaimWon,
        ShutdownLifecycleStage::TerminalSnapshotReady};

    std::span<const ShutdownLifecycleStage> expected;
    switch (branch) {
      case ShutdownBranch::CooperativeRejected: expected = rejected_stages; break;
      case ShutdownBranch::CooperativeAccepted: expected = accepted_stages; break;
      case ShutdownBranch::GuestOwnerExit: expected = guest_exit_stages; break;
      case ShutdownBranch::ExplicitPublication: expected = explicit_stages; break;
      case ShutdownBranch::ShutdownFirst: expected = shutdown_first_stages; break;
      case ShutdownBranch::Unclassified: break;
    }
    std::optional<ShutdownLifecycleStage> first_missing;
    std::uint64_t expected_observed = 0;
    for (const auto stage : expected) {
      if (observed(stage)) {
        ++expected_observed;
      } else if (!first_missing) {
        first_missing = stage;
      }
    }
    std::uint64_t stage_count_sum = 0;
    std::uint64_t unexpected_unique = 0;
    for (std::size_t index = 0; index < kShutdownLifecycleStages.size(); ++index) {
      stage_count_sum += impl_->shutdown_lifecycle_stage_counts[index];
      if (impl_->shutdown_lifecycle_stage_counts[index] == 0) continue;
      const bool optional_inline_acceptance_return =
          branch == ShutdownBranch::CooperativeAccepted &&
          kShutdownLifecycleStages[index] ==
              ShutdownLifecycleStage::UiQueueAccepted;
      if (!optional_inline_acceptance_return &&
          std::find(expected.begin(), expected.end(),
                    kShutdownLifecycleStages[index]) == expected.end())
        ++unexpected_unique;
    }
    const bool observation_equation_valid =
        stage_count_sum == impl_->shutdown_lifecycle_observations;
    const bool uniqueness_equation_valid =
        impl_->shutdown_lifecycle_observations ==
        impl_->shutdown_lifecycle_unique_size +
            impl_->shutdown_lifecycle_duplicates;
    const bool branch_partition_valid =
        branch != ShutdownBranch::Unclassified && unexpected_unique == 0 &&
        expected_observed <= impl_->shutdown_lifecycle_unique_size;
    const bool branch_complete = !first_missing && branch_partition_valid;
    const bool terminal_snapshot_ready =
        observed(ShutdownLifecycleStage::TerminalSnapshotReady);
    const bool terminal_gate_valid =
        branch != ShutdownBranch::CooperativeRejected && branch_complete &&
        terminal_snapshot_ready && observation_equation_valid &&
        uniqueness_equation_valid &&
        impl_->shutdown_lifecycle_invalid_enums == 0 &&
        impl_->shutdown_lifecycle_invalid_transitions == 0;

    out += "{\"record\":\"shutdown_lifetime_terminal_summary\"";
    out += ",\"evidence_scope\":\"through_terminal_snapshot_ready\"";
    out += ",\"branch\":";
    switch (branch) {
      case ShutdownBranch::Unclassified: AppendQuoted(out, "unclassified"); break;
      case ShutdownBranch::CooperativeAccepted: AppendQuoted(out, "cooperative_accepted"); break;
      case ShutdownBranch::CooperativeRejected: AppendQuoted(out, "cooperative_rejected"); break;
      case ShutdownBranch::GuestOwnerExit: AppendQuoted(out, "guest_owner_exit"); break;
      case ShutdownBranch::ExplicitPublication: AppendQuoted(out, "explicit_publication"); break;
      case ShutdownBranch::ShutdownFirst: AppendQuoted(out, "shutdown_first"); break;
    }
    out += ",\"observations\":" +
           std::to_string(impl_->shutdown_lifecycle_observations) +
           ",\"unique_stages\":" +
           std::to_string(impl_->shutdown_lifecycle_unique_size) +
           ",\"duplicates\":" +
           std::to_string(impl_->shutdown_lifecycle_duplicates) +
           ",\"invalid_enums\":" +
           std::to_string(impl_->shutdown_lifecycle_invalid_enums) +
           ",\"invalid_transitions\":" +
           std::to_string(impl_->shutdown_lifecycle_invalid_transitions) +
           ",\"expected_stages\":" + std::to_string(expected.size()) +
           ",\"expected_stages_observed\":" +
           std::to_string(expected_observed) +
           ",\"unexpected_unique_stages\":" +
           std::to_string(unexpected_unique);
    out += ",\"guest_exit_observations_by_owner_relation\":{";
    constexpr std::array owner_relations = {
        ShutdownOwnerRelation::NotApplicable,
        ShutdownOwnerRelation::BoundaryOwner,
        ShutdownOwnerRelation::AuxiliaryGuest,
        ShutdownOwnerRelation::ZeroIdentity};
    for (std::size_t index = 0; index < owner_relations.size(); ++index) {
      if (index != 0) out.push_back(',');
      AppendQuoted(out, StableName(owner_relations[index]));
      out += ':' +
             std::to_string(impl_->shutdown_guest_exits_by_owner_relation[index]);
    }
    out.push_back('}');
    out += ",\"first_missing_stage\":";
    if (first_missing) AppendQuoted(out, StableName(*first_missing));
    else out += "null";
    out += ",\"stage_counts\":{";
    for (std::size_t index = 0; index < kShutdownLifecycleStages.size(); ++index) {
      if (index != 0) out.push_back(',');
      AppendQuoted(out, StableName(kShutdownLifecycleStages[index]));
      out += ':' + std::to_string(impl_->shutdown_lifecycle_stage_counts[index]);
    }
    out += "},\"unique_stage_sequence\":[";
    for (std::size_t ordinal = 0;
         ordinal < impl_->shutdown_lifecycle_unique_size; ++ordinal) {
      if (ordinal != 0) out.push_back(',');
      const auto stage = impl_->shutdown_lifecycle_unique_sequence[ordinal];
      const auto index = *ShutdownStageIndex(stage);
      out += "{\"ordinal\":" +
             std::to_string(impl_->shutdown_lifecycle_first_ordinals[index]) +
             ",\"stage\":";
      AppendQuoted(out, StableName(stage));
      out += ",\"actor\":";
      AppendQuoted(out, StableName(impl_->shutdown_lifecycle_first_actors[index]));
      out += ",\"owner_relation\":";
      AppendQuoted(out,
                   StableName(impl_->shutdown_lifecycle_first_owner_relations[index]));
      out.push_back('}');
    }
    out += "],\"observation_equation_valid\":";
    AppendBool(out, observation_equation_valid);
    out += ",\"uniqueness_equation_valid\":";
    AppendBool(out, uniqueness_equation_valid);
    out += ",\"branch_partition_valid\":";
    AppendBool(out, branch_partition_valid);
    out += ",\"branch_complete\":";
    AppendBool(out, branch_complete);
    out += ",\"terminal_snapshot_ready\":";
    AppendBool(out, terminal_snapshot_ready);
    out += ",\"terminal_gate_valid\":";
    AppendBool(out, terminal_gate_valid);
    out += "}\n";
  }
  if (impl_->dispatch_window_v73_terminal) {
    const auto&t=*impl_->dispatch_window_v73_terminal;const auto&c=t.capture;const auto&i=t.ingress;const auto&p=t.prebind;
    const bool outer_eq=exact_partition(c.outer_original_attempts,{c.outer_original_returns,c.outer_original_faults,c.outer_original_inflight});
    const bool dispatch_eq=exact_partition(c.dispatch_original_attempts,{c.dispatch_original_returns,c.dispatch_original_faults,c.dispatch_original_inflight});
    const bool scope_admission_eq=exact_partition(c.scopes_requested,{c.scopes_admitted,c.scopes_rejected_capacity});
    const bool scope_eq=exact_partition(c.scopes_admitted,{c.scopes_closed_normal,c.scopes_closed_fault,c.active_scopes});
    const bool barrier_eq=c.barriers_entered==c.barriers_exited&&c.barriers_entered==c.scopes_rejected_capacity&&c.suppressed_calls<=c.dispatch_calls;
    const bool dispatch_partition_eq=exact_partition(c.dispatch_calls,{c.suppressed_calls,c.outside_scope_ignored,c.foreign_ignored,c.unrelated_ignored,c.target_key_matches,c.later_key_matches,c.wrong_key_faults});
    const bool record_eq=scope_eq&&c.scopes_admitted>=c.active_scopes&&exact_partition(c.scopes_admitted-c.active_scopes,{c.records_published,c.records_rejected});
    const bool target_eq=exact_partition(c.target_key_matches,{c.target_returned,c.target_faulted});
    const bool later_eq=exact_partition(c.later_key_matches,{c.later_returned,c.later_faulted});
    const bool ingress_admission_eq=exact_partition(i.submitted,{i.accepted,i.full,i.rejected_closed});
    const bool ingress_retention_eq=exact_partition(i.accepted,{i.drained,i.pending});
    const bool ingress_report_eq=i.admission_integrity==ingress_admission_eq&&i.retention_integrity==ingress_retention_eq;
    const bool prebind_admission_eq=exact_partition(p.observed,{p.retained,p.full,p.rejected_closed});
    const bool prebind_retention_eq=exact_partition(p.retained,{p.replayed,p.replay_failures,p.shutdown_discards,p.pending});
    const bool prebind_report_eq=p.admission_integrity==prebind_admission_eq&&p.retention_integrity==prebind_retention_eq;
    const bool observation_eq=impl_->dispatch_window_v73_observations==i.drained&&exact_partition(impl_->dispatch_window_v73_observations,{impl_->dispatch_window_v73_usable,impl_->dispatch_window_v73_unusable})&&exact_partition(impl_->dispatch_window_v73_observations,{impl_->dispatch_window_v73_records,impl_->dispatch_window_v73_record_cap_losses});
    const bool cross_layer_eq=c.records_published==i.accepted&&i.accepted==i.drained&&i.drained==impl_->dispatch_window_v73_observations;
    const bool lifecycle_eq=c.active_scopes==t.active_depth&&t.active_depth==0&&p.bound&&t.ingress_bound&&i.closed&&p.closed;
    const bool clean=c.records_rejected==0&&i.full==0&&i.rejected_closed==0&&i.wrong_owner_drains==0&&i.producer_mismatches==0&&i.poisoned==0&&i.unusable==0&&p.full==0&&p.rejected_closed==0&&p.replay_failures==0&&p.shutdown_discards==0&&impl_->dispatch_window_v73_record_cap_losses==0&&impl_->dispatch_window_v73_zero_sequences==0&&impl_->dispatch_window_v73_nonmonotonic_sequences==0&&impl_->dispatch_window_v73_sequence_gaps==0;
    const bool complete=lifecycle_eq&&cross_layer_eq&&outer_eq&&dispatch_eq&&scope_admission_eq&&scope_eq&&barrier_eq&&dispatch_partition_eq&&record_eq&&target_eq&&later_eq&&ingress_admission_eq&&ingress_retention_eq&&ingress_report_eq&&prebind_admission_eq&&prebind_retention_eq&&prebind_report_eq&&observation_eq&&clean&&c.arithmetic_faults==0&&i.arithmetic_faults==0&&p.arithmetic_faults==0&&impl_->dispatch_window_v73_contract_mismatches==0;
    out+="{\"record\":\"dispatch_window_v73_terminal_summary\",\"observations\":"+std::to_string(impl_->dispatch_window_v73_observations)+",\"records\":"+std::to_string(impl_->dispatch_window_v73_records)+",\"record_cap_losses\":"+std::to_string(impl_->dispatch_window_v73_record_cap_losses)+",\"usable\":"+std::to_string(impl_->dispatch_window_v73_usable)+",\"unusable\":"+std::to_string(impl_->dispatch_window_v73_unusable)+",\"contract_mismatches\":"+std::to_string(impl_->dispatch_window_v73_contract_mismatches)+",\"outer_equation_valid\":";AppendBool(out,outer_eq);out+=",\"dispatch_equation_valid\":";AppendBool(out,dispatch_eq);out+=",\"scope_admission_equation_valid\":";AppendBool(out,scope_admission_eq);out+=",\"scope_equation_valid\":";AppendBool(out,scope_eq);out+=",\"barrier_equation_valid\":";AppendBool(out,barrier_eq);out+=",\"dispatch_partition_equation_valid\":";AppendBool(out,dispatch_partition_eq);out+=",\"record_equation_valid\":";AppendBool(out,record_eq);out+=",\"target_equation_valid\":";AppendBool(out,target_eq);out+=",\"later_equation_valid\":";AppendBool(out,later_eq);out+=",\"ingress_admission_equation_valid\":";AppendBool(out,ingress_admission_eq);out+=",\"ingress_retention_equation_valid\":";AppendBool(out,ingress_retention_eq);out+=",\"ingress_integrity_report_valid\":";AppendBool(out,ingress_report_eq);out+=",\"prebind_admission_equation_valid\":";AppendBool(out,prebind_admission_eq);out+=",\"prebind_retention_equation_valid\":";AppendBool(out,prebind_retention_eq);out+=",\"prebind_integrity_report_valid\":";AppendBool(out,prebind_report_eq);out+=",\"observation_equation_valid\":";AppendBool(out,observation_eq);out+=",\"cross_layer_equation_valid\":";AppendBool(out,cross_layer_eq);out+=",\"lifecycle_equation_valid\":";AppendBool(out,lifecycle_eq);out+=",\"clean\":";AppendBool(out,clean);out+=",\"dispatch_window_evidence_complete\":";AppendBool(out,complete);out+=",\"semantics_limited_to_dispatch_window\":true}\n";
  }
  return out;
}

}  // namespace thps8::hooks::trace
