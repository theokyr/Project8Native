#pragma once
// Whether the render worker is walking a frame's jobs (sub_8235CBC0, the consumer), and a way for another thread to wait until it is not.
//
// The zone-load race (NEXT item 7, 2026-10-24): at a zone load the title's loader reads the new zone (6.4 MB) into guest memory whose old
// objects the frame the worker is walking still references; the walk then reads file data as objects (dk189-watch1: the read at +1155.9 ms,
// the worker reaching the overwritten state block at +1166.1, 17 ms into a walk of the frame it adopted at +1148.3). A read into guest memory
// waits for the walk in progress to finish (native_file_read_waits_walk), so the frame that could still reference the old memory is done
// before the read lands.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace thps::render_walk {

struct State {
  std::mutex mutex;
  std::condition_variable idle;
  bool walking = false;
  std::uint32_t worker_tid = 0;
  // When the walk in progress began (steady_clock ns, the flight recorder's clock): target_race_probe.h tells a change made during it.
  std::atomic<std::uint64_t> begin_ns{0};
};
inline State& Get() {
  static State* state = new State();   // never destroyed: guest threads may still wait during teardown
  return *state;
}
struct Scope {
  explicit Scope(std::uint32_t tid) {
    auto& s = Get();
    std::lock_guard lock(s.mutex);
    s.walking = true;
    s.worker_tid = tid;
    s.begin_ns.store(std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()),
                     std::memory_order_relaxed);
  }
  ~Scope() {
    auto& s = Get();
    {
      std::lock_guard lock(s.mutex);
      s.walking = false;
    }
    s.idle.notify_all();
  }
};
// Waits (at most `limit`) until no walk is in progress; returns how long it waited, 0 if it did not. The worker itself never waits.
inline std::chrono::microseconds WaitForWalk(std::uint32_t tid, std::chrono::milliseconds limit) {
  auto& s = Get();
  std::unique_lock lock(s.mutex);
  if (!s.walking || tid == s.worker_tid) return std::chrono::microseconds(0);
  const auto start = std::chrono::steady_clock::now();
  s.idle.wait_for(lock, limit, [&] { return !s.walking; });
  return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start);
}

}  // namespace thps::render_walk
