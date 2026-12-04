#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace thps8::level_launch_v55_branch {

inline constexpr std::uint32_t kEarlyPredicateLr = 0x8217CFD0u;
inline constexpr std::uint32_t kPostStorePredicateLr = 0x8217D0E8u;
enum class BranchClass : std::uint8_t {
  EarlyPredicate,
  PostStorePredicate,
  Unknown
};
enum class ReturnShape : std::uint8_t {
  ExactZero64,
  ExactOne64,
  Low32ZeroUpperNonzero,
  Low32OneUpperNonzero,
  OtherNoncanonical
};
enum class Path : std::uint8_t { EarlyOnly, EarlyThenPost };
enum class Reach : std::uint8_t { NotReached, Returned };
using ProducerToken = std::uintptr_t;

struct PredicateReturn {
  Reach reach = Reach::NotReached;
  ReturnShape shape = ReturnShape::OtherNoncanonical;
};
struct Observation {
  Path path = Path::EarlyOnly;
  PredicateReturn early{};
  PredicateReturn post{};
  bool poisoned = false;
};
static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);

[[nodiscard]] constexpr BranchClass ClassifyBranch(std::uint32_t lr) noexcept {
  return lr == kEarlyPredicateLr       ? BranchClass::EarlyPredicate
         : lr == kPostStorePredicateLr ? BranchClass::PostStorePredicate
                                       : BranchClass::Unknown;
}
[[nodiscard]] constexpr ReturnShape
ClassifyReturnShape(std::uint64_t r3) noexcept {
  if (r3 == 0)
    return ReturnShape::ExactZero64;
  if (r3 == 1)
    return ReturnShape::ExactOne64;
  if (static_cast<std::uint32_t>(r3) == 0)
    return ReturnShape::Low32ZeroUpperNonzero;
  if (static_cast<std::uint32_t>(r3) == 1)
    return ReturnShape::Low32OneUpperNonzero;
  return ReturnShape::OtherNoncanonical;
}

using ObservationSink = bool (*)(void *, Observation, ProducerToken) noexcept;
using OriginalCall = std::uint64_t (*)(void *, void *, std::uint8_t *);
struct CaptureCounters {
  std::uint64_t scopes_admitted = 0, scopes_rejected_capacity = 0;
  std::uint64_t scopes_closed_normal = 0, scopes_discarded_fault = 0;
  std::uint64_t calls_ignored_outside_scope = 0, foreign_calls_ignored = 0;
  std::uint64_t calls_observed = 0, duplicate_faults = 0, order_faults = 0,
                unrelated_lr_calls_ignored = 0;
  std::uint64_t records_published = 0, records_rejected = 0;
};

class Scope;
class Capture {
public:
  static constexpr std::size_t kMaxScopeDepth = 16;
  [[nodiscard]] Scope OpenScope(void *guest_context, std::uint8_t *base,
                                ProducerToken producer) noexcept;
  void ObserveReturn(void *guest_context, std::uint8_t *base,
                     std::uint32_t caller_lr, std::uint64_t r3) noexcept;
  [[nodiscard]] bool Active() const noexcept { return depth_ != 0; }
  [[nodiscard]] std::size_t ActiveDepth() const noexcept { return depth_; }
  [[nodiscard]] CaptureCounters SnapshotCounters() const noexcept {
    return counters_;
  }

private:
  friend class Scope;
  struct Frame {
    void *guest_context = nullptr;
    std::uint8_t *base = nullptr;
    ProducerToken producer = 0;
    std::uint64_t identity = 0;
    PredicateReturn early{}, post{};
    bool poisoned = false;
  };
  [[nodiscard]] bool CloseNormal(std::uint64_t, void *,
                                 ObservationSink) noexcept;
  void CloseFault(std::uint64_t) noexcept;
  std::array<Frame, kMaxScopeDepth> frames_{};
  std::size_t depth_ = 0;
  std::uint64_t next_identity_ = 1;
  CaptureCounters counters_{};
};

class Scope {
public:
  Scope() noexcept = default;
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;
  Scope(Scope &&) noexcept;
  Scope &operator=(Scope &&) noexcept;
  ~Scope();
  [[nodiscard]] explicit operator bool() const noexcept {
    return capture_ != nullptr;
  }
  [[nodiscard]] bool CloseNormal(void *context, ObservationSink sink) noexcept;
  void CloseFault() noexcept;

private:
  friend class Capture;
  Scope(Capture *capture, std::uint64_t identity) noexcept
      : capture_(capture), identity_(identity) {}
  Capture *capture_ = nullptr;
  std::uint64_t identity_ = 0;
};

[[nodiscard]] std::uint64_t CaptureAroundOriginal(Capture &, void *,
                                                  OriginalCall, void *,
                                                  std::uint8_t *,
                                                  std::uint32_t);
} // namespace thps8::level_launch_v55_branch
