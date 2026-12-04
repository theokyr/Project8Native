// Read-only call census over D3D9-X buffer-lifetime candidates.
//
// WHY THIS EXISTS
//
// L2 in perf-experiments-report-2.md replaces the first-consumer fingerprint -
// a content oracle, ~9.4 MB/frame of DRAM streaming on the thread that is 95.5%
// of the frame - with the provenance oracle D3D9 already has: a 360 title must
// Lock a vertex or index buffer to write it and Unlock when it is done.
// UnleashedRecomp hooks exactly that on the same statically-linked library and
// never hashes. The floor is 1.66 ms.
//
// It dies if THP8 never Locks: titles often allocate once and stream into the
// buffer from engine code without re-entering D3D9-X, which is how D35 died.
// So the first question is not "which function is Lock" but "does anything in
// this library get called at buffer-write rates from the title at all". That is
// a counting question, and this counts.
//
// CANDIDATE SELECTION - see deck-perf.md, "D3D9-X buffer-lifetime candidates"
//
// D3D9-X is statically linked, so there are no import names. UnleashedRecomp's
// buffer family gives the shape rather than the addresses: Lock takes four
// arguments and compiles to 0x48-0x50 bytes, its Unlock takes one and compiles
// to about 0x10, and they are adjacent. Applying that to the 1,952 generated
// functions in THP8's D3D9-X span (roughly 0x82350000-0x823C0000) leaves 89
// adjacent pairs. One collides with an address guest_swap_wait.h already owns
// and is dropped; the other 88 are hooked here.
//
// Deliberately NOT filtered by caller count. D3D9 methods are reached through
// the device or resource vtable and the generated sources are full of indirect
// calls, so the real entry point can have zero direct callers. The ledger in
// deck-perf.md ranks these 88 by title-side callers; this file does not.
//
// WHAT DISCRIMINATES, WITHOUT DISASSEMBLING ANYTHING
//
//   1. A Lock and its Unlock fire the SAME number of times.
//   2. A buffer-write Lock fires at a rate tied to buffer updates, not to the
//      ~2,667 draws or the ~8 passes a frame.
//   3. A pair that fires zero times in gameplay is not on the write path.
//
// Rule 3 is the cheap kill: if no pair clears it, L2 dies here for the cost of
// one bench run and the write-epoch build is never started.
//
// COST
//
// One cvar load per call when off. The report cadence is ten seconds and the
// lines are packed eight slots wide, because a per-frame diagnostic line buries
// the marks the bench harness reads out of the same log - that has broken a run
// before.

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(guest_d3d_buffer_census, false, "Guest",
                    "Count calls to candidate D3D9-X buffer-lifetime (Lock/Unlock) entry "
                    "points and log the nonzero totals every ten seconds. Read-only: every "
                    "hook chains straight to the generated body. Decides whether the title "
                    "writes its vertex and index buffers through D3D9-X at all, which is "
                    "the precondition for the producer write-signal lane (L2).");
REXCVAR_DEFINE_BOOL(guest_d3d_buffer_census_args, false, "Guest",
                    "With guest_d3d_buffer_census, log a few argument registers of the "
                    "rate-matched candidates on a per-slot stride chosen so the samples "
                    "land in gameplay rather than boot. Read-only and bounded: six lines "
                    "per function and then never again. A D3D9-X Lock is handed the "
                    "resource plus an offset/size/flags tail; its Unlock is handed the "
                    "resource and nothing else.");

namespace thps::d3d_buffer_census {

// Index order is the log's column order, and each even/odd index is one
// candidate Lock/Unlock pair in address order.
inline constexpr const char* kNames[] = {
    "82355D30", "82355D90", "82357A40", "82357A98", "8235DED8", "8235DF40", "823677C8", "82367800",
    "8236DC08", "8236DC40", "8236FA38", "8236FA90", "823712E8", "82371348", "82371898", "823718E0",
    "82375DB0", "82375DF0", "82375E00", "82375E58", "82375E68", "82375EB0", "82375F08", "82375F48",
    "82376000", "82376040", "823774E0", "82377548", "82377700", "82377768", "82377778", "823777E0",
    "823777F0", "82377858", "82377868", "823778D0", "82377900", "82377958", "82377A60", "82377AB8",
    "82377AC8", "82377B30", "82377D58", "82377DC0", "82377E50", "82377EB8", "82377F30", "82377F98",
    "82378220", "82378288", "82378448", "823784A8", "823785A0", "82378600", "82378728", "82378790",
    "823787A0", "82378808", "82378998", "823789E8", "823789F8", "82378A60", "82378F60", "82378FA8",
    "823796C0", "82379708", "8237BB68", "8237BBC0", "8237BC40", "8237BCA8", "82380A80", "82380AE8",
    "82380D70", "82380DB0", "82381248", "82381290", "82385AB0", "82385B00", "82385D48", "82385D98",
    "8238A970", "8238A9C0", "8238DFC0", "8238E000", "82391C50", "82391CA0", "823929B8", "82392A18",
    "823981C0", "82398200", "82398220", "82398288", "82399310", "82399378", "8239A990", "8239A9F8",
    "8239AE90", "8239AED0", "8239AFA0", "8239AFE0", "8239B918", "8239B970", "8239BB20", "8239BB78",
    "8239C010", "8239C048", "823A37F8", "823A3838", "823A3BC8", "823A3C30", "823A6070", "823A60C0",
    "823A6AE0", "823A6B40", "823A74A0", "823A74E0", "823AA288", "823AA2C8", "823ABD50", "823ABDB8",
    "823AC418", "823AC450", "823AC4D8", "823AC530", "823AC5C0", "823AC628", "823B2C78", "823B2CC0",
    "823B6BD8", "823B6C38", "823B6C48", "823B6CA8", "823B6CB8", "823B6D18", "823B6F70", "823B6FB0",
    "823B7028", "823B7068", "823B7330", "823B7370", "823B7638", "823B7688", "823B7698", "823B76E0",
    "823B76F0", "823B7738", "823B7AC8", "823B7B08", "823B8450", "823B8490", "823B8540", "823B85A8",
    "823B8800", "823B8850", "823B8870", "823B88A8", "823B88C0", "823B88F8", "823B8910", "823B8948",
    "823B8960", "823B89A0", "823B89B8", "823B89F8", "823B8A10", "823B8A50", "823B8A68", "823B8AA8",
    "823B8AC0", "823B8B08", "823BA158", "823BA1B8", "823BA1C8", "823BA228", "823BF9E0", "823BFA20",
};

inline constexpr uint32_t kSlotCount = static_cast<uint32_t>(std::size(kNames));
static_assert(kSlotCount % 2 == 0, "slots are Lock/Unlock pairs");

inline std::atomic<uint64_t> g_counts[kSlotCount];
inline std::atomic<uint64_t> g_report_gate{0};

inline bool Enabled() { return REXCVAR_GET(guest_d3d_buffer_census); }

// Ten seconds, packed. The gate keeps the clock read off all but one call in
// 65,536 because these hooks sit on library-internal paths that may be very
// hot, and a diagnostic that perturbs the thread it is measuring tells you
// about itself instead of the title.
inline void MaybeReport() {
  if ((g_report_gate.fetch_add(1, std::memory_order_relaxed) & 0xFFFF) != 0) {
    return;
  }
  using clock = std::chrono::steady_clock;
  static std::atomic<int64_t> last_ns{0};
  const int64_t now =
      std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now().time_since_epoch())
          .count();
  int64_t previous = last_ns.load(std::memory_order_relaxed);
  if (previous != 0 && now - previous < 10'000'000'000LL) {
    return;
  }
  if (!last_ns.compare_exchange_strong(previous, now, std::memory_order_relaxed)) {
    return;
  }
  if (previous == 0) {
    return;
  }
  std::string line;
  uint32_t on_line = 0;
  for (uint32_t i = 0; i < kSlotCount; ++i) {
    const uint64_t total = g_counts[i].load(std::memory_order_relaxed);
    if (!total) {
      continue;
    }
    line += kNames[i];
    line += "=";
    line += std::to_string(total);
    line += " ";
    if (++on_line == 8) {
      REXLOG_INFO("guest-d3d-buffer-census: {}", line);
      line.clear();
      on_line = 0;
    }
  }
  if (on_line) {
    REXLOG_INFO("guest-d3d-buffer-census: {}", line);
  }
  if (!on_line && line.empty()) {
    REXLOG_INFO("guest-d3d-buffer-census: no candidate fired");
  }
}

// ---------------------------------------------------------------- arguments
//
// The counting pass found six groups of functions whose call rate matches
// EXACTLY across three consecutive ten-second intervals - the enter/exit
// signature a Lock/Unlock pair has and almost nothing else does. Counting
// cannot say what they are; arguments can. A D3D9-X Lock is handed the
// resource in r3 and an offset/size/flags tail, and its Unlock is handed the
// same resource and nothing else.
//
// Sampling is per slot and late, because the first calls of anything in this
// library land during boot and level load - the wrong calls entirely. Each
// shortlisted slot carries a first-index and a stride chosen from its own
// measured total, so the samples fall across gameplay, and each prints at most
// kArgLines lines however long the run is.
inline constexpr uint64_t kArgLines = 6;

struct ArgPlan {
  const char* name;
  uint64_t first;
  uint64_t stride;
};

inline constexpr ArgPlan kArgPlans[] = {
    // rate-matched group, ~912 calls/frame
    {"823AC5C0", 1500000, 100000}, {"823AC628", 1500000, 100000},
    // rate-matched group, ~169 calls/frame - the buffer-update order of
    // magnitude, and the pair with the most title-side callers in the ledger
    {"823981C0", 1200000, 80000},  {"82398200", 1200000, 80000},
    // rate-matched group, ~43 calls/frame
    {"823B6F70", 150000, 10000},   {"823B7AC8", 150000, 10000},
    // rate-matched group, ~2 calls/frame
    {"82385B00", 2000, 200},       {"823B7028", 2000, 200},
    // rate-matched groups, ~1 call/frame - what a single dynamic buffer locked
    // once per frame would look like
    {"8235DED8", 5000, 400},       {"823712E8", 25000, 2000},
    {"8236DC08", 3500, 300},       {"8239AFA0", 9000, 600},
    {"823A6070", 3500, 300},       {"823A60C0", 1700, 150},
    // adjacent, identically shaped, EXACTLY equal totals, and dead after load:
    // the allocate-once pattern that killed D35, worth confirming
    {"823BA1C8", 100, 800},        {"823BA228", 100, 800},
};

inline std::atomic<uint64_t> g_arg_lines[kSlotCount];

inline const ArgPlan* PlanFor(uint32_t slot) {
  for (const ArgPlan& plan : kArgPlans) {
    // Pointer comparison is enough: both sides are the same string literals.
    if (plan.name[0] == kNames[slot][0] && plan.name[1] == kNames[slot][1] &&
        plan.name[2] == kNames[slot][2] && plan.name[3] == kNames[slot][3] &&
        plan.name[4] == kNames[slot][4] && plan.name[5] == kNames[slot][5] &&
        plan.name[6] == kNames[slot][6] && plan.name[7] == kNames[slot][7]) {
      return &plan;
    }
  }
  return nullptr;
}

inline void NoteArgs(uint32_t slot, uint64_t index, const auto& ctx, uint8_t* base) {
  if (!REXCVAR_GET(guest_d3d_buffer_census_args)) {
    return;
  }
  const ArgPlan* plan = PlanFor(slot);
  if (!plan || index < plan->first || ((index - plan->first) % plan->stride) >= 2) {
    return;
  }
  if (g_arg_lines[slot].fetch_add(1, std::memory_order_relaxed) >= kArgLines) {
    return;
  }
  REXLOG_INFO(
      "guest-d3d-buffer-args: sub_{} #{} r3={:08X} r4={:08X} r5={:08X} r6={:08X} "
      "r7={:08X} r8={:08X}",
      kNames[slot], index, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
      ctx.r8.u32);
  // The object behind r3, read-only. This is what separates the two readings
  // the rates alone cannot: a D3D9-X buffer descriptor carries a GPU-visible
  // base address (0x1xxxxxxx physical or 0xBxxxxxxx virtual) and a size, while
  // a refcounted engine object carries a vtable pointer in the 0x82xxxxxx code
  // range and a small integer. Guest pointers on this title live in the low 32
  // bits; anything outside the guest arena is not an object.
  const uint32_t object = ctx.r3.u32;
  if (object < 0x1000u || object >= 0xC0000000u) {
    return;
  }
  std::string words;
  for (uint32_t i = 0; i < 10; ++i) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08X ", REX_LOAD_U32(object + i * 4));
    words += buf;
  }
  REXLOG_INFO("guest-d3d-buffer-obj:  sub_{} #{} [r3]= {}", kNames[slot], index, words);
}

inline void Note(uint32_t slot, const auto& ctx, uint8_t* base) {
  const uint64_t index = g_counts[slot].fetch_add(1, std::memory_order_relaxed);
  NoteArgs(slot, index, ctx, base);
  MaybeReport();
}

}  // namespace thps::d3d_buffer_census

// Generated guest functions expose their original bodies through weak ELF
// aliases; Mach-O has no equivalent, matching guest_u8x4_unpack.h.
#if !defined(__APPLE__) || defined(THPS_P8_SDK_UPSTREAM)   // upstream codegen: weak thunks on Mach-O, hooks override them

#define THPS_D3D_BUFFER_HOOK(addr, slot)              \
  REX_HOOK_RAW(addr) {                                \
    REX_FUNC_PROLOGUE();                              \
    if (thps::d3d_buffer_census::Enabled()) {         \
      thps::d3d_buffer_census::Note(slot, ctx, base); \
    }                                                 \
    __imp__##addr(ctx, base);                         \
  }

THPS_D3D_BUFFER_HOOK(sub_82355D30, 0)
THPS_D3D_BUFFER_HOOK(sub_82355D90, 1)
THPS_D3D_BUFFER_HOOK(sub_82357A40, 2)
THPS_D3D_BUFFER_HOOK(sub_82357A98, 3)
THPS_D3D_BUFFER_HOOK(sub_8235DED8, 4)
THPS_D3D_BUFFER_HOOK(sub_8235DF40, 5)
THPS_D3D_BUFFER_HOOK(sub_823677C8, 6)
THPS_D3D_BUFFER_HOOK(sub_82367800, 7)
THPS_D3D_BUFFER_HOOK(sub_8236DC08, 8)
THPS_D3D_BUFFER_HOOK(sub_8236DC40, 9)
THPS_D3D_BUFFER_HOOK(sub_8236FA38, 10)
THPS_D3D_BUFFER_HOOK(sub_8236FA90, 11)
THPS_D3D_BUFFER_HOOK(sub_823712E8, 12)
THPS_D3D_BUFFER_HOOK(sub_82371348, 13)
THPS_D3D_BUFFER_HOOK(sub_82371898, 14)
THPS_D3D_BUFFER_HOOK(sub_823718E0, 15)
THPS_D3D_BUFFER_HOOK(sub_82375DB0, 16)
THPS_D3D_BUFFER_HOOK(sub_82375DF0, 17)
THPS_D3D_BUFFER_HOOK(sub_82375E00, 18)
THPS_D3D_BUFFER_HOOK(sub_82375E58, 19)
THPS_D3D_BUFFER_HOOK(sub_82375E68, 20)
THPS_D3D_BUFFER_HOOK(sub_82375EB0, 21)
THPS_D3D_BUFFER_HOOK(sub_82375F08, 22)
THPS_D3D_BUFFER_HOOK(sub_82375F48, 23)
THPS_D3D_BUFFER_HOOK(sub_82376000, 24)
THPS_D3D_BUFFER_HOOK(sub_82376040, 25)
THPS_D3D_BUFFER_HOOK(sub_823774E0, 26)
THPS_D3D_BUFFER_HOOK(sub_82377548, 27)
THPS_D3D_BUFFER_HOOK(sub_82377700, 28)
THPS_D3D_BUFFER_HOOK(sub_82377768, 29)
THPS_D3D_BUFFER_HOOK(sub_82377778, 30)
THPS_D3D_BUFFER_HOOK(sub_823777E0, 31)
THPS_D3D_BUFFER_HOOK(sub_823777F0, 32)
THPS_D3D_BUFFER_HOOK(sub_82377858, 33)
THPS_D3D_BUFFER_HOOK(sub_82377868, 34)
THPS_D3D_BUFFER_HOOK(sub_823778D0, 35)
THPS_D3D_BUFFER_HOOK(sub_82377900, 36)
THPS_D3D_BUFFER_HOOK(sub_82377958, 37)
THPS_D3D_BUFFER_HOOK(sub_82377A60, 38)
THPS_D3D_BUFFER_HOOK(sub_82377AB8, 39)
THPS_D3D_BUFFER_HOOK(sub_82377AC8, 40)
THPS_D3D_BUFFER_HOOK(sub_82377B30, 41)
THPS_D3D_BUFFER_HOOK(sub_82377D58, 42)
THPS_D3D_BUFFER_HOOK(sub_82377DC0, 43)
THPS_D3D_BUFFER_HOOK(sub_82377E50, 44)
THPS_D3D_BUFFER_HOOK(sub_82377EB8, 45)
THPS_D3D_BUFFER_HOOK(sub_82377F30, 46)
THPS_D3D_BUFFER_HOOK(sub_82377F98, 47)
THPS_D3D_BUFFER_HOOK(sub_82378220, 48)
THPS_D3D_BUFFER_HOOK(sub_82378288, 49)
THPS_D3D_BUFFER_HOOK(sub_82378448, 50)
THPS_D3D_BUFFER_HOOK(sub_823784A8, 51)
THPS_D3D_BUFFER_HOOK(sub_823785A0, 52)
THPS_D3D_BUFFER_HOOK(sub_82378600, 53)
THPS_D3D_BUFFER_HOOK(sub_82378728, 54)
THPS_D3D_BUFFER_HOOK(sub_82378790, 55)
THPS_D3D_BUFFER_HOOK(sub_823787A0, 56)
THPS_D3D_BUFFER_HOOK(sub_82378808, 57)
THPS_D3D_BUFFER_HOOK(sub_82378998, 58)
THPS_D3D_BUFFER_HOOK(sub_823789E8, 59)
THPS_D3D_BUFFER_HOOK(sub_823789F8, 60)
THPS_D3D_BUFFER_HOOK(sub_82378A60, 61)
THPS_D3D_BUFFER_HOOK(sub_82378F60, 62)
THPS_D3D_BUFFER_HOOK(sub_82378FA8, 63)
THPS_D3D_BUFFER_HOOK(sub_823796C0, 64)
THPS_D3D_BUFFER_HOOK(sub_82379708, 65)
THPS_D3D_BUFFER_HOOK(sub_8237BB68, 66)
THPS_D3D_BUFFER_HOOK(sub_8237BBC0, 67)
THPS_D3D_BUFFER_HOOK(sub_8237BC40, 68)
THPS_D3D_BUFFER_HOOK(sub_8237BCA8, 69)
THPS_D3D_BUFFER_HOOK(sub_82380A80, 70)
THPS_D3D_BUFFER_HOOK(sub_82380AE8, 71)
THPS_D3D_BUFFER_HOOK(sub_82380D70, 72)
THPS_D3D_BUFFER_HOOK(sub_82380DB0, 73)
THPS_D3D_BUFFER_HOOK(sub_82381248, 74)
THPS_D3D_BUFFER_HOOK(sub_82381290, 75)
THPS_D3D_BUFFER_HOOK(sub_82385AB0, 76)
THPS_D3D_BUFFER_HOOK(sub_82385B00, 77)
THPS_D3D_BUFFER_HOOK(sub_82385D48, 78)
THPS_D3D_BUFFER_HOOK(sub_82385D98, 79)
THPS_D3D_BUFFER_HOOK(sub_8238A970, 80)
THPS_D3D_BUFFER_HOOK(sub_8238A9C0, 81)
THPS_D3D_BUFFER_HOOK(sub_8238DFC0, 82)
THPS_D3D_BUFFER_HOOK(sub_8238E000, 83)
THPS_D3D_BUFFER_HOOK(sub_82391C50, 84)
THPS_D3D_BUFFER_HOOK(sub_82391CA0, 85)
THPS_D3D_BUFFER_HOOK(sub_823929B8, 86)
THPS_D3D_BUFFER_HOOK(sub_82392A18, 87)
THPS_D3D_BUFFER_HOOK(sub_823981C0, 88)
THPS_D3D_BUFFER_HOOK(sub_82398200, 89)
THPS_D3D_BUFFER_HOOK(sub_82398220, 90)
THPS_D3D_BUFFER_HOOK(sub_82398288, 91)
THPS_D3D_BUFFER_HOOK(sub_82399310, 92)
THPS_D3D_BUFFER_HOOK(sub_82399378, 93)
THPS_D3D_BUFFER_HOOK(sub_8239A990, 94)
THPS_D3D_BUFFER_HOOK(sub_8239A9F8, 95)
THPS_D3D_BUFFER_HOOK(sub_8239AE90, 96)
THPS_D3D_BUFFER_HOOK(sub_8239AED0, 97)
THPS_D3D_BUFFER_HOOK(sub_8239AFA0, 98)
THPS_D3D_BUFFER_HOOK(sub_8239AFE0, 99)
THPS_D3D_BUFFER_HOOK(sub_8239B918, 100)
THPS_D3D_BUFFER_HOOK(sub_8239B970, 101)
THPS_D3D_BUFFER_HOOK(sub_8239BB20, 102)
THPS_D3D_BUFFER_HOOK(sub_8239BB78, 103)
THPS_D3D_BUFFER_HOOK(sub_8239C010, 104)
THPS_D3D_BUFFER_HOOK(sub_8239C048, 105)
THPS_D3D_BUFFER_HOOK(sub_823A37F8, 106)
THPS_D3D_BUFFER_HOOK(sub_823A3838, 107)
THPS_D3D_BUFFER_HOOK(sub_823A3BC8, 108)
THPS_D3D_BUFFER_HOOK(sub_823A3C30, 109)
THPS_D3D_BUFFER_HOOK(sub_823A6070, 110)
THPS_D3D_BUFFER_HOOK(sub_823A60C0, 111)
THPS_D3D_BUFFER_HOOK(sub_823A6AE0, 112)
THPS_D3D_BUFFER_HOOK(sub_823A6B40, 113)
THPS_D3D_BUFFER_HOOK(sub_823A74A0, 114)
THPS_D3D_BUFFER_HOOK(sub_823A74E0, 115)
THPS_D3D_BUFFER_HOOK(sub_823AA288, 116)
THPS_D3D_BUFFER_HOOK(sub_823AA2C8, 117)
THPS_D3D_BUFFER_HOOK(sub_823ABD50, 118)
THPS_D3D_BUFFER_HOOK(sub_823ABDB8, 119)
THPS_D3D_BUFFER_HOOK(sub_823AC418, 120)
THPS_D3D_BUFFER_HOOK(sub_823AC450, 121)
THPS_D3D_BUFFER_HOOK(sub_823AC4D8, 122)
THPS_D3D_BUFFER_HOOK(sub_823AC530, 123)
THPS_D3D_BUFFER_HOOK(sub_823AC5C0, 124)
THPS_D3D_BUFFER_HOOK(sub_823AC628, 125)
THPS_D3D_BUFFER_HOOK(sub_823B2C78, 126)
THPS_D3D_BUFFER_HOOK(sub_823B2CC0, 127)
THPS_D3D_BUFFER_HOOK(sub_823B6BD8, 128)
THPS_D3D_BUFFER_HOOK(sub_823B6C38, 129)
THPS_D3D_BUFFER_HOOK(sub_823B6C48, 130)
THPS_D3D_BUFFER_HOOK(sub_823B6CA8, 131)
THPS_D3D_BUFFER_HOOK(sub_823B6CB8, 132)
THPS_D3D_BUFFER_HOOK(sub_823B6D18, 133)
THPS_D3D_BUFFER_HOOK(sub_823B6F70, 134)
THPS_D3D_BUFFER_HOOK(sub_823B6FB0, 135)
THPS_D3D_BUFFER_HOOK(sub_823B7028, 136)
THPS_D3D_BUFFER_HOOK(sub_823B7068, 137)
THPS_D3D_BUFFER_HOOK(sub_823B7330, 138)
THPS_D3D_BUFFER_HOOK(sub_823B7370, 139)
THPS_D3D_BUFFER_HOOK(sub_823B7638, 140)
THPS_D3D_BUFFER_HOOK(sub_823B7688, 141)
THPS_D3D_BUFFER_HOOK(sub_823B7698, 142)
THPS_D3D_BUFFER_HOOK(sub_823B76E0, 143)
THPS_D3D_BUFFER_HOOK(sub_823B76F0, 144)
THPS_D3D_BUFFER_HOOK(sub_823B7738, 145)
THPS_D3D_BUFFER_HOOK(sub_823B7AC8, 146)
THPS_D3D_BUFFER_HOOK(sub_823B7B08, 147)
THPS_D3D_BUFFER_HOOK(sub_823B8450, 148)
THPS_D3D_BUFFER_HOOK(sub_823B8490, 149)
THPS_D3D_BUFFER_HOOK(sub_823B8540, 150)
THPS_D3D_BUFFER_HOOK(sub_823B85A8, 151)
THPS_D3D_BUFFER_HOOK(sub_823B8800, 152)
THPS_D3D_BUFFER_HOOK(sub_823B8850, 153)
THPS_D3D_BUFFER_HOOK(sub_823B8870, 154)
THPS_D3D_BUFFER_HOOK(sub_823B88A8, 155)
THPS_D3D_BUFFER_HOOK(sub_823B88C0, 156)
THPS_D3D_BUFFER_HOOK(sub_823B88F8, 157)
THPS_D3D_BUFFER_HOOK(sub_823B8910, 158)
THPS_D3D_BUFFER_HOOK(sub_823B8948, 159)
THPS_D3D_BUFFER_HOOK(sub_823B8960, 160)
THPS_D3D_BUFFER_HOOK(sub_823B89A0, 161)
THPS_D3D_BUFFER_HOOK(sub_823B89B8, 162)
THPS_D3D_BUFFER_HOOK(sub_823B89F8, 163)
THPS_D3D_BUFFER_HOOK(sub_823B8A10, 164)
THPS_D3D_BUFFER_HOOK(sub_823B8A50, 165)
THPS_D3D_BUFFER_HOOK(sub_823B8A68, 166)
THPS_D3D_BUFFER_HOOK(sub_823B8AA8, 167)
THPS_D3D_BUFFER_HOOK(sub_823B8AC0, 168)
THPS_D3D_BUFFER_HOOK(sub_823B8B08, 169)
THPS_D3D_BUFFER_HOOK(sub_823BA158, 170)
THPS_D3D_BUFFER_HOOK(sub_823BA1B8, 171)
THPS_D3D_BUFFER_HOOK(sub_823BA1C8, 172)
THPS_D3D_BUFFER_HOOK(sub_823BA228, 173)
THPS_D3D_BUFFER_HOOK(sub_823BF9E0, 174)
THPS_D3D_BUFFER_HOOK(sub_823BFA20, 175)

#undef THPS_D3D_BUFFER_HOOK

#endif  // !__APPLE__
