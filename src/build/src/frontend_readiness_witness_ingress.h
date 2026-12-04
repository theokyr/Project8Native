#pragma once

#include "frontend_readiness_witness_capture.h"

#include <cstdint>
#include <mutex>
#include <optional>

namespace thps8::frontend_readiness {

using BoundaryOwnerToken = std::uintptr_t;

enum class AdmissionStatus : std::uint8_t { Accepted, Full, Closed };
enum class ProducerClass : std::uint8_t { SameOwner, OtherOwner, ZeroOwner };
enum class DrainStatus : std::uint8_t {
  Drained,
  Empty,
  WrongBoundaryOwner,
};

struct AdmissionResult {
  AdmissionStatus status = AdmissionStatus::Full;
  std::uint64_t sequence = 0;
};

struct DrainedWitness {
  WitnessEvidence evidence{};
  std::uint64_t sequence = 0;
  ProducerClass producer_class = ProducerClass::ZeroOwner;
};

struct DrainResult {
  DrainStatus status = DrainStatus::Empty;
  std::optional<DrainedWitness> witness;
};

struct IngressCounters {
  std::uint64_t submissions = 0;
  std::uint64_t accepted = 0;
  std::uint64_t full_losses = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t drain_calls = 0;
  std::uint64_t wrong_owner_drains = 0;
  std::uint64_t empty_drains = 0;
  std::uint64_t drained = 0;
  std::uint64_t producer_same = 0;
  std::uint64_t producer_other = 0;
  std::uint64_t producer_zero = 0;
  std::uint64_t shutdown_censored = 0;
  std::uint64_t pending = 0;
  // Admission transport losses exclude deliberate shutdown censorship.
  std::uint64_t transport_losses = 0;
  // All evidence not delivered to a boundary consumer. This is exactly
  // transport_losses + shutdown_censored.
  std::uint64_t losses = 0;
  bool submission_partition_valid = false;
  bool retention_balance_valid = false;
  bool producer_partition_valid = false;
};

// Capacity-one handoff. Once accepted, the first candidate is immutable until
// a valid bound-owner drain consumes it. Producer mismatch is evidence, not a
// reason to retain the item indefinitely.
class WitnessIngress {
public:
  explicit WitnessIngress(BoundaryOwnerToken boundary_owner) noexcept
      : boundary_owner_(boundary_owner) {}
  WitnessIngress(const WitnessIngress &) = delete;
  WitnessIngress &operator=(const WitnessIngress &) = delete;

  [[nodiscard]] AdmissionResult Submit(WitnessEvidence evidence,
                                       ProducerToken producer) noexcept;
  [[nodiscard]] DrainResult Drain(BoundaryOwnerToken owner) noexcept;
  void Close() noexcept;
  // Atomically seals admission and retires an accepted pending witness without
  // publishing its private producer token. Returns true only for the call that
  // actually censored a pending witness; subsequent calls are idempotent.
  [[nodiscard]] bool CloseAndCancelForShutdown() noexcept;
  [[nodiscard]] bool Closed() const noexcept;
  [[nodiscard]] bool Pending() const noexcept;
  [[nodiscard]] IngressCounters Counters() const noexcept;

private:
  struct PendingWitness {
    WitnessEvidence evidence{};
    ProducerToken producer = 0;
    std::uint64_t sequence = 0;
  };

  mutable std::mutex mutex_;
  BoundaryOwnerToken boundary_owner_ = 0;
  bool closed_ = false;
  std::optional<PendingWitness> pending_;
  std::uint64_t next_sequence_ = 1;
  IngressCounters counters_{};
};

} // namespace thps8::frontend_readiness
