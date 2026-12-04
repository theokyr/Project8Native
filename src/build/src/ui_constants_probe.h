// Where the UI shader's constants come from.
//
// `sub_823B33A0(device, start_register, source, count, ...)` is SetShaderConstants (decompiled call sites in
// `call_functions.c` pass `(p0, 216, data_827F0050, 12, 896)` and `(p0, 224, data_827F0050 + 128, 4, 128)`). The retail
// bridge assumes a device shadow at `device + 112*16`, but a measured dump of that bank at a UI draw was all zeros - so on
// this title the values may exist only in the packet the guest builds, i.e. at the source pointer this call is given.
//
// Read-only: logs the arguments and the first four float4s of the source, bounded.
#ifndef THPS_UI_CONSTANTS_PROBE_H_
#define THPS_UI_CONSTANTS_PROBE_H_

#include <atomic>
#include <cstdint>

#include <rex/logging.h>
#include <rex/memory.h>

#include "ui_batch_snapshot.h"

namespace thps::ui_constants {

inline void Probe(rex::memory::Memory* memory, std::uint32_t device, std::uint32_t start, std::uint32_t source,
                  std::uint32_t count, std::uint32_t extra) {
  if (memory == nullptr) return;
  const auto* p = memory->TranslateVirtual<const std::uint8_t*>(source);
  if (p == nullptr) return;
  // Capture on **every** call, not just the logged ones: the first eight calls happen during boot, long before the UI
  // draw, so putting the capture behind the logging cap captured the wrong constants and left the bank zero at draw time.
  // Capture **every** upload, indexed by register, with a non-zero guard. The shader's own ABI says it reads c154 (zw =
  // screen scale) and c255 (x = offset, y = sign), and the renderer already copies `vertex_constants[154]` and `[255]` into
  // the push block - so those two registers are what matter, and they are not in the 216/224 window I had been watching.
  (void)p; (void)start; (void)count;
  static std::atomic<std::uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) >= 8) return;
  const auto word = [&](int index) -> std::uint32_t {
    const auto* q = p + index * 4;
    return (std::uint32_t(q[0]) << 24) | (std::uint32_t(q[1]) << 16) | (std::uint32_t(q[2]) << 8) |
           std::uint32_t(q[3]);
  };
  const auto as_float = [](std::uint32_t bits) {
    float value = 0.f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  };
  REXLOG_INFO("shader constants: device={:08X} start={} source={:08X} count={} extra={} | "
              "f0=({:.3f},{:.3f},{:.3f},{:.3f}) f1=({:.3f},{:.3f},{:.3f},{:.3f}) "
              "f2=({:.3f},{:.3f},{:.3f},{:.3f}) f3=({:.3f},{:.3f},{:.3f},{:.3f})",
              device, start, source, count, extra, as_float(word(0)), as_float(word(1)), as_float(word(2)),
              as_float(word(3)), as_float(word(4)), as_float(word(5)), as_float(word(6)), as_float(word(7)),
              as_float(word(8)), as_float(word(9)), as_float(word(10)), as_float(word(11)), as_float(word(12)),
              as_float(word(13)), as_float(word(14)), as_float(word(15)));
}

}  // namespace thps::ui_constants

#endif  // THPS_UI_CONSTANTS_PROBE_H_
