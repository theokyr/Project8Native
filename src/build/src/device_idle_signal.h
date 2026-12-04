// The device idleness signal, shared between the device poll and the delivery thread.
//
// The poll (`sub_823BF8B0`) returns "nothing outstanding" between device operations, and with its body now
// running that status is truthful. The delivery thread uses it as a scheduling gate: an interrupt is delivered
// only while the guest is between device operations, so it cannot enter a structure the guest is working on.
//
// A plain header with no cvars, because the cvar-bearing `interrupt_dpc.h` can only live in one translation unit.
#pragma once

#include <atomic>
#include <cstdint>

namespace thps::device_idle {

inline std::atomic<std::uint32_t> generation{0};

inline void NoteIdle() { generation.fetch_add(1, std::memory_order_release); }
inline std::uint32_t Snapshot() { return generation.load(std::memory_order_acquire); }

}  // namespace thps::device_idle
