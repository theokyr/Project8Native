// The ring, for the "PM4 = 0" gate.
//
// "PM4 = 0" rested on an argument: with no GPU plugin there is no command processor, so nothing consumes the
// ring. That is not a measurement. The title still builds packets in guest memory - `sub_823A1F28` runs its
// body, because suppressing it entirely drained the class pools and the resource lookup then returned the null
// the frame loop dereferenced - so the only honest number is whether the **ring write pointer advances**.
//
// `VdInitializeRingBuffer` gives the ring's guest pointer and size; `VdEnableRingBufferRPtrWriteBack` gives the
// address the command processor writes the consumed position to. Both are recorded by overrides in
// `title_state_link_override.cpp` (the SDK's no-plugin handlers are no-ops, so nothing else observes them).
// This header carries the recorded state and the sampler, so the per-second tick summary - which lives in
// `interrupt_dpc.h` - can report progress without a second copy of the globals.
//
// A static header, not a cvar: a cvar defined in a header included twice collides on its `FLAGS_..._storage_`.
#ifndef THPS_NATIVE_RING_REGISTRATION_H_
#define THPS_NATIVE_RING_REGISTRATION_H_

#include <atomic>
#include <cstdint>

#include <rex/runtime.h>

namespace thps::ring {

struct Registration {
  std::atomic<std::uint32_t> base{0};
  std::atomic<std::uint32_t> size_log2{0};
  std::atomic<std::uint32_t> write_back{0};
  std::atomic<std::uint32_t> write_back_size_log2{0};
};

inline Registration& Instance() {
  static Registration registration;
  return registration;
}

// The gate's own counter: how many times the guest's ring write pointer has been observed to change, and the
// largest number of dwords it ever advanced by. A title that builds no PM4 leaves both at zero even though the
// packet-writing function ran.
struct Progress {
  std::uint32_t last_write_pointer = 0;
  std::uint64_t advances = 0;
  std::uint32_t total_dwords = 0;
  std::uint32_t max_step = 0;
  bool sampled_once = false;
};

inline Progress& Ledger() {
  static Progress progress;
  return progress;
}

inline std::uint32_t ReadGuest32(std::uint32_t address) {
  auto* runtime = rex::Runtime::instance();
  if (runtime == nullptr || runtime->memory() == nullptr) return 0;
  const auto* p = runtime->memory()->TranslateVirtual<const std::uint8_t*>(address);
  if (p == nullptr) return 0;
  return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
         std::uint32_t(p[3]);
}

// Samples the write-back word and folds any change into the ledger. With no GPU emulation the word is written by
// the command processor, so with no command processor it must never move; a non-zero advance is a real PM4 write
// and belongs in the gate's evidence, not in a comment.
inline void Sample() {
  const std::uint32_t write_back = Instance().write_back.load(std::memory_order_acquire);
  if (write_back == 0) return;
  const std::uint32_t value = ReadGuest32(write_back);
  Progress& ledger = Ledger();
  if (!ledger.sampled_once) {
    ledger.sampled_once = true;
    ledger.last_write_pointer = value;
    return;
  }
  if (value == ledger.last_write_pointer) return;
  // The ring wraps, so a change is measured as an unsigned step in dwords rather than a delta.
  const std::uint32_t step = value - ledger.last_write_pointer;
  ++ledger.advances;
  ledger.total_dwords += step;
  if (step > ledger.max_step) ledger.max_step = step;
  ledger.last_write_pointer = value;
}

}  // namespace thps::ring

#endif  // THPS_NATIVE_RING_REGISTRATION_H_
