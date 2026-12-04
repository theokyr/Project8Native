// Which manager the current render pass is walking.
//
// `sub_8235CBC0` takes the manager in r3 and walks its list at `+100`, calling `sub_8234ABE0` per entry. The
// per-entry hook that detects a poisoned entry lives in another translation unit, so the pass stashes the
// manager here. A static header rather than a cvar: a cvar defined in a header included twice collides on its
// `FLAGS_..._storage_`, which has already cost a build cycle.
#ifndef THPS_RENDER_PASS_MANAGER_H_
#define THPS_RENDER_PASS_MANAGER_H_

#include <atomic>
#include <cstdint>

namespace thps::render_workload {

inline thread_local std::uint32_t g_current_manager = 0;

// A pool free can run on a thread that has never entered the pass, so the most recent manager is also kept
// globally. Reachability at free time is the question that decides whether a job is released while still linked.
inline std::atomic<std::uint32_t> g_last_manager{0};

// Depth of the render pass on any thread. The pass snapshots its job list into a stack array at entry and iterates
// that array afterwards, so a job retired between the snapshot and the iteration leaves the pass walking freed
// memory - which is the `0x80808080` node whose head was valid when the pass started. Hardware does not run a
// graphics interrupt in the middle of the pass; the delivery thread can, because it only knows about IRQL. This
// counter is what lets delivery wait until no pass is in progress.
inline std::atomic<std::int32_t> g_pass_depth{0};

// How long the chain is, per pass.
//
// The walk is **null-terminated and unbounded**: it pushes every node onto a stack array at `r1+112` with no capacity
// check, and from a frame at `-336` that is only about 56 entries before the array reaches the caller's frame. So a
// chain longer than that corrupts the frame, and the downward iteration afterwards reads whatever is there. Counting
// the per-entry calls against the pass gives the length directly, which is the number that decides the bug.
inline thread_local std::uint32_t g_pass_nodes = 0;
inline std::atomic<std::uint32_t> g_pass_max_nodes{0};
inline std::atomic<std::uint32_t> g_pass_over_bound{0};

inline void NoteNode() {
  ++g_pass_nodes;
  std::uint32_t max = g_pass_max_nodes.load(std::memory_order_relaxed);
  while (g_pass_nodes > max && !g_pass_max_nodes.compare_exchange_weak(max, g_pass_nodes)) {
  }
}

inline std::uint32_t PassNodes() { return g_pass_nodes; }
inline std::uint32_t MaxPassNodes() { return g_pass_max_nodes.load(std::memory_order_relaxed); }
inline std::uint32_t PassesOverBound() { return g_pass_over_bound.load(std::memory_order_relaxed); }


inline void PassEnter() {
  g_pass_nodes = 0;
  g_pass_depth.fetch_add(1, std::memory_order_acq_rel);
}
inline void PassLeave() {
  // 48, not 56: the array starts at r1+112 in a frame at -336, so it reaches the caller's frame after 56 entries and
  // the last few are already inside the saved registers.
  if (g_pass_nodes > 48) {
    g_pass_over_bound.fetch_add(1, std::memory_order_relaxed);
  }
  g_pass_depth.fetch_sub(1, std::memory_order_acq_rel);
}
inline bool InPass() { return g_pass_depth.load(std::memory_order_acquire) > 0; }


inline std::uint32_t LastManager() { return g_last_manager.load(std::memory_order_relaxed); }

inline std::uint32_t CurrentManager() { return g_current_manager; }
inline void SetCurrentManager(std::uint32_t manager) {
  g_current_manager = manager;
  g_last_manager.store(manager, std::memory_order_relaxed);
}

}  // namespace thps::render_workload

#endif  // THPS_RENDER_PASS_MANAGER_H_
