// gpu_mmio_recipient.h: what the game's GPU MMIO recipient answers on the upstream SDK (merge doc 7.6.2). Pure, so it
// runs on either SDK generation.
#include "gpu_mmio_recipient.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace {
int failures = 0;
void check(bool condition, const char* name) {
  if (!condition) {
    std::cerr << "FAIL " << name << '\n';
    ++failures;
  }
}
}  // namespace

int main() {
  using namespace thps::gpu_mmio;
  // The addresses the upstream codegen types as GPU reads (codegen.mmio.json "matched") and their registers.
  check(RegisterIndex(kInterruptStatus) == 0x1951, "interrupt status is register 0x1951");
  check(RegisterIndex(kVCounter) == 0x194C, "V_COUNTER is register 0x194C");
  check(RegisterIndex(kViewportSize) == 0x1961, "viewport size is register 0x1961");
  check(kInterruptStatus - kGpuBlockBase < kGpuBlockSize && kVCounter - kGpuBlockBase < kGpuBlockSize &&
            kViewportSize - kGpuBlockBase < kGpuBlockSize,
        "the three reads are inside the GPU block upstream reserves");
  // The fork registered 0x7FD06544, which is not the handler's read and is outside the block.
  check(kForkRegisteredStatus != kInterruptStatus && kForkRegisteredStatus - kGpuBlockBase >= kGpuBlockSize,
        "the fork's registered word is not the status register");

  Inputs delivering{true, 1280, 720};
  Inputs idle{false, 1280, 720};
  // Bit 0 follows vblank delivery, exactly as the fork's ReadGraphicsInterruptStatus answered.
  check(ReadRegister(kInterruptStatus, delivering) == 1u, "status asserted while delivering");
  check(ReadRegister(kInterruptStatus, idle) == 0u, "status clear with no delivery");
  // V_COUNTER and the viewport are the emulated GPU's answers (fork GraphicsSystem::ReadRegister).
  check(ReadRegister(kVCounter, delivering) == 720u, "V_COUNTER is the display height");
  check(ReadRegister(kViewportSize, delivering) == ((1280u << 16) | 720u), "viewport is width << 16 | height");
  // Never a zero viewport for a real mode: sub_823BB560 traps (twllei) when VIEWPORT & 0xFFF is 0.
  check((ReadRegister(kViewportSize, delivering) & 0xFFFu) != 0u, "viewport height non-zero");
  // Clamped to the register's 12-bit fields.
  Inputs huge{true, 5000, 5000};
  check(ReadRegister(kVCounter, huge) == 0xFFFu, "V_COUNTER clamped to 0xFFF");
  check(ReadRegister(kViewportSize, huge) == ((0xFFFu << 16) | 0xFFFu), "viewport clamped to 0xFFF");
  // Every other register reads 0 (the title reads no other; writes are dropped by the recipient).
  check(ReadRegister(kGpuBlockBase + 0x0714, delivering) == 0u, "CP_RB_WPTR reads 0");
  check(ReadRegister(kGpuBlockBase, delivering) == 0u, "register 0 reads 0");
  // The register decode ignores the block base, as the emulated GPU's (addr & 0xFFFF) / 4 did.
  check(ReadRegister(0x7FC96544u, delivering) == 1u, "decode by (addr & 0xFFFF) / 4");
  if (failures == 0) std::cout << "gpu_mmio_recipient: all checks passed\n";
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
