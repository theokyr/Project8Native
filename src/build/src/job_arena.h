// The range render jobs live in, once they are allocated from a region of their own.
//
// `guest_native_job_arena` serves the 312-byte job from the system heap instead of the title's general pool, so the
// range the factory hands out is known exactly. That turns "is this node a job" into an address test: anything the
// render walk sees outside this range did not come from the factory, whatever the walk believes.
//
// A static header rather than a cvar: a cvar defined in a header included twice collides on its FLAGS_..._storage_.
#ifndef THPS_JOB_ARENA_H_
#define THPS_JOB_ARENA_H_

#include <atomic>
#include <cstdint>

namespace thps::job_arena {

inline std::atomic<std::uint32_t>& Low() {
  static std::atomic<std::uint32_t> low{0xFFFFFFFFu};
  return low;
}

inline std::atomic<std::uint32_t>& High() {
  static std::atomic<std::uint32_t> high{0};
  return high;
}

inline bool Active() { return High().load(std::memory_order_relaxed) != 0; }

inline bool Contains(std::uint32_t address) {
  const std::uint32_t low = Low().load(std::memory_order_relaxed);
  const std::uint32_t high = High().load(std::memory_order_relaxed);
  return high != 0 && address >= low && address < high;
}

}  // namespace thps::job_arena

#endif  // THPS_JOB_ARENA_H_
