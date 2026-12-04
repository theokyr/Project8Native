#pragma once

// Deterministic fixed-step guest frame delta (benchmark harness).
//
// Golden base: decomp `sub_823979A8` (matched
// `decomp/src/game/matched/cand_c4_c4_823979A8.c`) is the end-of-iteration
// timing updater and the sole producer of the float32 scaled frame delta at
// guest `0x826E6B98`:
//
//     826E6B90 = 826E6B94;               /* latched scale = requested scale */
//     826E6B98 = scaledSum * 826E6B94;   /* scaled frame delta (float32)     */
//
// Consumers read that global: skater core physics `820FC990` latches it into
// component+164, adjustment `820CDD48` and rotation `82113C7C` load it.
// Forcing it to 1/60 s immediately after the producer runs makes the
// simulation fixed-step, so a mark lands on a build-independent guest frame.
// This is a benchmark determinism lever, not retail parity: it intentionally
// changes how much game time one main iteration advances.
#include <bit>
#include <cmath>
#include <cstdint>

namespace thps8::deterministic_delta {

inline constexpr std::uint32_t kDeltaAddress = 0x826E6B98u;
inline constexpr float kFixedSeconds = 1.0f / 60.0f;
static_assert(std::bit_cast<std::uint32_t>(kFixedSeconds) == 0x3C888889u);

// A nonpositive or nonfinite published sample means the producer did not run
// as expected (uninitialized timer, faulted clock); leave the retail value in
// place rather than manufacture motion.
enum class Decision : std::uint8_t { Disabled, Nonpositive, Force };

inline Decision Decide(bool enabled, float published) noexcept {
  if (!enabled) return Decision::Disabled;
  if (!std::isfinite(published) || !(published > 0.0f))
    return Decision::Nonpositive;
  return Decision::Force;
}

struct Counters {
  std::uint64_t updates = 0;          // producer returned with the cvar on
  std::uint64_t forced = 0;           // value written to 0x826E6B98
  std::uint64_t read_failures = 0;    // checked read of the producer value
  std::uint64_t write_failures = 0;   // checked write of the fixed value
  std::uint64_t nonpositive = 0;      // producer sample rejected by Decide
};

inline void Observe(Decision decision, Counters& counters) noexcept {
  switch (decision) {
    case Decision::Disabled: return;
    case Decision::Nonpositive: ++counters.updates; ++counters.nonpositive; return;
    case Decision::Force: ++counters.updates; return;
  }
}

}  // namespace thps8::deterministic_delta
