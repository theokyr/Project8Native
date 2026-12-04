// Measurement (native_draw_caller_census, default 0 = off): which engine function submitted each guest draw.
//
// Engine-render-hook scoping round (2026-11-05, recomp/notes/native-renderer/engine-render-hook-scoping-2026-11-05.md). The three draw entry
// points (DrawIndexedPrimitive sub_823B4710, DrawPrimitive sub_823B4308, DrawPrimitiveUP sub_823B42A8) have 25 direct call sites in 20 title
// functions; the walk (sub_8235AA00) reaches most of them through its item dispatch. This census records, per draw, the guest return-address
// chain (ctx.lr, then the saved LR of each frame up the back chain: every frame on these paths saves LR at entry SP - 8), the walk item when
// the chain passes through the walk's mesh dispatch (the dispatched function saved the walk's r30 = item at entry SP - 24), the item's
// type, the mesh's words the redesign would key on, the stream override, and a hash of the world matrix the draw sees (render state +0).
// Rows of one frame (the draws between two entries of the consumer sub_8235CBC0) are written when the frame has at least
// native_draw_caller_census_min_draws draws, in bursts; profile-analysis/draw_caller_census.py reads the file. Read-only on guest memory.
#ifndef THPS_DRAW_CALLER_CENSUS_H_
#define THPS_DRAW_CALLER_CENSUS_H_

#include <rex/cvar.h>
#include <rex/logging.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

#include "flight_recorder.h"

REXCVAR_DECLARE(uint32_t, native_draw_caller_census);
REXCVAR_DECLARE(uint32_t, native_draw_caller_census_min_draws);
REXCVAR_DECLARE(uint32_t, native_draw_caller_census_burst);
REXCVAR_DECLARE(uint32_t, native_draw_caller_census_every);
REXCVAR_DECLARE(std::string, native_draw_caller_census_file);

namespace thps::render_workload {
#if defined(__APPLE__)
// Darwin: with constinit (as on the inline definition) the access is direct; without it the TLV wrapper _ZTW is referenced, and the
// defining TU never emits one for an inline thread_local.
extern thread_local constinit uint32_t g_aa_next_ordinal;
#else
extern thread_local uint32_t g_aa_next_ordinal;
#endif
}

namespace thps::draw_caller_census {

enum Entry : std::uint8_t { kIndexed = 0, kNonIndexed = 1, kUserPointer = 2 };

inline constexpr std::uint32_t kChain = 8;
inline constexpr std::uint32_t kRenderState = 0x827F0050u;  // data_827F0050: world matrix at +0, stream override at +15092

// One draw, little-endian, 128 bytes (four reserved words at the end) (draw_caller_census.py ROW).
struct Row {
  std::uint8_t entry = 0;
  std::uint8_t depth = 0;        // chain entries filled
  std::uint16_t item_type = 0;   // *(u16*)item when the item is known
  std::uint32_t chain[kChain] = {};
  std::uint32_t r31 = 0;         // the direct caller's r31 at the call (sub_82359E88 / 82357F68 keep the mesh there)
  std::uint32_t item = 0;        // the walk item (0 when the chain does not pass the walk's mesh dispatch)
  std::uint32_t mesh = 0;        // the item's mesh (item+12)
  std::uint32_t material = 0;    // mesh+20
  std::uint32_t vertex_buffer = 0;  // mesh+64
  std::uint32_t indices = 0;     // mesh+92
  std::uint32_t declaration = 0; // mesh+84
  std::uint32_t item_matrix = 0; // item+48 (types 4 / 512: the instance's world matrix pointer)
  std::uint32_t item_owner = 0;  // item+56
  std::uint32_t item_light = 0;  // item+8 (the light set sub_82355AD0 takes)
  std::uint32_t override_vb = 0; // *(render state + 15092) -> +0, the stream-0 override's vertex buffer (types 4 / 512 with item+60)
  std::uint32_t world_hash = 0;  // FNV-1a of the 64-byte world matrix at render state +0, as the draw sees it
  std::uint32_t walk_rs = 0;     // the current walk's manager, request, pass (flight::g_walk; stale outside a walk)
  std::uint32_t walk_flags = 0;
  std::uint32_t walk_idx = 0;
  std::uint32_t walk_serial = 0;
  std::uint32_t ordinal = 0;     // render_workload::g_aa_next_ordinal
  std::uint32_t primitive = 0;   // r4
  std::uint32_t count = 0;       // the entry's count argument
  std::uint32_t reserved[4] = {};
};
static_assert(sizeof(Row) == 128, "draw_caller_census.py reads 128-byte rows");

struct State {
  std::mutex mutex;
  std::vector<Row> frame;
  std::uint32_t last_frame_id = 0;
  std::uint64_t frame_start_ns = 0;
  std::uint64_t frame_start_real_ns = 0;
  std::uint64_t qualifying = 0;
  std::uint32_t written = 0;
  std::FILE* file = nullptr;
  bool failed = false;
};
inline State& Census() {
  static State state;
  return state;
}

inline std::uint32_t Load32(const std::uint8_t* base, std::uint32_t address) {
  if (!thps::flight::Plausible(address)) return 0u;
  std::uint32_t raw;
  std::memcpy(&raw, base + address, sizeof(raw));
  return __builtin_bswap32(raw);
}
inline std::uint16_t Load16(const std::uint8_t* base, std::uint32_t address) {
  if (!thps::flight::Plausible(address)) return 0u;
  std::uint16_t raw;
  std::memcpy(&raw, base + address, sizeof(raw));
  return __builtin_bswap16(raw);
}
inline std::uint64_t NowNs(clockid_t clock) {
  timespec ts{};
  clock_gettime(clock, &ts);
  return std::uint64_t(ts.tv_sec) * 1000000000ull + std::uint64_t(ts.tv_nsec);
}

// The frame's rows go to the file when it qualifies and the burst schedule picks it. Called with the mutex held.
inline void Flush(State& s) {
  const std::size_t draws = s.frame.size();
  if (draws >= REXCVAR_GET(native_draw_caller_census_min_draws) && s.written < REXCVAR_GET(native_draw_caller_census) && !s.failed) {
    const std::uint64_t q = s.qualifying++;
    const std::uint32_t every = std::max<std::uint32_t>(1u, REXCVAR_GET(native_draw_caller_census_every));
    if (q % every < REXCVAR_GET(native_draw_caller_census_burst)) {
      if (s.file == nullptr) {
        std::string path = REXCVAR_GET(native_draw_caller_census_file);
        if (path.empty()) {
          const std::string log = REXCVAR_QUERY(std::string, log_file);
          const auto slash = log.find_last_of('/');
          path = (slash == std::string::npos ? std::string() : log.substr(0, slash + 1)) + "draw-callers.bin";
        }
        s.file = std::fopen(path.c_str(), "wb");
        if (s.file == nullptr) {
          s.failed = true;
          REXLOG_WARN("native draw caller census: cannot open {}", path);
        } else {
          const std::uint32_t header[4] = {0x52434433u /* "3DCR" */, 1u, std::uint32_t(sizeof(Row)), kChain};
          std::fwrite(header, sizeof(header), 1, s.file);
          REXLOG_INFO("native draw caller census: {} (rows {} bytes)", path, sizeof(Row));
        }
      }
      if (s.file != nullptr) {
        const std::uint32_t tag = 0x4D415246u;  // "FRAM"
        const std::uint32_t n = std::uint32_t(draws);
        std::fwrite(&tag, 4, 1, s.file);
        std::fwrite(&n, 4, 1, s.file);
        std::fwrite(&s.frame_start_ns, 8, 1, s.file);
        std::fwrite(&s.frame_start_real_ns, 8, 1, s.file);
        std::fwrite(s.frame.data(), sizeof(Row), draws, s.file);
        std::fflush(s.file);
        if (++s.written >= REXCVAR_GET(native_draw_caller_census)) {
          std::fclose(s.file);
          s.file = nullptr;
          s.failed = true;  // done: nothing more is written
          REXLOG_INFO("native draw caller census: {} frames written", s.written);
        }
      }
    }
  }
  s.frame.clear();
}

inline void Note(Entry entry, const PPCContext& ctx, const std::uint8_t* base, std::uint32_t count) {
  static const bool on = REXCVAR_GET(native_draw_caller_census) != 0u;
  if (!on) return;
  Row row;
  row.entry = entry;
  row.primitive = ctx.r4.u32;
  row.count = count;
  row.r31 = ctx.r31.u32;
  row.chain[0] = static_cast<std::uint32_t>(ctx.lr);
  row.depth = 1;
  std::uint32_t sp = ctx.r1.u32;
  for (std::uint32_t k = 1; k < kChain; ++k) {
    const std::uint32_t back = Load32(base, sp);
    if (back <= sp || back - sp > 0x10000u) break;
    const std::uint32_t ret = Load32(base, back - 8u);
    if (ret < 0x82000000u || ret >= 0x82600000u) break;
    row.chain[k] = ret;
    row.depth = std::uint8_t(k + 1);
    // The walk's two mesh dispatches (sub_8235AA00 -> sub_8235A0F8, which tail-calls the drawer): the drawer saved the walk's r30 (the item)
    // at its entry SP - 24 as a doubleword; the low word is at - 20.
    if (row.item == 0u && (ret == 0x8235AC40u || ret == 0x8235AF48u)) row.item = Load32(base, back - 20u);
    sp = back;
  }
  if (row.item != 0u) {
    row.item_type = Load16(base, row.item);
    row.mesh = Load32(base, row.item + 12u);
    row.item_light = Load32(base, row.item + 8u);
    row.item_matrix = Load32(base, row.item + 48u);
    row.item_owner = Load32(base, row.item + 56u);
    if (row.mesh != 0u) {
      row.material = Load32(base, row.mesh + 20u);
      row.vertex_buffer = Load32(base, row.mesh + 64u);
      row.declaration = Load32(base, row.mesh + 84u);
      row.indices = Load32(base, row.mesh + 92u);
    }
  }
  if (const std::uint32_t override = Load32(base, kRenderState + 15092u); override != 0u) row.override_vb = Load32(base, override);
  std::uint32_t hash = 2166136261u;
  for (std::uint32_t i = 0; i < 64u; ++i) hash = (hash ^ base[kRenderState + i]) * 16777619u;
  row.world_hash = hash;
  row.walk_rs = thps::flight::g_walk.rs;
  row.walk_flags = thps::flight::g_walk.flags;
  row.walk_idx = thps::flight::g_walk.idx;
  row.walk_serial = thps::flight::g_walk.serial;
  row.ordinal = thps::render_workload::g_aa_next_ordinal;

  State& s = Census();
  std::lock_guard lock(s.mutex);
  const std::uint64_t now = NowNs(CLOCK_MONOTONIC);
  // A frame is the draws between two entries of the consumer (sub_8235CBC0 resets the walk ordinal; every walk raises both the ordinal and the
  // walk serial, so serial - ordinal is constant inside a frame and moves at the reset); a 100 ms gap also ends one (menus walk nothing).
  const std::uint32_t frame_id = row.walk_serial - row.ordinal;
  if (!s.frame.empty() && (frame_id != s.last_frame_id || now - s.frame_start_ns > 100000000ull)) Flush(s);
  if (s.frame.empty()) {
    s.frame_start_ns = now;
    s.frame_start_real_ns = NowNs(CLOCK_REALTIME);
  }
  s.last_frame_id = frame_id;
  s.frame.push_back(row);
}

}  // namespace thps::draw_caller_census

#endif  // THPS_DRAW_CALLER_CENSUS_H_
