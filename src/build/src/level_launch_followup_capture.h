#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace thps8::level_launch_followup {

inline constexpr std::uint32_t kManagerGlobalAddress = 0x82731994u;

enum class Operation : std::uint8_t { LaunchGame };
enum class ManagerClass : std::uint8_t {
  Usable,
  Null,
  Misaligned,
  AddressOverflow,
};
enum class ReadState : std::uint8_t { Unavailable, Stable, Torn };
enum class ManagerRelation : std::uint8_t { Unavailable, Same, Changed };

// Pointer-free raw structural state from two complete passes over the manager
// global and its three recovered fields. Token values are opaque retail u32s;
// the byte is only the raw value at +0x3D.
struct Snapshot {
  ReadState coherent_state = ReadState::Unavailable;
  ReadState manager_global_state = ReadState::Unavailable;
  ReadState request_token_state = ReadState::Unavailable;
  ReadState stored_request_state = ReadState::Unavailable;
  ReadState launch_flag_state = ReadState::Unavailable;
  ManagerClass manager_class = ManagerClass::Null;
  std::uint32_t request_token = 0;
  std::uint32_t stored_request = 0;
  std::uint8_t launch_flag_byte = 0;

  [[nodiscard]] constexpr bool TokensCorrelate() const noexcept {
    return coherent_state == ReadState::Stable &&
           request_token_state == ReadState::Stable &&
           stored_request_state == ReadState::Stable &&
           request_token == stored_request;
  }
};

struct Observation {
  Operation operation = Operation::LaunchGame;
  Snapshot pre{};
  Snapshot post{};
  // Pointer-free classification computed from the two stable manager-global
  // values. The guest addresses themselves never leave the capture component.
  ManagerRelation manager_relation = ManagerRelation::Unavailable;
};

static_assert(std::is_trivially_copyable_v<Snapshot>);
static_assert(std::is_standard_layout_v<Snapshot>);
static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);

using BoundaryOwnerToken = std::uintptr_t;
using OriginalCall = void (*)(void *context, void *guest_context,
                              std::uint8_t *base);
using CheckedRead = bool (*)(void *context, std::uint32_t address,
                             void *destination, std::size_t size);
using ObservationSink = void (*)(void *context, Observation observation,
                                 BoundaryOwnerToken producer);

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

class CaptureAccountingScope;
class CaptureCounters {
public:
  CaptureCounters() = default;
  CaptureCounters(const CaptureCounters &) = delete;
  CaptureCounters &operator=(const CaptureCounters &) = delete;
  [[nodiscard]] CaptureCounterSnapshot SnapshotCounters() const noexcept;
  void RecordDiagnosticReadFault() noexcept;
  void RecordSinkFault() noexcept;

private:
  friend class CaptureAccountingScope;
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

// `original` is a required adapter precondition. Diagnostics take a coherent
// pre snapshot, call retail exactly once, and take a post snapshot only after a
// normal return. Retail faults propagate; diagnostic callback faults do not.
void CaptureAroundOriginal(const CaptureOps &ops, void *guest_context,
                           std::uint8_t *base, BoundaryOwnerToken producer);

} // namespace thps8::level_launch_followup
