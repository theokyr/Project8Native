// A host-side PC sampler for the title's main thread, and a delay census.
//
// The kernel wait census found only four objects in 120 s, so the main game thread is not blocked in a
// kernel wait - it is spinning, sleeping, or looping in game or script code. This answers which, without a
// debugger (whose timing changes the answer): a host thread samples the guest program counter every 10 ms
// through the ThreadState the main thread already owns, histograms it, and reports the top entries. A
// separate counter records KeDelayExecutionThread calls and their callers, so "sleeping" is measured rather
// than assumed.
//
// The main thread's ThreadState is captured from a hook that provably runs on it - the present path - and
// the PC is read from the PPCContext the runtime keeps for that thread.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/thread_state.h>

namespace thps::live_sampler {

inline std::atomic<std::uint64_t> g_main_context{0};
inline std::mutex g_pc_mutex;
inline std::map<std::uint32_t, std::uint32_t> g_pc_histogram;
inline std::atomic<std::uint32_t> g_delay_calls{0};
inline std::mutex g_delay_mutex;
inline std::vector<std::array<std::uint32_t, 2>> g_delay_callers;
inline std::atomic<bool> g_started{false};
// Defined where `REXCVAR_GET` can name the cvar; read lazily so a value parsed from the command line after
// static initialisation is still seen.
bool Wanted();

// Called from a hook that runs on the main thread.
inline void NoteMainThreadContext() {
  static std::atomic<bool> captured{false};
  if (!Wanted()) return;
  if (captured.exchange(true)) return;
  if (auto* thread = rex::runtime::ThreadState::Get(); thread != nullptr) {
    g_main_context.store(reinterpret_cast<std::uint64_t>(thread->context()),
                         std::memory_order_release);
  }
}

inline void NoteDelay(std::uint32_t caller) {
  g_delay_calls.fetch_add(1, std::memory_order_relaxed);
  std::lock_guard lock(g_delay_mutex);
  for (auto& entry : g_delay_callers) {
    if (entry[0] == caller) {
      entry[1] += 1;
      return;
    }
  }
  if (g_delay_callers.size() < 16) {
    g_delay_callers.push_back({caller, 1});
  }
}

inline void Start() {
  if (!Wanted()) return;
  if (g_started.exchange(true)) return;
  std::thread([] {
    REXLOG_INFO("pc sampler: started (10 ms interval, 120 s)");
    for (int i = 0; i < 12000; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      const std::uint64_t address = g_main_context.load(std::memory_order_acquire);
      if (address == 0) continue;
      const auto* context = reinterpret_cast<const PPCContext*>(address);
      // Recompiled code has no program counter, so the sampler records the link register (the guest's
      // return address, i.e. the call site it is inside) and folds in the stack pointer, which says
      // whether the thread sits at a stable depth in one loop or is descending through calls.
      const std::uint32_t lr = static_cast<std::uint32_t>(context->lr);
      const std::uint32_t stack = context->r1.u32 & 0xFFFF0000u;
      std::lock_guard lock(g_pc_mutex);
      g_pc_histogram[(lr & 0x0FFFFFFCu) | (stack >> 28)] += 1;
    }
    std::vector<std::pair<std::uint32_t, std::uint32_t>> top;
    {
      std::lock_guard lock(g_pc_mutex);
      top.assign(g_pc_histogram.begin(), g_pc_histogram.end());
      REXLOG_INFO("pc sampler: {} distinct PCs, {} KeDelayExecutionThread calls", top.size(),
                  g_delay_calls.load(std::memory_order_relaxed));
    }
    std::sort(top.begin(), top.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });
    for (std::size_t i = 0; i < top.size() && i < 20; ++i) {
      REXLOG_INFO("  lr {:08X} (stack hi bits {}): {} samples", top[i].first & 0x0FFFFFFCu,
                  (top[i].first >> 28) & 0xF, top[i].second);
    }
    {
      std::lock_guard lock(g_delay_mutex);
      for (const auto& entry : g_delay_callers) {
        REXLOG_INFO("  KeDelayExecutionThread caller {:08X}: {} calls", entry[0], entry[1]);
      }
    }
    REXLOG_INFO("pc sampler: stopped");
  }).detach();
}

}  // namespace thps::live_sampler
