#pragma once

#include "level_launch_followup_ingress.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace thps8::level_launch_followup {

enum class PrebindStatus : std::uint8_t { Buffered, Full, Closed };

struct PrebindCounters {
  std::uint64_t observed = 0;
  std::uint64_t retained = 0;
  std::uint64_t overflow = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t replayed = 0;
  std::uint64_t replay_failures = 0;
  std::uint64_t shutdown_discards = 0;
  std::uint64_t pending = 0;
  bool integrity = true;
};

using PrebindReplayAdmitter = bool (*)(void *context, Observation observation,
                                      BoundaryOwnerToken producer) noexcept;

// Fixed-capacity allocation-free holding FIFO for structural LaunchGame
// observations captured before a boundary owner exists.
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

  void RefreshIntegrity() noexcept;

  std::array<Entry, kCapacity> queue_{};
  std::size_t size_ = 0;
  bool closed_ = false;
  PrebindCounters counters_{};
};

}  // namespace thps8::level_launch_followup
