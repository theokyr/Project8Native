#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <variant>

#include "clock_domains.h"
#include "thp8_seed_guest_load.h"
namespace thps8::guest {
using CommandId = std::uint64_t;
using CommandRevision = std::uint64_t;
using EnqueueSequence = std::uint64_t;
using GuestOwnerToken = std::uintptr_t;
using CommandClock = clock_domains::RealServiceClock;
enum class GuestPhase : std::uint8_t {
  Frontend,
  MainPostRetailBoundary,
  Presentation,
  Shutdown
};
enum class GuestThread : std::uint8_t {
  MainXThread,
  RenderXThread,
  InputPollXThread
};
struct CommandTarget {
  GuestPhase phase = GuestPhase::MainPostRetailBoundary;
  GuestThread thread = GuestThread::MainXThread;
  friend constexpr bool operator==(CommandTarget, CommandTarget) = default;
};
enum class Predicate : std::uint8_t { IsFrontend };
struct QueryPredicate {
  Predicate predicate = Predicate::IsFrontend;
};
enum class DiagnosticOpcode : std::uint8_t { CaptureStateTrace };
struct DiagnosticCommand {
  DiagnosticOpcode opcode = DiagnosticOpcode::CaptureStateTrace;
};
struct LoadPackageCommand {
  thp8_seed_guest::PackageId package =
      thp8_seed_guest::PackageId::RecompUiSeed;
};
using GuestCommand =
    std::variant<QueryPredicate, DiagnosticCommand, LoadPackageCommand>;
class Cancellation {
public:
  void Cancel() noexcept { cancelled_.store(true, std::memory_order_release); }
  [[nodiscard]] bool IsCancelled() const noexcept {
    return cancelled_.load(std::memory_order_acquire);
  }

private:
  std::atomic<bool> cancelled_{false};
};
using CancellationHandle = std::shared_ptr<Cancellation>;
struct CommandSubmission {
  GuestCommand command;
  CommandRevision revision = 0;
  CommandTarget target;
  CommandClock::time_point deadline = CommandClock::time_point::max();
  CancellationHandle cancellation;
};
struct QueuedCommand {
  CommandId id = 0;
  CommandRevision revision = 0;
  CommandTarget target;
  EnqueueSequence enqueue_sequence = 0;
  CommandClock::time_point deadline = CommandClock::time_point::max();
  CancellationHandle cancellation;
  GuestCommand command;
};
enum class AdmissionStatus : std::uint8_t {
  Accepted,
  QueueFull,
  ShuttingDown,
  UnsupportedTarget,
  StaleRevision,
  GuestUnavailable
};
struct Admission {
  AdmissionStatus status = AdmissionStatus::QueueFull;
  CommandId id = 0;
  EnqueueSequence enqueue_sequence = 0;
};
enum class CompletionStatus : std::uint8_t {
  Success,
  Rejected,
  Cancelled,
  Expired,
  GuestUnavailable,
  WrongThread,
  GuestFault
};
enum class ExecutionMode : std::uint8_t {
  None,
  GuestCallFrame,
  HostDiagnostic
};
struct PredicateResult {
  bool value = false;
};
struct DiagnosticResult {
  bool captured = false;
};
using CommandResult =
    std::variant<std::monostate, PredicateResult, DiagnosticResult,
                 thp8_seed_guest::Receipt>;
struct CommandCompletion {
  CommandId id = 0;
  CommandRevision revision = 0;
  EnqueueSequence enqueue_sequence = 0;
  CompletionStatus status = CompletionStatus::Rejected;
  ExecutionMode execution_mode = ExecutionMode::None;
  std::string detail;
  CommandResult result;
};
struct ExecutionResult {
  CompletionStatus status = CompletionStatus::Success;
  ExecutionMode execution_mode = ExecutionMode::None;
  std::string detail;
  CommandResult result;
};
// Borrowed only for one drain; the queue never stores either address.
struct GuestExecutionFrame {
  void *parent_context = nullptr;
  std::uintptr_t guest_base = 0;
  bool call_frame_capable = false;
  [[nodiscard]] bool Complete() const noexcept {
    return parent_context && guest_base && call_frame_capable;
  }
};
enum class OwnerBindStatus : std::uint8_t {
  Bound,
  AlreadyBound,
  ZeroOwner,
  ConflictingOwner
};
enum class DrainStatus : std::uint8_t {
  Drained,
  UnboundOwner,
  ZeroOwner,
  WrongOwner,
  MissingExecutionFrame,
  Sealed
};
struct DrainResult {
  DrainStatus status = DrainStatus::Drained;
  std::size_t completed = 0;
};
} // namespace thps8::guest
