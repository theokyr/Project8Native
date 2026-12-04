// What the UI draw samples: the stage-0 fetch constant, decoded far enough to decide whether the atlas is tiled.
//
// The question this answers is cheap and decisive: if the font atlas is linear, slice 2 needs no untiler at all and the
// packet can be built today. Only if it is tiled does the Xbox 360 tiled-address function have to be ported.
//
// The Xenos fetch constant for a texture is six dwords at `device + 1024 + stage * 24`; dword 0 carries the type,
// format, swizzle and the **tiled** bit, dword 1 the base address, dwords 2-3 the size/mip data and dwords 4-5 the
// pitch and filter. Logged once, with the raw dwords, so the interpretation is checkable rather than asserted.
#ifndef THPS_UI_ATLAS_PROBE_H_
#define THPS_UI_ATLAS_PROBE_H_

#include <cstdint>

#include <rex/logging.h>
#include <rex/memory.h>

namespace thps::ui_atlas {

inline std::uint32_t Read32(const std::uint8_t* base, std::uint32_t offset) {
  const auto* p = base + offset;
  return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
         std::uint32_t(p[3]);
}

// Logs the stage-0 fetch constant once, and says whether it looks tiled.
inline void ProbeOnce(rex::memory::Memory* memory, std::uint32_t device) {
  static bool done = false;
  if (done || memory == nullptr || device == 0) return;
  const auto* b = memory->TranslateVirtual<const std::uint8_t*>(device);
  if (b == nullptr) return;
  done = true;
  std::uint32_t fetch[6] = {};
  for (int i = 0; i < 6; ++i) fetch[i] = Read32(b, 1024u + i * 4u);
  // XE_GPU_FETCH_CONSTANT_0: bits 0-1 type, 2-5 swizzle components, bit 31 tiled.
  const std::uint32_t dword0 = fetch[0];
  const bool tiled = (dword0 >> 31) != 0;
  // Size: dword 2 bits carry width/height minus one, in units of 32x32 tiles for tiled textures.
  const std::uint32_t width = ((fetch[2] >> 22) & 0x3FFu) + 1u;
  const std::uint32_t height = ((fetch[2] >> 12) & 0x3FFu) + 1u;
  REXLOG_INFO("ui atlas: fetch={:08X} {:08X} {:08X} {:08X} {:08X} {:08X} | type={} base={:08X} "
              "tiled={} (bit31 of dword0) endian={} w={} h={} pitch={}",
              fetch[0], fetch[1], fetch[2], fetch[3], fetch[4], fetch[5], dword0 & 0x3u, fetch[1], tiled,
              (dword0 >> 2) & 0xFu, width, height, fetch[4]);
}

}  // namespace thps::ui_atlas

#endif  // THPS_UI_ATLAS_PROBE_H_
