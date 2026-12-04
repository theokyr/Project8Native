#pragma once

#include "level_launch_v55_branch_capture.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>

namespace thps8::level_launch_v55_branch {

enum class AdmissionStatus : std::uint8_t { Accepted, Full, Closed };
struct Admission {
  AdmissionStatus status = AdmissionStatus::Full;
  std::uint64_t sequence = 0;
};

struct Evidence {
  Observation observation{};
  std::uint64_t sequence = 0;
  bool producer_match = false;
  bool usable = false;
};

struct IngressCounters {
  std::uint64_t submitted = 0;
  std::uint64_t accepted = 0;
  std::uint64_t full = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t drained = 0;
  std::uint64_t pending = 0;
  std::uint64_t wrong_owner_drains = 0;
  std::uint64_t producer_mismatches = 0;
  std::uint64_t poisoned = 0;
  bool integrity = true;
};

class Ingress {
public:
  static constexpr std::size_t kCapacity = 64;
  explicit Ingress(ProducerToken owner) noexcept : owner_(owner) {}

  [[nodiscard]] Admission Submit(Observation observation,
                                 ProducerToken producer) noexcept;
  [[nodiscard]] std::size_t Drain(ProducerToken owner,
                                  std::span<Evidence> output) noexcept;
  void Close() noexcept;
  [[nodiscard]] IngressCounters SnapshotCounters() const noexcept;

private:
  struct Entry {
    Observation observation{};
    ProducerToken producer = 0;
    std::uint64_t sequence = 0;
  };
  mutable std::mutex mutex_;
  std::array<Entry, kCapacity> queue_{};
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  std::uint64_t next_sequence_ = 1;
  ProducerToken owner_ = 0;
  bool closed_ = false;
  IngressCounters counters_{};
};

enum class PrebindStatus : std::uint8_t { Buffered, Full, Closed };
struct PrebindCounters {
  std::uint64_t observed = 0;
  std::uint64_t retained = 0;
  std::uint64_t full = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t replayed = 0;
  std::uint64_t replay_failures = 0;
  std::uint64_t pending = 0;
  bool integrity = true;
};

class PrebindFifo {
public:
  static constexpr std::size_t kCapacity = 16;
  [[nodiscard]] PrebindStatus Buffer(Observation observation,
                                     ProducerToken producer) noexcept;
  void BindAndReplay(Ingress &ingress) noexcept;
  void Close() noexcept;
  [[nodiscard]] PrebindCounters SnapshotCounters() const noexcept;

private:
  struct Entry {
    Observation observation{};
    ProducerToken producer = 0;
  };
  std::array<Entry, kCapacity> queue_{};
  std::size_t size_ = 0;
  bool closed_ = false;
  PrebindCounters counters_{};
};

} // namespace thps8::level_launch_v55_branch
