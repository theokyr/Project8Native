#pragma once

// Build-only diagnosis of V990's disposal / CPU-consumer overlap and an opt-in
// owner-retirement experiment. Journal slots contain copied values; retrieval
// does not follow guest pointers. Slot writes never allocate, wait or wrap.
#if defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
#include <atomic>
#include <cstdint>
#include "resource_retirement_barrier.h"

namespace thps::retirement_trace {
enum class Op : std::uint32_t {
  JobPublished = 1, ListPublished, ListTakeBegin, JobRead, JobConsumed,
  DiscardBegin, DiscardEnd, DropBegin, DropEnd, Ready,
  DisposeBegin, DisposeEnd, ConsumerBegin, ConsumerEnd, ListTakeCommit,
  PhaseBegin, PhaseEnd, Deferred,
  AssetRegion, AssetReady, LastOwnerCpuUse, ScanInvalid, CommandRejected,
};
struct Event {
  std::atomic<std::uint64_t> committed{0};
  std::uint32_t op{}, sp{}, a{}, b{}, c{}, d{};
};
inline constexpr std::uint64_t kCapacity = 131072;
struct Journal {
  std::atomic<std::uint64_t> reserved{0};
  Event events[kCapacity];
};
extern Journal journal;
extern CpuRetirementBarrier barrier;
void Record(Op op, std::uint32_t sp, std::uint32_t a = 0,
            std::uint32_t b = 0, std::uint32_t c = 0,
            std::uint32_t d = 0) noexcept;
}  // namespace thps::retirement_trace
#endif
