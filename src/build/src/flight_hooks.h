// Hooks that feed the flight recorder, and the fault B probe. Included once, from main.cpp, after the census hooks.
//
// Fault B is a render-list node with no payload (`[node+12] == 0`) that the render thread's walk (sub_8235AA00) hands to its item
// test (sub_8235A8F8), which reads `0(r3)` and faults. These hooks (a) record the events of both threads around the walk so the
// interleaving can be read, and (b) when the node is found, log the list, the pass entry, the job slot, the arena that holds the node
// and the recorder's last events, then wait a bounded time to see whether a producer still fills the node in.
//
// The probe changes nothing unless a null payload is found. With `native_fault_b_skip` it then skips the item instead of faulting; that
// is a diagnostic aid for collecting several occurrences in one run, not a fix.
#pragma once

#include <format>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "flight_recorder.h"
#include "retire_block.h"

REXCVAR_DEFINE_BOOL(native_fault_b_probe, true, "Native",
                    "Log the render list, the pass entry, the job slot and the flight recorder when the walk finds a list node with no "
                    "payload (fault B), and wait a bounded time to see whether a producer fills it in.");
REXCVAR_DEFINE_BOOL(native_fault_b_skip, false, "Native",
                    "Diagnostic only: when the walk finds a node with no payload, skip the item instead of faulting, to collect more "
                    "than one occurrence per run. Not a fix.");
REXCVAR_DEFINE_UINT32(native_fault_b_wait_ms, 40, "Native",
                      "With native_fault_b_probe: how long to wait for a producer to fill in a null payload before giving up.");
REXCVAR_DEFINE_UINT32(native_walk_prefetch, 1, "Native",
                      "Walk-ahead prefetch of the item test's chain (walk-investigation-5 design B, decomp-speed-leads L3): 0 off, 1 prefetch, "
                      "2 census only, 3 prefetch and census. The hook loads only words the title's own predicate reads for that node. 1 by default (ab390: census in sync 100%, "
                      "on-time walk -0.3 ms; ab391-ab393 ran with it, faults 0).");
REXCVAR_DEFINE_UINT32(native_walk_prefetch_distance, 4, "Native",
                      "With native_walk_prefetch: how many nodes ahead of the item test the item line is prefetched (2-32).");
REXCVAR_DEFINE_UINT32(native_walk_draw_prefetch, 244, "Native",
                      "Walk-ahead prefetch of the mesh draw's guest objects (title-native round): for each type-1/4/512 node a few item tests ahead, follow "
                      "mesh -> vertex buffer (+24, SetStreamSource's base word) and material -> custom material -> pass samplers -> texture pairs (+24) "
                      "-> texture objects (+32, SetTexture's fetch word), one level per item test. The value is the lead of the last level in item "
                      "tests (1-15, the value's low 4 bits); the chain starts lead+8 tests ahead. +16: levels 0-1 one test further ahead (a two-test "
                      "gap before the mesh's loads); +32: prime the first lead+9 nodes of each pass at its first item test; +64: also the list node, the index "
                      "buffer (+24), the vertex / pixel programs' stage blocks, the material pass and its state arrays (next-miss round); +128: also the light set "
                      "82355AD0 hands 82354BE0 ([item+8], 252 bytes; the vertex_unpack DecodeU8x4Simd stall of dk445pcpu). 0 off; default 244 = 52 + 64 + 128 "
                      "(ab449/mk449, ab450/mk450, ab451/mk451). Hints only: no guest state changes.");
REXCVAR_DEFINE_UINT32(native_walk_draw_prefetch_census, 0, "Native",
                      "Diagnostic for native_walk_draw_prefetch: 1 counts at the mesh draw (82359E88) whether the chain derived that mesh's vertex "
                      "buffer, pairs and textures; 2 also times the loads of the three lines there (TSC buckets; it pulls them, so not for A/Bs). "
                      "Works with native_walk_draw_prefetch=0 as the control's timing.");

namespace thps::flight {

inline constexpr std::uint32_t kManager = 0x827EB030u;    // the render job manager
inline constexpr std::uint32_t kRing = 0x827EFFF0u;       // the retirement ring: +20 write, +24 read
inline constexpr std::uint32_t kJobTable = 0x82831F38u;   // the job slot table: +8 slots (32 bytes each), word 0 zero = done
inline constexpr std::uint32_t kPresentCount = 0x82970A10u;
inline constexpr std::uint32_t kItemTestCaller = 0x8235AAF4u;  // lr of the walk's call to sub_8235A8F8
inline constexpr std::uint32_t kEntryWaitCaller = 0x8235AAA4u;  // lr of the walk's call to sub_82370BA0

inline std::uint32_t Word(std::uint8_t* base, std::uint32_t address) {
  return Plausible(address) ? REX_LOAD_U32(address) : 0xFFFFFFFFu;
}

// Word 0 of a job's slot in the job table: the title's own "is this job done" test (sub_821E6928 waits for it to reach zero).
inline std::uint32_t JobSlotWord0(std::uint8_t* base, std::uint32_t handle) {
  if (handle == 0xFFFFFFFFu) return 0xFFFFFFFFu;
  const std::uint32_t slots = Word(base, kJobTable + 8);
  if (!Plausible(slots) || handle > 0x00FFFFFFu) return 0xFFFFFFFEu;
  return Word(base, slots + (handle << 5));
}

inline bool IsManagerArena(std::uint8_t* base, std::uint32_t arena) {
  for (std::uint32_t k = 0; k < 6; ++k) {
    if (arena == Word(base, kManager + 4 + 4 * k)) return true;
  }
  return false;
}

// Say which arena slot, if any, holds `address`, and whether that slot is the arena's current one. The manager's six arenas are the
// ones the main thread rotates at the end of every frame (sub_8235C798 calls sub_822FC118 on each).
inline void LocateInArenas(std::uint8_t* base, const char* what, std::uint32_t address) {
  bool found = false;
  for (std::uint32_t k = 0; k < 6; ++k) {
    const std::uint32_t arena = Word(base, kManager + 4 + 4 * k);
    if (!Plausible(arena)) continue;
    const std::uint32_t slots = Word(base, arena + 256);
    const std::uint32_t index = Word(base, arena + 260);
    const std::uint32_t capacity = Word(base, arena + 264);
    const std::uint32_t bases = Word(base, arena + 316);
    const std::uint32_t cursors = Word(base, arena + 320);
    if (slots == 0 || slots > 8 || !Plausible(bases) || !Plausible(cursors)) continue;
    for (std::uint32_t i = 0; i < slots; ++i) {
      const std::uint32_t slot_base = Word(base, bases + 4 * i);
      if (address >= slot_base && address - slot_base < capacity) {
        found = true;
        REXLOG_INFO("fault B arena: {} {:08X} is in manager arena {} ({:08X}) slot {} of {} (current slot {}), slot base={:08X} "
                    "cursor={:08X} capacity={:08X}",
                    what, address, k, arena, i, slots, index, slot_base, Word(base, cursors + 4 * i), capacity);
      }
    }
  }
  if (!found) REXLOG_INFO("fault B arena: {} {:08X} is in none of the manager's six arenas", what, address);
}

// The state both threads share, at the moment of a report.
inline void LogSharedState(std::uint8_t* base) {
  const ring_wait::RetireBlock* block = ring_wait::Block();
  REXLOG_INFO("fault B state: manager +92={:08X} +96={:08X} +100={:08X} +104={:08X} | ring +0={:08X} +4={:08X} +8={:08X} +16={:08X} "
              "+20={:08X} +24={:08X} | retire started={} completed={} | present_count={:08X}",
              Word(base, kManager + 92), Word(base, kManager + 96), Word(base, kManager + 100), Word(base, kManager + 104),
              Word(base, kRing + 0), Word(base, kRing + 4), Word(base, kRing + 8), Word(base, kRing + 16), Word(base, kRing + 20),
              Word(base, kRing + 24), block->started, block->completed, Word(base, kPresentCount));
}

inline void LogNodeWords(std::uint8_t* base, const char* label, std::uint32_t node) {
  if (!Plausible(node)) return;
  REXLOG_INFO("fault B node {}: {:08X}: {:08X} {:08X} {:08X} {:08X} | {:08X} {:08X} {:08X} {:08X}", label, node, Word(base, node),
              Word(base, node + 4), Word(base, node + 8), Word(base, node + 12), Word(base, node + 16), Word(base, node + 20),
              Word(base, node + 24), Word(base, node + 28));
}

struct ListScan {
  std::uint32_t nodes = 0, nulls = 0, first_null = 0, first_null_previous = 0, first_null_position = 0;
};

inline ListScan ScanList(std::uint8_t* base, std::uint32_t head) {
  ListScan scan;
  std::uint32_t node = head, previous = 0;
  while (Plausible(node) && scan.nodes < 20000) {
    if (Word(base, node + 12) == 0 && scan.first_null == 0) {
      scan.first_null = node;
      scan.first_null_previous = previous;
      scan.first_null_position = scan.nodes;
    }
    if (Word(base, node + 12) == 0) ++scan.nulls;
    ++scan.nodes;
    previous = node;
    node = Word(base, node + 4);
  }
  return scan;
}

// Log everything known about a list with a null node, then wait for a producer to fill the node in. Returns the payload the node has
// afterwards (zero when it stayed empty).
inline std::uint32_t ReportNullNode(std::uint8_t* base, const char* where, std::uint32_t node) {
  const WalkProbe& w = g_walk;
  const std::uint32_t job = Word(base, w.rs + 104);
  const std::uint32_t table = Word(base, job + 48);
  const std::uint32_t array = Word(base, table + 12);
  const std::uint32_t handle = Plausible(w.entry) ? Word(base, w.entry + 60) : 0xFFFFFFFFu;
  REXLOG_INFO("fault B {}: walk#{} rs={:08X} job={:08X} table={:08X} array={:08X} entry={:08X} idx={} flags={:08X} head={:08X} "
              "handle={:08X} slot0={:08X} | entry scan: nodes={} nulls={} first_null={:08X} | node={:08X}",
              where, w.serial, w.rs, job, table, array, w.entry, w.idx, w.flags, w.head, handle, JobSlotWord0(base, handle), w.nodes,
              w.nulls, w.first_null, node);
  if (Plausible(w.entry)) {
    REXLOG_INFO("fault B entry words: {:08X}: {:08X} {:08X} {:08X} {:08X} | {:08X} {:08X} {:08X} {:08X} | {:08X} {:08X} {:08X} {:08X} | "
                "{:08X} {:08X} {:08X} {:08X}",
                w.entry, Word(base, w.entry), Word(base, w.entry + 4), Word(base, w.entry + 8), Word(base, w.entry + 12),
                Word(base, w.entry + 16), Word(base, w.entry + 20), Word(base, w.entry + 24), Word(base, w.entry + 28),
                Word(base, w.entry + 32), Word(base, w.entry + 36), Word(base, w.entry + 40), Word(base, w.entry + 44),
                Word(base, w.entry + 48), Word(base, w.entry + 52), Word(base, w.entry + 56), Word(base, w.entry + 60));
    const ListScan now = ScanList(base, Word(base, w.entry + 36));
    REXLOG_INFO("fault B rescan: nodes={} nulls={} first_null={:08X} position={} previous={:08X}", now.nodes, now.nulls, now.first_null,
                now.first_null_position, now.first_null_previous);
    if (node == 0) node = now.first_null;
  }
  LogSharedState(base);
  LogNodeWords(base, "null", node);
  LocateInArenas(base, "null node", node);
  LocateInArenas(base, "pass entry", w.entry);
  LocateInArenas(base, "job", job);
  Dump(where, 700);
  std::uint32_t filled = 0;
  const std::uint32_t wait_ms = REXCVAR_GET(native_fault_b_wait_ms);
  if (Plausible(node) && wait_ms != 0) {
    const auto begin = std::chrono::steady_clock::now();
    for (;;) {
      filled = Word(base, node + 12);
      if (filled != 0) {
        REXLOG_INFO("fault B {}: node {:08X} was filled in after {} us: payload={:08X} (a producer was still writing it)", where, node,
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(
                                               std::chrono::steady_clock::now() - begin).count()),
                    filled);
        LogNodeWords(base, "filled", node);
        break;
      }
      if (std::chrono::steady_clock::now() - begin >= std::chrono::milliseconds(wait_ms)) {
        REXLOG_INFO("fault B {}: node {:08X} stayed empty for {} ms", where, node, wait_ms);
        break;
      }
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
  }
  return filled;
}

// Called right after the walk's pass-entry wait (sub_82370BA0), where the walk is about to traverse the entry's list.
inline void ScanWalkList(std::uint8_t* base, std::uint32_t entry) {
  WalkProbe& w = g_walk;
  w.entry = entry;
  if (!Plausible(entry)) return;
  w.handle = Word(base, entry + 60);
  w.head = Word(base, entry + 36);
  const ListScan scan = ScanList(base, w.head);
  w.nodes = scan.nodes;
  w.nulls = scan.nulls;
  w.first_null = scan.first_null;
  if (scan.nulls != 0) {
    static std::atomic<std::uint32_t> reports{0};
    if (reports.fetch_add(1, std::memory_order_relaxed) < 4) {
      Note(kNullItem, 0, entry, scan.first_null, scan.nulls, scan.nodes);
      ReportNullNode(base, "entry null", scan.first_null);
    }
  }
}

// native_walk_prefetch: copy the pass's list (node, and its item at +12: both words the walk's loop reads for every node) right before the
// traversal. A list longer than WalkAhead::kCap, or one that does not end, leaves the pass unprefetched.
inline void CaptureWalkAhead(std::uint8_t* base, std::uint32_t entry, std::uint32_t mode) {
  if (t_ahead == nullptr) t_ahead = new WalkAhead;
  WalkAhead& w = *t_ahead;
  w.live = false;
  w.census = mode >= 2u;
  w.count = 0;
  w.cursor = 1;  // at the first item test r24 already holds node(1)
  if (!Plausible(entry)) return;
  std::uint32_t node = REX_LOAD_U32(entry + 36);
  std::uint32_t n = 0;
  while (Plausible(node) && n < WalkAhead::kCap) {
    w.node[n] = node;
    w.item[n] = REX_LOAD_U32(node + 12);
    w.object[n] = 0;
    ++n;
    node = REX_LOAD_U32(node + 4);
  }
  if (Plausible(node)) {  // longer than the arrays
    ++w.long_passes;
    return;
  }
  w.node[n] = node;  // the terminator the last item test's r24 holds
  w.count = n;
  w.live = n != 0;
  w.serial = (w.serial + 1u) & 0x0FFFFFFFu;
  w.last_live = false;
  if (w.census) {
    ++w.passes;
    w.nodes += n;
    if (n > w.max_nodes) w.max_nodes = n;
  }
}

inline bool PrefetchType(std::uint32_t type) { return type == 1u || type == 4u || type == 512u; }


// native_walk_draw_prefetch: one level of each node's draw-time chain per item test (decomp bulk/mesh_draw.cpp: 82359E88, 82356820,
// 82355FF8 with apply_first_pass, 823577B8, 82355DA8's flags-0 path; SetStreamSource 823B8E50, SetTexture 823B2CE0). Level s works on
// node i + L + 8 - s, so each level's loads are the lines the level before it prefetched one item test earlier. Every pointer is a word
// guest memory holds, followed only when it is in the guest range (Plausible); the hints change no guest state.
//   0  the item line                                  5  the pass: [tech+28] + detail*320 + [82816D14]*48 + 80 -> its +40/+44 line
//   1  type 1/4/512: mesh = [item+12] -> +20, +64     6  samplers [pass+40] (<= 4), array [pass+44] -> its lines
//   2  vb [mesh+64] -> vb+24; material [mesh+20]      7  pair = [material + 32 + 4*[array+12k+8]] -> pair+24 (82355DA8, flags 0)
//      -> material +32/+92 (pairs) and +300 (custom)  8  texture = [pair+24] or [pair+28] -> texture+32 (and +16, which the title
//   3  [material+304] & 0x200: custom [material+300]     writes after the bind)
//   4  custom's vfunc 1 is 82355FF8: tech [custom+4], detail [custom+32] -> tech+12/+28
// Levels 3-8 run only on passes that reach 82359E88 (request without 0x20 / 0x800 / 0x1000: 8235A0F8).
// draw_ext (+64, next-miss round dk445): the same levels also carry the draw's other objects (decomp mesh_draw.cpp, material_pass_apply.cpp;
// SetIndices 823B9000 via NoteIndexBuffer, SetVertexShader 823B39B8, SetPixelShader 823B36F8, 82357268):
//   0  the list node's +12 (the walk's next item word)      6  vs = [pass+8] -> +892, ps = [pass+20] -> +60; material pass
//   1  mesh +92 (indices) and +112 (custom draw)                [technique+16] -> its +0 / +64 lines; the constant values
//   2  ib = [mesh+92] -> ib +0 / +24                             [custom+20] / [custom+28] and ranges [pass+28] / [pass+36]
//   5  technique = [tech+28] + detail*320 -> +16; pass +8   7  [vs+892] -> vs+872+it; [ps+60] -> ps+40+it; the pass's state
//                                                                and sampler-state arrays [mp+8] / [mp+16]
inline void StepDrawAhead(std::uint8_t* base, WalkAhead& w, std::uint32_t i, std::uint32_t request) {
  const std::uint32_t L = w.draw_lead;
  const std::uint32_t tag = w.serial << 4;
  const bool draws = (request & 0x1820u) == 0u;
  const std::uint32_t G = w.draw_gap;
  auto at = [&](std::uint32_t s) { return i + L + 8u - s + (s <= 1u ? G : 0u); };
  auto ready = [&](std::uint32_t j, std::uint32_t s) { return j < w.count && w.progress[j] == (tag | (s - 1u)); };
  auto pf = [&](std::uint32_t address) { __builtin_prefetch(base + address, 0, 2); };
  // the shader program objects live in low guest memory, below Plausible's range (tc447: vs 000C226C, ps 000C28AC, the variant's own
  // words, which 82357268 hands SetVertexShader / SetPixelShader as they are); above 0xE0000000 the host view would sit 0x1000 higher
  auto program = [](std::uint32_t address) { return (address & 3u) == 0u && address >= 0x10000u; };
  auto pfp = [&](std::uint32_t address) { __builtin_prefetch(base + address + (address >= 0xE0000000u ? 0x1000u : 0u), 0, 2); };
  const bool ext = w.draw_ext;
  // 8: texture objects
  if (std::uint32_t j = at(8); draws && ready(j, 8)) {
    for (std::uint32_t k = 0; k < w.samplers[j]; ++k) {
      const std::uint32_t pr = w.pair[j][k];
      std::uint32_t tx = 0;
      if (Plausible(pr)) {
        tx = REX_LOAD_U32(pr + 24);
        if (tx == 0) tx = REX_LOAD_U32(pr + 28);
      }
      if (!Plausible(tx)) tx = 0;
      w.tex[j][k] = tx;
      if (tx != 0) {
        pf(tx + 32);
        pf(tx + 16);
        ++w.dc.issued_tex;
      }
    }
    w.progress[j] = tag | 8u;
  }
  // 7: texture pairs
  if (std::uint32_t j = at(7); draws && ready(j, 7)) {
    const std::uint32_t ar = w.arr[j], mt = w.mat[j];
    for (std::uint32_t k = 0; k < w.samplers[j]; ++k) {
      const std::uint32_t index = REX_LOAD_U32(ar + 12u * k + 8u);
      std::uint32_t pr = index < 16u ? REX_LOAD_U32(mt + 32u + 4u * index) : 0u;
      if (!Plausible(pr)) pr = 0;
      w.pair[j][k] = pr;
      if (pr != 0) {
        pf(pr + 24);
        ++w.dc.issued_pair;
      }
    }
    if (ext) {
      if (const std::uint32_t vs = w.vs[j]; vs != 0u) {
        const std::uint32_t off = REX_LOAD_U32(vs + 892);
        if (off != 0u && off < 0x10000u) pfp(vs + 872 + off);
      }
      if (const std::uint32_t ps = w.ps[j]; ps != 0u) {
        const std::uint32_t off = REX_LOAD_U32(ps + 60);
        if (off != 0u && off < 0x10000u) pfp(ps + 40 + off);
      }
      if (const std::uint32_t mp = w.mpass[j]; mp != 0u) {
        const std::uint32_t states = REX_LOAD_U32(mp + 8), samplers = REX_LOAD_U32(mp + 16);
        if (Plausible(states)) pf(states);
        if (Plausible(samplers)) pf(samplers);
      }
    }
    w.progress[j] = tag | 7u;
  }
  // 6: the pass's sampler array
  if (std::uint32_t j = at(6); draws && ready(j, 6)) {
    const std::uint32_t p = w.pass[j];
    const std::uint32_t n = std::min<std::uint32_t>(REX_LOAD_U32(p + 40), WalkAhead::kPairs);
    const std::uint32_t ar = REX_LOAD_U32(p + 44);
    if (ext) {
      const std::uint32_t technique = w.technique[j];
      std::uint32_t vs = REX_LOAD_U32(p + 8), ps = REX_LOAD_U32(p + 20), mp = Plausible(technique) ? REX_LOAD_U32(technique + 16) : 0u;
      if (!program(vs) || vs > 0xFFFFF000u) vs = 0;
      if (!program(ps) || ps > 0xFFFFF000u) ps = 0;
      if (!Plausible(mp)) mp = 0;
      w.vs[j] = vs;
      w.ps[j] = ps;
      w.mpass[j] = mp;
      if (vs != 0u) {
        pfp(vs + 892);
        ++w.dc.issued_vs;
      }
      if (ps != 0u) {
        pfp(ps + 60);
        ++w.dc.issued_ps;
      }
      if (mp != 0u) {
        pf(mp);
        pf(mp + 64);
        ++w.dc.issued_mp;
      }
      for (const std::uint32_t at_ : {REX_LOAD_U32(w.custom[j] + 20), REX_LOAD_U32(w.custom[j] + 28), REX_LOAD_U32(p + 28),
                                      REX_LOAD_U32(p + 36)})
        if (Plausible(at_)) pf(at_);
    }
    if (n != 0u && Plausible(ar)) {
      w.arr[j] = ar;
      w.samplers[j] = static_cast<std::uint8_t>(n);
      pf(ar);
      pf(ar + 12u * n - 4u);
      w.progress[j] = tag | 6u;
    }
  }
  // 5: the technique pass
  if (std::uint32_t j = at(5); draws && ready(j, 5)) {
    const std::uint32_t passes = REX_LOAD_U32(w.tech[j] + 28);
    const std::uint32_t p = passes + w.detail[j] * 320u + REX_LOAD_U32(kPassSelect) * 48u + 80u;
    if (Plausible(passes) && Plausible(p)) {
      w.pass[j] = p;
      pf(p + 40);
      if (ext) {
        const std::uint32_t technique = passes + w.detail[j] * 320u;
        w.technique[j] = technique;
        pf(p + 8);
        if (Plausible(technique)) pf(technique + 16);
      }
      w.progress[j] = tag | 5u;
    }
  }
  // 4: the custom material (82355FF8's class only)
  if (std::uint32_t j = at(4); draws && ready(j, 4)) {
    const std::uint32_t cu = w.custom[j];
    const std::uint32_t vt = REX_LOAD_U32(cu);
    if (Plausible(vt) && REX_LOAD_U32(vt + 4) == kCustomDraw) {
      const std::uint32_t tm = REX_LOAD_U32(cu + 4);
      if (Plausible(tm)) {
        w.tech[j] = tm;
        w.detail[j] = REX_LOAD_U32(cu + 32);
        pf(tm + 12);
        pf(tm + 28);
        w.progress[j] = tag | 4u;
      }
    }
  }
  // 3: material -> custom material
  if (std::uint32_t j = at(3); draws && ready(j, 3)) {
    const std::uint32_t mt = w.mat[j];
    if ((REX_LOAD_U32(mt + 304) & 0x200u) != 0u) {
      const std::uint32_t cu = REX_LOAD_U32(mt + 300);
      if (Plausible(cu)) {
        w.custom[j] = cu;
        pf(cu);
        pf(cu + 56);
        w.progress[j] = tag | 3u;
      }
    }
  }
  // 2: mesh -> vertex buffer, material
  if (std::uint32_t j = at(2); ready(j, 2)) {
    const std::uint32_t ob = w.mesh[j];
    std::uint32_t v = REX_LOAD_U32(ob + 64);
    const std::uint32_t mt = REX_LOAD_U32(ob + 20);
    const std::uint32_t ov = REX_LOAD_U32(kDrawOverride);
    if (Plausible(ov)) {  // a morph override replaces stream 0 (82359E88); its buffer is the one bound first
      const std::uint32_t ovb = REX_LOAD_U32(ov);
      if (Plausible(ovb)) pf(ovb + 24);
    }
    if (!Plausible(v)) v = 0;
    w.vb[j] = v;
    if (v != 0) {
      pf(v + 24);
      ++w.dc.issued_vb;
    }
    if (ext) {
      std::uint32_t ib = REX_LOAD_U32(ob + 92);
      if (!Plausible(ib)) ib = 0;
      w.ib[j] = ib;
      if (ib != 0u) {
        pf(ib);
        pf(ib + 24);
        ++w.dc.issued_ib;
      }
    }
    if (w.draw_light) {
      // +128: the light set the walk unpacks before the node's draw (82355AD0 -> 82354BE0, its source [item+8], 252 bytes, 16-aligned).
      // Type 1 calls it when the mesh's +16 flags have 0x20000 (the line level 1 prefetched); types 4 / 512 decide by a halfword behind
      // [item+56] the chain does not follow, so theirs is prefetched every time. Never under request 0x40000 (the walk's r23). Like the
      // program words, the set may sit below Plausible's range: any 16-aligned word in [0x10000, 0xFFFFF000) is followed.
      std::uint32_t lt = 0;
      if ((request & 0x40000u) == 0u) {
        const std::uint32_t it = w.item[j];
        if (REX_LOAD_U16(it) != 1u || (REX_LOAD_U32(ob + 16) & 0x20000u) != 0u) lt = REX_LOAD_U32(it + 8);
        if ((lt & 15u) != 0u || lt < 0x10000u || lt > 0xFFFFF000u) lt = 0;
      }
      w.light[j] = lt;
      if (lt != 0u) {
        for (std::uint32_t a = lt & ~63u; a < lt + 252u; a += 64u) pfp(a);
        ++w.dc.issued_light;
      }
    }
    if (Plausible(mt)) {
      w.mat[j] = mt;
      pf(mt + 32);
      pf(mt + 92);
      pf(mt + 300);
      w.progress[j] = tag | 2u;
    }
  }
  // 1: item -> mesh
  if (std::uint32_t j = at(1); j < w.count) {
    const std::uint32_t it = w.item[j];
    w.progress[j] = tag;
    if (Plausible(it) && PrefetchType(REX_LOAD_U16(it))) {  // 1, 4 and 512 all reach 8235A0F8 -> 82359E88 (walk 0x8235AC40 / 0x8235AF48)
      const std::uint32_t ob = REX_LOAD_U32(it + 12);
      if (Plausible(ob)) {
        w.mesh[j] = ob;
        pf(ob + 20);
        pf(ob + 64);
        if (ext) {
          pf(ob + 92);
          pf(ob + 112);
        }
        w.progress[j] = tag | 1u;
      }
    }
  }
  // 0: the item line
  if (std::uint32_t j = at(0); j < w.count && Plausible(w.item[j])) {
    pf(w.item[j]);
    if (ext && Plausible(w.node[j])) pf(w.node[j] + 12);
  }
}

// One step of the walk-ahead, at the item test for node i (r24 = node(i+1), r3 = item(i), r4 = the pass's request). Each level loads only
// a word the title's predicate (8235A8F8 -> 82358D50) reads for that node, by its own conditions (decomp-speed-leads 3.1 / L3):
//   i+K    prefetch the item line (type @0, state @2, object @12)
//   i+K-1  type in {1, 4, 512}: load object @12, prefetch object+16 (flags @16, state @20)
//   i+K-2  request not forced, has 0xD000, flags lack 0x100000: load state @20, prefetch its +300/+304 line
//   i+K-3  the state's kind @304 (read under 0x1000 / 0xC000): a skater (0x200) -> prefetch owner +48/+56; else state +104/+232 (0x1000)
//          and +16 (0xC000)
inline void StepWalkAhead(std::uint8_t* base, std::uint32_t r24, std::uint32_t r3, std::uint32_t request, bool prefetch) {
  WalkAhead& w = *t_ahead;
  if (w.census) {
    ++w.hooks;
    std::uint32_t k = 0;
    while (k < w.request.size() && w.request_hooks[k] != 0 && w.request[k] != request) ++k;
    if (k < w.request.size()) {
      w.request[k] = request;
      ++w.request_hooks[k];
    }
  }
  if (!w.live) return;
  std::uint32_t j = w.cursor;
  if (j > w.count || w.node[j] != r24) {  // resync: a short forward search, else stop for this pass
    std::uint32_t s = j + 1;
    while (s <= w.count && s < j + 8 && w.node[s] != r24) ++s;
    if (s > w.count || w.node[s] != r24) {
      w.live = false;
      if (w.census) ++w.stops;
      return;
    }
    j = s;
    if (w.census) ++w.resyncs;
  } else if (w.census) {
    ++w.in_sync;
  }
  const std::uint32_t i = j - 1;  // the node under test
  w.cursor = j + 1;
  w.last_i = i;
  w.last_live = true;
  if (w.census) {
    ++w.item_tests;
    w.item_hits += w.item[i] == r3 ? 1u : 0u;
  }
  if (w.draw_lead != 0u) {
    // the pass head: nodes the chain would only reach after their draw. Run its virtual item tests -(L+8+G)..-1 back to back (their loads
    // overlap across nodes rather than hiding behind one another; unsigned wrap keeps those j out of range).
    if (w.draw_prime && i == 0u)
      for (std::uint32_t k = w.draw_lead + 8u + w.draw_gap; k != 0u; --k) StepDrawAhead(base, w, 0u - k, request);
    StepDrawAhead(base, w, i, request);
  }
  if (!prefetch) {
    // The census still derives the objects, so the 82359E88 hook can count how many it was handed.
    if (Plausible(r3) && PrefetchType(REX_LOAD_U16(r3))) w.object[i] = REX_LOAD_U32(r3 + 12);
    return;
  }
  static const std::uint32_t K = std::clamp<std::uint32_t>(REXCVAR_GET(native_walk_prefetch_distance), 2u, 32u);
  const bool forced = (request & 0x80000000u) != 0u;
  const bool needs_state = !forced && (request & 0xD000u) != 0u;
  if (i + K < w.count && Plausible(w.item[i + K])) __builtin_prefetch(base + w.item[i + K], 0, 2);
  if (i + K - 1 < w.count) {
    const std::uint32_t it = w.item[i + K - 1];
    if (Plausible(it)) {
      const std::uint32_t type = REX_LOAD_U16(it);
      if (forced ? type == 1u : PrefetchType(type)) {
        const std::uint32_t ob = REX_LOAD_U32(it + 12);
        w.object[i + K - 1] = ob;
        if (Plausible(ob)) __builtin_prefetch(base + ob + 16, 0, 2);
      }
    }
  }
  if (!needs_state) return;
  if (i + K - 2 < w.count) {
    const std::uint32_t ob = w.object[i + K - 2];
    if (Plausible(ob) && (REX_LOAD_U32(ob + 16) & 0x100000u) == 0u) {
      const std::uint32_t st = REX_LOAD_U32(ob + 20);
      if (Plausible(st)) __builtin_prefetch(base + st + 300, 0, 2);
    }
  }
  if (i + K - 3 < w.count) {
    const std::uint32_t ob = w.object[i + K - 3];
    if (Plausible(ob) && (REX_LOAD_U32(ob + 16) & 0x100000u) == 0u) {
      const std::uint32_t st = REX_LOAD_U32(ob + 20);
      if (Plausible(st)) {
        if ((REX_LOAD_U32(st + 304) & 0x200u) != 0u) {
          const std::uint32_t owner = REX_LOAD_U32(st + 300);
          if (Plausible(owner)) __builtin_prefetch(base + owner + 48, 0, 2);
        } else {
          if ((request & 0x1000u) != 0u) {
            __builtin_prefetch(base + st + 104, 0, 2);
            __builtin_prefetch(base + st + 232, 0, 2);
          }
          if ((request & 0xC000u) != 0u) __builtin_prefetch(base + st + 16, 0, 2);
        }
      }
    }
  }
}

inline void LogWalkAhead() {
  const WalkAhead& w = *t_ahead;
  auto pct = [](std::uint64_t a, std::uint64_t b) { return b ? 100.0 * double(a) / double(b) : 0.0; };
  std::string requests;
  for (std::size_t k = 0; k < w.request.size() && w.request_hooks[k] != 0; ++k)
    requests += std::format(" {:08X}:{:.1f}%", w.request[k], pct(w.request_hooks[k], w.hooks));
  REXLOG_INFO("walk-ahead census: hooks={} in_sync={:.2f}% resyncs={} stops={} passes={} nodes/pass mean={:.0f} max={} long={} "
              "item_hits={:.2f}% object_hits={:.2f}% ({} of {}) requests:{}",
              w.hooks, pct(w.in_sync, w.hooks), w.resyncs, w.stops, w.passes, w.passes ? double(w.nodes) / double(w.passes) : 0.0,
              w.max_nodes, w.long_passes, pct(w.item_hits, w.item_tests), pct(w.object_hits, w.object_tests), w.object_hits,
              w.object_tests, requests);
}

}  // namespace thps::flight

// ---------------------------------------------------------------- hooks that exist only for the recorder

#if !defined(THPS_TITLE_STATE_DIAGNOSTICS) && !defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
// The diagnostics units (title_state_link_override.cpp, guest_resource_retirement_trace.h) define these addresses themselves when
// those builds are on.

// Worker loop phase one: adopts the published snapshot and job list.
REX_HOOK_RAW(sub_8234E020) {
  REX_FUNC_PROLOGUE();
  thps::flight::Scope scope(thps::flight::kWorkerE020);
  __imp__sub_8234E020(ctx, base);
}

// The main thread's wait wrapper, around the ring wait (sub_8235DF50).
REX_HOOK_RAW(sub_8235E0B8) {
  REX_FUNC_PROLOGUE();
  thps::flight::Scope scope(thps::flight::kMainWaitWrapper);
  __imp__sub_8235E0B8(ctx, base);
}

// The main thread's acknowledgement: copies the ring's write index into its read index.
REX_HOOK_RAW(sub_8235E018) {
  REX_FUNC_PROLOGUE();
  const std::uint32_t ring = ctx.r3.u32;
  thps::flight::Note(thps::flight::kAck, 0, thps::flight::Word(base, ring + 20), thps::flight::Word(base, ring + 24), ring);
  __imp__sub_8235E018(ctx, base);
  thps::flight::Note(thps::flight::kAck, 1, thps::flight::Word(base, ring + 20), thps::flight::Word(base, ring + 24), ring);
}

// A render job finished with: releases its resources.
REX_HOOK_RAW(sub_8234ABE0) {
  REX_FUNC_PROLOGUE();
  thps::flight::Scope scope(thps::flight::kJobConsumed, ctx.r3.u32);
  __imp__sub_8234ABE0(ctx, base);
}

// The wait for a pass entry's async job. From the walk (sub_8235AA00 at 0x8235AAA4) it is the last thing before the list traversal,
// so that is where the list is scanned.
REX_HOOK_RAW(sub_82370BA0) {
  REX_FUNC_PROLOGUE();
  const std::uint32_t entry = ctx.r3.u32;
  const std::uint32_t caller = static_cast<std::uint32_t>(ctx.lr);
  std::uint32_t handle = 0xFFFFFFFFu;
  if (thps::flight::Plausible(entry)) handle = REX_LOAD_U32(entry + 60);
  thps::flight::Note(thps::flight::kEntryWait, 0, entry, handle, thps::flight::JobSlotWord0(base, handle), caller);
  __imp__sub_82370BA0(ctx, base);
  thps::flight::Note(thps::flight::kEntryWait, 1, entry, handle, thps::flight::JobSlotWord0(base, handle), caller);
  if (caller == thps::flight::kEntryWaitCaller && REXCVAR_GET(native_fault_b_probe)) thps::flight::ScanWalkList(base, entry);
  if (caller == thps::flight::kEntryWaitCaller) {
    static const std::uint32_t mode = REXCVAR_GET(native_walk_prefetch);
    static const std::uint32_t draw_value = REXCVAR_GET(native_walk_draw_prefetch);
    static const std::uint32_t draw_lead = draw_value & 15u;
    static const std::uint32_t draw_census = REXCVAR_GET(native_walk_draw_prefetch_census);
    if (mode != 0u || draw_lead != 0u || draw_census != 0u) {
      thps::flight::CaptureWalkAhead(base, entry, mode);
      thps::flight::t_ahead->draw_lead = draw_lead;
      thps::flight::t_ahead->draw_gap = (draw_value & 16u) != 0u ? 1u : 0u;
      thps::flight::t_ahead->draw_prime = (draw_value & 32u) != 0u;
      thps::flight::t_ahead->draw_ext = (draw_value & 64u) != 0u;
      thps::flight::t_ahead->draw_light = (draw_value & 128u) != 0u;
      thps::flight::t_ahead->draw_census = draw_census;
    }
  }
}
#endif  // !THPS_TITLE_STATE_DIAGNOSTICS

#if !defined(THPS_TITLE_STATE_DIAGNOSTICS) && !defined(THPS_FIXED_ITERATION_EXPERIMENT) && \
    !defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
// The handoff between the threads (render-worker-handoff.md): the main thread publishes the snapshot and the job list, the worker adopts
// them. The diagnostics unit and the fixed-iteration experiment define these addresses themselves.
REX_HOOK_RAW(sub_823602F8) {
  REX_FUNC_PROLOGUE();
  thps::flight::Scope scope(thps::flight::kPublishSnapshot);
  __imp__sub_823602F8(ctx, base);
}

REX_HOOK_RAW(sub_8235E308) {
  REX_FUNC_PROLOGUE();
  thps::flight::Scope scope(thps::flight::kAdoptSnapshot);
  __imp__sub_8235E308(ctx, base);
}

REX_HOOK_RAW(sub_8235C798) {
  REX_FUNC_PROLOGUE();
  const std::uint32_t manager = ctx.r3.u32;
  thps::target_race::BeforePublish(base);   // native_target_race_publish_delay_ms (diagnostic)
  thps::flight::Scope scope(thps::flight::kPublishList, manager, thps::flight::Word(base, manager + 92),
                            thps::flight::Word(base, manager + 96));
  __imp__sub_8235C798(ctx, base);
}

REX_HOOK_RAW(sub_8235A888) {
  REX_FUNC_PROLOGUE();
  const std::uint32_t manager = ctx.r3.u32;
  thps::flight::Scope scope(thps::flight::kTakeList, manager, thps::flight::Word(base, manager + 96),
                            thps::flight::Word(base, manager + 100));
  __imp__sub_8235A888(ctx, base);
}

REX_HOOK_RAW(sub_8235A878) {
  REX_FUNC_PROLOGUE();
  const std::uint32_t manager = ctx.r3.u32;
  thps::flight::Scope scope(thps::flight::kDiscardList, manager, thps::flight::Word(base, manager + 96),
                            thps::flight::Word(base, manager + 100));
  __imp__sub_8235A878(ctx, base);
  thps::ring_wait::NoteListTaken();   // guest_ring_wait_await_take: +96 is clear
}
#endif  // !THPS_TITLE_STATE_DIAGNOSTICS && !THPS_FIXED_ITERATION_EXPERIMENT

#if !defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
// The arena rotation. The UI geometry diagnostics define this address in retail_ui_command_bridge.cpp.
REX_HOOK_RAW(sub_822FC118) {
  REX_FUNC_PROLOGUE();
  const std::uint32_t arena = ctx.r3.u32;
  const bool tracked = thps::flight::Plausible(arena) && thps::flight::IsManagerArena(base, arena);
  std::uint32_t slots = 0, index = 0, capacity = 0;
  if (tracked) {
    slots = REX_LOAD_U32(arena + 256);
    index = REX_LOAD_U32(arena + 260);
    capacity = REX_LOAD_U32(arena + 264);
  }
  if (tracked) thps::flight::Note(thps::flight::kRotate, 0, arena, slots, index, capacity);
  __imp__sub_822FC118(ctx, base);
  if (tracked) thps::flight::Note(thps::flight::kRotate, 1, arena, slots, REX_LOAD_U32(arena + 260), capacity);
}
#endif  // !THPS_UI_GEOMETRY_DIAGNOSTICS

#if (defined(THPS_PERF_DIAGNOSTICS) || defined(THPS_NATIVE_REPLACEMENT)) && !defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
// The walk's item test. It was a bare census hook; the census behaviour is kept, and the fault B check is added in front of the call.
REX_HOOK_RAW(sub_8235A8F8) {
  REX_FUNC_PROLOGUE();
  if (thps::d3d_census::Enabled()) {
    const uint64_t call_index = thps::d3d_census::Note(thps::d3d_census::kSub8235A8F8);
    thps::d3d_census::NoteArgs(thps::d3d_census::kSub8235A8F8, call_index, ctx, base);
    thps::d3d_census::NoteSphere(thps::d3d_census::kSub8235A8F8, call_index, ctx, base);
  }
  if (ctx.r3.u32 == 0 && static_cast<std::uint32_t>(ctx.lr) == thps::flight::kItemTestCaller && REXCVAR_GET(native_fault_b_probe)) {
    static std::atomic<std::uint32_t> reports{0};
    const std::uint32_t n = reports.fetch_add(1, std::memory_order_relaxed) + 1;
    thps::flight::Note(thps::flight::kNullItem, 1, ctx.r24.u32, ctx.r28.u32, n);
    if (n <= 4) {
      const std::uint32_t payload = thps::flight::ReportNullNode(base, "item null", 0);
      if (payload != 0) {
        // A producer filled the node while the probe waited: carry on with the real item.
        ctx.r3.u64 = payload;
        ctx.r30.u64 = payload;
      }
    }
    if (ctx.r3.u32 == 0 && REXCVAR_GET(native_fault_b_skip)) return;  // r3 is zero: the walk reads that as "item not visible"
  }
  if (thps::flight::t_ahead != nullptr && static_cast<std::uint32_t>(ctx.lr) == thps::flight::kItemTestCaller) {
    static const std::uint32_t mode = REXCVAR_GET(native_walk_prefetch);
    thps::flight::StepWalkAhead(base, ctx.r24.u32, ctx.r3.u32, ctx.r4.u32, mode == 1u || mode == 3u);
    if (thps::flight::t_ahead->census && (thps::flight::t_ahead->hooks & ((1u << 20) - 1u)) == 0u) thps::flight::LogWalkAhead();
  }
  __imp__sub_8235A8F8(ctx, base);
  // The walk's tally, for the frame trace's walk-end marker.
  ++thps::flight::g_walk.tests;
  thps::flight::g_walk.passes += (ctx.r3.u32 & 0xFFu) != 0u ? 1u : 0u;
}
#endif
