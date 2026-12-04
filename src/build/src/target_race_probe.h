// Does another thread change a render job's target while the worker draws that job? (native_target_race_probe, diagnostic)
//
// The cretepark-load fault (ab555is3-base-1, 2026-11-05): read of guest 0x24 at lr 0x823BB018 on the render worker (F80000C0). The site
// is the prologue of `sub_823BB010` (Clear's body): with no colour target bound (device+12168 zero) it falls back to the depth target
// (device+12184) and reads `[depth+36]`; both were zero. The job's pass `sub_8234AE60` (called by the consumer `sub_8235CBC0` for each
// job) binds `*(job+308)`'s colour `+16` and depth `+20` through `sub_8236F7F0`, then clears with flags 0x30 when it has no colour.
// The target is a 60-byte block `sub_8234AD38` (the job's vtable +4) allocates, zeroes (`sub_8236F428`), stores into `job+308` and only
// then fills (`sub_8236F578`: +16 after the first surface, +20 after the last). `sub_8234ADA8` (vtable +8) puts it on the deferred free
// list (`sub_8236F3B8`) and zeroes +308; `sub_8236FAA8` frees that list. So the fault's state - a target with neither surface - is a
// target between its allocation and its fill, seen by a pass that ran while another thread was building it.
//
// The probe records each create / release / flush and each job pass in the flight recorder, and at each pass checks whether another
// thread is changing that job's target right now (phase 0) or has changed it since the walk in progress began (phase 1). The first of
// each, and the first pass that meets a target with no surfaces, dump the recorder. Off: no cost beyond the cvar read.
#pragma once

#include <format>
#include <atomic>
#include <chrono>
#include <thread>
#include <cstdint>
#include <mutex>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/thread.h>

#include "flight_recorder.h"
#include "render_pass_manager.h"
#include "render_walk_state.h"

REXCVAR_DEFINE_BOOL(native_target_race_probe, false, "Native",
                    "Diagnostic: record render-job target creates / releases (sub_8234AD38 / sub_8234ADA8) and each job pass (sub_8234AE60) in the "
                    "flight recorder, and log a pass that runs while, or in the same walk after, another thread changed that job's target (the "
                    "cretepark-load fault: read of guest 0x24 at lr 0x823BB018).");

REXCVAR_DEFINE_BOOL(native_target_free_after_walk, false, "Native",
                    "The render worker's deferred free of released render-job targets (sub_8236FAA8, at the end of its present step) waits while a "
                    "job list the worker can still walk - the adopted one at manager+100, which the next iteration walks again when main has not "
                    "published a newer one, or the published one at +96 - holds one of them: the free zeroes the target's surfaces (sub_8236F458), "
                    "and a walk through it cleared with no colour or depth target bound (read of guest 0x24 at lr 0x823BB018, the cretepark load, "
                    "ab555is3-base-1). The free runs at the first flush after a newer list is adopted.");
REXCVAR_DEFINE_BOOL(native_target_race_publish_delay_always, false, "Native",
                    "Diagnostic (fault B's reproducer, fault-b-untaken-list-2026-11-06.md): native_target_race_publish_delay_ms delays every "
                    "publish, not only those with released targets pending: main slower than a vblank, so the worker counts iterations with "
                    "nothing to walk, the completions guest_ring_wait_await_take does not trust.");
REXCVAR_DEFINE_UINT32(native_target_race_flush_delay_ms, 0, "Native",
                      "Diagnostic (fault B's reproducer, fault-b-untaken-list-2026-11-06.md): the render worker sleeps this long before its "
                      "deferred target free (sub_8236FAA8, the end of its present step) while main's latest render list waits untaken "
                      "(manager+96) - a slow load-screen present - so a main thread released before that take reaches its next frame's "
                      "target releases (SetScreenMode at a zone entry) before the free. 0 is off.");
REXCVAR_DEFINE_UINT32(native_target_race_walk_delay_ms, 0, "Native",
                      "Diagnostic (fault B's reproducer): the render worker sleeps this long at the start of each walk (sub_8235CBC0), so a main "
                      "thread released early is inside its next frame while the worker still walks the previous one. 0 is off.");
REXCVAR_DEFINE_UINT32(native_target_race_publish_delay_ms, 0, "Native",
                      "Diagnostic (the reproducer of the fault native_target_free_after_walk closes): the main thread sleeps this long before it "
                      "publishes a render list (sub_8235C798) while released targets wait on the deferred free list, i.e. right after a sweep released "
                      "them, so the worker flushes and walks its old list again before the new one arrives. 0 is off.");

namespace thps::target_race {

inline constexpr std::uint32_t kFreeList = 0x82800000u + 2504u;   // sub_8236F3B8 pushes a released target here (+56 links), sub_8236FAA8 frees

struct Change {
  std::atomic<std::uint32_t> job{0}, tid{0}, kind{0}, lr{0}, target{0};
  std::atomic<std::uint64_t> ns{0};
};
inline constexpr std::uint32_t kChanges = 1024;
inline Change g_changes[kChanges];
inline std::atomic<std::uint32_t> g_live[8];   // jobs whose target a thread is changing now
inline std::atomic<std::uint64_t> g_creates{0}, g_releases{0}, g_flushes{0}, g_begins{0}, g_live_races{0}, g_walk_races{0}, g_zero{0},
    g_null{0};

// Targets the deferred free list freed (sub_8236FAA8 -> sub_8236F458 zeroes +16..+48, then the heap free), until a create hands the
// address out again: a pass that meets one draws through a freed target.
struct Freed {
  std::atomic<std::uint32_t> target{0}, tid{0};
  std::atomic<std::uint64_t> ns{0};
};
inline Freed g_freed[kChanges];
inline Freed& FreedSlot(std::uint32_t target) { return g_freed[((target >> 2) * 2654435761u) >> 22]; }
inline std::atomic<std::uint64_t> g_flush_calls{0}, g_flush_in_walk{0}, g_freed_passes{0}, g_pending_refs{0}, g_current_refs{0}, g_deferred{0}, g_delays{0};
// How many jobs of the list at manager+offset (published +96, adopted +100; nodes linked by +4) hold `target` at +308.
inline std::uint32_t ListRefs(std::uint8_t* base, std::uint32_t manager, std::uint32_t offset, std::uint32_t target) {
  if (manager == 0) return 0;
  std::uint32_t refs = 0, n = 0;
  for (std::uint32_t job = REX_LOAD_U32(manager + offset); job != 0 && n < 1024; job = REX_LOAD_U32(job + 4), ++n)
    if (thps::flight::Plausible(job) && REX_LOAD_U32(job + 308) == target) ++refs;
  return refs;
}

inline Change& Slot(std::uint32_t job) { return g_changes[((job >> 2) * 2654435761u) >> 22]; }
inline std::uint32_t Tid() { return static_cast<std::uint32_t>(rex::thread::current_thread_id()); }

struct Live {
  int index = -1;
  explicit Live(std::uint32_t job) {
    for (int i = 0; i < 8; ++i) {
      std::uint32_t expected = 0;
      if (g_live[i].compare_exchange_strong(expected, job, std::memory_order_acq_rel)) {
        index = i;
        return;
      }
    }
  }
  ~Live() {
    if (index >= 0) g_live[index].store(0, std::memory_order_release);
  }
};

inline void NoteChange(std::uint32_t job, std::uint32_t kind, std::uint32_t target, std::uint32_t lr) {
  Change& c = Slot(job);
  c.job.store(job, std::memory_order_relaxed);
  c.tid.store(Tid(), std::memory_order_relaxed);
  c.kind.store(kind, std::memory_order_relaxed);
  c.lr.store(lr, std::memory_order_relaxed);
  c.target.store(target, std::memory_order_relaxed);
  c.ns.store(thps::flight::NowNs(), std::memory_order_release);
}

inline bool Bounded(std::uint64_t n) { return n <= 16 || (n & (n - 1)) == 0; }

inline void Summary(const char* why) {
  REXLOG_INFO("target race probe ({}): creates={} releases={} flush_calls={} flushes={} flushes_in_walk={} passes={} live_races={} "
              "walk_races={} freed_passes={} pending_refs={} adopted_refs={} deferred={} delays={} zero_targets={} null_targets={}",
              why, g_creates.load(), g_releases.load(), g_flush_calls.load(), g_flushes.load(), g_flush_in_walk.load(), g_begins.load(),
              g_live_races.load(), g_walk_races.load(), g_freed_passes.load(), g_pending_refs.load(), g_current_refs.load(), g_deferred.load(), g_delays.load(), g_zero.load(),
              g_null.load());
}

// At a job's pass, on the worker, before the body.
inline void CheckPass(std::uint32_t job, std::uint32_t lr, std::uint8_t* base) {
  const std::uint32_t target = job != 0 ? REX_LOAD_U32(job + 308) : 0u;
  const std::uint32_t flags = target != 0 ? REX_LOAD_U32(target + 12) : 0u;
  const std::uint32_t colour = target != 0 ? REX_LOAD_U32(target + 16) : 0u;
  const std::uint32_t depth = target != 0 ? REX_LOAD_U32(target + 20) : 0u;
  thps::flight::Note(thps::flight::kJobBegin, 0, job, target, colour, depth);
  const std::uint64_t passes = g_begins.fetch_add(1, std::memory_order_relaxed) + 1;
  const std::uint32_t me = Tid();
  bool live = false;
  for (auto& slot : g_live)
    if (slot.load(std::memory_order_acquire) == job) live = true;
  const Change& c = Slot(job);
  const std::uint64_t walk_ns = thps::render_walk::Get().begin_ns.load(std::memory_order_relaxed);
  const std::uint64_t change_ns = c.ns.load(std::memory_order_acquire);
  const bool in_walk = c.job.load(std::memory_order_relaxed) == job && c.tid.load(std::memory_order_relaxed) != me && change_ns >= walk_ns;
  if (live || in_walk) {
    const std::uint64_t n = (live ? g_live_races : g_walk_races).fetch_add(1, std::memory_order_relaxed) + 1;
    thps::flight::Note(thps::flight::kTargetRace, live ? 0 : 1, job, target, c.tid.load(std::memory_order_relaxed), c.kind.load(std::memory_order_relaxed));
    if (Bounded(n))
      REXLOG_WARN("target race probe: {} #{} job={:08X} target={:08X} flags={:08X} colour={:08X} depth={:08X} pass_lr={:08X} | last change: "
                  "{} by thread {:08X} lr={:08X} target={:08X} {:.3f} ms after the walk began, {:.3f} ms before this pass",
                  live ? "LIVE (the target is being changed now)" : "IN-WALK (changed since the walk began)", n, job, target, flags, colour,
                  depth, lr, c.kind.load() == 1 ? "create" : "release", c.tid.load(), c.lr.load(), c.target.load(),
                  double(std::int64_t(change_ns - walk_ns)) / 1e6, double(std::int64_t(thps::flight::NowNs() - change_ns)) / 1e6);
    if (n == 1) thps::flight::Dump(live ? "target race: live" : "target race: in walk", 1500);
  }
  if (target != 0) {
    const Freed& f = FreedSlot(target);
    if (f.target.load(std::memory_order_acquire) == target) {
      const std::uint64_t n = g_freed_passes.fetch_add(1, std::memory_order_relaxed) + 1;
      const std::uint64_t freed_ns = f.ns.load(std::memory_order_relaxed);
      thps::flight::Note(thps::flight::kTargetRace, 2, job, target, f.tid.load(std::memory_order_relaxed), colour);
      if (Bounded(n))
        REXLOG_WARN("target race probe: FREED #{} job={:08X} begins its pass through target {:08X} freed by thread {:08X} {:.3f} ms ago "
                    "({:.3f} ms after the walk began); colour={:08X} depth={:08X} flags={:08X}",
                    n, job, target, f.tid.load(), double(std::int64_t(thps::flight::NowNs() - freed_ns)) / 1e6,
                    double(std::int64_t(freed_ns - walk_ns)) / 1e6, colour, depth, flags);
      if (n == 1) thps::flight::Dump("target race: pass through a freed target", 1500);
    }
  }
  if (target == 0 || ((flags & 1u) == 0 && colour == 0 && depth == 0)) {
    const std::uint64_t n = (target == 0 ? g_null : g_zero).fetch_add(1, std::memory_order_relaxed) + 1;
    if (Bounded(n))
      REXLOG_WARN("target race probe: job={:08X} begins its pass with {} (flags={:08X}) #{}; last change {} by thread {:08X} lr={:08X}", job,
                  target == 0 ? "no target" : "a target with no surfaces", flags, n, c.kind.load() == 1 ? "create" : "release", c.tid.load(),
                  c.lr.load());
    if (n == 1) {
      Summary("bad target");
      thps::flight::Dump(target == 0 ? "job pass: no target" : "job pass: target with no surfaces", 1500);
    }
  }
  if ((passes & 0xFFFFu) == 0) Summary("periodic");
}

// native_target_race_publish_delay_ms, on the main thread before a render list is published.
inline void BeforePublish(std::uint8_t* base) {
  const std::uint32_t ms = REXCVAR_GET(native_target_race_publish_delay_ms);
  if (ms == 0 || (REX_LOAD_U32(kFreeList) == 0 && !REXCVAR_GET(native_target_race_publish_delay_always))) return;
  const std::uint64_t n = g_delays.fetch_add(1, std::memory_order_relaxed) + 1;
  if (Bounded(n)) REXLOG_INFO("target race reproducer: publish delayed {} ms with released targets pending (#{})", ms, n);
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// The jobs of the walk in progress (native_target_race_probe): main claiming one of them into its next frame is the arena overwrite of fault
// B's second form (a job's vtable read as zero, lr 0x8235CE9C) - main released while the worker still walks the slot it builds into.
inline constexpr std::uint32_t kWalkJobs = 64;
inline std::atomic<std::uint32_t> g_walk_jobs[kWalkJobs];
inline std::atomic<std::uint32_t> g_walk_count{0};
inline std::atomic<std::uint64_t> g_overwrites{0}, g_walk_delays{0};

inline void WalkBegin(std::uint8_t* base, std::uint32_t manager) {
  if (REXCVAR_GET(native_target_race_probe) && manager != 0) {
    std::uint32_t n = 0;
    for (std::uint32_t job = REX_LOAD_U32(manager + 100); job != 0 && n < kWalkJobs; job = REX_LOAD_U32(job + 4))
      g_walk_jobs[n++].store(job, std::memory_order_relaxed);
    g_walk_count.store(n, std::memory_order_release);
  }
  if (const std::uint32_t ms = REXCVAR_GET(native_target_race_walk_delay_ms); ms != 0) {
    const std::uint64_t n = g_walk_delays.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 1) REXLOG_INFO("target race reproducer: every walk delayed {} ms", ms);
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
  }
}
inline void WalkEnd() { g_walk_count.store(0, std::memory_order_release); }

// Main, after sub_8235C590 linked a new job into the frame it builds (manager+92).
inline void NoteClaim(std::uint8_t* base, std::uint32_t manager) {
  if (!REXCVAR_GET(native_target_race_probe) || manager == 0) return;
  const std::uint32_t job = REX_LOAD_U32(manager + 92);
  const std::uint32_t n = g_walk_count.load(std::memory_order_acquire);
  for (std::uint32_t i = 0; i < n; ++i) {
    if (g_walk_jobs[i].load(std::memory_order_relaxed) != job) continue;
    const std::uint64_t k = g_overwrites.fetch_add(1, std::memory_order_relaxed) + 1;
    thps::flight::Note(thps::flight::kTargetRace, 3, job, manager, i, n);
    if (Bounded(k))
      REXLOG_WARN("target race probe: OVERWRITE #{}: main claimed job {:08X} into its next frame while the worker walks it ({} of {} jobs); "
                  "published={:08X} adopted={:08X}", k, job, i, n, REX_LOAD_U32(manager + 96), REX_LOAD_U32(manager + 100));
    if (k == 1) thps::flight::Dump("target race: main claims into the walked arena slot", 1500);
    return;
  }
}

}  // namespace thps::target_race

// The clear with nothing bound (fault B's first form), caught before the body reads [0 + 36]: who called it, the job the consumer is on
// (manager+104), that job's target (its words, whether it is on the deferred free list or was freed), the active snapshot's back buffer
// (state+2800 / +2804, what a target with flags bit 0 binds) and main's and the staging copy's, then the flight recorder. The clear still
// runs (and faults): this names the state, it does not hide it.
namespace thps::target_race {
inline void BeforeClear(std::uint8_t* base, std::uint32_t device, std::uint32_t rects, std::uint32_t flags, std::uint32_t lr) {
  if (rects != 0 || device == 0 || REX_LOAD_U32(device + 12168) != 0 || REX_LOAD_U32(device + 12184) != 0) return;
  static std::atomic<std::uint32_t> seen{0};
  const std::uint32_t n = seen.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n > 4) return;
  const std::uint32_t manager = 0x827EB030u;
  const std::uint32_t job = REX_LOAD_U32(manager + 104);
  const std::uint32_t target = thps::flight::Plausible(job) ? REX_LOAD_U32(job + 308) : 0u;
  bool pending = false;
  for (std::uint32_t t = REX_LOAD_U32(kFreeList), k = 0; t != 0 && k < 256; t = REX_LOAD_U32(t + 56), ++k) pending |= t == target;
  const bool freed = target != 0 && FreedSlot(target).target.load(std::memory_order_acquire) == target;
  std::string words;
  if (thps::flight::Plausible(target))
    for (std::uint32_t i = 0; i < 60; i += 4) words += std::format(" {:08X}", REX_LOAD_U32(target + i));
  REXLOG_WARN("target race probe: CLEAR WITH NOTHING BOUND #{}: flags={:X} caller={:08X} thread={:08X} job={:08X} (job+24={:08X}) target={:08X} "
              "pending={} freed={} words:{} | active state+2800/2804={:08X}/{:08X} main={:08X}/{:08X} staging={:08X}/{:08X} | published={:08X} "
              "adopted={:08X} building={:08X} free_list={:08X}",
              n, flags, lr, Tid(), job, thps::flight::Plausible(job) ? REX_LOAD_U32(job + 24) : 0u, target, pending, freed, words,
              REX_LOAD_U32(0x827F0050u + 2800), REX_LOAD_U32(0x827F0050u + 2804), REX_LOAD_U32(0x827F7660u + 2800),
              REX_LOAD_U32(0x827F7660u + 2804), REX_LOAD_U32(0x827F3B60u + 2800), REX_LOAD_U32(0x827F3B60u + 2804),
              REX_LOAD_U32(manager + 96), REX_LOAD_U32(manager + 100), REX_LOAD_U32(manager + 92), REX_LOAD_U32(kFreeList));
  if (n == 1) thps::flight::Dump("target race: clear with nothing bound", 3000);
}
}  // namespace thps::target_race

// guest_render_workload.h's consumer hook and title_state_product_bridge.cpp's claim hook (declared there).
void ThpsP8TargetRaceWalkBegin(std::uint8_t* base, std::uint32_t manager) { thps::target_race::WalkBegin(base, manager); }
void ThpsP8TargetRaceWalkEnd() { thps::target_race::WalkEnd(); }
void ThpsP8TargetRaceNoteClaim(std::uint8_t* base, std::uint32_t manager) { thps::target_race::NoteClaim(base, manager); }

REX_EXTERN(__imp__sub_8234AE60);
REX_EXTERN(__imp__sub_823BB3C0);
// The D3D clear (XDK, decomp/src/runtime/d3d_device_clear.c): the fault B check above, only with the probe on.
REX_HOOK_RAW(sub_823BB3C0) {
  REX_FUNC_PROLOGUE();
  if (REXCVAR_GET(native_target_race_probe))
    thps::target_race::BeforeClear(base, ctx.r3.u32, ctx.r5.u32, ctx.r6.u32, static_cast<std::uint32_t>(ctx.lr));
  __imp__sub_823BB3C0(ctx, base);
}
REX_EXTERN(__imp__sub_8236FAA8);

#if defined(THPS_PERF_DIAGNOSTICS) || defined(THPS_NATIVE_REPLACEMENT)
// The job's pass, through guest_d3d_census_hooks.h's scope hook.
void ThpsP8JobPass(PPCContext& ctx, std::uint8_t* base) {
  if (REXCVAR_GET(native_target_race_probe)) thps::target_race::CheckPass(ctx.r3.u32, static_cast<std::uint32_t>(ctx.lr), base);
  __imp__sub_8234AE60(ctx, base);
}
#endif

#if !defined(THPS_TITLE_STATE_DIAGNOSTICS)
// title_state_link_override.cpp (the diagnostics build) defines these two itself.
REX_EXTERN(__imp__sub_8234AD38);
REX_EXTERN(__imp__sub_8234ADA8);
REX_HOOK_RAW(sub_8234AD38) {
  REX_FUNC_PROLOGUE();
  if (!REXCVAR_GET(native_target_race_probe)) {
    __imp__sub_8234AD38(ctx, base);
    return;
  }
  const std::uint32_t job = ctx.r3.u32, lr = static_cast<std::uint32_t>(ctx.lr);
  thps::flight::Note(thps::flight::kTargetCreate, 0, job, 0, lr);
  {
    thps::target_race::Live live(job);
    thps::target_race::NoteChange(job, 1, 0, lr);
    __imp__sub_8234AD38(ctx, base);
  }
  const std::uint32_t target = REX_LOAD_U32(job + 308);
  if (target != 0) {
    auto& f = thps::target_race::FreedSlot(target);
    if (f.target.load(std::memory_order_relaxed) == target) f.target.store(0, std::memory_order_release);
  }
  thps::target_race::NoteChange(job, 1, target, lr);
  thps::flight::Note(thps::flight::kTargetCreate, 1, job, target, lr);
  const std::uint64_t n = thps::target_race::g_creates.fetch_add(1, std::memory_order_relaxed) + 1;
  if (thps::target_race::Bounded(n))
    REXLOG_INFO("target race probe: create #{} job={:08X} target={:08X} colour={:08X} depth={:08X} lr={:08X} thread={:08X}", n, job, target,
                target ? REX_LOAD_U32(target + 16) : 0u, target ? REX_LOAD_U32(target + 20) : 0u, lr, thps::target_race::Tid());
}
REX_HOOK_RAW(sub_8234ADA8) {
  REX_FUNC_PROLOGUE();
  if (!REXCVAR_GET(native_target_race_probe)) {
    __imp__sub_8234ADA8(ctx, base);
    return;
  }
  const std::uint32_t job = ctx.r3.u32, lr = static_cast<std::uint32_t>(ctx.lr);
  const std::uint32_t target = REX_LOAD_U32(job + 308);
  thps::flight::Note(thps::flight::kTargetRelease, 0, job, target, lr);
  {
    thps::target_race::Live live(job);
    thps::target_race::NoteChange(job, 2, target, lr);
    __imp__sub_8234ADA8(ctx, base);
  }
  thps::target_race::NoteChange(job, 2, target, lr);
  const std::uint64_t n = thps::target_race::g_releases.fetch_add(1, std::memory_order_relaxed) + 1;
  if (thps::target_race::Bounded(n))
    REXLOG_INFO("target race probe: release #{} job={:08X} target={:08X} lr={:08X} thread={:08X}", n, job, target, lr, thps::target_race::Tid());
}
#endif

// The deferred target free (sub_8236FAA8, on the render worker at the end of its present step sub_82327EE0): never while a list the worker
// can still walk holds one of the targets. See native_target_free_after_walk.
REX_HOOK_RAW(sub_8236FAA8) {
  REX_FUNC_PROLOGUE();
  namespace tr = thps::target_race;
  const bool probe = REXCVAR_GET(native_target_race_probe);
  const bool defer = REXCVAR_GET(native_target_free_after_walk);
  const std::uint64_t calls = tr::g_flush_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (const std::uint32_t ms = REXCVAR_GET(native_target_race_flush_delay_ms); ms != 0 && REX_LOAD_U32(0x827EB030u + 96u) != 0) {
    static std::atomic<std::uint64_t> delays{0};
    if (const std::uint64_t n = delays.fetch_add(1, std::memory_order_relaxed) + 1; tr::Bounded(n))
      REXLOG_INFO("target race reproducer: flush delayed {} ms with main's latest list untaken (#{})", ms, n);
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
  }
  const std::uint32_t head = REX_LOAD_U32(tr::kFreeList);
  if (probe && calls <= 2) REXLOG_INFO("target race probe: flush call #{} head={:08X} thread={:08X}", calls, head, tr::Tid());
  if (head != 0 && (probe || defer)) {
    const std::uint32_t manager = thps::render_workload::LastManager();
    std::uint32_t count = 0, pending = 0, current = 0;
    for (std::uint32_t t = head; t != 0 && count < 256; t = REX_LOAD_U32(t + 56), ++count) {
      pending += tr::ListRefs(base, manager, 96, t);
      current += tr::ListRefs(base, manager, 100, t);
    }
    thps::flight::Note(thps::flight::kTargetFlush, 0, head, count, pending, current);
    if (defer && (pending != 0 || current != 0)) {
      // The list stays where the title keeps it (new releases prepend to it); the next flush after a newer list is adopted frees it all.
      const std::uint64_t n = tr::g_deferred.fetch_add(1, std::memory_order_relaxed) + 1;
      if (tr::Bounded(n))
        REXLOG_INFO("target free after walk: deferred #{}: {} released targets still held by {} published / {} adopted job(s) (manager {:08X})", n,
                    count, pending, current, manager);
      return;
    }
    if (probe) {
      const std::uint64_t now = thps::flight::NowNs();
      for (std::uint32_t t = head, i = 0; t != 0 && i < 256; t = REX_LOAD_U32(t + 56), ++i) {
        auto& f = tr::FreedSlot(t);
        f.tid.store(tr::Tid(), std::memory_order_relaxed);
        f.ns.store(now, std::memory_order_relaxed);
        f.target.store(t, std::memory_order_release);
      }
      const std::uint64_t n = tr::g_flushes.fetch_add(1, std::memory_order_relaxed) + 1;
      tr::g_pending_refs.fetch_add(pending, std::memory_order_relaxed);
      tr::g_current_refs.fetch_add(current, std::memory_order_relaxed);
      if (pending != 0 && tr::g_pending_refs.load(std::memory_order_relaxed) == pending)
        thps::flight::Dump("target race: the flush frees targets the published, not yet taken list holds", 1500);
      if (tr::Bounded(n) || pending != 0)
        REXLOG_INFO("target race probe: flush #{} frees {} targets (first {:08X}) on thread {:08X}, held by published {} / adopted {} jobs", n,
                    count, head, tr::Tid(), pending, current);
    }
  }
  __imp__sub_8236FAA8(ctx, base);
}
