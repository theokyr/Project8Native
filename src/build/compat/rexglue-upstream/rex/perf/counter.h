// Fork header name on the upstream SDK: the fork's rex::perf counters are upstream's rex::platform counters, which
// are registered and found by name (rex/platform/perf.h). Only the ids the game reads.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

#include <rex/platform/perf.h>

namespace rex::perf {

enum class CounterId {
  kFrameTimeUs,
  kDrawCalls,
  kVerticesProcessed,
  kPipelineCacheMisses,
  kTextureCacheMisses,
  kNativeDraws,
  kNativeFallbackDraws,
};

inline constexpr std::string_view CounterName(CounterId id) {
  switch (id) {
    case CounterId::kFrameTimeUs: return "frame_time_us";
    case CounterId::kDrawCalls: return "draw_calls";
    case CounterId::kVerticesProcessed: return "vertices_processed";
    case CounterId::kPipelineCacheMisses: return "pipeline_cache_misses";
    case CounterId::kTextureCacheMisses: return "texture_cache_misses";
    case CounterId::kNativeDraws: return "native_draws";
    case CounterId::kNativeFallbackDraws: return "native_fallback_draws";
  }
  return {};
}

// 0 for a counter no loaded module registered (the emulated command processor's, with no graphics driver).
inline std::int64_t GetSnapshotCounter(CounterId id) {
  const auto found = rex::platform::FindCounter(CounterName(id));
  return found ? rex::platform::GetSnapshotCounter(*found) : 0;
}

inline void SetCsvLogPath(const std::string& path) { rex::platform::SetCSVLogPath(path); }

}  // namespace rex::perf
