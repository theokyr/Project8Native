#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::restart_level_v57 {
inline constexpr std::uint32_t kRestartLevelCallerLr = 0x821C99D8u;
inline constexpr std::uint32_t kConsumerCallerLr = 0x8217F76Cu;
using ProducerToken = std::uintptr_t;

enum class ConsumerShape : std::uint8_t { NotObserved, Observed };
struct Observation {
  ConsumerShape consumer = ConsumerShape::NotObserved;
  bool poisoned = false;
};
static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);
static_assert(sizeof(Observation) <= 2);

using OriginalCall = void (*)(void *, void *, std::uint8_t *);
using ObservationSink = bool (*)(void *, Observation, ProducerToken) noexcept;
struct CaptureCounters {
  std::uint64_t outer_calls = 0, outer_qualified = 0, outer_unqualified = 0;
  std::uint64_t scopes_requested = 0, scopes_admitted = 0,
                scopes_rejected_capacity = 0,
                scopes_closed_normal = 0, scopes_discarded_fault = 0;
  std::uint64_t correlation_barriers_entered = 0,
                correlation_barriers_exited = 0,
                correlation_overflow_entered = 0,
                correlation_overflow_exited = 0,
                correlation_overflow_depth = 0,
                correlation_overflow_peak = 0,
                consumer_calls_suppressed = 0;
  std::uint64_t consumer_calls = 0, consumer_observed = 0,
                consumer_unrelated_lr_ignored = 0,
                consumer_outside_scope_ignored = 0,
                consumer_foreign_ignored = 0, duplicate_faults = 0;
  std::uint64_t outer_original_attempts = 0, outer_original_returns = 0,
                outer_original_faults = 0, outer_original_inflight = 0;
  std::uint64_t consumer_original_attempts = 0,
                consumer_original_returns = 0, consumer_original_faults = 0,
                consumer_original_inflight = 0;
  std::uint64_t records_published = 0, records_rejected = 0;
};

class Scope;
// Capture is deliberately thread-confined. Integration owns one instance per
// guest execution thread (TLS); its private scope/barrier stack is not shared.
class Capture {
public:
  static constexpr std::size_t kMaxScopeDepth = 16;
  static constexpr std::size_t kMaxCorrelationDepth = 64;
  [[nodiscard]] Scope OpenQualifiedScope(void *, std::uint8_t *,
                                         ProducerToken) noexcept;
  void ObserveConsumer(void *, std::uint8_t *, std::uint32_t) noexcept;
  [[nodiscard]] bool Active() const noexcept { return depth_ != 0; }
  [[nodiscard]] std::size_t ActiveDepth() const noexcept { return depth_; }
  [[nodiscard]] CaptureCounters SnapshotCounters() const noexcept {
    return counters_;
  }

private:
  friend class Scope;
  friend void CallConsumerOriginal(Capture &, void *, OriginalCall, void *,
                                   std::uint8_t *, std::uint32_t);
  friend void CaptureOuterOriginal(Capture &, void *, OriginalCall, void *,
                                   std::uint8_t *, std::uint32_t,
                                   ProducerToken, void *, ObservationSink);
  struct Frame {
    void *guest_context = nullptr;
    std::uint8_t *base = nullptr;
    ProducerToken producer = 0;
    std::uint64_t identity = 0;
    std::uint32_t consumer_count = 0;
    bool poisoned = false;
  };
  enum class CorrelationKind : std::uint8_t { Qualified, Barrier };
  enum class BarrierKind : std::uint8_t { Stored, Overflow };
  struct CorrelationEntry {
    CorrelationKind kind = CorrelationKind::Barrier;
    std::uint64_t identity = 0;
  };
  [[nodiscard]] bool CloseNormal(std::uint64_t, void *,
                                 ObservationSink) noexcept;
  void CloseFault(std::uint64_t) noexcept;
  [[nodiscard]] BarrierKind PushBarrier() noexcept;
  void PopBarrier(BarrierKind) noexcept;
  std::array<Frame, kMaxScopeDepth> frames_{};
  std::size_t depth_ = 0;
  std::array<CorrelationEntry, kMaxCorrelationDepth> correlation_{};
  std::size_t correlation_depth_ = 0;
  std::size_t correlation_overflow_depth_ = 0;
  std::uint64_t next_identity_ = 1;
  CaptureCounters counters_{};
};

class Scope {
public:
  Scope() noexcept = default;
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;
  Scope(Scope &&) noexcept;
  Scope &operator=(Scope &&) noexcept = delete;
  ~Scope();
  [[nodiscard]] explicit operator bool() const noexcept {
    return capture_ != nullptr;
  }
  [[nodiscard]] bool CloseNormal(void *, ObservationSink) noexcept;
  void CloseFault() noexcept;
private:
  friend class Capture;
  Scope(Capture *capture, std::uint64_t identity) noexcept
      : capture_(capture), identity_(identity) {}
  Capture *capture_ = nullptr;
  std::uint64_t identity_ = 0;
};

void CallConsumerOriginal(Capture &, void *, OriginalCall, void *,
                          std::uint8_t *, std::uint32_t);
void CaptureOuterOriginal(Capture &, void *, OriginalCall, void *,
                          std::uint8_t *, std::uint32_t, ProducerToken, void *,
                          ObservationSink);

enum class AdmissionStatus : std::uint8_t { Accepted, Full, Closed };
struct Admission { AdmissionStatus status = AdmissionStatus::Full; std::uint64_t sequence = 0; };
struct Evidence { Observation observation{}; std::uint64_t sequence = 0; bool producer_match = false; bool usable = false; };
struct IngressCounters {
  std::uint64_t submitted = 0, accepted = 0, full = 0, rejected_closed = 0,
                drained = 0, pending = 0, wrong_owner_drains = 0,
                producer_mismatches = 0, poisoned = 0, unusable = 0;
  bool closed = false, admission_integrity = true, retention_integrity = true;
};
class Ingress {
public:
  static constexpr std::size_t kCapacity = 64;
  explicit Ingress(ProducerToken owner) noexcept : owner_(owner) {}
  [[nodiscard]] Admission Submit(Observation, ProducerToken) noexcept;
  [[nodiscard]] std::size_t Drain(ProducerToken, std::span<Evidence>) noexcept;
  void Close() noexcept;
  [[nodiscard]] bool Closed() const noexcept;
  [[nodiscard]] IngressCounters SnapshotCounters() const noexcept;
private:
  struct Entry { Observation observation{}; ProducerToken producer = 0; std::uint64_t sequence = 0; };
  mutable std::mutex mutex_;
  std::array<Entry, kCapacity> queue_{};
  std::size_t head_ = 0, size_ = 0;
  std::uint64_t next_sequence_ = 1;
  ProducerToken owner_ = 0;
  bool closed_ = false;
  IngressCounters counters_{};
};

enum class PrebindStatus : std::uint8_t { Buffered, Full, Closed };
struct PrebindCounters {
  std::uint64_t observed = 0, retained = 0, full = 0, rejected_closed = 0,
                replayed = 0, replay_failures = 0, shutdown_discards = 0,
                pending = 0;
  bool bound = false, closed = false, admission_integrity = true,
       retention_integrity = true;
};
class PrebindFifo {
public:
  static constexpr std::size_t kCapacity = 16;
  [[nodiscard]] PrebindStatus Buffer(Observation, ProducerToken) noexcept;
  void BindAndReplay(Ingress &) noexcept;
  void Close() noexcept;
  [[nodiscard]] bool Bound() const noexcept;
  [[nodiscard]] bool Closed() const noexcept;
  [[nodiscard]] PrebindCounters SnapshotCounters() const noexcept;
private:
  struct Entry { Observation observation{}; ProducerToken producer = 0; };
  mutable std::mutex mutex_;
  std::array<Entry, kCapacity> queue_{};
  std::size_t size_ = 0;
  bool closed_ = false;
  PrebindCounters counters_{};
};
} // namespace thps8::restart_level_v57
