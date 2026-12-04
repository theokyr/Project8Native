#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::main_handoff {

using RelationToken = std::uintptr_t;
using GuestThreadToken = RelationToken;
using DrainOwnerToken = std::uintptr_t;

enum class ProducerCaller : std::uint8_t { PathA, PathB, Unknown };
enum class AckCaller : std::uint8_t { Expected, Unknown };

[[nodiscard]] constexpr AckCaller
ClassifyAckCaller(std::uint32_t link_register) noexcept {
  return link_register == 0x8235C8C4u ? AckCaller::Expected
                                      : AckCaller::Unknown;
}

[[nodiscard]] constexpr ProducerCaller
ClassifyProducerCaller(std::uint32_t link_register) noexcept {
  switch (link_register) {
  case 0x8234E110u:
    return ProducerCaller::PathA;
  case 0x8234E430u:
    return ProducerCaller::PathB;
  default:
    return ProducerCaller::Unknown;
  }
}

[[nodiscard]] constexpr std::uint32_t WrapDelta(std::uint32_t after,
                                                std::uint32_t before) noexcept {
  return after - before;
}

// Closed, pointer-free relation facts for one outermost E0B8 interval. Tokens
// are accepted only to derive these facts and are never retained here.
struct Evidence {
  std::uint64_t sequence = 0;
  std::uint32_t ack_entries = 0;
  std::uint32_t ack_returns = 0;
  std::uint32_t ack_expected = 0;
  std::uint32_t ack_unknown = 0;
  std::uint32_t df50_entries = 0;
  std::uint32_t df50_returns = 0;
  std::uint32_t producer_publications = 0;
  std::uint32_t producer_path_a = 0;
  std::uint32_t producer_path_b = 0;
  std::uint32_t producer_unknown = 0;
  std::uint32_t producer_same_thread = 0;
  std::uint32_t producer_other_thread = 0;
  std::uint32_t producer_same_owner = 0;
  std::uint32_t producer_other_owner = 0;
  bool coordinator_thread_stable = false;
  bool coordinator_exclusive = false;
  bool df50_thread_match = false;
  bool df50_owner_stable = false;
  bool df50_balanced = false;
  bool producer_epoch_stable = false;
  bool ack_balanced = false;
  bool ack_caller_stable = false;
  bool ack_thread_match = false;
  bool ack_before_coordinator = false;
  bool ack_reentered = false;
  bool ack_attached = false;
  bool nested_scope = false;
  bool usable = false;
};

static_assert(std::is_trivially_copyable_v<Evidence>);
static_assert(std::is_standard_layout_v<Evidence>);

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

struct CaptureResult {
  Evidence evidence{};
  bool completed = false;
};

struct CaptureCounters {
  std::uint64_t generation = 0;
  std::uint64_t active_coordinators = 0;
  std::uint64_t active_writers = 0;
  std::uint64_t active_acknowledgements = 0;
  std::uint64_t pending_acknowledgements = 0;
  std::uint64_t ack_entries = 0;
  std::uint64_t ack_returns = 0;
  std::uint64_t ack_expected = 0;
  std::uint64_t ack_unknown = 0;
  std::uint64_t ack_attached = 0;
  std::uint64_t ack_superseded_pending = 0;
  std::uint64_t coordinator_without_ack = 0;
  std::uint64_t orphan_ack_returns = 0;
  std::uint64_t ack_reentries = 0;
  std::uint64_t ack_cross_thread = 0;
  std::uint64_t ack_generation_mismatch = 0;
  std::uint64_t coordinator_entries = 0;
  std::uint64_t coordinator_returns = 0;
  std::uint64_t nested_entries = 0;
  std::uint64_t orphan_coordinator_returns = 0;
  std::uint64_t orphan_df50_entries = 0;
  std::uint64_t orphan_df50_returns = 0;
  std::uint64_t producer_publications = 0;
  std::uint64_t producer_path_a = 0;
  std::uint64_t producer_path_b = 0;
  std::uint64_t producer_unknown = 0;
  std::uint64_t producer_inside_active_coordinator = 0;
  std::uint64_t producer_outside_coordinator = 0;
  std::uint64_t report_inflight = 0;
  std::uint64_t report_accepted = 0;
  std::uint64_t report_rejected = 0;
  std::uint64_t report_unavailable = 0;
  std::uint64_t orphan_report_completions = 0;
  bool delta_valid = true;
  bool epoch_open = false;

  [[nodiscard]] bool ReportEquationValid() const noexcept {
    return coordinator_returns ==
           report_accepted + report_rejected + report_inflight;
  }
  [[nodiscard]] bool AckEntryEquationValid() const noexcept {
    return ack_entries == ack_returns + active_acknowledgements &&
           ack_entries == ack_expected + ack_unknown;
  }
  [[nodiscard]] bool AckPendingEquationValid() const noexcept {
    return ack_returns == ack_attached + ack_superseded_pending +
                              pending_acknowledgements;
  }
  [[nodiscard]] bool AckCoordinatorEquationValid() const noexcept {
    return coordinator_entries == ack_attached + coordinator_without_ack;
  }
};

enum class EpochOpenStatus : std::uint8_t { Opened, AlreadyOpen, Busy };

struct EpochOpenResult {
  EpochOpenStatus status = EpochOpenStatus::Busy;
  std::uint64_t generation = 0;
  CaptureCounters baseline{};
};

[[nodiscard]] EpochOpenResult OpenCaptureEpoch() noexcept;
void SealCaptureEpoch() noexcept;

enum class ReportDisposition : std::uint8_t {
  Accepted,
  Rejected,
  Unavailable,
};

// Process-lifetime, hook-owner-independent facade. Wrapper taps call only these
// TLS/atomic functions. The completed E0B8 result is then passed across the
// hooks producer gate and admitted with CaptureIngress::SubmitEvidence.
void CaptureCoordinatorEnter(RelationToken thread) noexcept;
[[nodiscard]] CaptureResult
CaptureCoordinatorReturn(RelationToken thread) noexcept;
void CompleteCaptureReport(ReportDisposition disposition) noexcept;
void CaptureDf50Enter(RelationToken thread, RelationToken ring_owner) noexcept;
void CaptureDf50Return(RelationToken thread,
                       RelationToken ring_owner) noexcept;
void CaptureProducerPublished(ProducerCaller caller, RelationToken thread,
                              RelationToken ring_owner) noexcept;
void CaptureAckEnter(AckCaller caller, GuestThreadToken thread) noexcept;
void CaptureAckReturn(AckCaller caller, GuestThreadToken thread) noexcept;
[[nodiscard]] CaptureCounters SnapshotCaptureCounters() noexcept;
[[nodiscard]] CaptureCounters
DeltaCaptureCounters(CaptureCounters after, CaptureCounters before) noexcept;

enum class BindStatus : std::uint8_t { Bound, AlreadyBound, InvalidOwner };
enum class DrainStatus : std::uint8_t { Drained, Unbound, WrongOwner };

struct DrainResult {
  DrainStatus status = DrainStatus::Unbound;
  std::size_t count = 0;
};

struct Counters {
  std::uint64_t coordinator_entries = 0;
  std::uint64_t coordinator_returns = 0;
  std::uint64_t nested_entries = 0;
  std::uint64_t orphan_coordinator_returns = 0;
  std::uint64_t orphan_df50_entries = 0;
  std::uint64_t orphan_df50_returns = 0;
  std::uint64_t accepted = 0;
  std::uint64_t invalid = 0;
  std::uint64_t overflow = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t drained = 0;
  std::uint64_t wrong_owner_drains = 0;
  std::size_t pending = 0;
  bool owner_bound = false;
  bool closed = false;

  [[nodiscard]] bool AdmissionEquationValid() const noexcept {
    return coordinator_returns == accepted + invalid + overflow + rejected_closed;
  }
  [[nodiscard]] bool QueueEquationValid() const noexcept {
    return accepted == drained + pending;
  }
};

// Diagnostics-only capture. DF50 and E068 taps perform only TLS and lock-free
// atomic operations. The outermost E0B8 return is the sole bounded-ingress
// publication point and cannot influence guest execution.
class CaptureIngress {
public:
  static constexpr std::size_t kCapacity = 64;

  CaptureIngress() noexcept = default;
  explicit CaptureIngress(DrainOwnerToken owner) noexcept;
  CaptureIngress(const CaptureIngress &) = delete;
  CaptureIngress &operator=(const CaptureIngress &) = delete;

  [[nodiscard]] BindStatus BindBoundaryOwner(DrainOwnerToken owner) noexcept;
  [[nodiscard]] Admission SubmitEvidence(Evidence evidence) noexcept;

  void CoordinatorEnter(RelationToken thread) noexcept;
  [[nodiscard]] Admission CoordinatorReturn(RelationToken thread) noexcept;
  void Df50Enter(RelationToken thread, RelationToken ring_owner) noexcept;
  void Df50Return(RelationToken thread, RelationToken ring_owner) noexcept;
  void ProducerPublished(ProducerCaller caller, RelationToken thread,
                         RelationToken ring_owner) noexcept;

  void Close() noexcept;
  [[nodiscard]] DrainResult Drain(DrainOwnerToken owner,
                                  std::span<Evidence> destination) noexcept;
  [[nodiscard]] Counters SnapshotCounters() const noexcept;
  [[nodiscard]] std::size_t Pending() const noexcept;
  [[nodiscard]] bool Closed() const noexcept;

private:
  struct ProducerEpochs {
    std::uint32_t all = 0;
    std::uint32_t path_a = 0;
    std::uint32_t path_b = 0;
    std::uint32_t unknown = 0;
    std::uint32_t same_thread = 0;
    std::uint32_t other_thread = 0;
    std::uint32_t same_owner = 0;
    std::uint32_t other_owner = 0;
    bool stable = false;
  };

  [[nodiscard]] ProducerEpochs LoadProducerEpochs() const noexcept;
  [[nodiscard]] Admission Submit(Evidence evidence) noexcept;

  mutable std::mutex mutex_;
  std::array<Evidence, kCapacity> queue_{};
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  std::uint64_t next_sequence_ = 1;
  DrainOwnerToken boundary_owner_ = 0;
  bool closed_ = false;
  Counters counters_{};

  std::atomic<RelationToken> coordinator_thread_{0};
  std::atomic<RelationToken> current_ring_owner_{0};
  std::atomic<std::uint32_t> producer_active_writers_{0};
  std::atomic<std::uint32_t> producer_revision_{0};
  std::atomic<std::uint32_t> producer_all_{0};
  std::atomic<std::uint32_t> producer_path_a_{0};
  std::atomic<std::uint32_t> producer_path_b_{0};
  std::atomic<std::uint32_t> producer_unknown_{0};
  std::atomic<std::uint32_t> producer_same_thread_{0};
  std::atomic<std::uint32_t> producer_other_thread_{0};
  std::atomic<std::uint32_t> producer_same_owner_{0};
  std::atomic<std::uint32_t> producer_other_owner_{0};
  std::atomic<std::uint64_t> coordinator_entries_{0};
  std::atomic<std::uint64_t> nested_entries_{0};
  std::atomic<std::uint64_t> orphan_coordinator_returns_{0};
  std::atomic<std::uint64_t> orphan_df50_entries_{0};
  std::atomic<std::uint64_t> orphan_df50_returns_{0};
};

} // namespace thps8::main_handoff
