#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>

namespace thps8::main_loop_lifetime {

// This vocabulary is deliberately semantic and pointer-free. The wrapper
// classifies its return LR before entering this recorder; raw addresses never
// cross this interface.
enum class CallerClass : std::uint8_t { ExpectedOwner, Other };
enum class OwnerRelation : std::uint8_t {
  UnresolvedGuest,
  BoundaryOwner,
  AuxiliaryGuest,
  ZeroIdentity,
};
enum class Milestone : std::uint8_t {
  TerminalSinkReturned = 1,
  SdkTerminateReturned,
  BoundaryOwnerGuestExit,
  OnShutdownEntered,
  OnShutdownReturned,
  AppDestructorEntered,
  AppDestructorBodyReturning,
};
inline constexpr std::size_t kMilestoneCount = 7;
inline constexpr std::uint64_t kMaximumEventsPerGeneration = 65535;

enum class EventStatus : std::uint8_t {
  Accepted,
  Duplicate,
  OutOfOrder,
  Invalid,
  Overflow,
  PostSeal,
  Orphan,
  Reentered,
};
enum class CutState : std::uint8_t {
  Unobserved,
  NeverEntered,
  Active,
  Returned,
  Invalid,
};

struct MilestoneCut {
  Milestone milestone = Milestone::TerminalSinkReturned;
  CutState state = CutState::Unobserved;
  std::uint64_t entries = 0;
  std::uint64_t normal_returns = 0;
  bool active = false;
  std::uint64_t event_ordinal = 0;
};

struct Snapshot {
  std::uint64_t generation = 0;
  std::uint64_t entries = 0;
  std::uint64_t normal_returns = 0;
  std::uint64_t expected_caller_entries = 0;
  std::uint64_t other_caller_entries = 0;
  std::uint64_t boundary_owner_entries = 0;
  std::uint64_t unresolved_guest_entries = 0;
  std::uint64_t auxiliary_guest_entries = 0;
  std::uint64_t zero_identity_entries = 0;
  std::uint64_t reentries = 0;
  std::uint64_t orphan_returns = 0;
  std::uint64_t duplicate_milestones = 0;
  std::uint64_t duplicate_seals = 0;
  std::uint64_t out_of_order_milestones = 0;
  std::uint64_t invalid_events = 0;
  std::uint64_t overflows = 0;
  std::uint64_t post_seal_events = 0;
  std::uint64_t generation_mismatches = 0;
  std::uint64_t resolution_attempts = 0;
  std::uint64_t resolutions_accepted = 0;
  std::uint64_t resolution_no_active = 0;
  std::uint64_t resolution_stale = 0;
  std::uint64_t resolution_nonmatching = 0;
  std::uint64_t resolution_already_resolved = 0;
  bool active = false;
  bool sealed = false;
  bool stable = true;
  std::array<MilestoneCut, kMilestoneCount> cuts{};

  [[nodiscard]] bool BalanceEquationValid() const noexcept;
  [[nodiscard]] bool CallerPartitionValid() const noexcept;
  [[nodiscard]] bool OwnerPartitionValid() const noexcept;
  [[nodiscard]] bool ResolutionEquationValid() const noexcept;
  [[nodiscard]] bool MilestoneCutsValid() const noexcept;
  [[nodiscard]] bool Valid() const noexcept;
};
static_assert(std::is_trivially_copyable_v<Snapshot>);
static_assert(std::is_standard_layout_v<Snapshot>);

// Starts an isolated process-lifetime generation and clears all prior facts.
// Integration should call this before the title begins, not while callbacks
// from the previous generation can still execute.
[[nodiscard]] std::uint64_t ResetCapture() noexcept;
[[nodiscard]] EventStatus MainLoopEnter(CallerClass caller,
                                        OwnerRelation relation) noexcept;
[[nodiscard]] EventStatus MainLoopNormalReturn() noexcept;
[[nodiscard]] EventStatus ResolveCurrentScopeAsBoundaryOwner() noexcept;
[[nodiscard]] EventStatus ObserveMilestone(Milestone milestone) noexcept;
[[nodiscard]] EventStatus SealCapture() noexcept;
[[nodiscard]] Snapshot SnapshotCapture() noexcept;

// Stable key order and closed string vocabularies make this suitable for a
// bounded one-line diagnostic record. No caller-supplied text is accepted.
[[nodiscard]] std::string SerializeJson(const Snapshot &snapshot);

// The caller and owner relation are value-classified before retail executes.
// The adapter invokes the required original exactly once, holds no recorder
// serialization across it, and never needs to reread guest context afterward.
template <class Original>
decltype(auto) CaptureAroundOriginal(CallerClass caller, OwnerRelation relation,
                                     Original &&original) {
  const auto admitted = MainLoopEnter(caller, relation);
  if constexpr (std::is_void_v<std::invoke_result_t<Original>>) {
    std::forward<Original>(original)();
    if (admitted == EventStatus::Accepted) (void)MainLoopNormalReturn();
  } else {
    decltype(auto) result = std::forward<Original>(original)();
    if (admitted == EventStatus::Accepted) (void)MainLoopNormalReturn();
    return result;
  }
}

} // namespace thps8::main_loop_lifetime
