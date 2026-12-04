#pragma once

#include <atomic>
#include <cstdint>

namespace thps8::main_iteration {

// Process shutdown outlives the SDK's 200 ms title-termination window. Only
// the accepted UI shutdown callback publishes this request. It is never reset
// for an in-process guest relaunch while old threads may still be alive.
class ProcessStopRequest {
public:
  void Request() noexcept { requested_.store(true, std::memory_order_release); }
  bool requested() const noexcept {
    return requested_.load(std::memory_order_acquire);
  }

private:
  std::atomic<bool> requested_{false};
};
inline ProcessStopRequest process_stop;

template <typename ThreadApi>
inline void CheckCurrentThreadTermination(const ProcessStopRequest &stop) {
  if (!ThreadApi::IsInThread())
    return;
  auto *const thread = ThreadApi::GetCurrentThread();
  if (!thread || !thread->is_guest_thread())
    return;
  if (stop.requested() && thread->is_running()) {
    // Same current-thread unwind used by SDK CheckTitleTermination. No remote
    // thread kill, fabricated return, or guest-context continuation after exit.
    thread->Exit(0);
    return;
  }
  ThreadApi::CheckTitleTermination();
}

// Exact dispatcher/group-completion backedges are supplied by the manifest
// mid-assembly hooks (82376208 and 821E6968; shutdown-job-drain.md).
// There are no guest register arguments, and the SDK's non-terminating path
// only reads thread/title state. In particular, preserve the preceding cmp's
// CR6 so the original conditional backedge remains authoritative.
template <typename ThreadApi>
inline void CheckJobDrainTermination(
    const ProcessStopRequest &stop = process_stop) {
  CheckCurrentThreadTermination<ThreadApi>(stop);
}

// SDK-independent adapter so exact-caller/thread/context/unwind behavior can
// be tested without launching the title. Production supplies
// XThread/PPCContext. This safe point is deliberately independent of
// experimental pacing flags.
template <typename ThreadApi, typename Context>
inline void CheckTermination(std::uint64_t caller, Context &context,
                             const ProcessStopRequest &stop = process_stop) {
  if (caller != 0x8222AB0C)
    return;
  const Context saved = context;
  // Both stop paths use the SDK's current-thread Exit unwind.
  // Never catch that unwind or turn it into an ordinary guest return.
  CheckCurrentThreadTermination<ThreadApi>(stop);
  context = saved;
}

} // namespace thps8::main_iteration
