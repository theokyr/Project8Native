#pragma once

#include <atomic>
#include <cstdint>
#include <type_traits>

namespace thps8::level_launch_core {

inline constexpr std::uint32_t kUnnamedCallerLr = 0x8213C3ACu;
inline constexpr std::uint32_t kRetryCallerLr = 0x8217DBCCu;
inline constexpr std::uint32_t kLaunchGameCallerLr = 0x8217DC20u;
inline constexpr std::uint32_t kDoneJoinLevelCleanupCallerLr = 0x82185E10u;

enum class CallerClass : std::uint8_t {
  Unnamed,
  Retry,
  LaunchGame,
  DoneJoinLevelCleanup,
  Unknown,
};

struct Observation {
  CallerClass caller = CallerClass::Unknown;
};

static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);

using BoundaryOwnerToken = std::uintptr_t;
using OriginalCall = void (*)(void *context, void *guest_context,
                              std::uint8_t *base);
using ObservationSink = void (*)(void *context, Observation observation,
                                 BoundaryOwnerToken producer);

struct CaptureCounterSnapshot {
  std::uint64_t entries = 0;
  std::uint64_t original_calls = 0;
  std::uint64_t returns = 0;
  std::uint64_t faults = 0;
  std::uint64_t inflight = 0;
  std::uint64_t sink_faults = 0;

  [[nodiscard]] constexpr bool Balanced() const noexcept {
    return entries == returns + faults + inflight &&
           original_calls == returns + faults + inflight;
  }
};

class CaptureAccountingScope;
class CaptureCounters {
 public:
  CaptureCounters() = default;
  CaptureCounters(const CaptureCounters &) = delete;
  CaptureCounters &operator=(const CaptureCounters &) = delete;
  [[nodiscard]] CaptureCounterSnapshot SnapshotCounters() const noexcept;
  void RecordSinkFault() noexcept;

 private:
  friend class CaptureAccountingScope;
  std::atomic<std::uint64_t> entries_{0};
  std::atomic<std::uint64_t> original_calls_{0};
  std::atomic<std::uint64_t> returns_{0};
  std::atomic<std::uint64_t> faults_{0};
  std::atomic<std::uint64_t> inflight_{0};
  std::atomic<std::uint64_t> sink_faults_{0};
};

struct CaptureOps {
  void *original_context = nullptr;
  OriginalCall original = nullptr;
  void *observation_context = nullptr;
  ObservationSink observe = nullptr;
  CaptureCounters *counters = nullptr;
};

[[nodiscard]] constexpr CallerClass ClassifyCaller(
    std::uint32_t caller_lr) noexcept {
  switch (caller_lr) {
    case kUnnamedCallerLr:
      return CallerClass::Unnamed;
    case kRetryCallerLr:
      return CallerClass::Retry;
    case kLaunchGameCallerLr:
      return CallerClass::LaunchGame;
    case kDoneJoinLevelCleanupCallerLr:
      return CallerClass::DoneJoinLevelCleanup;
    default:
      return CallerClass::Unknown;
  }
}

// `original` is a required adapter precondition. The raw LR remains private:
// only its exact caller class can reach the observation sink. Retail is called
// exactly once and faults propagate without fabricating a normal-return record.
void CaptureAroundOriginal(const CaptureOps &ops, void *guest_context,
                           std::uint8_t *base, std::uint32_t caller_lr,
                           BoundaryOwnerToken producer);

}  // namespace thps8::level_launch_core
