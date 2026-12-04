#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::level_launch {

enum class CallerClass : std::uint8_t { LaunchLevel, Unknown };

enum class ManagerClass : std::uint8_t {
  Usable,
  Null,
  Misaligned,
  AddressOverflow,
};

enum class ReadState : std::uint8_t { Unavailable, Stable, Torn };

[[nodiscard]] constexpr CallerClass
ClassifyCaller(std::uint32_t link_register) noexcept {
  return link_register == 0x8217DB7Cu ? CallerClass::LaunchLevel
                                      : CallerClass::Unknown;
}

// Pointer-free structural evidence for one normally returned retail launch
// call. `level_id` is the opaque checksum supplied by retail LaunchLevel; this
// record does not assert residency, a title phase, or zone lifetime.
struct Observation {
  CallerClass caller = CallerClass::Unknown;
  std::uint32_t level_id = 0;
  ManagerClass manager_class = ManagerClass::Null;
  ReadState manager_global_state = ReadState::Unavailable;
  bool manager_matches_global = false;
  ReadState pre_level_id_state = ReadState::Unavailable;
  bool pre_level_id_matches = false;
  ReadState post_level_id_state = ReadState::Unavailable;
  bool post_level_id_matches = false;
  ReadState post_launch_flag_state = ReadState::Unavailable;
  bool post_launch_flag_matches = false;
};

static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);

using BoundaryOwnerToken = std::uintptr_t;

struct Evidence {
  Observation observation{};
  std::uint64_t sequence = 0;
  bool usable = false;
  bool producer_owner_match = false;
  bool caller_match = false;
  bool structural_match = false;
};

enum class AdmissionStatus : std::uint8_t { Accepted, QueueFull, Closed };

struct Admission {
  AdmissionStatus status = AdmissionStatus::QueueFull;
  std::uint64_t sequence = 0;
};

enum class DrainStatus : std::uint8_t { Drained, WrongBoundaryOwner };

struct DrainResult {
  DrainStatus status = DrainStatus::WrongBoundaryOwner;
  std::size_t count = 0;
};

struct Counters {
  std::uint64_t accepted = 0;
  std::uint64_t dropped = 0;
  std::uint64_t rejected_closed = 0;
  std::uint64_t wrong_owner_drains = 0;
  std::uint64_t producer_owner_mismatches = 0;
  std::uint64_t unknown_callers = 0;
  std::uint64_t null_managers = 0;
  std::uint64_t misaligned_managers = 0;
  std::uint64_t overflowing_managers = 0;
  std::uint64_t unavailable_manager_globals = 0;
  std::uint64_t torn_manager_globals = 0;
  std::uint64_t manager_mismatches = 0;
  std::uint64_t unavailable_pre_level_ids = 0;
  std::uint64_t torn_pre_level_ids = 0;
  std::uint64_t pre_level_id_mismatches = 0;
  std::uint64_t unavailable_post_level_ids = 0;
  std::uint64_t torn_post_level_ids = 0;
  std::uint64_t post_level_id_mismatches = 0;
  std::uint64_t unavailable_post_launch_flags = 0;
  std::uint64_t torn_post_launch_flags = 0;
  std::uint64_t post_launch_flag_mismatches = 0;
  std::uint64_t drained = 0;
};

// Allocation-free MPSC admission with one externally proven guest boundary
// owner. Producer identity remains private and is reduced to equality at drain.
class Ingress {
public:
  static constexpr std::size_t kCapacity = 64;

  explicit Ingress(BoundaryOwnerToken boundary_owner) noexcept
      : boundary_owner_(boundary_owner) {}
  Ingress(const Ingress &) = delete;
  Ingress &operator=(const Ingress &) = delete;

  [[nodiscard]] Admission Submit(Observation observation,
                                 BoundaryOwnerToken producer) noexcept;
  void Close() noexcept;
  [[nodiscard]] DrainResult Drain(BoundaryOwnerToken owner,
                                  std::span<Evidence> destination) noexcept;
  [[nodiscard]] Counters SnapshotCounters() const noexcept;
  [[nodiscard]] std::size_t Pending() const noexcept;
  [[nodiscard]] bool Closed() const noexcept;

private:
  struct QueuedEvidence {
    Evidence evidence{};
    BoundaryOwnerToken producer = 0;
  };

  static bool StructuralMatch(const Observation &observation) noexcept;

  mutable std::mutex mutex_;
  std::array<QueuedEvidence, kCapacity> queue_{};
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  std::uint64_t next_sequence_ = 1;
  BoundaryOwnerToken boundary_owner_ = 0;
  bool closed_ = false;
  Counters counters_{};
};

} // namespace thps8::level_launch
