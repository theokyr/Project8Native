// The stage-0 guest texture object, shared between the SetTexture hook and the UI batch probe.
//
// `sub_823B2CE0(device, stage, resource)` is SetTexture, and the object it points at carries the texture's real extent,
// format and tiling - unlike the fetch constant, whose field layout is easy to misread (0x4FFF & 0x1FFF is 0x0FFF, so 4096
// wide, not 8192). The census hook records the bind; the UI batch probe dumps the object once.
#ifndef THPS_UI_TEXTURE_OBJECT_H_
#define THPS_UI_TEXTURE_OBJECT_H_

#include <atomic>
#include <cstdint>
#include <cstdio>

#include <rex/logging.h>
#include <rex/memory.h>

namespace thps::ui_texture {

inline std::atomic<std::uint32_t>& Resource() {
  static std::atomic<std::uint32_t> resource{0};
  return resource;
}

// The last few distinct stage-0 binds, newest first. The text's glyph batches must sample the 1024x256 font atlas, but the batch's
// own sheet is sometimes a small sheet bound afterwards (measured: flush reports `by_self=00000000 at_draw=EA777028
// last_bind=B1F23028`), so the candidates are kept and the batch picks the one whose declared size fits its UVs.
inline std::atomic<std::uint32_t>* RecentBinds() {
  static std::atomic<std::uint32_t> recent[8] = {};
  return recent;
}
// The stage-1 texture object: the dual-texture UI pair (8AD8A17EC2D63185 / C58F737150D97311, the 36-byte vertex) takes its colour from
// stage 1 and only its alpha from stage 0 - the special meter's fill.
inline std::atomic<std::uint32_t>& Stage1Resource() {
  static std::atomic<std::uint32_t> resource{0};
  return resource;
}

inline void RecordBind(std::uint32_t device, std::uint32_t stage, std::uint32_t resource) {
  // The *current* texture per stage, updated on every bind, so the draw can read what it actually samples.
  if (stage == 1) Stage1Resource().store(resource, std::memory_order_relaxed);
  if (stage == 0 && resource != 0) {
    Resource().store(resource, std::memory_order_relaxed);
    std::atomic<std::uint32_t>* recent = RecentBinds();
    bool seen = false;
    for (int i = 0; i < 8; ++i)
      if (recent[i].load(std::memory_order_relaxed) == resource) seen = true;
    if (!seen) {
      for (int i = 7; i > 0; --i) recent[i].store(recent[i - 1].load(std::memory_order_relaxed), std::memory_order_relaxed);
      recent[0].store(resource, std::memory_order_relaxed);
    }
  }
  (void)device;
}

// The sheet of the text batch being drawn. `sub_8234FCA0` (flush) computes it from the decomp's own chain before its body runs,
// and publishes it here; the DrawPrimitiveUP that the body reaches reads it, and the flush clears it straight after. Any other
// draw sees 0 and takes the stage-0 bind. See the flush hook in title_state_link_override.cpp for the chain and its citations.
inline std::atomic<std::uint32_t>& CurrentBatch() {
  static std::atomic<std::uint32_t> resource{0};
  return resource;
}
inline void SetCurrentBatch(std::uint32_t resource) { CurrentBatch().store(resource, std::memory_order_relaxed); }
inline std::uint32_t GetCurrentBatch() { return CurrentBatch().load(std::memory_order_relaxed); }

// Dumps the first 128 bytes of the stage-0 texture object, once per run.
inline void DumpOnce(rex::memory::Memory* memory) {
  static bool done = false;
  const std::uint32_t resource = Resource().load(std::memory_order_relaxed);
  if (done || memory == nullptr || resource == 0) return;
  const auto* b = memory->TranslateVirtual<const std::uint8_t*>(resource);
  if (b == nullptr) return;
  done = true;
  char words[640];
  int written = 0;
  for (std::uint32_t offset = 0; offset < 128; offset += 4) {
    const auto* p = b + offset;
    const std::uint32_t value = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
                                (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
    written += std::snprintf(words + written, sizeof(words) - written, "%02X:%08X ", offset, value);
    if (written >= static_cast<int>(sizeof(words)) - 16) break;
  }
  REXLOG_INFO("ui texture object: resource={:08X} {}", resource, words);
}

}  // namespace thps::ui_texture

#endif  // THPS_UI_TEXTURE_OBJECT_H_
