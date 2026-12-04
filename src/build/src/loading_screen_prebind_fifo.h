#pragma once

#include "loading_screen_transition_ingress.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace thps8::loading_screen {

enum class PrebindStatus : std::uint8_t { Buffered, Full, Closed };

struct PrebindCounters {
  std::uint64_t observed = 0;
  std::uint64_t retained = 0;
  std::uint64_t replayed = 0;
  std::uint64_t lost = 0;
  std::uint64_t pending = 0;
  std::uint64_t overflow = 0;
  std::uint64_t replay_failures = 0;
  std::uint64_t shutdown_discards = 0;
  bool integrity = true;
};

// Returns true only when the destination ingress retained the observation.
// The private producer token is passed through but is never exposed by this
// buffer's counters or other public evidence.
using PrebindReplayAdmitter = bool (*)(void *context, Observation observation,
                                      BoundaryOwnerToken producer) noexcept;

// Bounded, allocation-free holding FIFO for loading observations which arrive
// before a boundary owner exists. The hooks owner serializes all calls with its
// loading-ingress mutex. Binding consumes the retained prefix exactly once;
// failed admissions are explicit losses and are never retried or reordered.
class PrebindFifo {
public:
  static constexpr std::size_t kCapacity = 16;

  PrebindFifo() noexcept = default;
  PrebindFifo(const PrebindFifo &) = delete;
  PrebindFifo &operator=(const PrebindFifo &) = delete;

  [[nodiscard]] PrebindStatus Buffer(Observation observation,
                                     BoundaryOwnerToken producer) noexcept;
  void BindAndReplay(void *context, PrebindReplayAdmitter admitter) noexcept;
  void Close() noexcept;

  [[nodiscard]] PrebindCounters SnapshotCounters() const noexcept;
  [[nodiscard]] std::size_t Pending() const noexcept;
  [[nodiscard]] bool Closed() const noexcept;

private:
  struct Entry {
    Observation observation{};
    BoundaryOwnerToken producer = 0;
  };

  void RecordLoss(std::uint64_t &cause) noexcept;
  void RefreshIntegrity() noexcept;

  std::array<Entry, kCapacity> queue_{};
  std::size_t size_ = 0;
  bool closed_ = false;
  PrebindCounters counters_{};
};

} // namespace thps8::loading_screen
