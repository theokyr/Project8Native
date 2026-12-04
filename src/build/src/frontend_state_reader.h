#pragma once

#include <cstddef>
#include <cstdint>

namespace thps8::state {

inline constexpr std::uint32_t kFrontendOwnerGlobal = 0x82731994u;

enum class FrontendReadState : std::uint8_t {
  Frontend,
  NotFrontend,
  Unavailable,
};

// Closed, pointer-free diagnostics for an evidence-sensitive guest-memory
// observation. Callers must not supplement these with guest addresses.
enum class FrontendUnavailableReason : std::uint8_t {
  None,
  ReadFailure,
  ReadBudgetExhausted,
  NullPointer,
  MisalignedPointer,
  AddressOverflow,
  TornSnapshot,
  InvalidHashBits,
  LookupMiss,
  CycleDetected,
  EntryBudgetExhausted,
};

using GuestReadCallback = bool (*)(void* context, std::uint32_t address,
                                   void* destination,
                                   std::size_t byte_count);

struct FrontendReaderLimits {
  // Counts individual callback invocations across both complete observation
  // passes. Within each pass every accepted field also consumes two adjacent
  // reads, so neither short nor traversal-wide tears can publish a result.
  std::size_t max_reads = 512;
  std::size_t max_entries = 64;
};

struct FrontendReadResult {
  FrontendReadState state = FrontendReadState::Unavailable;
  FrontendUnavailableReason reason = FrontendUnavailableReason::ReadFailure;
  std::size_t reads_attempted = 0;
  std::size_t entries_visited = 0;
};

// Reads the recovered InFrontend data shape without invoking guest code. An
// accepted result requires two identical complete internal address/value paths.
// All multi-byte values are guest big-endian. No guest identifier or pointer is
// retained in the result.
[[nodiscard]] FrontendReadResult ReadFrontendState(
    GuestReadCallback read, void* context,
    FrontendReaderLimits limits = {});

}  // namespace thps8::state
