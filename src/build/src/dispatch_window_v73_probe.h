#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::dispatch_window_v73 {

inline constexpr std::uint32_t kTargetCallerLr = 0x8217E604u;
inline constexpr std::uint32_t kTargetKey = 0xAE754239u;
inline constexpr std::uint32_t kLaterCallerLr = 0x8217E644u;
inline constexpr std::uint32_t kLaterKey = 0x63BBA6ADu;
using ProducerToken = std::uintptr_t;

enum class DispatchState : std::uint8_t { NotObserved, Returned, Faulted };
enum class RelativeOrder : std::uint8_t {
  NotComparable,
  TargetBeforeLater,
  LaterBeforeTarget,
};
enum class WindowState : std::uint8_t { Normal, Faulted };
enum class PoisonReason : std::uint8_t {
  None,
  WrongTargetKey,
  WrongLaterKey,
  DuplicateTarget,
  DuplicateLater,
  LaterBeforeTarget,
  Multiple,
};

struct Observation {
  DispatchState target = DispatchState::NotObserved;
  DispatchState later = DispatchState::NotObserved;
  RelativeOrder relative_order = RelativeOrder::NotComparable;
  WindowState window = WindowState::Normal;
  PoisonReason poison = PoisonReason::None;
};
static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);
static_assert(sizeof(Observation) <= 5);

using OriginalCall = void (*)(void *, void *, std::uint8_t *);
using ObservationSink = bool (*)(void *, Observation, ProducerToken) noexcept;

struct CaptureCounters {
  std::uint64_t scopes_requested = 0, scopes_admitted = 0,
                scopes_rejected_capacity = 0, scopes_closed_normal = 0,
                scopes_closed_fault = 0, active_scopes = 0;
  std::uint64_t barriers_entered = 0, barriers_exited = 0,
                suppressed_calls = 0;
  std::uint64_t dispatch_calls = 0, outside_scope_ignored = 0,
                foreign_ignored = 0, unrelated_ignored = 0;
  std::uint64_t target_key_matches = 0, target_returned = 0,
                target_faulted = 0, later_key_matches = 0,
                later_returned = 0, later_faulted = 0;
  std::uint64_t wrong_key_faults = 0, duplicate_faults = 0,
                order_faults = 0;
  std::uint64_t outer_original_attempts = 0, outer_original_returns = 0,
                outer_original_faults = 0, outer_original_inflight = 0;
  std::uint64_t dispatch_original_attempts = 0,
                dispatch_original_returns = 0,
                dispatch_original_faults = 0,
                dispatch_original_inflight = 0;
  std::uint64_t records_published = 0, records_rejected = 0,
                arithmetic_faults = 0;
};

class Scope;
class Capture {
public:
  static constexpr std::size_t kMaxScopeDepth = 16;
  [[nodiscard]] Scope OpenScope(void *, std::uint8_t *, ProducerToken) noexcept;
  [[nodiscard]] std::size_t ActiveDepth() const noexcept { return depth_; }
  [[nodiscard]] CaptureCounters SnapshotCounters() const noexcept { return counters_; }
  void PrimeForTesting(CaptureCounters counters,
                       std::size_t barrier_depth = 0) noexcept {
    counters_ = counters;
    barrier_depth_ = barrier_depth;
  }
  [[nodiscard]] std::size_t BarrierDepthForTesting() const noexcept {
    return barrier_depth_;
  }

private:
  friend class Scope;
  friend void CallDispatchOriginal(Capture &, void *, OriginalCall, void *,
                                   std::uint8_t *, std::uint32_t,
                                   std::uint32_t);
  friend void CaptureOuterOriginal(Capture &, void *, OriginalCall, void *,
                                   std::uint8_t *, ProducerToken, void *,
                                   ObservationSink);
  struct Frame {
    void *context = nullptr;
    std::uint8_t *base = nullptr;
    ProducerToken producer = 0;
    std::uint64_t identity = 0;
    DispatchState target = DispatchState::NotObserved;
    DispatchState later = DispatchState::NotObserved;
    PoisonReason poison = PoisonReason::None;
    bool target_before_later = false;
    bool later_before_target = false;
  };
  [[nodiscard]] bool Close(std::uint64_t, WindowState, void *,
                           ObservationSink) noexcept;
  void Poison(Frame &, PoisonReason) noexcept;
  std::array<Frame, kMaxScopeDepth> frames_{};
  std::size_t depth_ = 0;
  std::size_t barrier_depth_ = 0;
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
  [[nodiscard]] explicit operator bool() const noexcept { return capture_ != nullptr; }
  [[nodiscard]] bool CloseNormal(void *, ObservationSink) noexcept;
  [[nodiscard]] bool CloseFault(void *, ObservationSink) noexcept;
private:
  friend class Capture;
  Scope(Capture *capture, std::uint64_t identity) noexcept
      : capture_(capture), identity_(identity) {}
  Capture *capture_ = nullptr;
  std::uint64_t identity_ = 0;
};

void CallDispatchOriginal(Capture &, void *, OriginalCall, void *,
                          std::uint8_t *, std::uint32_t, std::uint32_t);
void CaptureOuterOriginal(Capture &, void *, OriginalCall, void *,
                          std::uint8_t *, ProducerToken, void *,
                          ObservationSink);

enum class AdmissionStatus : std::uint8_t { Accepted, Full, Closed };
struct Admission { AdmissionStatus status = AdmissionStatus::Full; std::uint64_t sequence = 0; };
struct Evidence { Observation observation{}; std::uint64_t sequence = 0; bool producer_match = false; bool usable = false; };
struct IngressCounters {
  std::uint64_t submitted = 0, accepted = 0, full = 0, rejected_closed = 0,
                drained = 0, pending = 0, wrong_owner_drains = 0,
                producer_mismatches = 0, poisoned = 0, unusable = 0,
                arithmetic_faults = 0;
  bool closed = false, admission_integrity = true, retention_integrity = true;
};
class Ingress {
public:
  static constexpr std::size_t kCapacity = 64;
  explicit Ingress(ProducerToken owner) noexcept : owner_(owner) {}
  [[nodiscard]] Admission Submit(Observation, ProducerToken) noexcept;
  [[nodiscard]] std::size_t Drain(ProducerToken, std::span<Evidence>) noexcept;
  void Close() noexcept;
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
                pending = 0, arithmetic_faults = 0;
  bool bound = false, closed = false, admission_integrity = true,
       retention_integrity = true;
};
class PrebindFifo {
public:
  static constexpr std::size_t kCapacity = 16;
  [[nodiscard]] PrebindStatus Buffer(Observation, ProducerToken) noexcept;
  void BindAndReplay(Ingress &) noexcept;
  void Close() noexcept;
  [[nodiscard]] PrebindCounters SnapshotCounters() const noexcept;
private:
  struct Entry { Observation observation{}; ProducerToken producer = 0; };
  mutable std::mutex mutex_;
  std::array<Entry, kCapacity> queue_{};
  std::size_t size_ = 0;
  bool closed_ = false;
  PrebindCounters counters_{};
};

} // namespace thps8::dispatch_window_v73
