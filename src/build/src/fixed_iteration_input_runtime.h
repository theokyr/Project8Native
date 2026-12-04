#pragma once

#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "fixed_iteration_runtime.h"
#include "fixed_iteration_input_replay.h"
#include <rex/input/input.h>
#include <rex/memory.h>
#include <rex/system/thread_state.h>
#include <cstring>
#include <limits>

namespace thps8::fixed_iteration {
static_assert(sizeof(rex::input::X_INPUT_STATE) ==
              sizeof(input::ObservedIterationInputCache::Packet));

// These are the three observed direct callers of the common retail wrapper,
// not an assertion that all future modules/indirect callers are classified.
inline bool ClassifiedInputCaller(std::uint64_t caller) noexcept {
  return caller == 0x823A643C || caller == 0x823A6258 || caller == 0x823A6BC8;
}

inline std::uint8_t* CheckedInputPacket(std::uint32_t address) {
  constexpr std::uint32_t size =
      sizeof(input::ObservedIterationInputCache::Packet);
  if (!address || address > std::numeric_limits<std::uint32_t>::max() -
                               (size - 1)) return nullptr;
  auto* const thread = rex::runtime::ThreadState::Get();
  auto* const memory = thread ? thread->memory() : nullptr;
  if (!memory) return nullptr;
  auto* const heap = memory->LookupHeap(address);
  if (!heap) return nullptr;
  const auto access = heap->QueryRangeAccess(address, address + size - 1);
  if (access != rex::memory::PageAccess::kReadWrite &&
      access != rex::memory::PageAccess::kExecuteReadWrite) return nullptr;
  return memory->TranslateVirtual<std::uint8_t*>(address);
}

template <typename Original>
inline void PollObservedInput(PPCContext& context, std::uint8_t* base,
                              Original original) {
  const auto token = state.input_token;
  auto* const thread = rex::system::XThread::IsInThread()
      ? rex::system::XThread::GetCurrentThread() : nullptr;
  const auto user = context.r3.u32;
  const auto destination = context.r4.u32;
  if (!REXCVAR_GET(observed_iteration_input_cache) || state.disabled ||
      state.depth || !thread || !thread->is_guest_thread() ||
      reinterpret_cast<std::uintptr_t>(thread) != token.owner ||
      !token.iteration || owner.load() != token.owner ||
      state.ticket.iteration != token.iteration || !state.ticket.serial ||
      user >= 4 || !ClassifiedInputCaller(context.lr)) {
    ++state.input_bypasses;
    original(context, base);
    return;
  }
  // ANY_USER aliases intentionally take the SDK path, preserving its mapping.
  // An invalid destination also takes the original path: this experiment must
  // not manufacture a successful return for a call the SDK would fault on.
  auto* packet_memory = destination ? CheckedInputPacket(destination) : nullptr;
  if (destination && !packet_memory) {
    ++state.input_bypasses;
    original(context, base);
    return;
  }
  input::ObservedIterationInputCache::Result result;
  if (state.inputs.Lookup(token, user, &result)) {
    input::ReplayObservedInput(context, packet_memory, result);
    ++state.input_hits;
    return;
  }

  // A guest termination/unwind cannot leave a reusable partially sampled
  // iteration. Do not catch or translate the SDK's unwind exception.
  struct UnwindGuard {
    bool returned = false;
    ~UnwindGuard() {
      if (!returned) { state.disabled = true; RetireInput(); }
    }
  } guard;
  original(context, base);
  guard.returned = true;
  input::ObservedIterationInputCache::Packet packet{};
  const auto status = context.r3.u32;
  // A successful null query produces no packet. It remains uncached until a
  // real packet is sampled; failure statuses can be cached without any write.
  if (status == 0) {
    packet_memory = destination ? CheckedInputPacket(destination) : nullptr;
    if (!packet_memory) { ++state.input_bypasses; return; }
    std::memcpy(packet.data(), packet_memory, packet.size());
  }
  if (state.inputs.StoreFirst(token, user, status, status == 0 ? &packet : nullptr))
    ++state.input_samples;
}
}  // namespace thps8::fixed_iteration
#endif
