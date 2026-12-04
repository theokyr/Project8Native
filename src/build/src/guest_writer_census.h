// Diagnostic-only census of guest vertex-producing writes.
//
// The native residency path must not skip a correctness hash merely because a
// known title hook did not report a write: unknown guest writers may exist.
// This logger supplies evidence for that question only. It records each exact
// destination window produced by the two already-verified unpack hooks so an
// offline tool can compare them with the SDK's independently logged residency
// misses and cold uploads.

#pragma once

#include <cstdint>
#include <mutex>
#include <string_view>
#include <unordered_set>

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(guest_writer_census, false, "Guest",
                    "DIAGNOSTIC ONLY - log unique destination windows written "
                    "by the verified THP8 vertex unpack hooks");

namespace thps::writer_census {

inline std::mutex g_mutex;
inline std::unordered_set<uint64_t> g_u8x4_windows;
inline std::unordered_set<uint64_t> g_vertex_windows;

inline uint64_t WindowKey(uint32_t start, uint32_t length) {
  return uint64_t{start} | (uint64_t{length} << 32);
}

inline void Note(std::string_view kind, uint32_t start, uint32_t length) {
  if (!REXCVAR_GET(guest_writer_census)) {
    return;
  }
  const uint32_t physical_start = start & UINT32_C(0x1FFFFFFF);
  std::lock_guard<std::mutex> lock(g_mutex);
  auto &windows = kind == "u8x4" ? g_u8x4_windows : g_vertex_windows;
  if (!windows.insert(WindowKey(physical_start, length)).second) {
    return;
  }
  REXLOG_INFO("guest-writer-census: kind={} guest_start=0x{:08X} "
              "physical_start=0x{:08X} length=0x{:X}",
              kind, start, physical_start, length);
}

} // namespace thps::writer_census
