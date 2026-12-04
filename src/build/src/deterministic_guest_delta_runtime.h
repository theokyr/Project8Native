#pragma once

// Benchmark-only deterministic fixed-step frame delta. See
// deterministic_guest_delta.h for the decomp-golden producer contract
// (`sub_823979A8` publishing guest 0x826E6B98).
//
// This header is intentionally independent of THPS_FIXED_ITERATION_EXPERIMENT:
// the deterministic gate needs the producer write on an ordinary diagnostic
// title build. It performs one checked big-endian guest word read/write and is
// default-off.
#include "deterministic_guest_delta.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/memory.h>
#include <rex/system/thread_state.h>
#include <cstring>

REXCVAR_DEFINE_BOOL(
    deterministic_guest_delta, false, "Guest",
    "EXPERIMENTAL benchmark harness: force the end-of-iteration scaled frame "
    "delta (826E6B98) to 1/60 s so captures are fixed-step and reproducible; "
    "not retail parity")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::deterministic_delta::runtime {

inline Counters& counters() noexcept {
  static Counters value;
  return value;
}

inline std::uint8_t* CheckedWord(std::uint32_t address, bool write) noexcept {
  if (!address || (address & 3) || address > UINT32_MAX - 3) return nullptr;
  auto* thread = rex::runtime::ThreadState::Get();
  auto* memory = thread ? thread->memory() : nullptr;
  auto* heap = memory ? memory->LookupHeap(address) : nullptr;
  if (!heap) return nullptr;
  const auto access = heap->QueryRangeAccess(address, address + 3);
  if (access == rex::memory::PageAccess::kNoAccess ||
      (write && access != rex::memory::PageAccess::kReadWrite &&
       access != rex::memory::PageAccess::kExecuteReadWrite))
    return nullptr;
  return memory->TranslateVirtual<std::uint8_t*>(address);
}

inline bool Read(std::uint32_t address, std::uint32_t& value) noexcept {
  const auto* p = CheckedWord(address, false);
  if (!p) return false;
  value = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
          (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
  return true;
}

inline bool Write(std::uint32_t address, std::uint32_t value) noexcept {
  auto* p = CheckedWord(address, true);
  if (!p) return false;
  p[0] = std::uint8_t(value >> 24);
  p[1] = std::uint8_t(value >> 16);
  p[2] = std::uint8_t(value >> 8);
  p[3] = std::uint8_t(value);
  return true;
}

// Call immediately after the real sub_823979A8 import returns, so the retail
// producer has written the scaled delta and no consumer has read it yet.
inline void AfterTimingUpdater() noexcept {
  if (!REXCVAR_GET(deterministic_guest_delta)) return;
  auto& c = counters();
  std::uint32_t published_bits = 0;
  if (!Read(kDeltaAddress, published_bits)) {
    ++c.read_failures;
    return;
  }
  const auto decision = Decide(true, std::bit_cast<float>(published_bits));
  Observe(decision, c);
  if (decision != Decision::Force) return;
  if (!Write(kDeltaAddress, std::bit_cast<std::uint32_t>(kFixedSeconds)))
    ++c.write_failures;
  else
    ++c.forced;
  if (c.forced == 1 || c.forced % 1024 == 0)
    REXLOG_INFO("deterministic-guest-delta: forced={} updates={} nonpositive={} "
                "read_failures={} write_failures={} step=1/60",
                c.forced, c.updates, c.nonpositive, c.read_failures,
                c.write_failures);
}

}  // namespace thps8::deterministic_delta::runtime
