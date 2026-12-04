// Observers for crash B (recomp/facts/roam-soak-crashes-2026-10-20.md), all behind `native_allocator_observer` and all read-only: nothing here changes an outcome.
//
// The fault: the title's per-frame collector sweep `sub_82323190` deletes an object through its deleting destructor `sub_8234ADE8`, which frees it through the engine allocator
// `sub_823990A0`; the allocator's small-block class lookup `sub_82398FE0` misses (the object is outside the pool's range), so `sub_82397D78` runs the generic heap path and reads
// the block header's owner word, which is 0, and the dispatch through that null owner faults. The object is 0x300BB000 on both the Deck and the host, its vtable word is the render
// job class 0x82017138, and that address is in the guest's low virtual heap while every engine-allocator block and every render job (arena allocator `sub_822FC340`) is not.
//
// Three observers:
//   sub_82397D78   the free itself: object, header words, vtable, caller (flags owner 0 / already 0xDEADDEAD).
//   sub_8234ADE8   the sweep's delete: counts deletes and flags objects outside the engine heap's regions, with the swap counter the age test reads.
//   sub_822FC340   the render-job arena allocator: its range, so "is that address a job?" is answered by measurement.
// and a walk of the sweep's list (head at 0x82779A70) that attributes a delete to its node, the node's stamp and its neighbours.
#pragma once

#include <atomic>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(native_allocator_observer, false, "Native",
                    "Observer only: log the engine allocator's generic frees whose block has no owner or is already stamped, the collector deletes outside the engine heap, and the "
                    "render-job arena's range, with the sweep's node for such a delete. Changes nothing.");

namespace thps::allocator_observer {

inline std::atomic<std::uint64_t> g_frees{0}, g_bad_frees{0}, g_collector_deletes{0}, g_odd_collectors{0}, g_arena_allocs{0}, g_foreign_jobs{0},
    g_foreign_allocs{0};
inline std::atomic<std::uint32_t> g_arena_low{0xFFFFFFFFu}, g_arena_high{0};

// ---- the free (sub_82397D78): the block is obj - 16 - *(obj-4); its owner word is what the dispatch dereferences.
struct Free {
  std::uint32_t object = 0, caller = 0, size_word = 0, block = 0, owner = 0, stamp = 0, vtable = 0, low = 0, high = 0, alloc = 0;
};
inline void NoteFree(const Free& f) {
  const std::uint64_t n = g_frees.fetch_add(1, std::memory_order_relaxed) + 1;
  if (f.owner != 0u && f.stamp != 0xDEADDEADu) return;
  const std::uint64_t bad = g_bad_frees.fetch_add(1, std::memory_order_relaxed) + 1;
  if (bad <= 64)
    REXLOG_WARN("native allocator: free #{} obj={:08X} caller={:08X} size_word={:08X} block={:08X} owner={:08X} stamp={:08X} obj[0]={:08X} {} pool=[{:08X},{:08X})",
                bad, f.object, f.caller, f.size_word, f.block, f.owner, f.stamp, f.vtable,
                f.owner == 0u ? "OWNER NULL (the crash)" : "already 0xDEADDEAD (freed before)", f.low, f.high);
  if (n % 8192u == 0u) REXLOG_INFO("native allocator: {} generic frees, {} bad", n, bad);
}

// ---- the render-job arena allocator (sub_822FC340(heap, bytes, align, flags); the job factory sub_8235C590 asks for 240 and 312).
inline void NoteArenaAllocation(std::uint32_t address, std::uint32_t bytes) {
  if (address == 0 || address == 0xFFFFFFFFu) return;
  const std::uint64_t n = g_arena_allocs.fetch_add(1, std::memory_order_relaxed) + 1;
  std::uint32_t low = g_arena_low.load(std::memory_order_relaxed);
  while (address < low && !g_arena_low.compare_exchange_weak(low, address, std::memory_order_relaxed)) {
  }
  std::uint32_t high = g_arena_high.load(std::memory_order_relaxed);
  while (address > high && !g_arena_high.compare_exchange_weak(high, address, std::memory_order_relaxed)) {
  }
  if (REXCVAR_GET(native_allocator_observer) && (n <= 8u || n % 4096u == 0u))
    REXLOG_INFO("native allocator: job range alloc #{:08X} bytes={} low={:08X} high={:08X}", address, bytes,
                g_arena_low.load(std::memory_order_relaxed), g_arena_high.load(std::memory_order_relaxed));
}
inline bool InArena(std::uint32_t address) {
  const std::uint32_t low = g_arena_low.load(std::memory_order_relaxed), high = g_arena_high.load(std::memory_order_relaxed);
  return low != 0xFFFFFFFFu && address >= low && address <= high + 132000u;
}


}  // namespace thps::allocator_observer
#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them

// The creation-and-registration of a collector (`sub_82322E98`, read from the recompiled guest code):
//   r3 = record, r4 = "register on the sweep's list" flag, r5 = arg forwarded to the claim.
//   The record: +0 object (written by this call), +16 class id, +20 the sweep's sort key, +24 the 64-bit stamp.
// It builds the object with `sub_8234AA98(record+16's class, 0)` - which allocates 312 bytes from the engine allocator `sub_8239A1F0` and constructs it - stores that
// into the record's +0, claims it, and when the flag is set allocates a 40-byte node and links it onto the list (node[0] = record[0]). So this one function both creates
// the object crash B finds foreign and puts it on the list: logging the record and the created object here names the constructor without guessing.
REX_EXTERN(__imp__sub_82322E98);
REX_HOOK_RAW(sub_82322E98) {
  REX_FUNC_PROLOGUE();
  const std::uint32_t record = ctx.r3.u32;
  const std::uint32_t register_flag = ctx.r4.u32;
  const std::uint32_t call_lr = ctx.lr;
  const std::uint32_t class_id = record != 0u ? REX_LOAD_U32(record + 16u) : 0u;
  __imp__sub_82322E98(ctx, base);
  if (!REXCVAR_GET(native_allocator_observer) || record == 0u) return;
  const std::uint32_t object = REX_LOAD_U32(record);
  const std::uint32_t alloc = REX_LOAD_U32(0x829713A8u);
  std::uint32_t low = 0, high = 0;
  if (alloc != 0u && alloc < 0xFFFF0000u) {
    low = REX_LOAD_U32(alloc + 1448u);
    high = REX_LOAD_U32(alloc + 1452u);
  }
  const bool pooled = low != 0u && high > low && object >= low && object < high;
  if (pooled || thps::allocator_observer::InArena(object)) return;
  const std::uint64_t n = thps::allocator_observer::g_foreign_jobs.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n <= 24u)
    REXLOG_WARN("native allocator: collector created outside the engine pool #{} obj={:08X} class={:08X} key={} register={} lr={:08X} obj[0]={:08X} pool=[{:08X},{:08X})",
                n, object, class_id, REX_LOAD_U32(record + 20u), register_flag, call_lr, REX_LOAD_U32(object), low, high);
}

REX_HOOK_RAW(sub_822FC340) {
  REX_FUNC_PROLOGUE();
  __imp__sub_822FC340(ctx, base);
  thps::allocator_observer::NoteArenaAllocation(ctx.r3.u32, ctx.r4.u32);   // always: the delete guard needs the arena's range
}

// The sweep's delete. The list is circular, anchored at the head object at 0x82779A70 (created by sub_8266EC00, initialised by sub_82322E20 with self-links at +32/+36): a node's
// word 0 is the object it holds, +24 the stamp the age test compares. Walking it names the node for a delete; who inserts nodes is still open (sub_82323968 clears the list).
REX_HOOK_RAW(sub_82397D78) {
  REX_FUNC_PROLOGUE();
  if (REXCVAR_GET(native_allocator_observer)) {
    using thps::allocator_observer::Free;
    Free f{};
    f.object = ctx.r3.u32;
    f.caller = ctx.lr;
    if (f.object != 0u) {
      f.size_word = REX_LOAD_U32(f.object - 4u);
      f.block = f.object - 16u - f.size_word;
      if (f.block >= 0x10000u && f.block < 0xFFFF0000u) {
        f.owner = REX_LOAD_U32(f.block);
        f.stamp = REX_LOAD_U32(f.block + 4u);
      }
      f.vtable = REX_LOAD_U32(f.object);
      f.alloc = REX_LOAD_U32(0x829713A8u);
      if (f.alloc != 0u && f.alloc < 0xFFFF0000u) {
        f.low = REX_LOAD_U32(f.alloc + 1448u);
        f.high = REX_LOAD_U32(f.alloc + 1452u);
      }
    }
    thps::allocator_observer::NoteFree(f);
  }
  __imp__sub_82397D78(ctx, base);   // the guest body, unchanged
}

#endif

// The sweep's delete, as a callable: the guard header owns the one sub_8234ADE8 hook (it decides whether the destructor runs at all) and calls this when the observer is on.
namespace thps::allocator_observer {
inline void NoteCollectorDelete(std::uint8_t* base, std::uint32_t object, std::uint32_t flag) {
  const std::uint64_t deletes = g_collector_deletes.fetch_add(1, std::memory_order_relaxed) + 1;
  if (object >= 0x20000000u && object < 0xA0000000u) {
    const std::uint64_t odd = g_odd_collectors.fetch_add(1, std::memory_order_relaxed) + 1;
    if (odd <= 32) {
      const std::uint64_t counter = REX_LOAD_U64(0x82970A10u);
      REXLOG_WARN("native allocator: collector delete #{} obj={:08X} flag={} obj[0]={:08X} obj[24]={:08X} swap_counter={} arena={}", odd, object, flag, REX_LOAD_U32(object),
                  REX_LOAD_U32(object + 24u), counter, InArena(object) ? 1 : 0);
      const std::uint32_t head = REX_LOAD_U32(0x82779A70u);
      if (head == 0) {
        REXLOG_WARN("native allocator:   sweep list head is null");
      } else {
        std::uint32_t node = REX_LOAD_U32(head + 32u);
        bool found = false;
        for (int steps = 0; steps < 64 && node != 0 && node != head; ++steps) {
          if (REX_LOAD_U32(node) == object) {
            const std::uint64_t stamp = REX_LOAD_U64(node + 24u);
            REXLOG_WARN("native allocator:   node={:08X} obj={:08X} stamp={} age={} next={:08X} prev={:08X} head={:08X}", node, object, stamp, counter - stamp,
                        REX_LOAD_U32(node + 32u), REX_LOAD_U32(node + 36u), head);
            found = true;
            break;
          }
          node = REX_LOAD_U32(node + 32u);
        }
        if (!found) REXLOG_WARN("native allocator:   no node holds obj={:08X} within 64 of head={:08X}", object, head);
      }
    }
  } else if (deletes % 4096u == 0u) {
    REXLOG_INFO("native allocator: {} collector deletes, {} outside the engine heap", deletes, g_odd_collectors.load(std::memory_order_relaxed));
  }
}
}  // namespace thps::allocator_observer
