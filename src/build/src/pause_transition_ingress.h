#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::pause {

// Closed classification of every direct retail caller currently present in
// the generated default executable. Values are semantic labels, never guest
// addresses; unknown return addresses remain explicit and fail closed.
enum class PauseCallerClass : std::uint8_t {
  PauseGame,
  UnPauseGame,
  DirectPause82198460,
  DirectUnpause821984B8,
  DirectCaller8217D3E8,
  Unknown,
};

[[nodiscard]] constexpr PauseCallerClass ClassifyPauseCaller(
    std::uint32_t link_register) noexcept {
  switch (link_register) {
    case 0x821C8E0C:
      return PauseCallerClass::PauseGame;
    case 0x821C8E50:
      return PauseCallerClass::UnPauseGame;
    case 0x82198460:
      return PauseCallerClass::DirectPause82198460;
    case 0x821984B8:
      return PauseCallerClass::DirectUnpause821984B8;
    case 0x8217D3E8:
      return PauseCallerClass::DirectCaller8217D3E8;
    default:
      return PauseCallerClass::Unknown;
  }
}

// Captured immediately after the original pause setter returns. This is safe
// to serialize: it deliberately contains neither the owner pointer nor any
// guest address.
struct PauseSetterObservation {
  PauseCallerClass caller = PauseCallerClass::Unknown;
  std::uint8_t requested_low_byte = 0;
  std::uint8_t global_byte = 0;
  std::uint8_t owner_plus_18_byte = 0;
  bool guest_owner_thread = false;
};

static_assert(std::is_trivially_copyable_v<PauseSetterObservation>);
static_assert(std::is_standard_layout_v<PauseSetterObservation>);

struct PauseTransitionEvidence {
  PauseSetterObservation observation{};
  std::uint64_t sequence = 0;
  // False means the observation must not be used as semantic pause evidence.
  bool usable = false;
};

enum class AdmissionStatus : std::uint8_t {
  Accepted,
  QueueFull,
  Closed,
};

struct Admission {
  AdmissionStatus status = AdmissionStatus::QueueFull;
  // Zero is reserved for rejected observations.
  std::uint64_t sequence = 0;
};

enum class DrainStatus : std::uint8_t {
  Drained,
  WrongBoundaryOwner,
};

struct DrainResult {
  DrainStatus status = DrainStatus::WrongBoundaryOwner;
  std::size_t count = 0;
};

struct PauseIngressCounters {
  std::uint64_t accepted = 0;
  std::uint64_t dropped = 0;
  std::uint64_t mismatches = 0;
  std::uint64_t drained = 0;
  // Drain attempts made with a non-zero token other than the first proven
  // boundary-owner token. Such attempts never consume queued evidence.
  std::uint64_t wrong_owner_drains = 0;
  // Setter observations rejected after lifecycle closure. These never enter
  // the retained evidence queue and are terminally visible.
  std::uint64_t rejected_closed = 0;
};

// Opaque process-local identity of the guest XThread which owns the recovered
// boundary. It is used only for equality and must never be serialized.
using BoundaryOwnerToken = std::uintptr_t;

// Fixed-capacity multi-producer admission followed by one boundary-owner
// consumer. Submit performs no allocation. The first Drain binds the explicit
// guest boundary-owner token; host-thread migration for that same guest token
// remains valid, while any other (or absent) token fails closed.
class PauseTransitionIngress {
 public:
  static constexpr std::size_t kCapacity = 64;

  PauseTransitionIngress() = default;
  PauseTransitionIngress(const PauseTransitionIngress&) = delete;
  PauseTransitionIngress& operator=(const PauseTransitionIngress&) = delete;

  [[nodiscard]] Admission Submit(PauseSetterObservation observation) noexcept;
  void Close() noexcept;
  [[nodiscard]] DrainResult Drain(
      BoundaryOwnerToken owner,
      std::span<PauseTransitionEvidence> destination) noexcept;
  [[nodiscard]] PauseIngressCounters Counters() const noexcept;
  [[nodiscard]] std::size_t Pending() const noexcept;

 private:
  static bool IsMismatch(const PauseSetterObservation& observation) noexcept;
  static bool IsUsable(const PauseSetterObservation& observation) noexcept;

  mutable std::mutex mutex_;
  std::array<PauseTransitionEvidence, kCapacity> queue_{};
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  std::uint64_t next_sequence_ = 1;
  BoundaryOwnerToken boundary_owner_ = 0;
  bool boundary_owner_bound_ = false;
  bool closed_ = false;

  std::atomic<std::uint64_t> accepted_{0};
  std::atomic<std::uint64_t> dropped_{0};
  std::atomic<std::uint64_t> mismatches_{0};
  std::atomic<std::uint64_t> drained_{0};
  std::atomic<std::uint64_t> wrong_owner_drains_{0};
  std::atomic<std::uint64_t> rejected_closed_{0};
};

}  // namespace thps8::pause
