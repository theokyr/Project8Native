#pragma once

#include "level_launch_ingress.h"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace thps8::level_launch {

inline constexpr std::uint32_t kManagerGlobalAddress = 0x82731994u;

using OriginalCall = void (*)(void *context, void *guest_context,
                              std::uint8_t *base, std::uint32_t manager,
                              std::uint32_t requested_level_id);
using CheckedRead = bool (*)(void *context, std::uint32_t address,
                             void *destination, std::size_t size);
using ObservationSink = void (*)(void *context, Observation observation,
                                 BoundaryOwnerToken producer);

struct CaptureOps;
class CaptureAccountingScope;

struct CaptureCounterSnapshot {
  std::uint64_t entries = 0;
  std::uint64_t original_calls = 0;
  std::uint64_t returns = 0;
  std::uint64_t faults = 0;
  std::uint64_t inflight = 0;
  std::uint64_t diagnostic_read_faults = 0;
  std::uint64_t sink_faults = 0;

  [[nodiscard]] constexpr bool Balanced() const noexcept {
    return entries == returns + faults + inflight &&
           original_calls == returns + faults + inflight;
  }
};

class CaptureCounters {
public:
  CaptureCounters() = default;
  CaptureCounters(const CaptureCounters &) = delete;
  CaptureCounters &operator=(const CaptureCounters &) = delete;
  [[nodiscard]] CaptureCounterSnapshot Snapshot() const noexcept;
  void RecordDiagnosticReadFault() noexcept;
  void RecordSinkFault() noexcept;

private:
  friend class CaptureAccountingScope;
  friend void CaptureAroundOriginal(const CaptureOps &, void *, std::uint8_t *,
                                    std::uint32_t, std::uint32_t, CallerClass,
                                    BoundaryOwnerToken);
  std::atomic<std::uint64_t> entries_{0};
  std::atomic<std::uint64_t> original_calls_{0};
  std::atomic<std::uint64_t> returns_{0};
  std::atomic<std::uint64_t> faults_{0};
  std::atomic<std::uint64_t> inflight_{0};
  std::atomic<std::uint64_t> diagnostic_read_faults_{0};
  std::atomic<std::uint64_t> sink_faults_{0};
};

struct CaptureOps {
  void *original_context = nullptr;
  OriginalCall original = nullptr;
  void *read_context = nullptr;
  CheckedRead read = nullptr;
  void *observation_context = nullptr;
  ObservationSink observe = nullptr;
  CaptureCounters *counters = nullptr;
};

// `original` is a required production-adapter precondition. When a sink exists,
// checked pre-state reads happen before retail; retail is then called exactly
// once, followed by checked post-state reads after its normal return.
void CaptureAroundOriginal(const CaptureOps &ops, void *guest_context,
                           std::uint8_t *base, std::uint32_t manager,
                           std::uint32_t requested_level_id, CallerClass caller,
                           BoundaryOwnerToken producer);

} // namespace thps8::level_launch
