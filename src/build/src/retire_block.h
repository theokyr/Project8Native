#pragma once
#include <time.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

// The retirement block: the handshake between the worker's render body (sub_8234E200) and the main thread's ring wait
// (sub_8235DF50, guest_ring_wait.h). It lives in the SDK's system heap, and its wake-up is a guest KEVENT that the kernel layer
// maps to a native event. The worker sets the event through xeKeSetEvent, and the main thread waits on it through
// xeKeWaitForSingleObject, so both sides use the kernel's own dispatch rather than a host lock.

#include <atomic>
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/kernel/xboxkrnl/threading.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/xevent.h>
#include <rex/system/xthread.h>

extern std::atomic<std::uint64_t> g_thps_job_pulses;   // the job submit pulses (title_replacement_hooks.cpp, sub_821E6590)

namespace thps::ring_wait {

// The render gate's guest byte: the body walks only while it is set (sub_8234E200).
inline constexpr std::uint32_t kRenderGate = 0x827F0000u;

struct RetireBlock {
  // Host-side counts. Only the worker writes them and only the main thread reads them; the KEVENT's set and wait order the two.
  std::uint32_t started = 0;    // worker iterations begun
  std::uint32_t completed = 0;  // worker iterations finished
  rex::system::X_KEVENT event;  // guest-format dispatch object
};

// The block, allocated once from the SDK's system heap. The kernel object is created as KeInitializeEvent creates one: the
// header is set (synchronisation event, unsignalled) and the kernel layer maps it to a native XEvent.
inline RetireBlock* Block() {
  static RetireBlock* block = [] {
    auto* runtime = rex::Runtime::instance();
    const std::uint32_t guest = runtime->memory()->SystemHeapAlloc(sizeof(RetireBlock), 16);
    auto* created = runtime->memory()->TranslateVirtual<RetireBlock*>(guest);
    std::memset(created, 0, sizeof(RetireBlock));
    created->event.header.type = 1;  // SynchronizationEvent: auto-reset, one waiter released per set
    created->event.header.signal_state = 0;
#if defined(THPS_P8_SDK_UPSTREAM)
    // Upstream's object table creates the native event from the dispatch header on the first KeSetEvent /
    // KeWaitForSingleObject at this address (ObjectTable::Resolve), as KeInitializeEvent's guest object does.
#else
    rex::system::XObject::GetNativeObject<rex::system::XEvent>(runtime->kernel_state(), &created->event, 1);
#endif
    return created;
  }();
  return block;
}

inline void NoteIterationStarted() { ++Block()->started; }

// Measurement (worker.csv main_prod_ms / main_cpu_ms / main_pulses): the main thread's last production, from its release to its next ring
// wait - the wall time, its own CPU over it, and the job submits it pulsed (g_thps_job_pulses, the sub_821E6590 hook). A worker row reads
// the latest finished one (main-thread-investigation-2026-10-28.md).
inline std::atomic<std::uint64_t> g_main_prod_ns{0}, g_main_prod_cpu_ns{0}, g_main_prod_pulses{0};
inline std::uint64_t g_main_release_ns = 0, g_main_release_cpu_ns = 0, g_main_release_pulses = 0;   // main thread only
inline std::uint64_t MainThreadCpuNs() {
  timespec ts{};
  ::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return std::uint64_t(ts.tv_sec) * 1'000'000'000ull + std::uint64_t(ts.tv_nsec);
}
inline std::uint64_t MainSteadyNs() {
  return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
// guest_main_publish_wait_us (native_runtime_core.cpp, late-ticks-census-2026-10-30.md): whether main is between its release and its next
// ring wait (it has not yet published the frame it was released for), and the worker completion count it was released at. Written by the
// main thread, read by the render worker at the end of an iteration; the worker waits on g_publish_cv while main is late.
inline std::atomic<bool> g_main_producing{false};
inline std::atomic<std::uint32_t> g_main_release_completed{0};
inline std::atomic<bool> g_publish_waiter{false};
inline std::mutex g_publish_mutex;
inline std::condition_variable g_publish_cv;
inline void NoteMainReleased() {
  g_main_release_ns = MainSteadyNs();
  g_main_release_cpu_ns = MainThreadCpuNs();
  g_main_release_pulses = g_thps_job_pulses.load(std::memory_order_relaxed);
  g_main_release_completed.store(Block()->completed, std::memory_order_relaxed);
  g_main_producing.store(true, std::memory_order_seq_cst);
}
inline void NoteMainProductionEnd() {
  if (g_main_producing.load(std::memory_order_relaxed)) {
    g_main_producing.store(false, std::memory_order_seq_cst);
    // Order the wake after a waiter's predicate check: it holds the mutex from that check until it sleeps.
    if (g_publish_waiter.load(std::memory_order_seq_cst)) {
      { std::lock_guard lock(g_publish_mutex); }
      g_publish_cv.notify_all();
    }
  }
  if (g_main_release_ns == 0) return;
  g_main_prod_ns.store(MainSteadyNs() - g_main_release_ns, std::memory_order_relaxed);
  g_main_prod_cpu_ns.store(MainThreadCpuNs() - g_main_release_cpu_ns, std::memory_order_relaxed);
  g_main_prod_pulses.store(g_thps_job_pulses.load(std::memory_order_relaxed) - g_main_release_pulses, std::memory_order_relaxed);
  g_main_release_ns = 0;
}
// guest_main_publish_wait_on=1 (window-stalls-2026-10-30.md): the word the next iteration adopts. sub_8235C798 stores the built list at
// queue+96 (0x8235C8B4, inside the queue's critical section) and the worker's frame start (sub_8234E020 > sub_8235A888) moves it to +100
// and clears it, so a non-zero word is a frame the next iteration will walk. Main reaches its ring wait (sub_8235DF50, where
// NoteMainProductionEnd fires) only after the rest of sub_8235C798, sub_823602F8's timers, sub_82200858 and sub_822F1E00.
inline constexpr std::uint32_t kRenderListPublished = 0x827EB030u + 96u;
inline bool RenderListPublished(const std::uint8_t* base) {
  return reinterpret_cast<const volatile std::uint32_t*>(base + kRenderListPublished)[0] != 0u;
}
// Main thread, right after that store (the ThpsP8RenderHandoffListCommit mid-asm hook): wake a worker waiting for the publish. The fence
// pairs with the waiter's: either it sees the stored word, or this sees its flag.
inline void NoteMainPublished() {
  std::atomic_thread_fence(std::memory_order_seq_cst);
  if (g_publish_waiter.load(std::memory_order_seq_cst)) {
    { std::lock_guard lock(g_publish_mutex); }
    g_publish_cv.notify_all();
  }
}
inline void NoteIterationCompleted() {
  ++Block()->completed;
  rex::kernel::xboxkrnl::xeKeSetEvent(&Block()->event, 1, 0);
}

REXCVAR_DECLARE(bool, guest_ring_wait_trace);

// Trace one retirement decision: the guest thread that made it, the guest caller and the iteration counts. Off by default.
// The first 64 decisions, then every 1024th, are logged, so a stall cannot fill the log.
inline void TraceHandshake(const char* where, std::uint32_t site, std::uint32_t released) {
  if (!REXCVAR_GET(guest_ring_wait_trace)) return;
  static std::atomic<std::uint64_t> seen{0};
  const std::uint64_t n = seen.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n > 64 && (n & 0x3FF) != 0) return;
  auto* thread = rex::system::XThread::GetCurrentThread();
  const RetireBlock* block = Block();
  REXLOG_INFO("retire-trace #{} {}: guest={:08X} site={:08X} started={} completed={} released={}", n, where,
              thread ? thread->thread_id() : 0u, site, block->started, block->completed, released);
}

}  // namespace thps::ring_wait
