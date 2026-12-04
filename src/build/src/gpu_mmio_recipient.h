// The game's GPU MMIO recipient on the upstream rexglue SDK: what a read of a GPU register returns when no graphics
// driver is loaded (the native product). Pure: no SDK types, so tests/gpu_mmio_recipient_test.cpp checks it on
// either SDK generation. native_runtime_core.cpp attaches it (rex::ppc::AttachMMIO, block kGPU).
//
// Why the game owns this (merge doc 7.6.2). Upstream codegen types the title's GPU register accesses
// (codegen.mmio.json "matched": 3 reads, 4 writes) as REX_GPU_LOAD32 / REX_GPU_STORE32 on the kGPU slot, which with
// no driver is the null recipient: every read 0, every write dropped. Three reads matter to the native frame loop:
//
//   0x7FC86544  reg 0x1951  interrupt status   sub_823B4E38 (the title's graphics interrupt handler, source 0): bit 0
//                                              clear returns at once, set counts the vblank (+15124), retires a
//                                              pending swap (+15132 -> *(+10772)+4 = 0) and calls the frame callback
//   0x7FC86530  reg 0x194C  D1MODE_V_COUNTER   sub_823BB560: r = V_COUNTER * 100 / (VIEWPORT & 0xFFF) + 1 ...
//   0x7FC86584  reg 0x1961  D1MODE_VIEWPORT    ... and `twllei` traps when VIEWPORT & 0xFFF is 0 (a null read)
//
// What the fork did (read from d4b52cf and the shipped pb615rd binary): the fork's REX_MM_LOAD_U32 sent every load
// in 0x7F000000..0x7FFFFFFF to MMIOHandler::CheckLoad, which matches a registered range exactly. The native product
// registered only 0x7FD06544 (native_runtime_core.cpp, RegisterGraphicsInterruptStatus, mask 0xFFFFFFFF) - not the
// 0x7FC86544 the handler reads (lis r11,0x7FC8; lwz r11,0x6544(r11)) - so CheckLoad matched nothing and returned the
// uninitialised stack word `_v` (sub_823B4E38+0xC5: lea 0x20(%rsp),%rdx; call CheckLoad; mov 0x20(%rsp),%eax). The
// Deck log of the measured product (vv616rd-1) has the registration line and never the read callback's first-read
// line. The other two reads were likewise unserved. So the fork product's answer was undefined (stale host stack,
// build dependent); there is no value to copy.
//
// What this recipient answers instead is the contract both halves of the fork were written to:
//   - the interrupt status is the read callback the game registered for it (ReadGraphicsInterruptStatus): bit 0
//     asserted while a vblank delivery path runs (the DPC thread, or the legacy host tick), else 0. With the DPC on
//     (the product default) that is 1, which is also the emulated GPU's answer (fork GraphicsSystem::ReadRegister
//     0x1951 -> 1) - the semantics the title's handler was written against;
//   - V_COUNTER and VIEWPORT are the emulated GPU's answers (same ReadRegister): the display height, and
//     (width << 16) | height, each clamped to 0xFFF, from VdQueryVideoMode;
//   - every other GPU register reads 0 and every write is dropped (the fork with no plugin dropped writes; reads
//     of other registers do not occur in this title - codegen.mmio.json lists all seven sites).
// native_gpu_mmio=0 leaves the slot to upstream's null recipient (every read 0) for an A/B.
#pragma once

#include <algorithm>
#include <cstdint>

namespace thps::gpu_mmio {

inline constexpr std::uint32_t kGpuBlockBase = 0x7FC80000u;
inline constexpr std::uint32_t kGpuBlockSize = 0x10000u;
inline constexpr std::uint32_t kInterruptStatus = 0x7FC86544u;  // reg 0x1951
inline constexpr std::uint32_t kVCounter = 0x7FC86530u;         // reg 0x194C, R500_D1MODE_V_COUNTER
inline constexpr std::uint32_t kViewportSize = 0x7FC86584u;     // reg 0x1961, AVIVO_D1MODE_VIEWPORT_SIZE
// The word the fork product registered (never read by the title; kept so a log line can name it).
inline constexpr std::uint32_t kForkRegisteredStatus = 0x7FD06544u;

struct Inputs {
  bool delivering = false;           // a vblank delivery path runs (interrupt DPC or the legacy host tick)
  std::uint32_t display_width = 0;   // VdQueryVideoMode
  std::uint32_t display_height = 0;
};

inline constexpr std::uint32_t RegisterIndex(std::uint32_t address) { return (address & 0xFFFFu) / 4u; }

inline std::uint32_t ReadRegister(std::uint32_t address, const Inputs& in) {
  switch (RegisterIndex(address)) {
    case RegisterIndex(kInterruptStatus):
      return in.delivering ? 1u : 0u;
    case RegisterIndex(kVCounter):
      return std::min(in.display_height, 0x0FFFu);
    case RegisterIndex(kViewportSize):
      return (std::min(in.display_width, 0x0FFFu) << 16) | std::min(in.display_height, 0x0FFFu);
    default:
      return 0u;
  }
}

}  // namespace thps::gpu_mmio
