// Flight recorder for the main/worker render handoff (fault B).
//
// A lock-free ring of timestamped, thread-tagged events written from the hooks that bracket the handoff: the main thread's frame-end
// publication and its wait, the worker's three phases (E020, E680, E200), the consumer and its walks, the arena rotations and the
// job waits. Nothing is read from the ring until the walk finds a list node with no payload, and then the last few hundred events
// are logged in order. The point is to see which events of the other thread fall inside the walk that faulted, so the release
// point that is missing can be named from evidence, not guessed.
//
// Recording costs one atomic increment and one 32-byte store. It does not lock, allocate or call the guest.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>

#include <rex/logging.h>
#include <rex/thread.h>

namespace thps::flight {

enum Tag : std::uint16_t {
  kWorkerE020,      // a worker loop phase: adopt the published snapshot and list
  kWorkerE680,      // the consumer phase: device setup, then the walk of every published job
  kWorkerE200,      // the render body: the swap wait and the present
  kConsumer,        // sub_8235CBC0: a=manager b=list head at +100
  kJobRead,         // the consumer reads one job off its local array: a=job b=jobs remaining c=manager
  kJobConsumed,     // sub_8234ABE0 on a job: a=job
  kWalk,            // sub_8235AA00: a=rs b=pass index c=flags d=job
  kEntryWait,       // sub_82370BA0 on a pass entry: a=entry b=job handle at +60 c=slot word 0 d=lr
  kJobWait,         // sub_821E6928: a=job handle b=lr
  kMainWait,        // the main thread's ring wait, sub_8235DF50: a=ring+20 b=ring+24 c=started d=completed
  kMainWaitWrapper, // sub_8235E0B8
  kAck,             // sub_8235E018: a=ring+20 b=ring+24
  kPublishList,     // sub_8235C798: the frame-end publication: a=manager b=manager+92 c=manager+96
  kPublishSnapshot, // sub_823602F8
  kAdoptSnapshot,   // sub_8235E308
  kTakeList,        // sub_8235A888: a=manager b=manager+96 c=manager+100
  kDiscardList,     // sub_8235A878
  kRotate,          // sub_822FC118 on an arena: a=arena b=slots c=slot index d=capacity
  kFactory,         // sub_8234AA98: a=the new job
  kScope,           // a census scope slot: a=slot (see guest_d3d_census.h kNames)
  kNullItem,        // the walk found a node with no payload
  kDevicePoll,      // sub_823BF8B0, the device's "anything outstanding" poll, answered idle natively: a=lr (the caller)
  kStaleState,      // the 82359E88 guard cleared a stale nested-state flag: a=object b=state c=owner
  kGuestWrite,      // a write to the watched guest page (native_watch_guest_address), on the writing thread: a=physical start b=length
  kTargetCreate,    // sub_8234AD38, a job's render target created (target_race_probe.h): a=job b=target (end) c=lr
  kTargetRelease,   // sub_8234ADA8, a job's render target released to the deferred free list: a=job b=target c=lr
  kTargetFlush,     // sub_8236FAA8, the deferred free list freed: a=list head
  kJobBegin,        // sub_8234AE60, the worker begins a job's pass: a=job b=target c=[target+16] d=[target+20]
  kTargetRace,      // target_race_probe.h: a job's pass began while (phase 0) or after (phase 1, in this walk) another thread changed its target
  kTagCount,
};

inline constexpr const char* kTagNames[kTagCount] = {
    "E020",     "E680",       "E200",         "consumer",      "job-read", "job-consumed", "walk",
    "entry-wait", "job-wait", "main-wait",    "main-wait-wrap", "ack",     "publish-list", "publish-snap",
    "adopt-snap", "take-list", "discard-list", "rotate",       "factory",  "scope",        "NULL-ITEM",
    "device-poll", "STALE-STATE", "GUEST-WRITE", "target-create", "target-release", "target-flush", "job-begin", "TARGET-RACE",
};

// phase 0 = begin or a point event, 1 = end.
struct Event {
  std::uint64_t ns = 0;
  std::uint32_t tid = 0;
  std::uint16_t tag = 0;
  std::uint16_t phase = 0;
  std::uint32_t a = 0, b = 0, c = 0, d = 0;
};
static_assert(sizeof(Event) == 32);

inline constexpr std::uint32_t kCapacity = 1u << 15;  // 1 MB
inline Event g_ring[kCapacity];
inline std::atomic<std::uint64_t> g_next{0};

inline std::uint64_t NowNs() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

inline std::uint32_t Tid() {
  static thread_local std::uint32_t tid = rex::thread::current_thread_id();
  return tid;
}

inline void Note(Tag tag, std::uint16_t phase, std::uint32_t a = 0, std::uint32_t b = 0, std::uint32_t c = 0,
                 std::uint32_t d = 0) {
  const std::uint64_t slot = g_next.fetch_add(1, std::memory_order_relaxed);
  Event& e = g_ring[slot & (kCapacity - 1)];
  e.ns = NowNs();
  e.tid = Tid();
  e.tag = tag;
  e.phase = phase;
  e.a = a;
  e.b = b;
  e.c = c;
  e.d = d;
}

// Log the newest `count` events, oldest first, with the time relative to the first of them.
inline void Dump(const char* why, std::uint32_t count) {
  const std::uint64_t end = g_next.load(std::memory_order_relaxed);
  const std::uint64_t available = end < kCapacity ? end : kCapacity;
  const std::uint64_t n = count < available ? count : available;
  if (n == 0) return;
  const std::uint64_t first = end - n;
  const std::uint64_t t0 = g_ring[first & (kCapacity - 1)].ns;
  REXLOG_INFO("flight: dump '{}' events={} window_ms={:.3f}", why, n,
              static_cast<double>(g_ring[(end - 1) & (kCapacity - 1)].ns - t0) / 1.0e6);
  for (std::uint64_t i = first; i < end; ++i) {
    const Event& e = g_ring[i & (kCapacity - 1)];
    const char* name = e.tag < kTagCount ? kTagNames[e.tag] : "?";
    REXLOG_INFO("flight: {:+10.3f} t={} {}{} a={:08X} b={:08X} c={:08X} d={:08X}",
                static_cast<double>(static_cast<std::int64_t>(e.ns - t0)) / 1.0e6, e.tid, name,
                e.phase == 0 ? "" : " end", e.a, e.b, e.c, e.d);
  }
}

// A guest pointer that could be a heap object: aligned and inside the title's address space. Not proof it is mapped, so the
// callers use it only for pointers a live list holds.
inline bool Plausible(std::uint32_t address) {
  return (address & 3u) == 0 && address >= 0x10000000u && address < 0xE0000000u;
}

// What the render thread's current walk (sub_8235AA00) is working on, so a later hook on the same thread can name the list. Plain
// data; filled by the walk's hook and by the pass-entry wait that precedes the list traversal.
struct WalkProbe {
  std::uint32_t serial = 0;  // walks begun on this thread
  std::uint32_t rs = 0;      // r3: the manager
  std::uint32_t flags = 0;   // r4
  std::uint32_t idx = 0;     // r5: the pass index
  std::uint32_t entry = 0;   // the pass entry the walk traverses, once known
  std::uint32_t head = 0;    // the entry's list head (+36) after the entry wait
  std::uint32_t handle = 0;  // the entry's job handle (+60)
  std::uint32_t nodes = 0;   // list length at the scan
  std::uint32_t nulls = 0;   // nodes with no payload at the scan
  std::uint32_t first_null = 0;
  std::uint32_t previous_next = 0;  // the next pointer the last item test saw: the node after the one being tested
  std::uint32_t tests = 0;   // item tests (sub_8235A8F8) the walk has made
  std::uint32_t passes = 0;  // of those, the ones that said the item is visible
};
inline thread_local WalkProbe g_walk;

// native_walk_prefetch (walk-investigation-5 design B, with decomp-speed-leads L3's load gating): the pass's nodes and items, captured by
// the list scan after the entry wait, and the objects and states the item-test hook derived K steps ahead of the title. The item-test
// hook fills it; the 82359E88 guard (native_runtime_core.cpp) reads it for the census's object hits.
struct WalkAhead {
  static constexpr std::uint32_t kCap = 8192;
  std::array<std::uint32_t, kCap + 1> node{}, item{}, object{};
  std::uint32_t count = 0;   // nodes captured; node[count] is the list's terminator
  std::uint32_t cursor = 0;  // the index the next hook's r24 (node(i+1)) should match
  bool live = false;
  bool census = false;
  // Census counters, process-cumulative for this thread.
  std::uint64_t hooks = 0, in_sync = 0, resyncs = 0, stops = 0, passes = 0, nodes = 0, long_passes = 0, item_hits = 0, item_tests = 0,
                object_hits = 0, object_tests = 0, max_nodes = 0;
  std::array<std::uint32_t, 8> request{};
  std::array<std::uint64_t, 8> request_hooks{};
  // native_walk_draw_prefetch: the draw-time chain of each type-1 node's mesh, one level per item test, so every load hits a line the
  // previous level prefetched. progress[j] = (pass serial << 4) | the last level done for node j in this pass; a level runs only when the
  // one before it ran for the same node in the same pass (a resync or a short pass leaves the rest of the chain alone).
  static constexpr std::uint32_t kPairs = 4;  // samplers followed per mesh
  std::uint32_t draw_lead = 0;                // 0 off; the last level (texture fetch line) runs this many item tests ahead
  std::uint32_t draw_gap = 0;                 // 1: levels 0-1 one more test ahead (two tests between level 1 and level 2)
  bool draw_prime = false;                    // run the pass head's chain at its first item test
  bool draw_ext = false;                      // +64: also the list node, the index buffer, the shader programs and the material pass
  bool draw_light = false;                    // +128: also the light set 82355AD0 unpacks ([item+8], 82354BE0's 252-byte source)
  std::uint32_t draw_census = 0;              // 1 counters at the 82359E88 hook, 2 also time the three lines' loads there
  std::uint32_t serial = 0;                   // passes captured
  std::uint32_t last_i = 0;                   // the node under test at the last item-test hook
  bool last_live = false;
  std::array<std::uint32_t, kCap + 1> progress{}, mesh{}, mat{}, vb{}, custom{}, tech{}, detail{}, pass{}, arr{};
  std::array<std::uint32_t, kCap + 1> ib{}, technique{}, vs{}, ps{}, mpass{};  // draw_ext's objects
  std::array<std::uint32_t, kCap + 1> light{};                                  // draw_light's light set (0: none issued)
  std::array<std::uint8_t, kCap + 1> samplers{};
  std::array<std::array<std::uint32_t, kPairs>, kCap + 1> pair{}, tex{};
  struct DrawCensus {
    std::uint64_t draws = 0, located = 0, mesh_hits = 0, vb_hits = 0, custom = 0, chain_full = 0, pair_hits = 0, pair_tests = 0,
                  tex_hits = 0, tex_tests = 0, issued_vb = 0, issued_pair = 0, issued_tex = 0;
    // load timing (TSC ticks) buckets: < 100, < 200, < 400, >= 400
    std::array<std::uint64_t, 4> t_vb{}, t_pair{}, t_tex{};
    std::uint64_t ticks_vb = 0, ticks_pair = 0, ticks_tex = 0;
    // draw_ext: hits (the chain's object is the one the draw uses) and load timing of the index buffer (+24), the vertex / pixel
    // programs' stage blocks (+892 / +60), the material pass (+4) and the list node (+12)
    std::uint64_t ext_tests = 0, ib_hits = 0, vs_hits = 0, ps_hits = 0, mp_hits = 0, issued_ib = 0, issued_vs = 0, issued_ps = 0,
                  issued_mp = 0;
    std::uint32_t sample_vs = 0, sample_ps = 0;  // the first program words seen (which range the programs live in)
    std::array<std::uint64_t, 4> t_ib{}, t_vs{}, t_ps{}, t_mp{}, t_node{};
    std::uint64_t ticks_ib = 0, ticks_vs = 0, ticks_ps = 0, ticks_mp = 0, ticks_node = 0;
    // draw_light: 82354BE0 calls on the walk, those whose source the chain prefetched for the node under test, and the source's
    // +244 line (the unpack's first load) timed at the call
    std::uint64_t light_calls = 0, light_hits = 0, issued_light = 0;
    std::array<std::uint64_t, 4> t_light{};
    std::uint64_t ticks_light = 0;
  } dc;
};
// native_walk_draw_prefetch's guest addresses (flight_hooks.h StepDrawAhead, the 82359E88 census).
inline constexpr std::uint32_t kDrawOverride = 0x827F0050u + 15092u;  // the render state's stream-0 override (a morph target)
inline constexpr std::uint32_t kPassSelect = 0x82816D14u;             // 82375068's word: the technique's pass row (823577B8)
inline constexpr std::uint32_t kCustomDraw = 0x82355FF8u;             // {vt_820165D4} vfunc 1, the custom material draw
inline thread_local WalkAhead* t_ahead = nullptr;  // allocated by the walk thread on its first pass with the cvar on

inline void NoteWalkBegin(std::uint32_t rs, std::uint32_t flags, std::uint32_t idx) {
  const std::uint32_t serial = g_walk.serial + 1;
  g_walk = WalkProbe{};
  g_walk.serial = serial;
  g_walk.rs = rs;
  g_walk.flags = flags;
  g_walk.idx = idx;
}

// A big-endian guest word, for callers that have `base` but not the REX_LOAD macros in scope. Linux and macOS arm64 layout: no physical-window
// host offset below 0xE0000000, and the callers only pass heap and global addresses.
inline std::uint32_t GuestLoad32(const std::uint8_t* base, std::uint32_t address) {
  if (!Plausible(address)) return 0xFFFFFFFFu;
  return __builtin_bswap32(*reinterpret_cast<const volatile std::uint32_t*>(base + address));
}

// RAII scope: begin on construction, end on destruction.
class Scope {
 public:
  Scope(Tag tag, std::uint32_t a = 0, std::uint32_t b = 0, std::uint32_t c = 0, std::uint32_t d = 0)
      : tag_(tag), a_(a), b_(b), c_(c), d_(d) {
    Note(tag_, 0, a_, b_, c_, d_);
  }
  ~Scope() { Note(tag_, 1, a_, b_, c_, d_); }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  Tag tag_;
  std::uint32_t a_, b_, c_, d_;
};

// A census scope slot (guest_d3d_census.h), recorded only when the caller says the slot is one worth keeping.
class SlotScope {
 public:
  SlotScope(bool record, std::uint32_t slot, std::uint32_t a, std::uint32_t b) : record_(record), slot_(slot), a_(a), b_(b) {
    if (record_) Note(kScope, 0, slot_, a_, b_);
  }
  ~SlotScope() {
    if (record_) Note(kScope, 1, slot_, a_, b_);
  }
  SlotScope(const SlotScope&) = delete;
  SlotScope& operator=(const SlotScope&) = delete;

 private:
  bool record_;
  std::uint32_t slot_, a_, b_;
};

// The main thread's ring wait (sub_8235DF50): begin with the ring and handshake counters, end with how it was released.
// reason: 0 = unwound, 1 = the retirement handshake released it, 2 = a ring pulse (the guest's own condition) released it.
class MainWaitScope {
 public:
  MainWaitScope(const std::uint8_t* base, std::uint32_t ring, std::uint32_t started, std::uint32_t completed)
      : base_(base), ring_(ring) {
    Note(kMainWait, 0, GuestLoad32(base_, ring_ + 20), GuestLoad32(base_, ring_ + 24), started, completed);
  }
  ~MainWaitScope() { Note(kMainWait, 1, reason, GuestLoad32(base_, ring_ + 20), GuestLoad32(base_, ring_ + 24), attempts); }
  MainWaitScope(const MainWaitScope&) = delete;
  MainWaitScope& operator=(const MainWaitScope&) = delete;
  std::uint32_t reason = 0;
  std::uint32_t attempts = 0;

 private:
  const std::uint8_t* base_;
  std::uint32_t ring_;
};

}  // namespace thps::flight
