#pragma once

#include <chrono>
#include <compare>
#include <cstdint>

namespace thps8::clock_domains {

// Service deadlines remain on unscaled host monotonic time. This is a named
// boundary only: it deliberately preserves steady_clock's exact behavior.
using RealServiceClock = std::chrono::steady_clock;

// A completed guest presentation is an event ordinal, not elapsed time and
// not a simulation tick. Keep construction explicit and expose no arithmetic
// or cross-domain conversion.
class PresentationFrameOrdinal {
public:
  explicit constexpr PresentationFrameOrdinal(std::uint64_t value) noexcept
      : value_(value) {}

  friend constexpr bool operator==(PresentationFrameOrdinal,
                                   PresentationFrameOrdinal) = default;
  friend constexpr auto operator<=>(PresentationFrameOrdinal,
                                    PresentationFrameOrdinal) = default;

private:
  std::uint64_t value_;
};

// Raw elapsed ticks from the guest hardware timebase epoch are neither a
// presentation ordinal nor a host chrono duration. Conversion requires the
// separately recovered guest timebase frequency and stays outside this seam.
class GuestTimebaseElapsedTicks {
public:
  explicit constexpr GuestTimebaseElapsedTicks(std::uint64_t value) noexcept
      : value_(value) {}

  friend constexpr bool operator==(GuestTimebaseElapsedTicks,
                                   GuestTimebaseElapsedTicks) = default;

private:
  std::uint64_t value_;
};

// The recovered swap callback computes these two values in one invocation.
// This pairing does not claim host-present, scanout, or simulation identity.
struct GuestSwapCompletionStamp {
  PresentationFrameOrdinal completed;
  GuestTimebaseElapsedTicks elapsed;

  friend constexpr bool operator==(const GuestSwapCompletionStamp &,
                                   const GuestSwapCompletionStamp &) = default;
};

[[nodiscard]] constexpr bool
PresentationDeadlineReached(PresentationFrameOrdinal completed,
                            PresentationFrameOrdinal deadline) noexcept {
  return completed >= deadline;
}

} // namespace thps8::clock_domains
