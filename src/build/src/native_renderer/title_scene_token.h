#pragma once
#include <cstdint>

namespace thps::native_renderer {
// The scene-input token is a 32-bit identifier end to end. It is stored whole in
// the ordered marker word emitted for the draw, used as the key of
// `scene_inputs_pending`, and read back whole when the draw consumes it, so the
// space is the 32-bit one and the only thing a guard has to prevent is handing
// out a value a live input still holds. That can only happen when the next value
// wraps to zero, which is what this asks.
//
// It is a named function because the form it replaced was written inline:
//
//     if(scene_input_token+1u>=scene_input_token || scene_inputs_pending.size()>=4096)
//
// `token+1u >= token` is true for every unsigned value, so that guard rejected
// every scene input unconditionally and would have admitted exactly one - the
// one at the moment of wraparound. The failure was invisible from the outside:
// the rejection path logs only its first eight occurrences, and the counters
// that would have shown thousands of rejections are written by
// `StopNativeTitleCapture`, which runs when the coordinator completes, which is
// what the empty scene packet stream prevents. Every scene-dependent symptom
// downstream followed from this one comparison.
//
// Bounds that a run outgrows are normal here; a replacement guard that rejects
// everything is not, and a predicate this easy to get backwards belongs
// somewhere a test can reach it. The bridge itself is not compiled by the host
// test tree, so an assertion living next to the call site could never run.
constexpr bool scene_input_token_exhausted(uint32_t current) noexcept {
    return current+1u==0u;
}
}
