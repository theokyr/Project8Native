#pragma once

#include <cstddef>
#include <cstdint>

namespace thps8::state {

inline constexpr std::uint32_t kPauseStateByte = 0x82778B54u;

enum class PauseReadState : std::uint8_t {
  Running,
  Paused,
  Unavailable,
};

enum class PauseUnavailableReason : std::uint8_t {
  None,
  ReadFailure,
  ReadBudgetExhausted,
  TornSnapshot,
};

using PauseGuestReadCallback = bool (*)(void* context,
                                        std::uint32_t address,
                                        void* destination,
                                        std::size_t byte_count);

struct PauseReaderLimits {
  // A successful observation uses exactly four callback invocations: two
  // adjacent reads in each of two complete passes.
  std::size_t max_reads = 4;
};

struct PauseReadResult {
  PauseReadState state = PauseReadState::Unavailable;
  PauseUnavailableReason reason = PauseUnavailableReason::ReadFailure;
  std::size_t reads_attempted = 0;
};

// Reads the canonical pause byte without invoking guest code or retaining a
// guest pointer. Zero means running and any nonzero value means paused. A
// result is published only when both paired reads and both complete passes
// agree; every failure is closed as Unavailable.
[[nodiscard]] PauseReadResult ReadPauseState(
    PauseGuestReadCallback read, void* context,
    PauseReaderLimits limits = {});

}  // namespace thps8::state
