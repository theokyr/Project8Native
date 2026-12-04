#pragma once

#include "viewport_registry_membership_ingress_v59.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>

namespace thps8::viewport_registry_membership_v59 {

enum class PrebindStatus : std::uint8_t { Buffered, Full, Closed, Invalid };
struct PrebindBatchResult {
  PrebindStatus status = PrebindStatus::Invalid;
  std::size_t count = 0;
};
struct PrebindCounters {
  std::uint64_t observed_batches = 0;
  std::uint64_t observed = 0;
  std::uint64_t retained = 0;
  std::uint64_t replayed = 0;
  std::uint64_t replay_failures = 0;
  std::uint64_t replay_in_flight = 0;
  std::uint64_t overflow = 0;
  std::uint64_t invalid = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t shutdown_discards = 0;
  std::uint64_t pending = 0;
  bool bound = false;
  bool closed = false;
  bool equations = true;
  bool clean = true;
};
using ReplayAdmitter = BatchAdmission (*)(
    void *context, std::span<const InsertionInput> batch) noexcept;

class Prebind {
 public:
  static constexpr std::size_t kCapacity = 32;
  Prebind() noexcept = default;
  Prebind(const Prebind &) = delete;
  Prebind &operator=(const Prebind &) = delete;

  [[nodiscard]] PrebindBatchResult Buffer(
      std::span<const InsertionInput> batch) noexcept;
  void BindAndReplay(void *context, ReplayAdmitter admitter) noexcept;
  void Close() noexcept;
  [[nodiscard]] PrebindCounters SnapshotCounters() const noexcept;
  [[nodiscard]] bool Closed() const noexcept;

 private:
  void Refresh() noexcept;
  mutable std::mutex mutex_;
  std::array<InsertionInput, kCapacity> queue_{};
  std::size_t size_ = 0;
  bool bound_ = false;
  bool closed_ = false;
  PrebindCounters counters_{};
};

}  // namespace thps8::viewport_registry_membership_v59
