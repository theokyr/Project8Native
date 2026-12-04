// Measurement: where the render worker's present tail goes on the guest thread (native_worker_timing_file reads these per iteration).
//
// The title's frame-rate lock (sub_82327EE0) sets the next frame's target when a frame ends; a frame that ends after that blank has passed
// waits a whole further blank (`if (counter >= target) target = counter + 1`). So a heavy frame fits one vblank only when its walk and the
// present work before the lock fit 16.7 ms together. These sums split that present work. Monotonic; the reader takes per-iteration deltas.
#pragma once

#include <atomic>
#include <cstdint>

namespace thps::tail_timing {
inline std::atomic<std::uint64_t> g_present_ns{0};       // PresentFrame on the guest thread, whole
inline std::atomic<std::uint64_t> g_ui_ns{0};            // its UI and menu-art packet build
inline std::atomic<std::uint64_t> g_stream_wait_ns{0};   // BeginFrame's wait for the stream workers' last records
inline std::atomic<std::uint64_t> g_begin_ns{0};         // BeginFrame, whole (the wait, the texture release and the unconverted draws' textures)
inline std::atomic<std::uint64_t> g_post_wait_ns{0};     // the hand-over's wait for the presenter to finish the previous frame
inline std::atomic<std::uint64_t> g_last_post_wait_ns{0};  // the latest hand-over's wait alone (0 when it did not wait): guest_walk_start_defer_us
inline std::atomic<std::uint64_t> g_chain_ns{0};           // TakeChain: the postfx chain records processed into packets
inline std::atomic<std::uint64_t> g_records{0};          // records the frame took
}  // namespace thps::tail_timing
