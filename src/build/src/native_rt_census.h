// Per-interval counts of the title's use of render target 0 (RT0): how often it is bound, how many indexed draws land while it
// is bound, and how many resolves copy from it, and into which textures. Measurement only. The presenter logs and resets the
// counts every 240 presents (`native_rt_census`), so the per-frame structure of the scene pass is read from the run, not assumed.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

namespace thps::native_rt_census {

struct Interval {
  std::atomic<std::uint64_t> binds{0};          // binder calls that bind a surface at slot 0
  std::atomic<std::uint64_t> indexed{0};        // indexed draws while RT0 is bound
  std::atomic<std::uint64_t> indexed_all{0};    // every indexed draw
  std::atomic<std::uint64_t> resolves{0};       // resolves while RT0 is bound
  std::atomic<std::uint64_t> resolves_clear{0}; // of those, the ones that carry a colour pointer (a clear)
};

inline Interval& Current() {
  static Interval interval;
  return interval;
}

// Resolve destinations seen in the interval, with counts. Bounded: a menu names a few dozen textures.
inline std::mutex& DestinationMutex() {
  static std::mutex mutex;
  return mutex;
}
inline std::vector<std::pair<std::uint32_t, std::uint64_t>>& Destinations() {
  static std::vector<std::pair<std::uint32_t, std::uint64_t>> destinations;
  return destinations;
}
inline void NoteDestination(std::uint32_t texture) {
  std::lock_guard<std::mutex> guard(DestinationMutex());
  auto& destinations = Destinations();
  for (auto& entry : destinations) {
    if (entry.first == texture) {
      ++entry.second;
      return;
    }
  }
  if (destinations.size() < 64) destinations.emplace_back(texture, 1u);
}

}  // namespace thps::native_rt_census
