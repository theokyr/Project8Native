#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <type_traits>

namespace thps8::loading_screen {

enum class Operation : std::uint8_t { Show, Hide, Unknown };

// Complete direct-call closure for the recovered show/hide implementations.
// Return addresses remain adapter inputs only; traceable evidence retains this
// closed classification rather than a guest address.
enum class CallerClass : std::uint8_t {
  ScriptShow,
  InternalShow,
  ScriptHide,
  Unknown,
};

[[nodiscard]] constexpr CallerClass
ClassifyCaller(std::uint32_t link_register) noexcept {
  switch (link_register) {
  case 0x821C9784u:
    return CallerClass::ScriptShow;
  case 0x823290A0u:
    return CallerClass::InternalShow;
  case 0x821C9918u:
    return CallerClass::ScriptHide;
  default:
    return CallerClass::Unknown;
  }
}

[[nodiscard]] constexpr Operation
ExpectedOperation(CallerClass caller) noexcept {
  switch (caller) {
  case CallerClass::ScriptShow:
  case CallerClass::InternalShow:
    return Operation::Show;
  case CallerClass::ScriptHide:
    return Operation::Hide;
  case CallerClass::Unknown:
    return Operation::Unknown;
  }
  return Operation::Unknown;
}

// Pointer-free post-retail observation of the only byte whose show/hide writer
// and consumer contract is statically closed.
struct Observation {
  Operation operation = Operation::Unknown;
  CallerClass caller = CallerClass::Unknown;
  std::uint8_t active_byte = 0;
  bool active_valid = false;
};

static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_standard_layout_v<Observation>);

using BoundaryOwnerToken = std::uintptr_t;

struct Evidence {
  Observation observation{};
  std::uint64_t sequence = 0;
  bool usable = false;
  bool producer_owner_match = false;
  bool caller_operation_match = false;
  bool postcondition_match = false;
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
  std::uint64_t caller_operation_mismatches = 0;
  std::uint64_t invalid_active_reads = 0;
  std::uint64_t postcondition_mismatches = 0;
  std::uint64_t drained = 0;
};

// Allocation-free MPSC admission with one externally proven guest boundary
// owner. Producer identity stays private and is reduced to equality on drain.
class TransitionIngress {
public:
  static constexpr std::size_t kCapacity = 64;

  explicit TransitionIngress(BoundaryOwnerToken boundary_owner) noexcept
      : boundary_owner_(boundary_owner) {}
  TransitionIngress(const TransitionIngress &) = delete;
  TransitionIngress &operator=(const TransitionIngress &) = delete;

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

  static bool CallerOperationMatches(const Observation &observation) noexcept;
  static bool PostconditionMatches(const Observation &observation) noexcept;

  mutable std::mutex mutex_;
  std::array<QueuedEvidence, kCapacity> queue_{};
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  std::uint64_t next_sequence_ = 1;
  BoundaryOwnerToken boundary_owner_ = 0;
  bool closed_ = false;
  Counters counters_{};
};

} // namespace thps8::loading_screen
