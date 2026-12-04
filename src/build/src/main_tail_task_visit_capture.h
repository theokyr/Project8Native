#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::main_tail_task_visit {

using RelationToken = std::uintptr_t;
using DrainOwnerToken = std::uintptr_t;

enum class TaskCaller : std::uint8_t { ExpectedMainTail, Unknown };
enum class OpaqueCaller : std::uint8_t { ExpectedMainTail, Unknown };
enum class CutoffState : std::uint8_t {
  NoInterval,
  PreTask,
  TaskActive,
  BetweenTaskOpaque,
  OpaqueActive,
  PostOpaque,
  PreVisit = PreTask,
  VisitActive = TaskActive,
  PostVisit = BetweenTaskOpaque,
};

struct Evidence {
  std::uint64_t sequence = 0;
  std::uint64_t interval_ordinal = 0;
  std::uint32_t task_entries = 0;
  std::uint32_t task_returns = 0;
  std::uint32_t expected_caller_entries = 0;
  std::uint32_t unknown_caller_entries = 0;
  std::uint32_t opaque_entries = 0;
  std::uint32_t opaque_returns = 0;
  std::uint32_t expected_opaque_caller_entries = 0;
  std::uint32_t unknown_opaque_caller_entries = 0;
  bool interval_thread_stable = false;
  bool task_thread_match = false;
  bool task_caller_stable = false;
  bool task_balanced = false;
  bool reentered = false;
  bool opaque_thread_match = false;
  bool opaque_caller_stable = false;
  bool opaque_balanced = false;
  bool opaque_reentered = false;
  bool task_before_opaque = false;
  bool boundary_thread_match = false;
  bool usable = false;
};
static_assert(std::is_trivially_copyable_v<Evidence>);
static_assert(std::is_standard_layout_v<Evidence>);

struct CaptureResult {
  Evidence evidence{};
  bool completed = false;
};

enum class ReportDisposition : std::uint8_t {
  Accepted,
  Rejected,
  Unavailable,
};

struct Counters {
  std::uint64_t generation = 0;
  std::uint64_t intervals_opened = 0;
  std::uint64_t intervals_closed = 0;
  std::uint64_t orphan_task_entries = 0;
  std::uint64_t orphan_task_returns = 0;
  std::uint64_t orphan_opaque_entries = 0;
  std::uint64_t orphan_opaque_returns = 0;
  std::uint64_t orphan_boundary_closes = 0;
  std::uint64_t report_inflight = 0;
  std::uint64_t report_accepted = 0;
  std::uint64_t report_rejected = 0;
  std::uint64_t report_unavailable = 0;
  std::uint64_t orphan_report_completions = 0;
  std::uint64_t cutoff_no_interval = 0;
  std::uint64_t cutoff_pre_visit = 0;
  std::uint64_t cutoff_visit_active = 0;
  std::uint64_t cutoff_post_visit = 0;
  std::uint64_t cutoff_pre_task = 0;
  std::uint64_t cutoff_task_active = 0;
  std::uint64_t cutoff_between_task_opaque = 0;
  std::uint64_t cutoff_opaque_active = 0;
  std::uint64_t cutoff_post_opaque = 0;
  bool epoch_open = false;
  bool delta_valid = true;

  [[nodiscard]] bool ReportEquationValid() const noexcept {
    return intervals_closed ==
           report_accepted + report_rejected + report_inflight;
  }
  [[nodiscard]] bool CutoffPartitionValid() const noexcept {
    return cutoff_no_interval + cutoff_pre_task + cutoff_task_active +
               cutoff_between_task_opaque + cutoff_opaque_active +
               cutoff_post_opaque ==
           1;
  }
};

enum class EpochOpenStatus : std::uint8_t { Opened, AlreadyOpen, Busy };
struct EpochOpenResult {
  EpochOpenStatus status = EpochOpenStatus::Busy;
  std::uint64_t generation = 0;
  Counters baseline{};
};

[[nodiscard]] EpochOpenResult OpenCaptureEpoch() noexcept;
void SealCaptureEpoch() noexcept;
void BeginInterval(RelationToken thread) noexcept;
void TaskEnter(TaskCaller caller, RelationToken thread) noexcept;
void TaskReturn(TaskCaller caller, RelationToken thread) noexcept;
void OpaqueScanEnter(OpaqueCaller caller, RelationToken thread) noexcept;
void OpaqueScanReturn(OpaqueCaller caller, RelationToken thread) noexcept;
[[nodiscard]] CaptureResult CloseIntervalAtBoundary(RelationToken thread) noexcept;
void CompleteCaptureReport(ReportDisposition disposition) noexcept;
[[nodiscard]] Counters SnapshotCounters() noexcept;
[[nodiscard]] Counters DeltaCounters(Counters after, Counters before) noexcept;

enum class AdmissionStatus : std::uint8_t {
  Accepted,
  QueueFull,
  Invalid,
  Closed,
};
struct Admission {
  AdmissionStatus status = AdmissionStatus::Invalid;
  std::uint64_t sequence = 0;
};
enum class BindStatus : std::uint8_t { Bound, AlreadyBound, InvalidOwner };
enum class DrainStatus : std::uint8_t { Drained, Unbound, WrongOwner };
struct DrainResult {
  DrainStatus status = DrainStatus::Unbound;
  std::size_t count = 0;
};
struct IngressCounters {
  std::uint64_t submitted = 0;
  std::uint64_t accepted = 0;
  std::uint64_t invalid = 0;
  std::uint64_t overflow = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t drained = 0;
  std::uint64_t wrong_owner_drains = 0;
  std::size_t pending = 0;
  bool owner_bound = false;
  bool closed = false;
  [[nodiscard]] bool SubmissionEquationValid() const noexcept {
    return submitted == accepted + invalid + overflow + rejected_closed;
  }
  [[nodiscard]] bool QueueEquationValid() const noexcept {
    return accepted == drained + pending;
  }
};

class Ingress {
public:
  static constexpr std::size_t kCapacity = 64;
  Ingress() noexcept = default;
  explicit Ingress(DrainOwnerToken owner) noexcept;
  [[nodiscard]] BindStatus BindBoundaryOwner(DrainOwnerToken owner) noexcept;
  [[nodiscard]] Admission SubmitEvidence(Evidence evidence) noexcept;
  void Close() noexcept;
  [[nodiscard]] DrainResult Drain(DrainOwnerToken owner,
                                  std::span<Evidence> destination) noexcept;
  [[nodiscard]] IngressCounters SnapshotCounters() const noexcept;
private:
  mutable std::mutex mutex_;
  std::array<Evidence, kCapacity> queue_{};
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  std::uint64_t next_sequence_ = 1;
  DrainOwnerToken owner_ = 0;
  bool closed_ = false;
  IngressCounters counters_{};
};

} // namespace thps8::main_tail_task_visit
