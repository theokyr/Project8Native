// Default-off R5 plumbing probe: carry THP8's API-shaped draw arguments from
// guest render threads to the GPU plugin's guest-output callback without a
// per-draw lock or wait. This still renders every draw through the emulated
// path. It proves only that a bounded bulk handoff can preserve record order
// and keep up with the title before native rendering owns any state.

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

#include <rex/cvar.h>
#include <rex/graphics/native_guest_output.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>

REXCVAR_DEFINE_BOOL(
    guest_native_draw_queue_probe, false, "Guest",
    "Diagnostic only: bulk-queue THP8 D3D9-X draw arguments to the GPU "
    "guest-output callback while retaining the complete emulated path");
REXCVAR_DEFINE_BOOL(
    guest_native_output_clear_probe, false, "Guest",
    "Diagnostic only: replace the guest output with a solid magenta native "
    "clear to prove command and image ownership at the callback boundary");
REXCVAR_DEFINE_BOOL(
    guest_native_output_triangle_probe, false, "Guest",
    "Diagnostic only: replace the guest output with one authored native "
    "full-screen triangle to prove graphics-pipeline ownership");
REXCVAR_DEFINE_BOOL(
    guest_native_shader_object_census, false, "Guest",
    "Diagnostic only: log the stable header and command-block fields of "
    "each unique THP8 shader object");
REXCVAR_DEFINE_BOOL(
    guest_native_duplicate_keyed_draw, false, "Guest",
    "Diagnostic only: duplicate one backend draw per frame after both "
    "shader hashes have been keyed to live THP8 objects");
REXCVAR_DEFINE_BOOL(
    guest_native_replace_keyed_draw, false, "Guest",
    "Diagnostic only: issue one fully keyed backend draw from the title "
    "callback and suppress its identical ordinary draw command");
REXCVAR_DEFINE_UINT32(
    guest_native_replace_ordinal_mask, 4u, "Guest",
    "Diagnostic only: bit N admits THP8 scene-render invocation ordinal N to "
    "keyed replacement; 0x4 is the historical main-pass behaviour. The ordinal "
    "is the index of the frame's `sub_8235AA00` call, and 1 and 2 are the two "
    "stencil passes");
REXCVAR_DEFINE_BOOL(
    guest_native_replace_main_pass_draws, false, "Guest",
    "Diagnostic only: replace every unambiguous fully keyed draw authored "
    "inside THP8 ordered pass 2 while retaining all backend preparation");
REXCVAR_DEFINE_BOOL(
    guest_native_title_overlap_census, false, "Guest",
    "Diagnostic only: compare title-known current-frame geometry with "
    "the backend's complete previous-frame prefetch set");
REXCVAR_DEFINE_BOOL(
    guest_native_title_disjoint_upload_cost, false, "Guest",
    "Diagnostic only: copy at most 16 MiB of title-known current-frame "
    "geometry into a frame-lifetime backend upload arena without binding it");
REXCVAR_DEFINE_BOOL(
    guest_native_title_disjoint_freshness_census, false, "Guest",
    "Diagnostic only: compare title-ahead disjoint geometry with guest "
    "memory at each exact backend draw without binding it");
REXCVAR_DEFINE_BOOL(
    guest_native_title_disjoint_rolling_census, false, "Guest",
    "Diagnostic only: append newly available exact title geometry before "
    "later backend draws and census coverage without binding it");
REXCVAR_DEFINE_BOOL(
    guest_native_primitive_reset_census, false, "Guest",
    "Diagnostic only: compare the title-authored 16-bit primitive-reset "
    "decision with an independent backend scan");
REXCVAR_DEFINE_BOOL(
    guest_pm4_context_run_census, false, "Guest",
    "Diagnostic only: classify THP8's complete dirty context-register runs "
    "as changed or redundant before retail PM4 emission");
REXCVAR_DEFINE_BOOL(
    guest_pm4_context_word_repack, false, "Guest",
    "Experimental: repack THP8 dirty context state into exact changed-word "
    "runs while preserving the retail overflow helper and fixed trailer");
REXCVAR_DEFINE_BOOL(
    guest_pm4_fetch_descriptor_repack, false, "Guest",
    "Experimental: omit only wholly redundant six-word Xenos fetch "
    "descriptors while preserving changed descriptors atomically");
REXCVAR_DEFINE_BOOL(
    guest_pm4_context_full_reemit, false, "Guest",
    "Diagnostic control: re-emit every retail dirty context run through the "
    "generic overflow helper without omitting any register word");
REXCVAR_DEFINE_UINT32(
    guest_pm4_context_repack_word_min, 0, "Guest",
    "First relative context-register word eligible for exact repack omission");
REXCVAR_DEFINE_UINT32(
    guest_pm4_context_repack_word_max, 384, "Guest",
    "One-past-last relative context-register word eligible for exact repack "
    "omission");

namespace thps::native_draw_queue {

enum class CommandKind : uint32_t {
  kDrawIndexed,
  kDrawNonIndexed,
  kSetVertexBuffer,
  kSetIndexBuffer,
  kSetVertexLayout,
  kSetFvfLayout,
  kSetVertexShader,
  kSetPixelShader,
  kSetTexture,
  kSetConstants,
  kSetTarget,
  kSetDepthTarget,
  kMaterialDispatchCandidate,
};

struct CommandRecord {
  uint64_t ordinal = 0;
  CommandKind kind = CommandKind::kDrawIndexed;
  uint32_t args[8]{};
};

struct DrawSnapshotRecord {
  CommandKind kind = CommandKind::kDrawIndexed;
  uint32_t args[15]{};
};

struct VertexSnapshotRecord {
  uint32_t fetch_constant = 0;
  uint32_t guest_base = 0;
  uint32_t size_bytes = 0;
};

struct TextureSnapshotRecord {
  uint32_t fetch_constant = 0;
  uint32_t dwords[6]{};
};

struct OrderedTextureEventRecord {
  uint32_t draw_token = UINT32_MAX;
  uint32_t lane = UINT32_MAX;
  uint32_t fetch = UINT32_MAX;
  uint32_t dwords[6]{};
};

// Several full Funpark frames even after adding the roughly two vertex-buffer
// updates per draw. The callback drains once per guest output, so reaching
// capacity means the mechanism is not keeping up and must fail visibly rather
// than overwrite.
inline constexpr uint64_t kCapacity = 1u << 16;

template <typename Record> struct Slot {
  std::atomic<uint64_t> sequence{0};
  Record record{};
};

template <typename Record, uint64_t Capacity = kCapacity> class Queue {
public:
  Queue() {
    static_assert(Capacity != 0 && (Capacity & (Capacity - 1)) == 0);
    for (uint64_t index = 0; index < Capacity; ++index) {
      slots_[index].sequence.store(index, std::memory_order_relaxed);
    }
  }

  bool Push(const Record &record) {
    uint64_t ticket = write_ticket_.load(std::memory_order_relaxed);
    while (true) {
      const uint64_t read = read_ticket_.load(std::memory_order_acquire);
      if (ticket - read >= Capacity) {
        dropped_.fetch_add(1, std::memory_order_relaxed);
        return false;
      }
      if (write_ticket_.compare_exchange_weak(ticket, ticket + 1,
                                              std::memory_order_relaxed,
                                              std::memory_order_relaxed)) {
        break;
      }
    }

    Slot<Record> &slot = slots_[ticket & (Capacity - 1)];
    slot.record = record;
    slot.sequence.store(ticket + 1, std::memory_order_release);
    return true;
  }

  template <typename Consumer> uint64_t Drain(Consumer &&consumer) {
    uint64_t read = read_ticket_.load(std::memory_order_relaxed);
    uint64_t count = 0;
    while (true) {
      Slot<Record> &slot = slots_[read & (Capacity - 1)];
      if (slot.sequence.load(std::memory_order_acquire) != read + 1) {
        break;
      }
      consumer(slot.record);
      slot.sequence.store(read + Capacity, std::memory_order_release);
      ++read;
      ++count;
    }
    read_ticket_.store(read, std::memory_order_release);
    return count;
  }

  bool TryPop(Record &record) {
    uint64_t read = read_ticket_.load(std::memory_order_relaxed);
    Slot<Record> &slot = slots_[read & (Capacity - 1)];
    if (slot.sequence.load(std::memory_order_acquire) != read + 1) {
      return false;
    }
    record = slot.record;
    slot.sequence.store(read + Capacity, std::memory_order_release);
    read_ticket_.store(read + 1, std::memory_order_release);
    return true;
  }

  uint64_t ReserveOrdinal() {
    return ordinal_.fetch_add(1, std::memory_order_relaxed);
  }
  uint64_t queued() const {
    return write_ticket_.load(std::memory_order_acquire);
  }
  uint64_t drained() const {
    return read_ticket_.load(std::memory_order_acquire);
  }
  uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }

private:
  alignas(64) std::atomic<uint64_t> write_ticket_{0};
  alignas(64) std::atomic<uint64_t> read_ticket_{0};
  alignas(64) std::atomic<uint64_t> ordinal_{0};
  alignas(64) std::atomic<uint64_t> dropped_{0};
  std::array<Slot<Record>, Capacity> slots_{};
};

inline Queue<CommandRecord> g_queue;
inline Queue<DrawSnapshotRecord> g_draw_snapshot_queue;
inline Queue<DrawSnapshotRecord> g_draw_preflight_queue;
inline Queue<VertexSnapshotRecord> g_vertex_snapshot_queue;
inline Queue<TextureSnapshotRecord> g_texture_snapshot_queue;
inline Queue<OrderedTextureEventRecord> g_ordered_texture_event_queue;
inline thread_local uint32_t g_snapshot_index_base = 0;
inline thread_local uint32_t g_snapshot_index_element_size = 0;
inline thread_local uint32_t g_snapshot_vertex_shader = 0;
inline thread_local uint32_t g_snapshot_pixel_shader = 0;
inline thread_local uint32_t g_ordered_texture_last_state[32][6]{};
inline thread_local std::array<bool, 32> g_ordered_texture_last_valid{};
inline thread_local uint32_t g_ordered_texture_last_device = 0;
inline std::atomic<uint32_t> g_ordered_texture_next_lane{0};
inline thread_local uint32_t g_ordered_texture_lane = UINT32_MAX;
inline std::array<DrawSnapshotRecord, 16384> g_draw_preflight_catalog{};

// Preflight queue census. The queue and the catalog it fills had no counters at all, which is why
// `online_catalog_inserts` - which counts the *snapshot* catalog, a different thing - was read as
// evidence about this one. These four count both sides of the handoff: what the census hook pushed
// with a token, whether the bounded Push accepted it, what the single per-window pop loop drained,
// and how many drained entries the token guard rejected.
inline std::atomic<uint64_t> g_preflight_pushes{0};
inline std::atomic<uint64_t> g_preflight_push_failures{0};

// Every `OnGuestOutput` call classified by what its context carries. `token_offers` counts the
// token-bearing ones, but a zero there cannot distinguish "the SDK never calls the probe at draw
// time" from "it does and the token is unset by then". These two separate those cases, and the
// draw-valid split says whether the probe runs at issue at all.
// Family census: the AA pass ordinal is the frame's structure (the title calls `sub_8235AA00` once
// per pass), so counting by it says which families the replacement covers and which it does not.
// `draws` and `marked` come from the emitters; `candidates` and `replaced` from the gate. A family is
// only reachable if it is marked (no marker means no token, and the lookup is token-keyed) and only
// covered if it is a main-pass candidate; the two counts say which of those is the limit.
inline constexpr uint32_t kFamilyCount = 8;
inline std::atomic<uint64_t> g_family_draws[kFamilyCount];
inline std::atomic<uint64_t> g_family_marked[kFamilyCount];
inline std::atomic<uint64_t> g_family_nonindexed[kFamilyCount];
inline std::atomic<uint64_t> g_family_candidates[kFamilyCount];
inline std::atomic<uint64_t> g_family_replaced[kFamilyCount];
// Matches per family, and matches whose record carried no ordinal at all. Declared with the other
// per-family counters so the text builder below can read them.
inline std::array<std::atomic<uint64_t>, 8> g_family_matches{};
// Populating side, per ordinal. Three facts decide why a family can have draws and no matches, and
// they are different facts: whether its records reach the drain at all, whether any of them won a
// catalog slot (the catalog is first-wins per geometry key), and whether they carry an ordered draw
// token - the token is what lets the probe recover the exact record, so a family whose records have no
// token can only ever be matched by geometry, which cannot tell two passes apart.
// Lookup side: what the SDK's probe context carries for each indexed draw it offers.
inline std::atomic<uint64_t> lookup_indexed_total{0};
inline std::atomic<uint64_t> lookup_zero_geometry_total{0};
inline std::atomic<uint64_t> lookup_geometry_present_total{0};
inline std::atomic<uint64_t> lookup_with_token_total{0};
inline std::atomic<uint64_t> lookup_without_token_total{0};
inline std::array<std::atomic<uint64_t>, 8> g_family_drained{};
inline std::array<std::atomic<uint64_t>, 8> g_family_slot_creates{};
inline std::array<std::atomic<uint64_t>, 8> g_family_token_records{};
inline std::atomic<uint64_t> g_family_slot_creates_without_ordinal{0};
inline std::atomic<uint64_t> g_family_matches_without_ordinal{0};

// Matches per family. A family can show draws and no candidates either because its records never
// matched the probe's geometry or because they matched and were then refused, and the fix differs in
// each case - so this is reported beside the census rather than inferred from the candidate count.
inline std::string FamilyMatchText() {
  std::string text;
  for (uint32_t ordinal = 0; ordinal < kFamilyCount; ++ordinal) {
    const uint64_t matches =
        g_family_matches[ordinal].load(std::memory_order_relaxed);
    const uint64_t draws =
        g_family_draws[ordinal].load(std::memory_order_relaxed);
    if (draws == 0 && matches == 0) {
      continue;
    }
    if (!text.empty()) {
      text += ' ';
    }
    text += std::to_string(ordinal) + ":matched=" + std::to_string(matches);
  }
  return text;
}

// What each ordinal contributed to the catalog, beside what it drew and what matched.
inline std::string FamilyPopulationText() {
  std::string text;
  for (uint32_t ordinal = 0; ordinal < kFamilyCount; ++ordinal) {
    const uint64_t drained =
        g_family_drained[ordinal].load(std::memory_order_relaxed);
    if (drained == 0) {
      continue;
    }
    if (!text.empty()) {
      text += ' ';
    }
    text += std::to_string(ordinal) + ":drained=" + std::to_string(drained) +
            ",slots=" +
            std::to_string(g_family_slot_creates[ordinal].load(std::memory_order_relaxed)) +
            ",tokens=" +
            std::to_string(g_family_token_records[ordinal].load(std::memory_order_relaxed));
  }
  return text;
}

// A compact per-family line for the census report. Built only when a report is due, so the cost is
// per report window rather than per draw.
inline std::string FamilyCensusText() {
  std::string text;
  for (uint32_t ordinal = 0; ordinal < kFamilyCount; ++ordinal) {
    const uint64_t draws =
        g_family_draws[ordinal].load(std::memory_order_relaxed);
    if (draws == 0) {
      continue;
    }
    if (!text.empty()) {
      text += ' ';
    }
    text += std::to_string(ordinal) + ":draws=" + std::to_string(draws) +
            ",marked=" +
            std::to_string(g_family_marked[ordinal].load(std::memory_order_relaxed)) +
            ",nonindexed=" +
            std::to_string(
                g_family_nonindexed[ordinal].load(std::memory_order_relaxed)) +
            ",cand=" +
            std::to_string(
                g_family_candidates[ordinal].load(std::memory_order_relaxed)) +
            ",repl=" +
            std::to_string(
                g_family_replaced[ordinal].load(std::memory_order_relaxed));
  }
  return text.empty() ? std::string("none") : text;
}

// Which scene-render invocation ordinals the replacement is allowed to cover. UINT32_MAX means no
// ordinal (a draw outside any guard), which is never admitted: there is no pass to reason about.
inline bool ReplaceOrdinalAdmitted(uint32_t ordinal) {
  if (ordinal >= kFamilyCount) {
    return false;
  }
  return (REXCVAR_GET(guest_native_replace_ordinal_mask) >> ordinal) != 0u;
}

inline std::atomic<uint64_t> g_family_draws_without_ordinal{0};

inline void NoteFamilyDraw(uint32_t ordinal, bool indexed, bool marked) {
  if (ordinal >= kFamilyCount) {
    // A draw announced before the AA pass scope opened carries no ordinal, and the per-family buckets
    // cannot hold it - `ordinal < kFamilyCount` is false for UINT32_MAX - so it was invisible here.
    // Counting it is the measurement: the substitution gate can never admit one, so the whole of a
    // run's replacement rate turns on how many of the draws that match geometry are in this class.
    g_family_draws_without_ordinal.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  g_family_draws[ordinal].fetch_add(1, std::memory_order_relaxed);
  if (!indexed) {
    g_family_nonindexed[ordinal].fetch_add(1, std::memory_order_relaxed);
  }
  if (marked) {
    g_family_marked[ordinal].fetch_add(1, std::memory_order_relaxed);
  }
}

inline std::atomic<uint64_t> g_probe_calls_total{0};
inline std::atomic<uint64_t> g_probe_draw_valid_total{0};
inline std::atomic<uint64_t> g_probe_draw_geometry_total{0};
inline std::atomic<uint64_t> g_ordered_texture_first_capture_total{0};
inline std::atomic<uint64_t> g_ordered_texture_changed_total{0};
inline std::atomic<uint64_t> g_ordered_texture_push_failures_total{0};
inline std::atomic<uint64_t> g_preflight_pops{0};
inline std::atomic<uint64_t> g_preflight_token_skips{0};
inline std::array<bool, 16384> g_draw_preflight_catalog_occupied{};

struct ContextRunShadow {
  uint32_t device = 0;
  uint32_t values[64][6]{};
  bool valid[64][6]{};
};

inline thread_local ContextRunShadow g_context_run_shadow{};
inline std::atomic<uint64_t> g_context_run_calls{0};
inline std::atomic<uint64_t> g_context_run_empty_calls{0};
inline std::atomic<uint64_t> g_context_runs{0};
inline std::atomic<uint64_t> g_context_redundant_runs{0};
inline std::atomic<uint64_t> g_context_entries{0};
inline std::atomic<uint64_t> g_context_redundant_entries{0};
inline std::atomic<uint64_t> g_context_words{0};
inline std::atomic<uint64_t> g_context_redundant_words{0};
inline std::atomic<uint64_t> g_context_changed_word_runs{0};
inline std::atomic<uint64_t> g_context_projected_payload_words{0};

inline ContextRunShadow *ContextRunShadowFor(uint32_t device) {
  if (g_context_run_shadow.device != device) {
    g_context_run_shadow = {};
    g_context_run_shadow.device = device;
  }
  return &g_context_run_shadow;
}

inline void NoteDirectContextRegisterRuns(const PPCContext &ctx,
                                          uint8_t *base) {
  if (!REXCVAR_GET(guest_pm4_context_run_census) &&
      !REXCVAR_GET(guest_pm4_context_word_repack) &&
      !REXCVAR_GET(guest_pm4_fetch_descriptor_repack) &&
      !REXCVAR_GET(guest_pm4_context_full_reemit)) {
    return;
  }
  const uint32_t device = ctx.r3.u32;
  const uint64_t dirty = ctx.r4.u64;
  const uint32_t register_base = ctx.r5.u32;
  const uint32_t values_base = ctx.r6.u32;
  ContextRunShadow *shadow = ContextRunShadowFor(device);
  for (uint32_t index = 0; index < 64; ++index) {
    if ((dirty & (uint64_t(1) << (63u - index))) == 0) {
      continue;
    }
    const uint32_t target = register_base + index;
    if (target < 18432u || target >= 18432u + 64u * 6u) {
      continue;
    }
    const uint32_t shadow_word = target - 18432u;
    const uint32_t shadow_entry = shadow_word / 6u;
    const uint32_t entry_word = shadow_word % 6u;
    shadow->values[shadow_entry][entry_word] =
        REX_LOAD_U32(values_base + index * 4u);
    shadow->valid[shadow_entry][entry_word] = true;
  }
}

inline bool HandleContextRegisterRuns(PPCContext &ctx, uint8_t *base) {
  const bool census = REXCVAR_GET(guest_pm4_context_run_census);
  const bool repack = REXCVAR_GET(guest_pm4_context_word_repack);
  const bool descriptor_repack =
      REXCVAR_GET(guest_pm4_fetch_descriptor_repack);
  const bool full_reemit = REXCVAR_GET(guest_pm4_context_full_reemit);
  if (!census && !repack && !descriptor_repack && !full_reemit) {
    return false;
  }
  const uint32_t device = ctx.r3.u32;
  const uint64_t dirty = ctx.r4.u64;
  g_context_run_calls.fetch_add(1, std::memory_order_relaxed);
  if (dirty == 0) {
    g_context_run_empty_calls.fetch_add(1, std::memory_order_relaxed);
    return false;
  }

  ContextRunShadow *shadow = ContextRunShadowFor(device);

  uint64_t calls_runs = 0;
  uint64_t calls_redundant_runs = 0;
  uint64_t calls_entries = 0;
  uint64_t calls_redundant_entries = 0;
  uint64_t calls_words = 0;
  uint64_t calls_redundant_words = 0;
  uint64_t calls_changed_word_runs = 0;
  uint64_t filtered_dirty = 0;
  std::array<uint16_t, 384> changed_run_starts{};
  std::array<uint16_t, 384> changed_run_lengths{};
  std::array<uint16_t, 64> original_run_starts{};
  std::array<uint16_t, 64> original_run_lengths{};
  uint32_t index = 0;
  while (index < 64) {
    const uint64_t bit = uint64_t(1) << (63u - index);
    if ((dirty & bit) == 0) {
      ++index;
      continue;
    }
    original_run_starts[calls_runs] = uint16_t(index * 6u);
    ++calls_runs;
    bool run_redundant = true;
    bool inside_changed_word_run = false;
    while (index < 64 && (dirty & (uint64_t(1) << (63u - index))) != 0) {
      bool entry_redundant = true;
      std::array<uint32_t, 6> entry_values{};
      std::array<bool, 6> entry_words_redundant{};
      for (uint32_t word = 0; word < 6; ++word) {
        const uint32_t relative_word = index * 6u + word;
        const uint32_t value = REX_LOAD_U32(device + 1024u + index * 24u +
                                            word * 4u);
        entry_values[word] = value;
        const bool omission_eligible =
            relative_word >=
                REXCVAR_GET(guest_pm4_context_repack_word_min) &&
            relative_word < REXCVAR_GET(guest_pm4_context_repack_word_max);
        const bool naturally_redundant = shadow->valid[index][word] &&
                                         shadow->values[index][word] == value;
        entry_words_redundant[word] = naturally_redundant;
        const bool word_redundant = omission_eligible && naturally_redundant;
        calls_redundant_words += word_redundant;
        if (!descriptor_repack) {
          if (!word_redundant && !inside_changed_word_run) {
            changed_run_starts[calls_changed_word_runs] =
                uint16_t(relative_word);
            ++calls_changed_word_runs;
          }
          if (!word_redundant) {
            ++changed_run_lengths[calls_changed_word_runs - 1u];
          }
          inside_changed_word_run = !word_redundant;
        }
        entry_redundant &= naturally_redundant;
      }
      if (descriptor_repack) {
        if (!entry_redundant) {
          filtered_dirty |= uint64_t(1) << (63u - index);
        }
        if (!entry_redundant && !inside_changed_word_run) {
          changed_run_starts[calls_changed_word_runs] = uint16_t(index * 6u);
          ++calls_changed_word_runs;
        }
        if (!entry_redundant) {
          changed_run_lengths[calls_changed_word_runs - 1u] += 6u;
        }
        inside_changed_word_run = !entry_redundant;
      }
      for (uint32_t word = 0; word < 6; ++word) {
        shadow->values[index][word] = entry_values[word];
        shadow->valid[index][word] = true;
      }
      ++calls_entries;
      calls_words += 6;
      calls_redundant_entries += entry_redundant;
      run_redundant &= entry_redundant;
      ++index;
    }
    original_run_lengths[calls_runs - 1u] =
        uint16_t(index * 6u - original_run_starts[calls_runs - 1u]);
    calls_redundant_runs += run_redundant;
  }
  g_context_runs.fetch_add(calls_runs, std::memory_order_relaxed);
  g_context_redundant_runs.fetch_add(calls_redundant_runs,
                                     std::memory_order_relaxed);
  g_context_entries.fetch_add(calls_entries, std::memory_order_relaxed);
  g_context_redundant_entries.fetch_add(calls_redundant_entries,
                                        std::memory_order_relaxed);
  g_context_words.fetch_add(calls_words, std::memory_order_relaxed);
  g_context_redundant_words.fetch_add(calls_redundant_words,
                                      std::memory_order_relaxed);
  g_context_changed_word_runs.fetch_add(calls_changed_word_runs,
                                        std::memory_order_relaxed);
  g_context_projected_payload_words.fetch_add(
      descriptor_repack ? (calls_entries - calls_redundant_entries) * 6u
                        : (calls_words - calls_redundant_words),
      std::memory_order_relaxed);
  if (!repack && !descriptor_repack && !full_reemit) {
    return false;
  }
  if (descriptor_repack) {
    // Keep the retail serializer authoritative. The 64 dirty bits map
    // one-to-one to the 64 six-dword SHADER_CONSTANT_FETCH descriptors, so
    // clearing only wholly redundant bits preserves descriptor atomicity and
    // lets sub_823C19C8 retain its original packet grouping, overflow handling
    // and fixed trailer.
    if (filtered_dirty != 0) {
      ctx.r4.u64 = filtered_dirty;
      return false;
    }
    // The retail routine assumes at least one dirty bit and enters its bit
    // scan with that invariant. If every descriptor was redundant, fall
    // through to the proven custom path below: it emits no register runs but
    // still writes the retail fixed trailer and advances the ring pointer.
  }

  uint32_t write = REX_LOAD_U32(device + 40u);
  const uint32_t emit_run_count =
      full_reemit ? uint32_t(calls_runs) : uint32_t(calls_changed_word_runs);
  for (uint32_t run = 0; run < emit_run_count; ++run) {
    const uint32_t run_start = full_reemit ? original_run_starts[run]
                                           : changed_run_starts[run];
    const uint32_t run_length = full_reemit ? original_run_lengths[run]
                                            : changed_run_lengths[run];
    PPCContext emit_ctx = ctx;
    emit_ctx.r3.u32 = device;
    emit_ctx.r4.u32 = write;
    emit_ctx.r5.u32 = 18432u + run_start;
    emit_ctx.r6.u32 = device + 1020u + run_start * 4u;
    emit_ctx.r7.u32 = run_length;
    emit_ctx.r8.u32 = 1u;
    __imp__sub_823C12C0(emit_ctx, base);
    write = emit_ctx.r3.u32;
  }

  REX_STORE_U32(device + 40u, write);
  if (write + 16u > REX_LOAD_U32(device + 48u)) {
    PPCContext flush_ctx = ctx;
    flush_ctx.r3.u32 = device;
    __imp__sub_823B5ED8(flush_ctx, base);
    write = flush_ctx.r3.u32;
  }
  REX_STORE_U32(write + 4u, 0x00025000u);
  REX_STORE_U32(write + 8u, 0u);
  REX_STORE_U32(write + 12u, 0u);
  REX_STORE_U32(write + 16u, 0u);
  REX_STORE_U32(device + 40u, write + 16u);
  return true;
}

inline void PushDrawSnapshot(CommandKind kind, const PPCContext &ctx,
                             uint8_t *base, uint32_t pass_ordinal,
                             uint32_t draw_token) {
  if (!REXCVAR_GET(guest_native_draw_queue_probe)) {
    return;
  }
  DrawSnapshotRecord record{};
  record.kind = kind;
  record.args[0] = ctx.r4.u32;
  record.args[1] = ctx.r7.u32;
  record.args[2] = kind == CommandKind::kDrawIndexed;
  record.args[3] =
      g_snapshot_index_base + ctx.r6.u32 * g_snapshot_index_element_size;
  record.args[4] = ctx.r7.u32 * g_snapshot_index_element_size;
  record.args[5] = g_snapshot_index_element_size;
  record.args[6] = g_snapshot_vertex_shader;
  record.args[7] = g_snapshot_pixel_shader;
  record.args[12] = pass_ordinal;
  record.args[13] = draw_token;
  if (draw_token != UINT32_MAX &&
      REXCVAR_GET(guest_native_replace_main_pass_draws)) {
    // There is one GPU, so there is one texture state set; the lane is not a per-thread identity.
    // This used to take `g_ordered_texture_next_lane.fetch_add(1)` once per thread, which numbers
    // lanes by how many threads have ever called this hook - and the lane array holds 8. Measured:
    // `ordered_texture_lane_applications=0` while `ordered_texture_delta_overflows=36`, i.e. events
    // were being drained and every one of them carried `lane >= 8`, so the per-lane state the check
    // reads was never written and the size check rejected the records without counting it.
    // Lane 0 is the single state set; `g_ordered_texture_last_device` still resets the change
    // tracker when the device changes.
    g_ordered_texture_lane = 0;
    record.args[14] = g_ordered_texture_lane;
    const uint32_t device = ctx.r3.u32;
    if (g_ordered_texture_last_device != device) {
      g_ordered_texture_last_device = device;
      g_ordered_texture_last_valid.fill(false);
    }
    for (uint32_t fetch = 0; fetch < 32; ++fetch) {
      OrderedTextureEventRecord update{};
      update.draw_token = draw_token;
      update.lane = g_ordered_texture_lane;
      update.fetch = fetch;
      for (uint32_t dword = 0; dword < 6; ++dword) {
        update.dwords[dword] =
            REX_LOAD_U32(device + 1024u + fetch * 24u + dword * 4u);
      }
      if (!g_ordered_texture_last_valid[fetch] ||
          !std::equal(std::begin(update.dwords), std::end(update.dwords),
                      std::begin(g_ordered_texture_last_state[fetch]))) {
        std::copy(std::begin(update.dwords), std::end(update.dwords),
                  std::begin(g_ordered_texture_last_state[fetch]));
        // Counted by reason: a slot never captured in this thread must push its first value, and only
        // a changed slot pushes afterwards. If the first-capture count is not ~32 per lane while the
        // lane's validity is failing, the two counts are not describing the same population.
        if (!g_ordered_texture_last_valid[fetch]) {
          ++g_ordered_texture_first_capture_total;
        } else {
          ++g_ordered_texture_changed_total;
        }
        g_ordered_texture_last_valid[fetch] = true;
        if (!g_ordered_texture_event_queue.Push(update)) {
          ++g_ordered_texture_push_failures_total;
        }
      }
    }
  }
  if (REXCVAR_GET(guest_native_primitive_reset_census) &&
      kind == CommandKind::kDrawIndexed && g_snapshot_index_element_size == 2 &&
      ctx.r4.u32 == 0x06) {
    const uint32_t device = ctx.r3.u32;
    const uint32_t mode = REX_LOAD_U32(device + 10440u);
    const uint32_t reset_index = REX_LOAD_U32(device + 10328u) & 0x00FFFFFFu;
    if ((mode & (1u << 21)) != 0 && reset_index < UINT16_MAX) {
      bool reset_used = false;
      bool ffff_used = false;
      const uint32_t base_address = record.args[3];
      for (uint32_t index = 0; index < ctx.r7.u32; ++index) {
        const uint16_t value = REX_LOAD_U16(base_address + index * 2u);
        reset_used |= value == uint16_t(reset_index);
        ffff_used |= value == UINT16_MAX;
      }
      record.args[8] = 1;
      record.args[9] = reset_used;
      record.args[10] = ffff_used;
    }
  }
  g_draw_snapshot_queue.Push(record);
  if (draw_token != UINT32_MAX &&
      REXCVAR_GET(guest_native_replace_main_pass_draws)) {
    if (!g_draw_preflight_queue.Push(record)) {
      g_preflight_push_failures.fetch_add(1, std::memory_order_relaxed);
    }
    g_preflight_pushes.fetch_add(1, std::memory_order_relaxed);
  }
}

inline void Push(CommandKind kind, const PPCContext &ctx) {
  if (!REXCVAR_GET(guest_native_draw_queue_probe)) {
    return;
  }
  CommandRecord record{};
  record.ordinal = g_queue.ReserveOrdinal();
  record.kind = kind;
  record.args[0] = ctx.r3.u32;
  record.args[1] = ctx.r4.u32;
  record.args[2] = ctx.r5.u32;
  record.args[3] = ctx.r6.u32;
  record.args[4] = ctx.r7.u32;
  record.args[5] = ctx.r8.u32;
  record.args[6] = ctx.r9.u32;
  g_queue.Push(record);
}

inline void NoteDrawIndexed(const PPCContext &ctx, uint8_t *base,
                            uint32_t pass_ordinal,
                            uint32_t draw_token = UINT32_MAX) {
  PushDrawSnapshot(CommandKind::kDrawIndexed, ctx, base, pass_ordinal,
                   draw_token);
  Push(CommandKind::kDrawIndexed, ctx);
}
inline void NoteDrawNonIndexed(const PPCContext &ctx, uint8_t *base,
                               uint32_t pass_ordinal,
                               uint32_t draw_token = UINT32_MAX) {
  PushDrawSnapshot(CommandKind::kDrawNonIndexed, ctx, base, pass_ordinal,
                   draw_token);
  Push(CommandKind::kDrawNonIndexed, ctx);
}
inline void NoteVertexBuffer(const PPCContext &ctx, uint8_t *base) {
  const uint32_t stream = ctx.r4.u32;
  if (REXCVAR_GET(guest_native_draw_queue_probe) && stream < 18 &&
      ctx.r5.u32 != 0) {
    const uint32_t offset = ctx.r6.u32;
    const uint32_t buffer_base = REX_LOAD_U32(ctx.r5.u32 + 24);
    const uint32_t buffer_size = REX_LOAD_U32(ctx.r5.u32 + 28) & 0x0FFFFFFFu;
    VertexSnapshotRecord vertex{};
    vertex.fetch_constant = 95u - stream;
    // The physical address, which is the command processor's convention (its DMA and fetch bases are physical). The +0x1000 that
    // was here made every vertex read the wrong memory; the matcher compensated with the matching subtraction below.
    vertex.guest_base = ((buffer_base + offset) & 0x1FFFFFFFu) & ~3u;
    vertex.size_bytes =
        offset <= buffer_size ? (buffer_size - offset) & ~3u : 0;
    if (vertex.guest_base != 0 && vertex.size_bytes != 0) {
      g_vertex_snapshot_queue.Push(vertex);
    }
  }
  Push(CommandKind::kSetVertexBuffer, ctx);
}
inline void NoteIndexBuffer(const PPCContext &ctx, uint8_t *base) {
  if (ctx.r4.u32 != 0) {
    // Physical, as the command processor's IndexBufferInfo::guest_base is. The +0x1000 that was here read empty memory.
    g_snapshot_index_base = REX_LOAD_U32(ctx.r4.u32 + 24) & 0x1FFFFFFFu;
    g_snapshot_index_element_size =
        (REX_LOAD_U32(ctx.r4.u32) & 0x80000000u) != 0 ? 4u : 2u;
  } else {
    g_snapshot_index_base = 0;
    g_snapshot_index_element_size = 0;
  }
  Push(CommandKind::kSetIndexBuffer, ctx);
}
inline void NoteVertexLayout(const PPCContext &ctx) {
  Push(CommandKind::kSetVertexLayout, ctx);
}
inline void NoteFvfLayout(const PPCContext &ctx) {
  Push(CommandKind::kSetFvfLayout, ctx);
}
inline void NoteShader(const PPCContext &ctx, uint8_t *base, bool vertex) {
  if (!REXCVAR_GET(guest_native_draw_queue_probe)) {
    return;
  }
  CommandRecord record{};
  record.ordinal = g_queue.ReserveOrdinal();
  record.kind =
      vertex ? CommandKind::kSetVertexShader : CommandKind::kSetPixelShader;
  record.args[0] = ctx.r3.u32;
  record.args[1] = ctx.r4.u32;
  if (record.args[1] != 0) {
    const uint32_t metadata = record.args[1] + (vertex ? 872u : 40u);
    const uint32_t source = REX_LOAD_U32(record.args[1] + (vertex ? 28u : 24u));
    const uint32_t encoded_size = REX_LOAD_U32(metadata + 8);
    record.args[2] = (source & 0x1FFFFFFFu) + 0x1040u;
    record.args[3] = encoded_size >= 0x40u ? (encoded_size - 0x40u) / 4u : 0;
  }
  g_queue.Push(record);
}
inline void NoteVertexShader(const PPCContext &ctx, uint8_t *base) {
  g_snapshot_vertex_shader = ctx.r4.u32;
  NoteShader(ctx, base, true);
}
inline void NotePixelShader(const PPCContext &ctx, uint8_t *base) {
  g_snapshot_pixel_shader = ctx.r4.u32;
  NoteShader(ctx, base, false);
}

inline void NoteShaderObject(const PPCContext &ctx, uint8_t *base,
                             bool vertex) {
  if (!REXCVAR_GET(guest_native_shader_object_census) || ctx.r4.u32 == 0) {
    return;
  }

  // The setters themselves prove these ranges are resident: the pixel path
  // consumes the block at +40, while the vertex path consumes the block at
  // +872. Register each object once so the diagnostic doesn't turn thousands
  // of ordinary binds into log traffic.
  static std::array<std::atomic<uint32_t>, 1024> seen{};
  const uint32_t object = ctx.r4.u32;
  bool inserted = false;
  for (auto &slot : seen) {
    uint32_t value = slot.load(std::memory_order_relaxed);
    if (value == object) {
      return;
    }
    if (value == 0 && slot.compare_exchange_strong(value, object,
                                                   std::memory_order_relaxed)) {
      inserted = true;
      break;
    }
  }
  if (!inserted) {
    return;
  }

  const uint32_t metadata = object + (vertex ? 872u : 40u);
  const uint32_t relative = REX_LOAD_U32(metadata + 20);
  const uint32_t block = relative ? metadata + relative : 0;
  const uint32_t source = REX_LOAD_U32(object + (vertex ? 28u : 24u));
  REXLOG_INFO(
      "THP8 shader object: stage={} object={:08X} "
      "head={:08X},{:08X},{:08X},{:08X},"
      "{:08X},{:08X},{:08X},{:08X} metadata={:08X},{:08X},{:08X},{:08X},"
      "{:08X},{:08X},{:08X},{:08X} relative={:08X} block={:08X} "
      "block_head={:08X},{:08X},{:08X},{:08X},{:08X},{:08X},{:08X},{:08X} "
      "source={:08X} source_head={:08X},{:08X},{:08X},{:08X},{:08X},{:08X},"
      "{:08X},{:08X},{:08X},{:08X},{:08X},{:08X}",
      vertex ? "vs" : "ps", object, REX_LOAD_U32(object + 0),
      REX_LOAD_U32(object + 4), REX_LOAD_U32(object + 8),
      REX_LOAD_U32(object + 12), REX_LOAD_U32(object + 16),
      REX_LOAD_U32(object + 20), REX_LOAD_U32(object + 24),
      REX_LOAD_U32(object + 28), REX_LOAD_U32(metadata + 0),
      REX_LOAD_U32(metadata + 4), REX_LOAD_U32(metadata + 8),
      REX_LOAD_U32(metadata + 12), REX_LOAD_U32(metadata + 16), relative,
      REX_LOAD_U32(metadata + 24), REX_LOAD_U32(metadata + 28), relative, block,
      block ? REX_LOAD_U32(block + 0) : 0, block ? REX_LOAD_U32(block + 4) : 0,
      block ? REX_LOAD_U32(block + 8) : 0, block ? REX_LOAD_U32(block + 12) : 0,
      block ? REX_LOAD_U32(block + 16) : 0,
      block ? REX_LOAD_U32(block + 20) : 0,
      block ? REX_LOAD_U32(block + 24) : 0,
      block ? REX_LOAD_U32(block + 28) : 0, source,
      source ? REX_LOAD_U32(source + 0) : 0,
      source ? REX_LOAD_U32(source + 4) : 0,
      source ? REX_LOAD_U32(source + 8) : 0,
      source ? REX_LOAD_U32(source + 12) : 0,
      source ? REX_LOAD_U32(source + 16) : 0,
      source ? REX_LOAD_U32(source + 20) : 0,
      source ? REX_LOAD_U32(source + 24) : 0,
      source ? REX_LOAD_U32(source + 28) : 0,
      source ? REX_LOAD_U32(source + 32) : 0,
      source ? REX_LOAD_U32(source + 36) : 0,
      source ? REX_LOAD_U32(source + 40) : 0,
      source ? REX_LOAD_U32(source + 44) : 0);
}
inline void NoteTexture(uint32_t device, uint32_t stage, uint32_t resource,
                        uint8_t *base) {
  if (!REXCVAR_GET(guest_native_draw_queue_probe)) {
    return;
  }
  if (stage < 32) {
    TextureSnapshotRecord texture{};
    texture.fetch_constant = stage;
    for (uint32_t dword = 0; dword < 6; ++dword) {
      texture.dwords[dword] =
          REX_LOAD_U32(device + 1024u + stage * 24u + dword * 4u);
    }
    g_texture_snapshot_queue.Push(texture);
  }
  CommandRecord record{};
  record.ordinal = g_queue.ReserveOrdinal();
  record.kind = CommandKind::kSetTexture;
  record.args[0] = device;
  record.args[1] = stage;
  record.args[2] = resource;
  g_queue.Push(record);
}
inline void NoteConstants(const PPCContext &ctx) {
  Push(CommandKind::kSetConstants, ctx);
}
inline void NoteTarget(const PPCContext &ctx) {
  Push(CommandKind::kSetTarget, ctx);
}
inline void NoteDepthTarget(const PPCContext &ctx) {
  Push(CommandKind::kSetDepthTarget, ctx);
}

inline void NoteMaterialDispatchCandidate(const PPCContext &ctx,
                                          uint8_t *base) {
  if (!REXCVAR_GET(guest_native_draw_queue_probe)) {
    return;
  }
  CommandRecord record{};
  record.ordinal = g_queue.ReserveOrdinal();
  record.kind = CommandKind::kMaterialDispatchCandidate;
  record.args[0] = ctx.r3.u32;
  record.args[1] = ctx.r4.u32;
  record.args[2] = ctx.r5.u32;
  if (record.args[0] != 0) {
    const uint32_t object = REX_LOAD_U32(record.args[0] + 300);
    if (object != 0) {
      const uint32_t vtable = REX_LOAD_U32(object);
      if (vtable != 0) {
        record.args[6] = REX_LOAD_U32(vtable + 4);
        record.args[7] = REX_LOAD_U32(vtable + 8);
      }
    }
  }
  g_queue.Push(record);
}

inline uint64_t Mix(uint64_t hash, uint64_t value) {
  hash ^= value;
  return hash * 1099511628211ull;
}

inline bool g_prepare_seen_since_output = false;
inline uint64_t g_prepare_calls_since_output = 0;
inline uint64_t g_prepare_main_backlog_first = 0;
inline uint64_t g_prepare_draw_backlog_first = 0;
inline uint64_t g_prepare_vertex_backlog_first = 0;
inline uint64_t g_prepare_texture_backlog_first = 0;
inline rex::graphics::NativeGuestRangeOverlapCensus g_overlap_census{};
inline rex::graphics::NativeGuestDisjointUploadCensus
    g_disjoint_upload_census{};
inline uint64_t g_disjoint_draws_offered = 0;
inline uint64_t g_disjoint_draws_censused = 0;
inline uint64_t g_disjoint_draws_fully_covered = 0;
inline uint64_t g_disjoint_draws_exact = 0;
inline uint64_t g_disjoint_draws_stale = 0;
inline uint64_t g_disjoint_ranges_requested = 0;
inline uint64_t g_disjoint_ranges_covered = 0;
inline uint64_t g_disjoint_ranges_stale = 0;
inline uint64_t g_disjoint_bytes_compared = 0;
inline uint64_t g_disjoint_append_calls = 0;
inline uint64_t g_disjoint_duplicate_ranges = 0;
inline uint64_t g_disjoint_ranges_dropped = 0;
inline uint64_t g_disjoint_census_frame = ~uint64_t(0);
inline uint64_t g_primitive_reset_offered = 0;
inline uint64_t g_primitive_reset_title_eligible = 0;
inline uint64_t g_primitive_reset_matches = 0;
inline uint64_t g_primitive_reset_mismatches = 0;
inline uint64_t g_primitive_reset_ambiguous = 0;

inline void MaybeReportContextRegisterRuns(
    const rex::graphics::NativeGuestOutputProbeContext &context) {
  if (!REXCVAR_GET(guest_pm4_context_run_census) || context.current_draw_valid ||
      context.guest_output_width == 0) {
    return;
  }
  static uint64_t outputs = 0;
  if ((++outputs % 60u) != 0) {
    return;
  }
  const uint64_t calls =
      g_context_run_calls.exchange(0, std::memory_order_relaxed);
  const uint64_t empty_calls =
      g_context_run_empty_calls.exchange(0, std::memory_order_relaxed);
  const uint64_t runs = g_context_runs.exchange(0, std::memory_order_relaxed);
  const uint64_t redundant_runs =
      g_context_redundant_runs.exchange(0, std::memory_order_relaxed);
  const uint64_t entries =
      g_context_entries.exchange(0, std::memory_order_relaxed);
  const uint64_t redundant_entries =
      g_context_redundant_entries.exchange(0, std::memory_order_relaxed);
  const uint64_t words = g_context_words.exchange(0, std::memory_order_relaxed);
  const uint64_t redundant_words =
      g_context_redundant_words.exchange(0, std::memory_order_relaxed);
  const uint64_t changed_word_runs =
      g_context_changed_word_runs.exchange(0, std::memory_order_relaxed);
  const uint64_t projected_payload_words =
      g_context_projected_payload_words.exchange(0,
                                                 std::memory_order_relaxed);
  const uint64_t current_packet_words = words + runs + calls * 4u;
  const uint64_t projected_packet_words =
      projected_payload_words + changed_word_runs + calls * 4u;
  constexpr double frames = 60.0;
  REXLOG_INFO(
      "THP8 PM4 context runs[60 outputs, per output]: calls={:.1f} "
      "empty_calls={:.1f} runs={:.1f} redundant_runs={:.1f} ({:.1f}%) "
      "entries={:.1f} redundant_entries={:.1f} ({:.1f}%) words={:.1f} "
      "redundant_words={:.1f} ({:.1f}%) changed_word_runs={:.1f} "
      "packet_words={:.1f} projected_packet_words={:.1f} saving={:.1f}%",
      double(calls) / frames, double(empty_calls) / frames,
      double(runs) / frames, double(redundant_runs) / frames,
      runs ? 100.0 * double(redundant_runs) / double(runs) : 0.0,
      double(entries) / frames, double(redundant_entries) / frames,
      entries ? 100.0 * double(redundant_entries) / double(entries) : 0.0,
      double(words) / frames, double(redundant_words) / frames,
      words ? 100.0 * double(redundant_words) / double(words) : 0.0,
      double(changed_word_runs) / frames,
      double(current_packet_words) / frames,
      double(projected_packet_words) / frames,
      current_packet_words
          ? 100.0 * double(current_packet_words - projected_packet_words) /
                double(current_packet_words)
          : 0.0);
}

inline bool
OnGuestOutput(const rex::graphics::NativeGuestOutputProbeContext &context,
              void *) {
  MaybeReportContextRegisterRuns(context);
  ++g_probe_calls_total;
  if (context.current_draw_valid) {
    ++g_probe_draw_valid_total;
    // The gate below runs only for `current_draw_prepare` calls, and those carry a degenerate
    // context. This pair says whether the draw-valid calls - which never reach it - are the ones
    // that actually hold the geometry the catalog was filled from.
    if (context.current_geometry.index_guest_base != 0) {
      ++g_probe_draw_geometry_total;
      static bool logged_first_draw_key = false;
      if (!logged_first_draw_key) {
        logged_first_draw_key = true;
        REXLOG_INFO(
            "THP8 probe first draw-valid key: ({},{},{},{:08X},{},{}) indexed={} prepare={}",
            context.current_primitive_type, context.current_index_count,
            context.current_indexed, context.current_geometry.index_guest_base,
            context.current_geometry.index_size_bytes,
            context.current_index_element_size, context.current_indexed,
            context.current_draw_prepare);
      }
    }
  }
  if (context.current_draw_prepare) {
    ++g_prepare_calls_since_output;
    const bool first_prepare = !g_prepare_seen_since_output;
    if (first_prepare) {
      g_prepare_seen_since_output = true;
      g_prepare_main_backlog_first = g_queue.queued() - g_queue.drained();
      g_prepare_draw_backlog_first =
          g_draw_snapshot_queue.queued() - g_draw_snapshot_queue.drained();
      g_prepare_vertex_backlog_first =
          g_vertex_snapshot_queue.queued() - g_vertex_snapshot_queue.drained();
      g_prepare_texture_backlog_first = g_texture_snapshot_queue.queued() -
                                        g_texture_snapshot_queue.drained();
    }
    const bool overlap_census =
        first_prepare && REXCVAR_GET(guest_native_title_overlap_census) &&
        context.census_current_range_overlap != nullptr;
    const bool disjoint_upload =
        first_prepare &&
        (REXCVAR_GET(guest_native_title_disjoint_upload_cost) ||
         REXCVAR_GET(guest_native_title_disjoint_freshness_census)) &&
        context.upload_current_ranges_disjoint != nullptr;
    const bool rolling_upload =
        REXCVAR_GET(guest_native_title_disjoint_rolling_census) &&
        context.upload_current_ranges_disjoint_incremental != nullptr;
    if (rolling_upload && g_disjoint_census_frame != context.current_frame) {
      g_disjoint_census_frame = context.current_frame;
      g_disjoint_upload_census = {};
      g_disjoint_draws_offered = 0;
      g_disjoint_draws_censused = 0;
      g_disjoint_draws_fully_covered = 0;
      g_disjoint_draws_exact = 0;
      g_disjoint_draws_stale = 0;
      g_disjoint_ranges_requested = 0;
      g_disjoint_ranges_covered = 0;
      g_disjoint_ranges_stale = 0;
      g_disjoint_bytes_compared = 0;
      g_disjoint_append_calls = 0;
      g_disjoint_duplicate_ranges = 0;
      g_disjoint_ranges_dropped = 0;
    }
    if (overlap_census || disjoint_upload || rolling_upload) {
      static thread_local std::array<rex::graphics::NativeGuestMemoryRange,
                                     8192>
          ranges{};
      uint32_t range_count = 0;
      DrawSnapshotRecord draw{};
      while (g_draw_snapshot_queue.TryPop(draw)) {
        if (draw.kind == CommandKind::kDrawIndexed && draw.args[3] != 0 &&
            draw.args[4] != 0 && range_count < ranges.size()) {
          ranges[range_count++] = {draw.args[3], draw.args[4]};
        } else if (draw.kind == CommandKind::kDrawIndexed &&
                   draw.args[3] != 0 && draw.args[4] != 0) {
          ++g_disjoint_ranges_dropped;
        }
      }
      VertexSnapshotRecord vertex{};
      while (g_vertex_snapshot_queue.TryPop(vertex)) {
        if (vertex.guest_base != 0 && vertex.size_bytes != 0 &&
            range_count < ranges.size()) {
          ranges[range_count++] = {vertex.guest_base, vertex.size_bytes};
        } else if (vertex.guest_base != 0 && vertex.size_bytes != 0) {
          ++g_disjoint_ranges_dropped;
        }
      }
      std::sort(ranges.begin(), ranges.begin() + range_count,
                [](const auto &left, const auto &right) {
                  return left.guest_base < right.guest_base ||
                         (left.guest_base == right.guest_base &&
                          left.size_bytes < right.size_bytes);
                });
      const auto unique_end =
          std::unique(ranges.begin(), ranges.begin() + range_count,
                      [](const auto &left, const auto &right) {
                        return left.guest_base == right.guest_base &&
                               left.size_bytes == right.size_bytes;
                      });
      range_count = uint32_t(unique_end - ranges.begin());
      if (overlap_census) {
        context.census_current_range_overlap(context.command_context,
                                             ranges.data(), range_count,
                                             &g_overlap_census);
      }
      if (disjoint_upload) {
        context.upload_current_ranges_disjoint(context.command_context,
                                               ranges.data(), range_count,
                                               &g_disjoint_upload_census);
      }
      if (rolling_upload) {
        rex::graphics::NativeGuestDisjointUploadCensus append{};
        const uint32_t previous_ranges = g_disjoint_upload_census.union_ranges;
        context.upload_current_ranges_disjoint_incremental(
            context.command_context, ranges.data(), range_count, false,
            &append);
        ++g_disjoint_append_calls;
        const uint32_t new_ranges = append.union_ranges >= previous_ranges
                                        ? append.union_ranges - previous_ranges
                                        : append.union_ranges;
        if (append.requested_ranges >= new_ranges + append.failed_ranges) {
          g_disjoint_duplicate_ranges +=
              append.requested_ranges - new_ranges - append.failed_ranges;
        }
        g_disjoint_upload_census.requested_ranges += append.requested_ranges;
        g_disjoint_upload_census.union_ranges = append.union_ranges;
        g_disjoint_upload_census.failed_ranges += append.failed_ranges;
        g_disjoint_upload_census.limit_exceeded |= append.limit_exceeded;
        g_disjoint_upload_census.requested_bytes += append.requested_bytes;
        g_disjoint_upload_census.union_bytes = append.union_bytes;
        g_disjoint_upload_census.uploaded_bytes += append.uploaded_bytes;
      }
    }
    DrawSnapshotRecord preflight{};
    while (g_draw_preflight_queue.TryPop(preflight)) {
      g_preflight_pops.fetch_add(1, std::memory_order_relaxed);
      if (preflight.args[13] == UINT32_MAX) {
        g_preflight_token_skips.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
      const uint32_t slot = preflight.args[13] &
                            uint32_t(g_draw_preflight_catalog.size() - 1);
      g_draw_preflight_catalog[slot] = preflight;
      g_draw_preflight_catalog_occupied[slot] = true;
    }
    if (context.current_ordered_draw_token == UINT32_MAX) {
      return false;
    }
    const uint32_t slot = context.current_ordered_draw_token &
                          uint32_t(g_draw_preflight_catalog.size() - 1);
    return g_draw_preflight_catalog_occupied[slot] &&
           g_draw_preflight_catalog[slot].args[13] ==
               context.current_ordered_draw_token &&
           ReplaceOrdinalAdmitted(g_draw_preflight_catalog[slot].args[12]);
  }
  uint64_t frame_hash = 1469598103934665603ull;
  uint64_t expected_ordinal = g_queue.drained();
  bool ordered = true;
  uint64_t frame_draws = 0;
  uint64_t frame_indexed_draws = 0;
  uint64_t frame_nonindexed_draws = 0;
  uint64_t frame_vertex_binds = 0;
  uint64_t frame_index_binds = 0;
  uint64_t frame_layout_binds = 0;
  uint64_t frame_fvf_layout_sets = 0;
  uint64_t frame_vertex_shader_binds = 0;
  uint64_t frame_pixel_shader_binds = 0;
  uint64_t frame_texture_binds = 0;
  uint64_t frame_constant_sets = 0;
  uint64_t frame_target_binds = 0;
  uint64_t frame_depth_target_binds = 0;
  uint64_t frame_draws_with_vertex = 0;
  uint64_t frame_draws_with_index = 0;
  uint64_t frame_draws_with_layout = 0;
  uint64_t frame_draws_after_fvf_layout = 0;
  uint64_t frame_draws_with_vertex_shader = 0;
  uint64_t frame_draws_with_pixel_shader = 0;
  uint64_t frame_draws_with_resolved_vertex_shader = 0;
  uint64_t frame_draws_with_resolved_pixel_shader = 0;
  uint64_t frame_draws_with_backend_vertex_shader = 0;
  uint64_t frame_draws_with_backend_pixel_shader = 0;
  uint64_t frame_shader_object_conflicts = 0;
  uint64_t frame_backend_draws_skipped = 0;
  uint64_t frame_draws_unmatched = 0;
  uint64_t frame_shader_anchored_draws = 0;
  uint64_t frame_shader_anchored_matches = 0;
  uint64_t frame_index_ranges_mapped = 0;
  uint64_t frame_vertex_ranges_mapped = 0;
  uint64_t frame_vertex_ranges_unowned = 0;
  uint32_t draw_shader_index = 0;
  uint64_t frame_draws_with_texture = 0;
  uint64_t frame_draws_after_constants = 0;
  uint64_t frame_draws_with_target = 0;
  uint64_t frame_draws_with_depth_target = 0;
  static std::array<uint32_t, 18> vertex_buffers{};
  static std::array<uint32_t, 26> textures{};
  static std::array<uint32_t, 4> targets{};
  static uint32_t depth_target = 0;
  static uint32_t index_buffer = 0;
  static uint32_t vertex_layout = 0;
  static bool fvf_layout_seen = false;
  static uint32_t vertex_shader = 0;
  static uint32_t pixel_shader = 0;
  static uint32_t vertex_shader_address = 0;
  static uint32_t vertex_shader_dwords = 0;
  static uint32_t pixel_shader_address = 0;
  static uint32_t pixel_shader_dwords = 0;
  static bool vertex_shader_resolved = false;
  static bool pixel_shader_resolved = false;
  static uint64_t vertex_shader_direct_hash = 0;
  static uint64_t pixel_shader_direct_hash = 0;
  static std::array<uint64_t, 1024> seen_shader_identities{};
  static std::array<uint32_t, 1024> mapped_vertex_shader_objects{};
  static std::array<uint64_t, 1024> mapped_vertex_shader_hashes{};
  static std::array<uint32_t, 1024> mapped_pixel_shader_objects{};
  static std::array<uint64_t, 1024> mapped_pixel_shader_hashes{};
  static bool keyed_draw_duplicated_since_output = false;
  static uint64_t keyed_draw_duplicates_since_output = 0;
  static uint64_t keyed_draw_replacements_since_output = 0;
  // How often the native issue path was offered the draw and how often the SDK refused it.
  static uint64_t issue_attempts_since_output = 0;
  static uint64_t issue_refusals_since_output = 0;
  static uint64_t main_pass_replacement_fallbacks_since_output = 0;
  static std::array<DrawSnapshotRecord, 16384> draw_snapshot_catalog{};
  static std::array<bool, 16384> draw_snapshot_catalog_occupied{};
  static uint32_t draw_snapshot_catalog_count = 0;
  // Whole-run key recurrence, at function scope so the report can read it. Never reset: the report
  // fires every 256 callbacks, so its last line is the whole run.
  static std::array<uint64_t, 8192> indexed_key_set{};
  static std::array<uint8_t, 8192> indexed_key_set_used{};
  // Records whose pass ordinal was filled in by a later draw of the same geometry.
  // Every main-pass candidate, and whether the SDK offered an issue callback for it. Read before the
  // early returns, so a candidate refused by the texture check still contributes.
  static uint64_t candidate_issue_probes_total = 0;
  static uint64_t candidate_issue_available_total = 0;
  static uint64_t candidate_issue_missing_total = 0;
  // Candidates that reached the issue decision, split by whether the SDK offered an issue callback.
  static uint64_t replace_offers_total = 0;
  static uint64_t replace_offers_with_issue_total = 0;
  static uint64_t replace_offers_without_issue_total = 0;
  static uint64_t ordinal_late_fills_total = 0;
  static uint64_t matched_total = 0;
  static uint64_t matched_refused_ordinal_total = 0;
  static uint64_t matched_refused_ordinal_shift_total = 0;
  static uint32_t indexed_key_distinct_total = 0;
  static uint64_t indexed_key_draws_total = 0;
  static uint32_t indexed_key_trace_count = 0;
  static std::array<DrawSnapshotRecord, 16384> draw_token_catalog{};
  static std::array<bool, 16384> draw_token_catalog_occupied{};
  static std::array<VertexSnapshotRecord, 65536> vertex_snapshot_catalog{};
  static std::array<bool, 65536> vertex_snapshot_catalog_occupied{};
  static uint32_t vertex_snapshot_catalog_count = 0;
  static uint64_t vertex_snapshot_collisions_total = 0;
  static std::array<TextureSnapshotRecord, 65536> texture_snapshot_catalog{};
  static std::array<bool, 65536> texture_snapshot_catalog_occupied{};
  static uint32_t texture_snapshot_catalog_count = 0;
  static uint64_t texture_snapshot_collisions_total = 0;
  struct OrderedTextureLaneState {
    uint32_t fetch_dwords[32][6]{};
    std::array<bool, 32> valid{};
  };
  static std::array<OrderedTextureLaneState, 8> ordered_texture_lanes{};
  // Per-draw texture state, so a candidate can be compared against the textures of its own draw
  // rather than against whatever the lane last saw. The lane is a single last-writer-wins cell and
  // the candidate is a specific draw; when textures move between them the comparison fails for a
  // reason that has nothing to do with the candidate. Direct-mapped on the token, which is unique
  // per draw, so an entry survives only until the table wraps - and the check happens in the probe
  // for the same draw, so it does not need to survive longer. A token first seen here is seeded from
  // the lane, so fetch slots that did not change at that draw carry the state in force at its time.
  struct OrderedDrawTextureState {
    uint32_t token = UINT32_MAX;
    uint32_t dwords[32][6]{};
  };
  static std::array<OrderedDrawTextureState, 8192> ordered_draw_texture_state{};
  static std::array<OrderedTextureEventRecord, 131072>
      ordered_texture_delta_catalog{};
  static std::array<bool, 131072> ordered_texture_delta_catalog_occupied{};
  static uint64_t ordered_texture_delta_overflows = 0;
  // Where the drain's time goes: how many events were applied, how many of them seeded a new token
  // (the 192-dword copy), and the total milliseconds the loop spent in this window.
  static uint64_t ordered_texture_drain_ms_since_output = 0;
  // The worst single window, because the p95 question is about bursts, not the average.
  static uint64_t ordered_texture_drain_ms_max_since_output = 0;
  static uint64_t ordered_texture_drain_events_since_output = 0;
  static uint64_t ordered_texture_seeds_since_output = 0;
  static uint64_t online_draw_matches_since_output = 0;
  static uint64_t online_index_matches_since_output = 0;
  static uint64_t online_catalog_inserts_since_output = 0;
  static uint64_t online_snapshot_overflows_since_output = 0;
  static uint64_t online_draw_matches_total = 0;
  static uint64_t online_index_matches_total = 0;
  static uint64_t online_catalog_inserts_total = 0;
  static uint64_t online_snapshot_overflows_total = 0;
  static uint64_t online_vertex_matches_since_output = 0;
  static uint64_t online_vertex_matches_total = 0;
  static uint64_t online_texture_matches_since_output = 0;
  static uint64_t online_texture_matches_total = 0;
  static uint64_t main_pass_index_candidates_since_output = 0;
  static uint64_t main_pass_vertex_rejects_since_output = 0;
  static uint64_t main_pass_texture_rejects_since_output = 0;
  static uint64_t token_offers_since_output = 0;
  static uint64_t token_slot_misses_since_output = 0;
  static uint64_t token_identity_mismatches_since_output = 0;
  static uint64_t token_pass_mismatches_since_output = 0;
  static uint64_t token_geometry_mismatches_since_output = 0;
  static uint64_t token_matches_since_output = 0;
  // The fallback scan (used whenever the probe carries no token, which is nearly every draw) walks
  // the geometry catalog from an open-addressed slot and stops at the first empty one. These three
  // say whether it stops empty, walks over entries that share the key, or reaches one and fails the
  // comparison - the last is the case where the two address domains can be read off directly.
  static uint64_t fallback_scans_since_output = 0;
  static uint64_t fallback_empties_since_output = 0;
  static uint64_t fallback_key_hits_since_output = 0;
  // Distinguished from the mismatching probes: a walk that passes entries sharing the whole key can
  // only fail on the geometry comparison, which is a different fault from the key being absent.
  static uint64_t fallback_same_key_since_output = 0;
  // Scans of the biased key form, entered only when the first scan found nothing.
  static uint64_t fallback_biased_scans_since_output = 0;
  // Which address the geometry predicate is matching on. `bias_zero` is the measured case.
  static uint64_t bias_zero_matches_since_output = 0;
  static uint64_t ordered_texture_lanes_filled_since_output = 0;
  static uint64_t ordered_texture_lane_invalid_since_output = 0;
  static uint64_t ordered_texture_reject_unseeded_since_output = 0;
  static uint64_t ordered_texture_lane_applications_since_output = 0;
  static uint64_t ordered_texture_reject_lane_range_since_output = 0;
  static uint64_t ordered_texture_reject_mismatch_since_output = 0;
  static uint64_t bias_0x1000_matches_since_output = 0;
  static std::array<uint32_t, 32> material_targets{};
  static uint32_t material_target_count = 0;
  static std::array<uint32_t, 32> material_followup_targets{};
  static uint32_t material_followup_target_count = 0;
  static uint64_t total_indexed_draws = 0;
  static uint64_t total_nonindexed_draws = 0;
  static bool constant_state_seen = false;
  if (context.current_draw_valid) {
    if (REXCVAR_GET(guest_native_primitive_reset_census) &&
        context.current_primitive_reset_scan_valid) {
      ++g_primitive_reset_offered;
    }
    if ((REXCVAR_GET(guest_native_title_disjoint_freshness_census) ||
         REXCVAR_GET(guest_native_title_disjoint_rolling_census)) &&
        context.current_indexed) {
      ++g_disjoint_draws_offered;
      if (context.census_current_geometry_disjoint != nullptr) {
        rex::graphics::NativeGuestDisjointDrawCensus census{};
        if (context.census_current_geometry_disjoint(
                context.command_context,
                context.current_geometry.index_guest_base,
                context.current_geometry.index_size_bytes,
                &context.current_geometry, &census)) {
          ++g_disjoint_draws_censused;
          g_disjoint_draws_fully_covered += census.fully_covered;
          g_disjoint_draws_exact += census.exact;
          g_disjoint_draws_stale += census.fully_covered && !census.exact;
          g_disjoint_ranges_requested += census.requested_ranges;
          g_disjoint_ranges_covered += census.covered_ranges;
          g_disjoint_ranges_stale += census.stale_ranges;
          g_disjoint_bytes_compared += census.compared_bytes;
        }
      }
    }
    const auto geometry_hash = [](const DrawSnapshotRecord &title) {
      uint64_t hash = 1469598103934665603ull;
      for (uint32_t index = 0; index < 6; ++index) {
        hash ^= title.args[index];
        hash *= 1099511628211ull;
      }
      hash ^= hash >> 33;
      hash *= 0xff51afd7ed558ccdull;
      hash ^= hash >> 33;
      hash *= 0xc4ceb9fe1a85ec53ull;
      hash ^= hash >> 33;
      return hash;
    };
    const auto same_snapshot_key = [](const DrawSnapshotRecord &left,
                                      const DrawSnapshotRecord &right) {
      return left.kind == right.kind &&
             std::equal(std::begin(left.args), std::begin(left.args) + 6,
                        std::begin(right.args));
    };
    DrawSnapshotRecord snapshot{};
    while (g_draw_snapshot_queue.TryPop(snapshot)) {
      static bool logged_first_insert_key = false;
      if (!logged_first_insert_key) {
        logged_first_insert_key = true;
        REXLOG_INFO(
            "THP8 preflight first insert key: ({},{},{},{:08X},{},{}) hash={:016X}",
            snapshot.args[0], snapshot.args[1], snapshot.args[2], snapshot.args[3],
            snapshot.args[4], snapshot.args[5], geometry_hash(snapshot));
      }
      // The insert key is built from the guest's registers at the hook; the lookup key from the SDK's
      // parse of the same draw. If those two produce different key spaces, geometry matching can only
      // ever hit coincidences, so the first few of each are named rather than counted.
      {
        static std::array<uint64_t, 6> insert_keys{};
        static uint32_t insert_key_count = 0;
        if (insert_key_count < insert_keys.size()) {
          const uint64_t h = geometry_hash(snapshot);
          bool seen = false;
          for (uint32_t i = 0; i < insert_key_count; ++i) {
            seen |= insert_keys[i] == h;
          }
          if (!seen) {
            insert_keys[insert_key_count] = h;
            ++insert_key_count;
            REXLOG_INFO("THP8 insert key {}: ({},{},{},{:08X},{},{}) ord={}",
                        insert_key_count, snapshot.args[0], snapshot.args[1],
                        snapshot.args[2], snapshot.args[3], snapshot.args[4],
                        snapshot.args[5], snapshot.args[12]);
          }
        }
      }
      if (snapshot.args[12] < kFamilyCount) {
        g_family_drained[snapshot.args[12]].fetch_add(1, std::memory_order_relaxed);
        if (snapshot.args[13] != UINT32_MAX) {
          g_family_token_records[snapshot.args[12]].fetch_add(1, std::memory_order_relaxed);
        }
      }
      if (snapshot.args[13] != UINT32_MAX) {
        const uint32_t token_slot =
            snapshot.args[13] & uint32_t(draw_token_catalog.size() - 1);
        draw_token_catalog[token_slot] = snapshot;
        draw_token_catalog_occupied[token_slot] = true;
      }
      const uint32_t slot = uint32_t(geometry_hash(snapshot)) &
                            uint32_t(draw_snapshot_catalog.size() - 1);
      bool stored = false;
      for (uint32_t probe = 0; probe < draw_snapshot_catalog.size(); ++probe) {
        const uint32_t candidate =
            (slot + probe) & uint32_t(draw_snapshot_catalog.size() - 1);
        if (!draw_snapshot_catalog_occupied[candidate]) {
          draw_snapshot_catalog[candidate] = snapshot;
          draw_snapshot_catalog_occupied[candidate] = true;
          ++draw_snapshot_catalog_count;
          if (snapshot.args[12] < kFamilyCount) {
            g_family_slot_creates[snapshot.args[12]].fetch_add(
                1, std::memory_order_relaxed);
          } else {
            g_family_slot_creates_without_ordinal.fetch_add(
                1, std::memory_order_relaxed);
          }
          stored = true;
          break;
        }
        if (same_snapshot_key(draw_snapshot_catalog[candidate], snapshot)) {
          auto &previous = draw_snapshot_catalog[candidate];
          const bool previous_ordinal_known = previous.args[12] != UINT32_MAX;
          const bool snapshot_ordinal_known = snapshot.args[12] != UINT32_MAX;
          if (previous.args[8] != snapshot.args[8] ||
              previous.args[9] != snapshot.args[9] ||
              previous.args[10] != snapshot.args[10] ||
              (previous_ordinal_known && snapshot_ordinal_known &&
               previous.args[12] != snapshot.args[12])) {
            previous.args[11] = 1;
          }
          // An ordinal that only arrives later is not instability. `previous` is written once and
          // then never updated, so the record for a key was fixed by whichever draw announced it
          // first - and the frame's opening draws are announced before the AA pass scope opens, so
          // for those keys the stored ordinal was permanently UINT32_MAX. An ordinal-less record can
          // never pass the substitution gate, which is why a direct run matched two thousand keys
          // and replaced none of them while the same keys replaced under the gate: the gate's routes
          // happen to announce each key first from inside a scope. Filling in the ordinal (and the
          // token that goes with it) is the difference between the two, and it is a fill-in, not an
          // overwrite: a real ordinal is never replaced by another real ordinal here.
          if (!previous_ordinal_known && snapshot_ordinal_known) {
            previous.args[12] = snapshot.args[12];
            previous.args[13] = snapshot.args[13];
            ++ordinal_late_fills_total;
          }
          stored = true;
          break;
        }
      }
      if (!stored) {
        ++online_snapshot_overflows_since_output;
        ++online_snapshot_overflows_total;
      }
      ++online_catalog_inserts_since_output;
      ++online_catalog_inserts_total;
    }
    const auto vertex_hash = [](const VertexSnapshotRecord &vertex) {
      uint64_t hash = 1469598103934665603ull;
      hash = (hash ^ vertex.fetch_constant) * 1099511628211ull;
      hash = (hash ^ vertex.guest_base) * 1099511628211ull;
      hash = (hash ^ vertex.size_bytes) * 1099511628211ull;
      hash ^= hash >> 33;
      hash *= 0xff51afd7ed558ccdull;
      hash ^= hash >> 33;
      hash *= 0xc4ceb9fe1a85ec53ull;
      return hash ^ (hash >> 33);
    };
    VertexSnapshotRecord vertex{};
    while (g_vertex_snapshot_queue.TryPop(vertex)) {
      const uint32_t slot = uint32_t(vertex_hash(vertex)) &
                            uint32_t(vertex_snapshot_catalog.size() - 1);
      if (!vertex_snapshot_catalog_occupied[slot]) {
        vertex_snapshot_catalog_occupied[slot] = true;
        ++vertex_snapshot_catalog_count;
      } else {
        const auto &previous = vertex_snapshot_catalog[slot];
        if (previous.fetch_constant != vertex.fetch_constant ||
            previous.guest_base != vertex.guest_base ||
            previous.size_bytes != vertex.size_bytes) {
          ++vertex_snapshot_collisions_total;
        }
      }
      vertex_snapshot_catalog[slot] = vertex;
    }
    const auto texture_hash = [](const TextureSnapshotRecord &texture) {
      uint64_t hash =
          (1469598103934665603ull ^ texture.fetch_constant) * 1099511628211ull;
      for (uint32_t dword : texture.dwords) {
        hash = (hash ^ dword) * 1099511628211ull;
      }
      hash ^= hash >> 33;
      hash *= 0xff51afd7ed558ccdull;
      hash ^= hash >> 33;
      hash *= 0xc4ceb9fe1a85ec53ull;
      return hash ^ (hash >> 33);
    };
    const auto same_texture = [](const TextureSnapshotRecord &left,
                                 const TextureSnapshotRecord &right) {
      return left.fetch_constant == right.fetch_constant &&
             std::equal(std::begin(left.dwords), std::end(left.dwords),
                        std::begin(right.dwords));
    };
    TextureSnapshotRecord texture{};
    while (g_texture_snapshot_queue.TryPop(texture)) {
      static bool logged_first_texture_insert = false;
      if (!logged_first_texture_insert && texture.fetch_constant != 0) {
        logged_first_texture_insert = true;
        REXLOG_INFO(
            "THP8 preflight first texture insert: fetch={} dwords={:08X},{:08X},{:08X},{:08X},{:08X},{:08X} hash={:016X}",
            texture.fetch_constant, texture.dwords[0], texture.dwords[1],
            texture.dwords[2], texture.dwords[3], texture.dwords[4],
            texture.dwords[5], texture_hash(texture));
      }
      const uint32_t slot = uint32_t(texture_hash(texture)) &
                            uint32_t(texture_snapshot_catalog.size() - 1);
      if (!texture_snapshot_catalog_occupied[slot]) {
        texture_snapshot_catalog_occupied[slot] = true;
        ++texture_snapshot_catalog_count;
      } else if (!same_texture(texture_snapshot_catalog[slot], texture)) {
        ++texture_snapshot_collisions_total;
      }
      texture_snapshot_catalog[slot] = texture;
    }
    const auto texture_delta_hash = [](uint32_t token, uint32_t fetch) {
      uint64_t hash = (uint64_t(token) << 32) | fetch;
      hash ^= hash >> 33;
      hash *= 0xff51afd7ed558ccdull;
      hash ^= hash >> 33;
      return uint32_t(hash ^ (hash >> 32));
    };
    OrderedTextureEventRecord event{};
    // Timed and counted, because the two costs here are of very different shapes: the event stream is
    // long and cheap per item, while a token first seen in the state table copies all 32 fetch slots.
    // Which one dominates is a measurement, not an argument.
    const uint64_t drain_start_ms = rex::chrono::Clock::QueryHostUptimeMillis();
    uint64_t drain_events = 0;
    while (g_ordered_texture_event_queue.TryPop(event)) {
      ++drain_events;
      const uint32_t slot =
          texture_delta_hash(event.draw_token, event.fetch) &
          uint32_t(ordered_texture_delta_catalog.size() - 1);
      bool stored = false;
      for (uint32_t probe = 0; probe < ordered_texture_delta_catalog.size();
           ++probe) {
        const uint32_t candidate =
            (slot + probe) &
            uint32_t(ordered_texture_delta_catalog.size() - 1);
        if (!ordered_texture_delta_catalog_occupied[candidate] ||
            (ordered_texture_delta_catalog[candidate].draw_token ==
                 event.draw_token &&
             ordered_texture_delta_catalog[candidate].fetch == event.fetch)) {
          ordered_texture_delta_catalog[candidate] = event;
          ordered_texture_delta_catalog_occupied[candidate] = true;
          stored = true;
          break;
        }
      }
      ordered_texture_delta_overflows += !stored;
      // Apply the event to its lane here, at drain time, rather than leaving the lane to be filled
      // only by deltas that happen to carry the token of the draw currently being checked. The
      // catalog above is keyed by (token, fetch) and every draw has a unique token, so with millions
      // of draws against 131072 slots it saturates and recent keys cannot be inserted at all - which
      // is why `delta_present` was false for exactly the draws being checked while `first_capture`
      // showed the seeding had happened. The lane is stateful and last-writer-wins is the semantics
      // the comparison wants: the texture state as of the most recent capture on that lane.
      if (event.lane < ordered_texture_lanes.size() && event.fetch < 32) {
        auto &lane = ordered_texture_lanes[event.lane];
        std::copy(std::begin(event.dwords), std::end(event.dwords),
                  std::begin(lane.fetch_dwords[event.fetch]));
        lane.valid[event.fetch] = true;
        ++ordered_texture_lane_applications_since_output;
        auto &block =
            ordered_draw_texture_state[event.draw_token &
                                       uint32_t(ordered_draw_texture_state.size() - 1)];
        if (block.token != event.draw_token) {
          block.token = event.draw_token;
          ++ordered_texture_seeds_since_output;
          // One copy, not 192 indexed stores. The two arrays have identical layout, so this is a
          // flat 768-byte move; the nested loop it replaces defeated vectorisation (6 is not a
          // power of two and the array is 2D). Measured before this change: 4,581 seeds per report
          // window, 34% of all drained events, inside ~2.1 ms per frame of drain time.
          std::memcpy(block.dwords, lane.fetch_dwords, sizeof(block.dwords));
        }
        std::copy(std::begin(event.dwords), std::end(event.dwords),
                  std::begin(block.dwords[event.fetch]));
      }
    }
    const uint64_t drain_ms =
        rex::chrono::Clock::QueryHostUptimeMillis() - drain_start_ms;
    ordered_texture_drain_ms_since_output += drain_ms;
    if (drain_ms > ordered_texture_drain_ms_max_since_output) {
      ordered_texture_drain_ms_max_since_output = drain_ms;
    }
    ordered_texture_drain_events_since_output += drain_events;
    const auto title_vertex_geometry =
        [&](const DrawSnapshotRecord &,
            rex::graphics::NativeGuestDrawGeometry *expected) {
          if (expected == nullptr ||
              context.current_geometry.vertex_binding_count == 0 ||
              context.current_geometry.vertex_binding_count > 4) {
            return false;
          }
          expected->vertex_binding_count =
              context.current_geometry.vertex_binding_count;
          for (uint32_t backend = 0;
               backend < context.current_geometry.vertex_binding_count;
               ++backend) {
            VertexSnapshotRecord wanted{};
            wanted.fetch_constant =
                context.current_geometry.vertex_fetch_constants[backend];
            wanted.guest_base = context.current_geometry.vertex_guest_bases[backend];
            wanted.size_bytes =
                context.current_geometry.vertex_size_bytes[backend];
            const uint32_t slot = uint32_t(vertex_hash(wanted)) &
                                  uint32_t(vertex_snapshot_catalog.size() - 1);
            const auto &owned = vertex_snapshot_catalog[slot];
            if (!vertex_snapshot_catalog_occupied[slot] ||
                owned.fetch_constant != wanted.fetch_constant ||
                owned.guest_base != wanted.guest_base ||
                owned.size_bytes != wanted.size_bytes) {
              return false;
            }
            expected->vertex_fetch_constants[backend] = owned.fetch_constant;
            expected->vertex_guest_bases[backend] =
                context.current_geometry.vertex_guest_bases[backend];
            expected->vertex_size_bytes[backend] =
                context.current_geometry.vertex_size_bytes[backend];
          }
          return true;
        };
    const auto title_texture_state =
        [&](const DrawSnapshotRecord &title,
            rex::graphics::NativeGuestDrawTextures *expected) {
          if (expected == nullptr) {
            return false;
          }
          expected->used_fetch_mask = context.current_textures.used_fetch_mask;
          const bool ordered_textures = title.args[13] != UINT32_MAX;
          OrderedTextureLaneState *ordered_texture_state = nullptr;
          if (title.args[13] != UINT32_MAX) {
            if (title.args[14] >= ordered_texture_lanes.size()) {
              // Counted, because this rejection used to be invisible: it returns before any of the
              // reject counters and was the reason a lane-application count of zero looked like a
              // drain that never ran. The values are printed because the writer sets the lane to 0,
              // so a lane index out of range here means the record being read is not the record the
              // writer produced.
              ++ordered_texture_reject_lane_range_since_output;
              static bool logged_first_lane_range = false;
              if (!logged_first_lane_range) {
                logged_first_lane_range = true;
                REXLOG_INFO(
                    "THP8 preflight lane range reject: lane={} token={} kind={} prim={} "
                    "count={} base={:08X} pass={} arg11={} token_path={}",
                    title.args[14], title.args[13], int(title.kind), title.args[0],
                    title.args[1], title.args[3], title.args[12], title.args[11],
                    context.current_ordered_draw_token != UINT32_MAX);
              }
              return false;
            }
            ordered_texture_state = &ordered_texture_lanes[title.args[14]];
            for (uint32_t fetch = 0; fetch < 32; ++fetch) {
              const uint32_t slot =
                  texture_delta_hash(title.args[13], fetch) &
                  uint32_t(ordered_texture_delta_catalog.size() - 1);
              for (uint32_t probe = 0;
                   probe < ordered_texture_delta_catalog.size(); ++probe) {
                const uint32_t candidate =
                    (slot + probe) &
                    uint32_t(ordered_texture_delta_catalog.size() - 1);
                if (!ordered_texture_delta_catalog_occupied[candidate]) {
                  break;
                }
                const auto &delta = ordered_texture_delta_catalog[candidate];
                if (delta.draw_token == title.args[13] &&
                    delta.fetch == fetch) {
                  ++ordered_texture_lanes_filled_since_output;
                  if (delta.lane != title.args[14]) {
                    return false;
                  }
                  {
                    // The seed key beside the check key: which lane and fetch a delta landed on, and
                    // which lane and token the check is reading. Printed once so a mismatch between
                    // the two is visible rather than deduced.
                    static bool logged_first_lane_seed = false;
                    if (!logged_first_lane_seed) {
                      logged_first_lane_seed = true;
                      REXLOG_INFO(
                          "THP8 preflight first lane seed: delta_lane={} fetch={} "
                          "delta_token={} check_lane={} check_token={}",
                          delta.lane, fetch, title.args[13], title.args[14],
                          title.args[13]);
                    }
                  }
                  std::copy(std::begin(delta.dwords), std::end(delta.dwords),
                            std::begin(
                                ordered_texture_state->fetch_dwords[fetch]));
                  ordered_texture_state->valid[fetch] = true;
                  break;
                }
              }
            }
          }
          uint32_t texture_bits = context.current_textures.used_fetch_mask;
          uint32_t fetch_constant;
          while (rex::bit_scan_forward(texture_bits, &fetch_constant)) {
            texture_bits &= ~(uint32_t(1) << fetch_constant);
            TextureSnapshotRecord wanted{};
            wanted.fetch_constant = fetch_constant;
            std::copy(
                std::begin(
                    context.current_textures.fetch_dwords[fetch_constant]),
                std::end(context.current_textures.fetch_dwords[fetch_constant]),
                std::begin(wanted.dwords));
            if (ordered_textures) {
              const bool have_state = ordered_texture_state != nullptr;
              const bool slot_valid =
                  have_state && ordered_texture_state->valid[fetch_constant];
              // Prefer the state recorded for this draw's own token; the lane is the fallback for a
              // token the table no longer holds.
              const auto &token_block =
                  ordered_draw_texture_state[title.args[13] &
                                             uint32_t(ordered_draw_texture_state.size() - 1)];
              const bool token_state =
                  token_block.token == title.args[13] && have_state;
              const bool value_equal =
                  have_state &&
                  std::equal(
                      std::begin(wanted.dwords), std::end(wanted.dwords),
                      token_state
                          ? std::begin(token_block.dwords[fetch_constant])
                          : std::begin(ordered_texture_state
                                           ->fetch_dwords[fetch_constant]));
              if (!slot_valid || !value_equal) {
                // Split by reason: an unseeded slot and a wrong value are different faults and the
                // aggregate counter could not say which one was being counted.
                if (!slot_valid) {
                  ++ordered_texture_reject_unseeded_since_output;
                } else {
                  ++ordered_texture_reject_mismatch_since_output;
                }
                // Does a delta exist for exactly the key this check needed? Present means the seeding
                // reached the catalog and only the lane failed to absorb it; absent means the key was
                // never pushed for this token at all.
                const uint32_t delta_slot =
                    texture_delta_hash(title.args[13], fetch_constant) &
                    uint32_t(ordered_texture_delta_catalog.size() - 1);
                bool delta_present = false;
                for (uint32_t delta_probe = 0;
                     delta_probe < ordered_texture_delta_catalog.size();
                     ++delta_probe) {
                  const uint32_t delta_candidate =
                      (delta_slot + delta_probe) &
                      uint32_t(ordered_texture_delta_catalog.size() - 1);
                  if (!ordered_texture_delta_catalog_occupied[delta_candidate]) {
                    break;
                  }
                  if (ordered_texture_delta_catalog[delta_candidate].draw_token ==
                          title.args[13] &&
                      ordered_texture_delta_catalog[delta_candidate].fetch ==
                          fetch_constant) {
                    delta_present = true;
                    break;
                  }
                }
                // Two one-shot lines, one per fault, because they are different questions. The
                // unseeded case says the lane never received the slot; the mismatch case says it did
                // and the two sides disagree, which is a format or domain question and needs both
                // values printed in full to answer.
                if (!slot_valid) {
                  static bool logged_first_unseeded = false;
                  if (!logged_first_unseeded) {
                    logged_first_unseeded = true;
                    REXLOG_INFO(
                        "THP8 preflight first unseeded reject: token={} lane={} fetch={} "
                        "delta_present={} backend={:08X},{:08X},{:08X},{:08X},{:08X},{:08X}",
                        title.args[13], title.args[14], fetch_constant, delta_present,
                        wanted.dwords[0], wanted.dwords[1], wanted.dwords[2],
                        wanted.dwords[3], wanted.dwords[4], wanted.dwords[5]);
                  }
                } else {
                  static bool logged_first_mismatch = false;
                  if (!logged_first_mismatch) {
                    logged_first_mismatch = true;
                    REXLOG_INFO(
                        "THP8 preflight first texture value mismatch: token={} lane={} fetch={} "
                        "delta_present={} backend={:08X},{:08X},{:08X},{:08X},{:08X},{:08X} "
                        "lane={:08X},{:08X},{:08X},{:08X},{:08X},{:08X}",
                        title.args[13], title.args[14], fetch_constant, delta_present,
                        wanted.dwords[0], wanted.dwords[1], wanted.dwords[2],
                        wanted.dwords[3], wanted.dwords[4], wanted.dwords[5],
                        ordered_texture_state->fetch_dwords[fetch_constant][0],
                        ordered_texture_state->fetch_dwords[fetch_constant][1],
                        ordered_texture_state->fetch_dwords[fetch_constant][2],
                        ordered_texture_state->fetch_dwords[fetch_constant][3],
                        ordered_texture_state->fetch_dwords[fetch_constant][4],
                        ordered_texture_state->fetch_dwords[fetch_constant][5]);
                  }
                }
                return false;
              }
            } else {
              const uint32_t slot =
                  uint32_t(texture_hash(wanted)) &
                  uint32_t(texture_snapshot_catalog.size() - 1);
              if (!texture_snapshot_catalog_occupied[slot] ||
                  !same_texture(texture_snapshot_catalog[slot], wanted)) {
                static bool logged_first_texture_lookup_miss = false;
                if (!logged_first_texture_lookup_miss) {
                  logged_first_texture_lookup_miss = true;
                  REXLOG_INFO(
                      "THP8 preflight first texture lookup miss: fetch={} dwords={:08X},{:08X},{:08X},{:08X},{:08X},{:08X} hash={:016X} slot={} occupied={}",
                      wanted.fetch_constant, wanted.dwords[0], wanted.dwords[1],
                      wanted.dwords[2], wanted.dwords[3], wanted.dwords[4],
                      wanted.dwords[5], texture_hash(wanted), slot,
                      texture_snapshot_catalog_occupied[slot]);
                }
                return false;
              }
            }
            std::copy(std::begin(wanted.dwords), std::end(wanted.dwords),
                      std::begin(expected->fetch_dwords[fetch_constant]));
          }
          return true;
        };
    // The catalog's index base and the backend's are in the same address domain, which is measured:
    // the first record drained from `g_draw_snapshot_queue` logged `(13,4,1,0A6EB340,8,2)` and the
    // first draw-valid probe logged `(13,4,true,0A6EB340,8,2)`, equal term for term. This predicate
    // previously required `args[3] - 0x1000u` to equal the backend value, so it could never hold - and
    // since `same_snapshot_key` compares the same field without the bias, the two predicates
    // disagreed about the same record. Equality is the rule; the biased form is still accepted and
    // counted, so if any records really are offset the counter says so instead of the check hiding it.
    const auto matches_index_geometry = [&](const DrawSnapshotRecord &title) {
      if (title.args[0] != context.current_primitive_type ||
          title.args[1] != context.current_index_count ||
          bool(title.args[2]) != context.current_indexed) {
        return false;
      }
      if (!context.current_indexed) {
        return true;
      }
      if (title.args[4] != context.current_geometry.index_size_bytes ||
          title.args[5] != context.current_index_element_size) {
        return false;
      }
      if (title.args[3] == context.current_geometry.index_guest_base) {
        ++bias_zero_matches_since_output;
        return true;
      }
      if (title.args[3] >= 0x1000u &&
          title.args[3] - 0x1000u == context.current_geometry.index_guest_base) {
        ++bias_0x1000_matches_since_output;
        return true;
      }
      return false;
    };
    DrawSnapshotRecord lookup{};
    lookup.kind = context.current_indexed ? CommandKind::kDrawIndexed
                                          : CommandKind::kDrawNonIndexed;
    lookup.args[0] = context.current_primitive_type;
    lookup.args[1] = context.current_index_count;
    lookup.args[2] = context.current_indexed;
    lookup.args[3] = context.current_geometry.index_guest_base;
    lookup.args[4] = context.current_geometry.index_size_bytes;
    lookup.args[5] = context.current_index_element_size;
    // What the probe's geometry actually carries. The lookup sees millions of calls but only a few
    // hundred distinct keys, which means the tuple is collapsing - so it is counted rather than assumed:
    // a call whose geometry is entirely zero cannot match any record, however many are in the catalog.
    {
      static std::array<uint64_t, 6> lookup_keys{};
      static uint32_t lookup_key_count = 0;
      if (context.current_indexed && lookup_key_count < lookup_keys.size()) {
        const uint64_t h = geometry_hash(lookup);
        bool seen = false;
        for (uint32_t i = 0; i < lookup_key_count; ++i) {
          seen |= lookup_keys[i] == h;
        }
        if (!seen) {
          lookup_keys[lookup_key_count] = h;
          ++lookup_key_count;
          REXLOG_INFO("THP8 lookup key {}: ({},{},{},{:08X},{},{})",
                      lookup_key_count, lookup.args[0], lookup.args[1],
                      lookup.args[2], lookup.args[3], lookup.args[4],
                      lookup.args[5]);
        }
      }
    }
    if (context.current_indexed) {
      ++lookup_indexed_total;
      const bool zero_geometry = context.current_geometry.index_guest_base == 0 &&
                                 context.current_geometry.index_size_bytes == 0 &&
                                 context.current_index_element_size == 0;
      if (zero_geometry) {
        ++lookup_zero_geometry_total;
      } else {
        ++lookup_geometry_present_total;
      }
      if (context.current_ordered_draw_token == UINT32_MAX) {
        ++lookup_without_token_total;
      } else {
        ++lookup_with_token_total;
      }
    }
    uint32_t slot = uint32_t(geometry_hash(lookup)) &
                    uint32_t(draw_snapshot_catalog.size() - 1);
    static bool logged_first_lookup_key = false;
    // Log the first *indexed* lookup, not merely the first one: the frame's opening draws are
    // non-indexed, so the first lookup is always a degenerate key (1,1,0,0,0,0) and says nothing about
    // whether the indexed side agrees with the insert side.
    static bool logged_first_indexed_lookup_key = false;
    if (!logged_first_indexed_lookup_key && context.current_indexed) {
      logged_first_indexed_lookup_key = true;
      const uint32_t probe_slot =
          uint32_t(geometry_hash(lookup)) &
          uint32_t(draw_snapshot_catalog.size() - 1);
      const bool probe_occupied = draw_snapshot_catalog_occupied[probe_slot];
      REXLOG_INFO(
          "THP8 preflight first indexed lookup key: ({},{},{},{:08X},{},{}) hash={:016X} "
          "slot={} occupied={} entry=({},{},{},{:08X},{},{})",
          lookup.args[0], lookup.args[1], lookup.args[2], lookup.args[3],
          lookup.args[4], lookup.args[5], geometry_hash(lookup), probe_slot,
          probe_occupied,
          probe_occupied ? draw_snapshot_catalog[probe_slot].args[0] : 0u,
          probe_occupied ? draw_snapshot_catalog[probe_slot].args[1] : 0u,
          probe_occupied ? draw_snapshot_catalog[probe_slot].args[2] : 0u,
          probe_occupied ? draw_snapshot_catalog[probe_slot].args[3] : 0u,
          probe_occupied ? draw_snapshot_catalog[probe_slot].args[4] : 0u,
          probe_occupied ? draw_snapshot_catalog[probe_slot].args[5] : 0u);
    }
    if (!logged_first_lookup_key) {
      logged_first_lookup_key = true;
      REXLOG_INFO(
          "THP8 preflight first lookup key: ({},{},{},{:08X},{},{}) hash={:016X} slot={}",
          lookup.args[0], lookup.args[1], lookup.args[2], lookup.args[3],
          lookup.args[4], lookup.args[5], geometry_hash(lookup), slot);
    }

    // Whole-run key recurrence. The replacement needs the probe's current geometry to equal a catalog
    // entry, so a draw has to appear more than once with the same index-base key. Distinct keys against
    // total indexed draws is the number that says whether it does, and it is the number the player path
    // turns on. Deliberately *not* reset with the report window: the report fires every 256 callbacks
    // and its last line is therefore the whole run, which is the only interval over which a gate run and
    // a direct run can be compared. A hash-equal pair counts as one key, so this can only under-count
    // distinctness, never inflate it, and the set stops admitting new keys when it fills rather than
    // wrapping onto old ones.
    if (context.current_indexed) {
      ++indexed_key_draws_total;
      const uint64_t key_hash = geometry_hash(lookup);
      if (indexed_key_distinct_total < indexed_key_set.size()) {
        uint32_t key_slot = uint32_t(key_hash) & uint32_t(indexed_key_set.size() - 1);
        for (;;) {
          if (indexed_key_set_used[key_slot] && indexed_key_set[key_slot] == key_hash) {
            break;
          }
          if (!indexed_key_set_used[key_slot]) {
            indexed_key_set[key_slot] = key_hash;
            indexed_key_set_used[key_slot] = 1;
            ++indexed_key_distinct_total;
            break;
          }
          key_slot = (key_slot + 1) & uint32_t(indexed_key_set.size() - 1);
        }
      }
      // Which term moves between frames is the question, so the first keys are traced in draw order
      // rather than sampled for distinctness: consecutive lines show whether the index base walks.
      if (indexed_key_trace_count < 64) {
        ++indexed_key_trace_count;
        REXLOG_INFO(
            "THP8 key trace {}: prim={} count={} indexed={} base={:08X} size={} "
            "elem={} hash={:016X}",
            indexed_key_trace_count, lookup.args[0], lookup.args[1], lookup.args[2],
            lookup.args[3], lookup.args[4], lookup.args[5], key_hash);
      }
    }
    if (REXCVAR_GET(guest_native_primitive_reset_census) &&
        context.current_primitive_reset_scan_valid) {
      for (uint32_t probe = 0; probe < draw_snapshot_catalog.size(); ++probe) {
        const uint32_t candidate =
            (slot + probe) & uint32_t(draw_snapshot_catalog.size() - 1);
        if (!draw_snapshot_catalog_occupied[candidate]) {
          break;
        }
        const auto &reset_title = draw_snapshot_catalog[candidate];
        if (!same_snapshot_key(reset_title, lookup)) {
          continue;
        }
        if (reset_title.args[11]) {
          ++g_primitive_reset_ambiguous;
        } else if (reset_title.args[8]) {
          ++g_primitive_reset_title_eligible;
          if (bool(reset_title.args[9]) ==
                  context.current_primitive_reset_used &&
              bool(reset_title.args[10]) ==
                  context.current_ffff_vertex_index_used) {
            ++g_primitive_reset_matches;
          } else {
            ++g_primitive_reset_mismatches;
          }
        }
        break;
      }
    }
    DrawSnapshotRecord title{};
    bool matched_snapshot = false;
    if (context.current_ordered_draw_token != UINT32_MAX) {
      ++token_offers_since_output;
      const uint32_t token_slot =
          context.current_ordered_draw_token &
          uint32_t(draw_token_catalog.size() - 1);
      if (!draw_token_catalog_occupied[token_slot]) {
        ++token_slot_misses_since_output;
      } else {
        const auto &token_title = draw_token_catalog[token_slot];
        const bool identity_matches =
            token_title.args[13] == context.current_ordered_draw_token;
        const bool pass_matches = ReplaceOrdinalAdmitted(token_title.args[12]);
        const bool geometry_matches = matches_index_geometry(token_title);
        token_identity_mismatches_since_output += !identity_matches;
        token_pass_mismatches_since_output += identity_matches && !pass_matches;
        token_geometry_mismatches_since_output +=
            identity_matches && pass_matches && !geometry_matches;
        if (identity_matches && pass_matches && !geometry_matches) {
          static bool logged_first_token_geometry_mismatch = false;
          if (!logged_first_token_geometry_mismatch) {
            logged_first_token_geometry_mismatch = true;
            REXLOG_INFO("THP8 ordered draw token first geometry mismatch: "
                        "token={} title=({},{},{},{:08X},{},{}) "
                        "backend=({},{},{},{:08X},{},{})",
                        context.current_ordered_draw_token,
                        token_title.args[0],
                        token_title.args[1], token_title.args[2],
                        token_title.args[3], token_title.args[4],
                        token_title.args[5], context.current_primitive_type,
                        context.current_index_count, context.current_indexed,
                        context.current_geometry.index_guest_base,
                        context.current_geometry.index_size_bytes,
                        context.current_index_element_size);
          }
        }
        matched_snapshot = identity_matches && pass_matches && geometry_matches;
        if (matched_snapshot) {
          ++token_matches_since_output;
          title = token_title;
        }
      }
    } else {
      ++fallback_scans_since_output;
      // Two starting slots, not one. The hook's key and the SDK's differ by a fixed 0x1000 for some
      // records - measured: the hook emits (6,463,1,0E31C720,926,2) where the SDK offers
      // (6,463,1,0E31B720,926,2) for the same draw, and those records carry ordinal 0 - and a key whose
      // base differs hashes to a different slot. A tolerance applied only at comparison time therefore
      // never fires: the scan walks the chain from its own slot, meets an empty slot, and stops before
      // it could ever reach the entry. That is why 1.2M ordinal-0 records sat in the catalog and not
      // one of them ever matched. So the biased form gets its own scan, entered only if the first
      // fails, and counted separately.
      DrawSnapshotRecord biased_lookup = lookup;
      const bool biased_possible = lookup.args[3] <= UINT32_MAX - 0x1000u;
      if (biased_possible) {
        biased_lookup.args[3] = lookup.args[3] + 0x1000u;
      }
      const uint32_t biased_slot =
          biased_possible
              ? uint32_t(geometry_hash(biased_lookup)) &
                    uint32_t(draw_snapshot_catalog.size() - 1)
              : slot;
      for (uint32_t attempt = 0;
           attempt < 2 && !matched_snapshot; ++attempt) {
        const uint32_t start_slot = attempt == 0 ? slot : biased_slot;
        if (attempt == 1) {
          ++fallback_biased_scans_since_output;
        }
        for (uint32_t probe = 0; probe < draw_snapshot_catalog.size(); ++probe) {
          const uint32_t candidate =
                (start_slot + probe) & uint32_t(draw_snapshot_catalog.size() - 1);
          if (!draw_snapshot_catalog_occupied[candidate]) {
            ++fallback_empties_since_output;
            break;
          }
          if (matches_index_geometry(draw_snapshot_catalog[candidate])) {
            title = draw_snapshot_catalog[candidate];
            matched_snapshot = true;
            break;
          }
          if (same_snapshot_key(draw_snapshot_catalog[candidate], lookup)) {
            ++fallback_same_key_since_output;
          } else {
            ++fallback_key_hits_since_output;
            // The first occupied slot whose key differed on an draw that *is* indexed on both sides. If
            // the probe and the hook disagree about geometry for indexed draws, this pair is where it
            // shows; if they agree, the entry for this key is simply not in this slot's probe chain.
            static bool logged_first_indexed_mismatch = false;
            if (!logged_first_indexed_mismatch && context.current_indexed &&
                  draw_snapshot_catalog[candidate].args[2] != 0) {
                logged_first_indexed_mismatch = true;
                const auto &other = draw_snapshot_catalog[candidate];
                REXLOG_INFO(
                    "THP8 first indexed mismatch: catalog=({},{},{},{:08X},{},{}) "
                    "probe=({},{},{},{:08X},{},{})",
                    other.args[0], other.args[1], other.args[2], other.args[3],
                    other.args[4], other.args[5], lookup.args[0], lookup.args[1],
                    lookup.args[2], lookup.args[3], lookup.args[4], lookup.args[5]);
            }
          }
          if (fallback_key_hits_since_output == 1 &&
                fallback_same_key_since_output == 0) {
            // The first probe that reached an occupied slot and failed the geometry comparison. The
            // guest-computed base carries the recompiler's address bias and the backend's does not, so
            // this pair is the measurement that decides whether the two are in the same domain.
            const auto &miss = draw_snapshot_catalog[candidate];
            REXLOG_INFO(
                  "THP8 preflight first geometry miss: catalog=({},{},{},{:08X},{},{}) "
                  "backend=({},{},{},{:08X},{},{})",
                  miss.args[0], miss.args[1], miss.args[2], miss.args[3],
                  miss.args[4], miss.args[5], context.current_primitive_type,
                  context.current_index_count, context.current_indexed,
                  context.current_geometry.index_guest_base,
                  context.current_geometry.index_size_bytes,
                  context.current_index_element_size);
          }
        }
    }
    }
    if (!matched_snapshot) {
      return false;
    }
    const bool main_pass_candidate =
        ReplaceOrdinalAdmitted(title.args[12]) && title.args[11] == 0;
    // Which of the two terms the candidate test refused decides what the player path needs: an ordinal
    // that the mask does not admit is a gate setting, while a key that recurs with a different ordinal
    // is the geometry being shared between passes and cannot be replaced from a per-key snapshot.
    // Summed over the run (not reset with the report) because the split is a ratio, and the report
    // window is far too short to hold both classes.
    if (matched_snapshot) {
      ++matched_total;
      if (title.args[12] < kFamilyCount) {
        g_family_matches[title.args[12]].fetch_add(1, std::memory_order_relaxed);
      } else {
        g_family_matches_without_ordinal.fetch_add(1, std::memory_order_relaxed);
      }
      if (!ReplaceOrdinalAdmitted(title.args[12])) {
        ++matched_refused_ordinal_total;
        // Which ordinals the matches actually carry is the whole question for the mask: the gate's
        // matches are admitted and the direct run's are not, so the ordinal is what differs. The first
        // few are named rather than only counted.
        static uint32_t refused_ordinal_trace = 0;
        if (refused_ordinal_trace < 12) {
          ++refused_ordinal_trace;
          REXLOG_INFO(
              "THP8 refused match {}: ordinal={} token={:08X} key=({},{},{},{:08X},{},{})",
              refused_ordinal_trace, title.args[12], title.args[13], title.args[0],
              title.args[1], title.args[2], title.args[3], title.args[4],
              title.args[5]);
        }
      } else if (title.args[11] != 0) {
        ++matched_refused_ordinal_shift_total;
      }
    }
    main_pass_index_candidates_since_output += main_pass_candidate;
    if (main_pass_candidate) {
      // Availability is a property of the probe context, not of the outcome, so it is read here -
      // before the vertex and texture checks and before the fallback return - rather than at the issue
      // call. Counting it at the issue call measured only the candidates that survived those three
      // early returns, which is why `replace_offers` read zero in every run whose candidates were
      // texture-rejected: a missing callback and a refused draw were indistinguishable, and I read the
      // zero as the SDK never filling the field. It is filled, and this counter is what says so.
      ++candidate_issue_probes_total;
      if (context.issue_current_indexed_draw != nullptr) {
        ++candidate_issue_available_total;
      } else {
        ++candidate_issue_missing_total;
      }
    }
    if (title.args[12] < kFamilyCount) {
      g_family_candidates[title.args[12]].fetch_add(
          main_pass_candidate ? 1 : 0, std::memory_order_relaxed);
    }
    rex::graphics::NativeGuestDrawGeometry expected_geometry{};
    rex::graphics::NativeGuestDrawTextures expected_textures{};
    if (!title_vertex_geometry(title, &expected_geometry)) {
      main_pass_vertex_rejects_since_output += main_pass_candidate;
      return false;
    }
    if (!title_texture_state(title, &expected_textures)) {
      main_pass_texture_rejects_since_output += main_pass_candidate;
      return false;
    }
    ++online_draw_matches_since_output;
    online_index_matches_since_output += context.current_indexed;
    ++online_vertex_matches_since_output;
    ++online_texture_matches_since_output;
    ++online_draw_matches_total;
    online_index_matches_total += context.current_indexed;
    ++online_vertex_matches_total;
    ++online_texture_matches_total;

    const bool replace_main_pass =
        REXCVAR_GET(guest_native_replace_main_pass_draws) &&
        ReplaceOrdinalAdmitted(title.args[12]) && title.args[11] == 0;
    if ((!REXCVAR_GET(guest_native_duplicate_keyed_draw) &&
         !REXCVAR_GET(guest_native_replace_keyed_draw) && !replace_main_pass) ||
        (!replace_main_pass && keyed_draw_duplicated_since_output) ||
        !context.current_indexed ||
        context.current_geometry.vertex_binding_count == 0 ||
        context.current_vertex_ucode_hash == 0 ||
        context.current_pixel_ucode_hash == 0) {
      main_pass_replacement_fallbacks_since_output +=
          REXCVAR_GET(guest_native_replace_main_pass_draws) &&
          ReplaceOrdinalAdmitted(title.args[12]);
      return false;
    }
    const bool replace =
        REXCVAR_GET(guest_native_replace_keyed_draw) || replace_main_pass;
    // The index base is passed in the SDK's address domain, which means subtracting the guest bias the
    // record carries. I removed this subtraction once, on the strength of a single logged pair
    // (`(13,4,1,0A6EB340,8,2)` against `(13,4,true,0A6EB340,8,2)`) that happened to be a draw where the
    // two domains coincide, and the token path has since measured what the rule actually is:
    // `PushDrawSnapshot` stores `g_snapshot_index_base + ...`, which carries the recompiler's bias, while
    // the issue call is checked against `draw.geometry.index_guest_base`, which does not. The app's own
    // marker proves the difference is real and fixed: it writes `g_snapshot_index_base - 0x1000u + ...`
    // precisely so the SDK can compare it, and that comparison is what lets the token through. With the
    // biased value here, 358,418 of 358,782 issues were refused; with the unbiased one they match.
    // Physical in both domains since the title-side producer stopped adding the bias, so the snapshot value is issued as it is.
    const uint32_t issue_index_base = title.args[3];
    const bool have_issue = context.issue_current_indexed_draw != nullptr;
    // Whether the SDK hands us a way to issue the draw is not something the app controls: the field is
    // filled by the SDK per offered draw, and a null one sends the candidate down the duplicate path
    // instead. Counted on the draws that actually reach this point rather than inferred, because a null
    // issue callback and a refused one look identical in the replacement count.
    if (replace) {
      ++replace_offers_total;
      if (have_issue) {
        ++replace_offers_with_issue_total;
      } else {
        ++replace_offers_without_issue_total;
        static bool logged_missing_issue = false;
        if (!logged_missing_issue) {
          logged_missing_issue = true;
          REXLOG_INFO(
              "THP8 candidate has no issue callback: valid={} prepare={} indexed={} "
              "duplicate={} prim={} count={} token={}",
              context.current_draw_valid, context.current_draw_prepare,
              context.current_indexed,
              context.duplicate_current_draw != nullptr,
              context.current_primitive_type, context.current_index_count,
              title.args[13]);
        }
      }
    }
    if (replace && have_issue) {
      ++issue_attempts_since_output;
    }
    const bool issued =
        replace && have_issue
            ? context.issue_current_indexed_draw(
                  context.command_context, issue_index_base, title.args[4],
                  title.args[5], &expected_geometry, &expected_textures)
            : context.duplicate_current_draw != nullptr &&
                  context.duplicate_current_draw(context.command_context);
    if (replace && have_issue && !issued) {
      ++issue_refusals_since_output;
      // The SDK refuses when its own per-draw state disagrees with the three terms we passed (not
      // indexed, no index buffer, or a base/size/element mismatch). Ours are printed so a refusal can
      // be told apart from a wrong request.
      static bool logged_first_issue_refusal = false;
      if (!logged_first_issue_refusal) {
        logged_first_issue_refusal = true;
        REXLOG_INFO(
            "THP8 first native issue refusal: expect=({:08X},{},{}) probe=({:08X},{},{}) "
            "indexed={} prim={} count={} token={}",
            title.args[3], title.args[4], title.args[5],
            context.current_geometry.index_guest_base,
            context.current_geometry.index_size_bytes,
            context.current_index_element_size, context.current_indexed,
            context.current_primitive_type, context.current_index_count,
            title.args[13]);
      }
    }
    if (issued) {
      keyed_draw_duplicated_since_output |= !replace_main_pass;
      ++keyed_draw_duplicates_since_output;
      keyed_draw_replacements_since_output += replace;
      if (replace && title.args[12] < kFamilyCount) {
        g_family_replaced[title.args[12]].fetch_add(1, std::memory_order_relaxed);
      }
    }
    return replace && issued;
  }
  const uint64_t frame_count = g_queue.Drain([&](const CommandRecord &record) {
    ordered &= record.ordinal == expected_ordinal++;
    frame_hash = Mix(frame_hash, record.ordinal);
    frame_hash = Mix(frame_hash, static_cast<uint32_t>(record.kind));
    for (uint32_t arg : record.args) {
      frame_hash = Mix(frame_hash, arg);
    }
    switch (record.kind) {
    case CommandKind::kDrawIndexed:
    case CommandKind::kDrawNonIndexed:
      ++frame_draws;
      frame_indexed_draws += record.kind == CommandKind::kDrawIndexed;
      frame_nonindexed_draws += record.kind == CommandKind::kDrawNonIndexed;
      total_indexed_draws += record.kind == CommandKind::kDrawIndexed;
      total_nonindexed_draws += record.kind == CommandKind::kDrawNonIndexed;
      frame_draws_with_vertex +=
          std::any_of(vertex_buffers.begin(), vertex_buffers.end(),
                      [](uint32_t buffer) { return buffer != 0; });
      frame_draws_with_index += index_buffer != 0;
      frame_draws_with_layout += vertex_layout != 0;
      frame_draws_after_fvf_layout += fvf_layout_seen;
      frame_draws_with_vertex_shader += vertex_shader != 0;
      frame_draws_with_pixel_shader += pixel_shader != 0;
      frame_draws_with_resolved_vertex_shader += vertex_shader_resolved;
      frame_draws_with_resolved_pixel_shader += pixel_shader_resolved;
      if (context.resolve_draw_shaders != nullptr) {
        uint64_t vertex_hash = 0;
        uint64_t pixel_hash = 0;
        uint32_t backend_primitive = 0;
        uint32_t backend_count = 0;
        bool backend_indexed = false;
        bool matched = false;
        uint32_t matched_backend_index = 0;
        const auto mapped_hash = [](uint32_t object, const auto &objects,
                                    const auto &hashes) {
          const auto found = std::find(objects.begin(), objects.end(), object);
          return object != 0 && found != objects.end()
                     ? hashes[size_t(found - objects.begin())]
                     : uint64_t(0);
        };
        const uint64_t vertex_anchor_hash =
            vertex_shader_resolved
                ? vertex_shader_direct_hash
                : mapped_hash(vertex_shader, mapped_vertex_shader_objects,
                              mapped_vertex_shader_hashes);
        const uint64_t pixel_anchor_hash =
            pixel_shader_resolved
                ? pixel_shader_direct_hash
                : mapped_hash(pixel_shader, mapped_pixel_shader_objects,
                              mapped_pixel_shader_hashes);
        const bool shader_anchored =
            vertex_anchor_hash != 0 || pixel_anchor_hash != 0;
        frame_shader_anchored_draws += shader_anchored;
        // THP8's API boundary may omit backend-only draws. Preserve order,
        // but allow a bounded number of those records between title draws.
        // r4 is the primitive type. r7 is the index/vertex count emitted in
        // the packet by both title entry points; r5 is a base/start field.
        constexpr uint32_t kMaximumBackendSkips = 64;
        const uint32_t search_end =
            shader_anchored
                ? context.draw_shader_count
                : std::min(context.draw_shader_count,
                           draw_shader_index + kMaximumBackendSkips + 1);
        for (uint32_t candidate = draw_shader_index; candidate < search_end;
             ++candidate) {
          if (!context.resolve_draw_shaders(
                  context.command_context, candidate, &vertex_hash, &pixel_hash,
                  &backend_primitive, &backend_count, &backend_indexed)) {
            break;
          }
          if (backend_primitive == record.args[1] &&
              backend_count == record.args[4] &&
              backend_indexed == (record.kind == CommandKind::kDrawIndexed) &&
              (vertex_anchor_hash == 0 || vertex_hash == vertex_anchor_hash) &&
              (pixel_anchor_hash == 0 || pixel_hash == pixel_anchor_hash)) {
            frame_backend_draws_skipped += candidate - draw_shader_index;
            draw_shader_index = candidate + 1;
            matched_backend_index = candidate;
            matched = true;
            frame_shader_anchored_matches += shader_anchored;
            break;
          }
        }
        if (matched) {
          frame_draws_with_backend_vertex_shader += vertex_hash != 0;
          frame_draws_with_backend_pixel_shader += pixel_hash != 0;
          const auto map_object = [&](bool vertex, uint32_t object,
                                      uint64_t hash) {
            if (object == 0 || hash == 0) {
              return;
            }
            auto &objects = vertex ? mapped_vertex_shader_objects
                                   : mapped_pixel_shader_objects;
            auto &hashes = vertex ? mapped_vertex_shader_hashes
                                  : mapped_pixel_shader_hashes;
            auto found = std::find(objects.begin(), objects.end(), object);
            if (found == objects.end()) {
              found = std::find(objects.begin(), objects.end(), uint32_t(0));
              if (found != objects.end()) {
                const size_t index = size_t(found - objects.begin());
                objects[index] = object;
                hashes[index] = hash;
                REXLOG_INFO("THP8 shader ordinal map: stage={} object={:08X} "
                            "hash={:016X}",
                            vertex ? "vs" : "ps", object, hash);
              }
            } else if (hashes[size_t(found - objects.begin())] != hash) {
              ++frame_shader_object_conflicts;
            }
          };
          map_object(true, vertex_shader, vertex_hash);
          map_object(false, pixel_shader, pixel_hash);
          if (context.resolve_draw_geometry != nullptr) {
            rex::graphics::NativeGuestDrawGeometry geometry{};
            if (context.resolve_draw_geometry(context.command_context,
                                              matched_backend_index,
                                              &geometry)) {
              const auto map_geometry = [&](uint32_t object,
                                            uint32_t guest_base,
                                            uint32_t size_bytes) {
                return object != 0 && guest_base != 0 && size_bytes != 0;
              };
              frame_index_ranges_mapped +=
                  map_geometry(index_buffer, geometry.index_guest_base,
                               geometry.index_size_bytes);
              const uint32_t binding_count =
                  std::min(geometry.vertex_binding_count, 4u);
              size_t stream_cursor = 0;
              for (uint32_t binding = 0; binding < binding_count; ++binding) {
                while (stream_cursor < vertex_buffers.size() &&
                       vertex_buffers[stream_cursor] == 0) {
                  ++stream_cursor;
                }
                if (stream_cursor < vertex_buffers.size() &&
                    map_geometry(vertex_buffers[stream_cursor],
                                 geometry.vertex_guest_bases[binding],
                                 geometry.vertex_size_bytes[binding])) {
                  ++frame_vertex_ranges_mapped;
                  ++stream_cursor;
                } else {
                  ++frame_vertex_ranges_unowned;
                }
              }
            }
          }
        } else {
          ++frame_draws_unmatched;
        }
      }
      frame_draws_with_texture +=
          std::any_of(textures.begin(), textures.end(),
                      [](uint32_t texture) { return texture != 0; });
      frame_draws_after_constants += constant_state_seen;
      frame_draws_with_target +=
          std::any_of(targets.begin(), targets.end(),
                      [](uint32_t target) { return target != 0; });
      frame_draws_with_depth_target += depth_target != 0;
      break;
    case CommandKind::kSetVertexBuffer:
      ++frame_vertex_binds;
      if (record.args[1] < vertex_buffers.size()) {
        vertex_buffers[record.args[1]] = record.args[2];
      }
      break;
    case CommandKind::kSetIndexBuffer:
      ++frame_index_binds;
      index_buffer = record.args[1];
      break;
    case CommandKind::kSetVertexLayout:
      ++frame_layout_binds;
      vertex_layout = record.args[1];
      break;
    case CommandKind::kSetFvfLayout:
      ++frame_fvf_layout_sets;
      fvf_layout_seen = true;
      break;
    case CommandKind::kSetVertexShader:
      ++frame_vertex_shader_binds;
      vertex_shader = record.args[1];
      vertex_shader_address = record.args[2];
      vertex_shader_dwords = record.args[3];
      {
        uint64_t hash = 0;
        vertex_shader_resolved =
            vertex_shader != 0 && vertex_shader_address != 0 &&
            vertex_shader_dwords != 0 && context.resolve_shader != nullptr &&
            context.resolve_shader(context.command_context, true,
                                   vertex_shader_address, vertex_shader_dwords,
                                   &hash);
        vertex_shader_direct_hash = vertex_shader_resolved ? hash : 0;
        const uint64_t identity = (uint64_t(1) << 63) |
                                  (uint64_t(vertex_shader_address) << 16) |
                                  vertex_shader_dwords;
        if (identity != 0 &&
            std::find(seen_shader_identities.begin(),
                      seen_shader_identities.end(),
                      identity) == seen_shader_identities.end()) {
          const auto empty =
              std::find(seen_shader_identities.begin(),
                        seen_shader_identities.end(), uint64_t(0));
          if (empty != seen_shader_identities.end()) {
            *empty = identity;
            REXLOG_INFO("THP8 shader resolve: stage=vs object={:08X} "
                        "guest={:08X} dwords={} "
                        "resolved={} hash={:016X}",
                        vertex_shader, vertex_shader_address,
                        vertex_shader_dwords, vertex_shader_resolved, hash);
          }
        }
      }
      break;
    case CommandKind::kSetPixelShader:
      ++frame_pixel_shader_binds;
      pixel_shader = record.args[1];
      pixel_shader_address = record.args[2];
      pixel_shader_dwords = record.args[3];
      {
        uint64_t hash = 0;
        pixel_shader_resolved =
            pixel_shader != 0 && pixel_shader_address != 0 &&
            pixel_shader_dwords != 0 && context.resolve_shader != nullptr &&
            context.resolve_shader(context.command_context, false,
                                   pixel_shader_address, pixel_shader_dwords,
                                   &hash);
        pixel_shader_direct_hash = pixel_shader_resolved ? hash : 0;
        const uint64_t identity =
            (uint64_t(pixel_shader_address) << 16) | pixel_shader_dwords;
        if (identity != 0 &&
            std::find(seen_shader_identities.begin(),
                      seen_shader_identities.end(),
                      identity) == seen_shader_identities.end()) {
          const auto empty =
              std::find(seen_shader_identities.begin(),
                        seen_shader_identities.end(), uint64_t(0));
          if (empty != seen_shader_identities.end()) {
            *empty = identity;
            REXLOG_INFO("THP8 shader resolve: stage=ps object={:08X} "
                        "guest={:08X} dwords={} "
                        "resolved={} hash={:016X}",
                        pixel_shader, pixel_shader_address, pixel_shader_dwords,
                        pixel_shader_resolved, hash);
          }
        }
      }
      break;
    case CommandKind::kSetTexture:
      ++frame_texture_binds;
      if (record.args[1] < textures.size()) {
        textures[record.args[1]] = record.args[2];
      }
      break;
    case CommandKind::kSetConstants:
      ++frame_constant_sets;
      constant_state_seen = true;
      break;
    case CommandKind::kSetTarget:
      ++frame_target_binds;
      if (record.args[1] < targets.size()) {
        targets[record.args[1]] = record.args[2];
      }
      break;
    case CommandKind::kSetDepthTarget:
      ++frame_depth_target_binds;
      depth_target = record.args[1];
      break;
    case CommandKind::kMaterialDispatchCandidate:
      if (record.args[6] != 0 &&
          std::find(material_targets.begin(), material_targets.end(),
                    record.args[6]) == material_targets.end() &&
          material_target_count < material_targets.size()) {
        material_targets[material_target_count++] = record.args[6];
        REXLOG_INFO("THP8 material dispatch target: index={} address={:08X}",
                    material_target_count - 1, record.args[6]);
      }
      if (record.args[7] != 0 &&
          std::find(material_followup_targets.begin(),
                    material_followup_targets.end(),
                    record.args[7]) == material_followup_targets.end() &&
          material_followup_target_count < material_followup_targets.size()) {
        material_followup_targets[material_followup_target_count++] =
            record.args[7];
        REXLOG_INFO("THP8 material followup target: index={} address={:08X}",
                    material_followup_target_count - 1, record.args[7]);
      }
      break;
    }
  });

  static std::atomic<uint64_t> callbacks{0};
  const uint64_t callback =
      callbacks.fetch_add(1, std::memory_order_relaxed) + 1;
  static uint64_t rolling_outputs = 0;
  const bool rolling_output =
      REXCVAR_GET(guest_native_title_disjoint_rolling_census) &&
      !context.current_draw_valid && context.guest_output_width != 0;
  const bool primitive_output =
      REXCVAR_GET(guest_native_primitive_reset_census) &&
      !context.current_draw_valid && context.guest_output_width != 0;
  const bool rolling_log =
      (rolling_output || primitive_output) && ((rolling_outputs++ & 0xF) == 0);
  if (callback == 1 || (callback & 0xFF) == 0 || rolling_log) {
    // Once per run: which ordinals the substitution gate actually admits. A mask that reads zero
    // makes the replacement silently never run, and every counter in this report then reads zero for
    // a reason no counter states.
    {
      static bool reported_mask = false;
      if (!reported_mask) {
        reported_mask = true;
        const uint32_t mask = REXCVAR_GET(guest_native_replace_ordinal_mask);
        REXLOG_INFO("THP8 ordinal substitution gate: mask={} admitted_ordinals={}",
                    mask, mask & ((1u << kFamilyCount) - 1u));
      }
    }
    if (token_offers_since_output != 0) {
      REXLOG_INFO(
          "THP8 ordered draw token: offers={} slot_misses={} "
          "identity_mismatches={} pass_mismatches={} geometry_mismatches={} "
          "matches={} texture_event_backlog={} texture_event_dropped={} "
          "texture_delta_overflows={}",
          token_offers_since_output, token_slot_misses_since_output,
          token_identity_mismatches_since_output,
          token_pass_mismatches_since_output,
          token_geometry_mismatches_since_output, token_matches_since_output,
          g_ordered_texture_event_queue.queued() -
              g_ordered_texture_event_queue.drained(),
          g_ordered_texture_event_queue.dropped(),
          ordered_texture_delta_overflows);
    }
    const uint64_t queued = g_queue.queued();
    const uint64_t drained = g_queue.drained();
    REXLOG_INFO(
        "THP8 native draw queue: callback={} frame_records={} draws={} "
        "indexed_draws={} "
        "nonindexed_draws={} total_indexed_draws={} total_nonindexed_draws={} "
        "vertex_binds={} "
        "index_binds={} layout_binds={} fvf_layout_sets={} "
        "vertex_shader_binds={} "
        "pixel_shader_binds={} texture_binds={} constant_sets={} "
        "target_binds={} depth_target_binds={} draws_with_vertex={} "
        "draws_with_index={} "
        "draws_with_layout={} "
        "draws_after_fvf_layout={} draws_with_vertex_shader={} "
        "draws_with_pixel_shader={} "
        "draws_with_resolved_vertex_shader={} "
        "draws_with_resolved_pixel_shader={} "
        "draws_with_backend_vertex_shader={} "
        "draws_with_backend_pixel_shader={} "
        "draw_shader_records={} backend_draws_skipped={} draws_unmatched={} "
        "shader_anchored_draws={} shader_anchored_matches={} "
        "shader_object_conflicts={} index_ranges_mapped={} "
        "vertex_ranges_mapped={} "
        "vertex_ranges_unowned={} "
        "material_targets={} material_followup_targets={} "
        "draws_with_texture={} draws_after_constants={} draws_with_target={} "
        "draws_with_depth_target={} keyed_draw_duplicates={} "
        "keyed_draw_replacements={} issue_attempts={} issue_refusals={} "
        "main_pass_replacement_fallbacks={} "
        "main_pass_index_candidates={} main_pass_vertex_rejects={} "
        "main_pass_texture_rejects={} "
        "online_draw_matches={} online_index_matches={} "
        "online_catalog_inserts={} "
        "preflight_pushes={} preflight_push_failures={} "
        "preflight_pops={} preflight_token_skips={} "
        "probe_calls={} probe_draw_valid_calls={} probe_draw_geometry_calls={} "
        "fallback_scans={} fallback_empties={} fallback_key_hits={} "
        "fallback_same_key={} fallback_biased_scans={} "
        "bias_zero={} bias_0x1000={} "
        "ordered_texture_lanes_filled={} ordered_texture_lane_invalid={} "
        "ordered_texture_reject_unseeded={} ordered_texture_reject_mismatch={} "
        "ordered_texture_lane_applications={} ordered_texture_delta_overflows={} "
        "ordered_texture_seeds={} ordered_texture_drain_ms={} "
        "ordered_texture_drain_ms_max={} "
        "ordered_texture_drain_events={} "
        "ordered_texture_reject_lane_range={} "
        "family_census={} draws_without_ordinal={} family_matches={} "
        "family_matches_without_ordinal={} family_population={} "
        "lookup_indexed={} lookup_zero_geometry={} lookup_geometry_present={} "
        "lookup_with_token={} lookup_without_token={} "
        "texture_event_backlog_main={} texture_event_dropped_main={} "
        "ordered_texture_first_capture={} ordered_texture_changed={} "
        "ordered_texture_push_failures={} "
        "online_catalog_entries={} online_snapshot_backlog={} "
        "online_snapshot_overflows={} "
        "vertex_catalog_entries={} vertex_snapshot_backlog={} "
        "vertex_snapshot_collisions_total={} vertex_snapshot_dropped={} "
        "texture_catalog_entries={} texture_snapshot_backlog={} "
        "texture_snapshot_collisions_total={} texture_snapshot_dropped={} "
        "online_draw_matches_total={} online_index_matches_total={} "
        "online_vertex_matches={} online_vertex_matches_total={} "
        "online_texture_matches={} online_texture_matches_total={} "
        "prepare_calls={} prepare_main_backlog_first={} "
        "prepare_draw_backlog_first={} prepare_vertex_backlog_first={} "
        "prepare_texture_backlog_first={} "
        "overlap_title_ranges={} overlap_previous_ranges={} "
        "overlap_new_title_ranges={} overlap_closure_components={} "
        "overlap_closure_previous_ranges={} overlap_closure_union_bytes={} "
        "overlap_previous_union_bytes={} "
        "disjoint_requested_ranges={} disjoint_union_ranges={} "
        "disjoint_failed_ranges={} disjoint_limit_exceeded={} "
        "disjoint_requested_bytes={} disjoint_union_bytes={} "
        "disjoint_uploaded_bytes={} "
        "disjoint_draws_offered={} disjoint_draws_censused={} "
        "disjoint_draws_fully_covered={} disjoint_draws_exact={} "
        "disjoint_draws_stale={} disjoint_ranges_requested={} "
        "disjoint_ranges_covered={} disjoint_ranges_stale={} "
        "disjoint_bytes_compared={} disjoint_append_calls={} "
        "disjoint_duplicate_ranges={} disjoint_ranges_dropped={} "
        "primitive_reset_offered={} primitive_reset_title_eligible={} "
        "primitive_reset_matches={} primitive_reset_mismatches={} "
        "primitive_reset_ambiguous={} "
        "online_catalog_inserts_total={} online_snapshot_overflows_total={} "
        "queued={} drained={} "
        "backlog={} dropped={} ordered={} hash={:016X} backend={} guest={}x{} "
        "display={}x{} indexed_key_distinct={} indexed_key_draws={} "
        "matched_total={} matched_refused_ordinal={} matched_refused_ordinal_shift={} "
        "ordinal_late_fills={} candidate_issue_probes={} "
        "candidate_issue_available={} candidate_issue_missing={} "
        "replace_offers={} "
        "replace_offers_with_issue={} replace_offers_without_issue={}",
        callback, frame_count, frame_draws, frame_indexed_draws,
        frame_nonindexed_draws, total_indexed_draws, total_nonindexed_draws,
        frame_vertex_binds, frame_index_binds, frame_layout_binds,
        frame_fvf_layout_sets, frame_vertex_shader_binds,
        frame_pixel_shader_binds, frame_texture_binds, frame_constant_sets,
        frame_target_binds, frame_depth_target_binds, frame_draws_with_vertex,
        frame_draws_with_index, frame_draws_with_layout,
        frame_draws_after_fvf_layout, frame_draws_with_vertex_shader,
        frame_draws_with_pixel_shader, frame_draws_with_resolved_vertex_shader,
        frame_draws_with_resolved_pixel_shader,
        frame_draws_with_backend_vertex_shader,
        frame_draws_with_backend_pixel_shader, context.draw_shader_count,
        frame_backend_draws_skipped, frame_draws_unmatched,
        frame_shader_anchored_draws, frame_shader_anchored_matches,
        frame_shader_object_conflicts, frame_index_ranges_mapped,
        frame_vertex_ranges_mapped, frame_vertex_ranges_unowned,
        material_target_count, material_followup_target_count,
        frame_draws_with_texture, frame_draws_after_constants,
        frame_draws_with_target, frame_draws_with_depth_target,
        keyed_draw_duplicates_since_output,
        keyed_draw_replacements_since_output, issue_attempts_since_output,
        issue_refusals_since_output,
        main_pass_replacement_fallbacks_since_output,
        main_pass_index_candidates_since_output,
        main_pass_vertex_rejects_since_output,
        main_pass_texture_rejects_since_output,
        online_draw_matches_since_output, online_index_matches_since_output,
        online_catalog_inserts_since_output,
        g_preflight_pushes.load(std::memory_order_relaxed),
        g_preflight_push_failures.load(std::memory_order_relaxed),
        g_preflight_pops.load(std::memory_order_relaxed),
        g_preflight_token_skips.load(std::memory_order_relaxed),
        g_probe_calls_total.load(std::memory_order_relaxed),
        g_probe_draw_valid_total.load(std::memory_order_relaxed),
        g_probe_draw_geometry_total.load(std::memory_order_relaxed),
        fallback_scans_since_output, fallback_empties_since_output,
        fallback_key_hits_since_output, fallback_same_key_since_output,
        fallback_biased_scans_since_output,
        bias_zero_matches_since_output, bias_0x1000_matches_since_output,
        ordered_texture_lanes_filled_since_output,
        ordered_texture_lane_invalid_since_output,
        ordered_texture_reject_unseeded_since_output,
        ordered_texture_reject_mismatch_since_output,
        ordered_texture_lane_applications_since_output,
        ordered_texture_delta_overflows, ordered_texture_seeds_since_output,
        ordered_texture_drain_ms_since_output, ordered_texture_drain_ms_max_since_output,
        ordered_texture_drain_events_since_output,
        ordered_texture_reject_lane_range_since_output,
        thps::native_draw_queue::FamilyCensusText(),
        thps::native_draw_queue::g_family_draws_without_ordinal.load(
            std::memory_order_relaxed),
        thps::native_draw_queue::FamilyMatchText(),
        thps::native_draw_queue::g_family_matches_without_ordinal.load(
            std::memory_order_relaxed),
        thps::native_draw_queue::FamilyPopulationText(),
        thps::native_draw_queue::lookup_indexed_total.load(std::memory_order_relaxed),
        thps::native_draw_queue::lookup_zero_geometry_total.load(std::memory_order_relaxed),
        thps::native_draw_queue::lookup_geometry_present_total.load(std::memory_order_relaxed),
        thps::native_draw_queue::lookup_with_token_total.load(std::memory_order_relaxed),
        thps::native_draw_queue::lookup_without_token_total.load(std::memory_order_relaxed),
        g_ordered_texture_event_queue.queued() -
            g_ordered_texture_event_queue.drained(),
        g_ordered_texture_event_queue.dropped(),
        g_ordered_texture_first_capture_total.load(std::memory_order_relaxed),
        g_ordered_texture_changed_total.load(std::memory_order_relaxed),
        g_ordered_texture_push_failures_total.load(std::memory_order_relaxed),
        draw_snapshot_catalog_count,
        g_draw_snapshot_queue.queued() - g_draw_snapshot_queue.drained(),
        online_snapshot_overflows_since_output, vertex_snapshot_catalog_count,
        g_vertex_snapshot_queue.queued() - g_vertex_snapshot_queue.drained(),
        vertex_snapshot_collisions_total, g_vertex_snapshot_queue.dropped(),
        texture_snapshot_catalog_count,
        g_texture_snapshot_queue.queued() - g_texture_snapshot_queue.drained(),
        texture_snapshot_collisions_total, g_texture_snapshot_queue.dropped(),
        online_draw_matches_total, online_index_matches_total,
        online_vertex_matches_since_output, online_vertex_matches_total,
        online_texture_matches_since_output, online_texture_matches_total,
        g_prepare_calls_since_output, g_prepare_main_backlog_first,
        g_prepare_draw_backlog_first, g_prepare_vertex_backlog_first,
        g_prepare_texture_backlog_first, g_overlap_census.title_ranges,
        g_overlap_census.previous_ranges, g_overlap_census.new_title_ranges,
        g_overlap_census.closure_components,
        g_overlap_census.closure_previous_ranges,
        g_overlap_census.closure_union_bytes,
        g_overlap_census.previous_union_bytes,
        g_disjoint_upload_census.requested_ranges,
        g_disjoint_upload_census.union_ranges,
        g_disjoint_upload_census.failed_ranges,
        g_disjoint_upload_census.limit_exceeded,
        g_disjoint_upload_census.requested_bytes,
        g_disjoint_upload_census.union_bytes,
        g_disjoint_upload_census.uploaded_bytes, g_disjoint_draws_offered,
        g_disjoint_draws_censused, g_disjoint_draws_fully_covered,
        g_disjoint_draws_exact, g_disjoint_draws_stale,
        g_disjoint_ranges_requested, g_disjoint_ranges_covered,
        g_disjoint_ranges_stale, g_disjoint_bytes_compared,
        g_disjoint_append_calls, g_disjoint_duplicate_ranges,
        g_disjoint_ranges_dropped, g_primitive_reset_offered,
        g_primitive_reset_title_eligible, g_primitive_reset_matches,
        g_primitive_reset_mismatches, g_primitive_reset_ambiguous,
        online_catalog_inserts_total, online_snapshot_overflows_total, queued,
        drained, queued - drained, g_queue.dropped(), ordered, frame_hash,
        static_cast<uint32_t>(context.backend), context.guest_output_width,
        context.guest_output_height, context.display_width,
        context.display_height, indexed_key_distinct_total,
        indexed_key_draws_total, matched_total, matched_refused_ordinal_total,
        matched_refused_ordinal_shift_total, ordinal_late_fills_total,
        candidate_issue_probes_total, candidate_issue_available_total,
        candidate_issue_missing_total, replace_offers_total,
        replace_offers_with_issue_total,
        replace_offers_without_issue_total);
    // These resets belong to the report, not to every call. At function scope they zeroed each
    // counter before the next call began, so every `*_since_output` field was a single-call sample
    // printed only when `callback & 0xFF == 0`. That is why `token_offers` read zero in every one of
    // the reports while the SDK was issuing hundreds of thousands of ordered-draw tokens.
  keyed_draw_duplicated_since_output = false;
  keyed_draw_duplicates_since_output = 0;
  keyed_draw_replacements_since_output = 0;
  issue_attempts_since_output = 0;
  issue_refusals_since_output = 0;
  main_pass_replacement_fallbacks_since_output = 0;
  main_pass_index_candidates_since_output = 0;
  main_pass_vertex_rejects_since_output = 0;
  main_pass_texture_rejects_since_output = 0;
  token_offers_since_output = 0;
  token_slot_misses_since_output = 0;
  token_identity_mismatches_since_output = 0;
  token_pass_mismatches_since_output = 0;
  token_geometry_mismatches_since_output = 0;
  token_matches_since_output = 0;
  fallback_scans_since_output = 0;
  fallback_empties_since_output = 0;
  fallback_key_hits_since_output = 0;
  fallback_same_key_since_output = 0;
  fallback_biased_scans_since_output = 0;
  bias_zero_matches_since_output = 0;
  ordered_texture_lanes_filled_since_output = 0;
  ordered_texture_lane_invalid_since_output = 0;
  ordered_texture_reject_unseeded_since_output = 0;
  ordered_texture_lane_applications_since_output = 0;
  ordered_texture_drain_ms_since_output = 0;
  ordered_texture_drain_ms_max_since_output = 0;
  ordered_texture_drain_events_since_output = 0;
  ordered_texture_seeds_since_output = 0;
  ordered_texture_reject_lane_range_since_output = 0;
  ordered_texture_reject_mismatch_since_output = 0;
  bias_0x1000_matches_since_output = 0;
  online_draw_matches_since_output = 0;
  online_index_matches_since_output = 0;
  online_vertex_matches_since_output = 0;
  online_texture_matches_since_output = 0;
  g_prepare_seen_since_output = false;
  g_prepare_calls_since_output = 0;
  g_prepare_main_backlog_first = 0;
  g_prepare_draw_backlog_first = 0;
  g_prepare_vertex_backlog_first = 0;
  g_prepare_texture_backlog_first = 0;
  }
  g_overlap_census = {};
  if (!REXCVAR_GET(guest_native_title_disjoint_rolling_census) ||
      !context.current_draw_valid) {
    g_disjoint_upload_census = {};
    g_disjoint_draws_offered = 0;
    g_disjoint_draws_censused = 0;
    g_disjoint_draws_fully_covered = 0;
    g_disjoint_draws_exact = 0;
    g_disjoint_draws_stale = 0;
    g_disjoint_ranges_requested = 0;
    g_disjoint_ranges_covered = 0;
    g_disjoint_ranges_stale = 0;
    g_disjoint_bytes_compared = 0;
    g_disjoint_append_calls = 0;
    g_disjoint_duplicate_ranges = 0;
    g_disjoint_ranges_dropped = 0;
    g_disjoint_census_frame = ~uint64_t(0);
  }
  // The title snapshots are ownership evidence for the current output frame,
  // not a process-lifetime object cache. Keeping the direct-mapped vertex and
  // texture catalogs forever eventually saturates them with dynamic ranges,
  // turning current exact tuples into false fallback collisions. Clear only
  // for the default-off main-pass replacement experiment and only at the
  // real guest-output boundary, after this frame's final draw callback.
  if (REXCVAR_GET(guest_native_replace_main_pass_draws) &&
      !context.current_draw_valid && context.guest_output_width != 0) {
    draw_snapshot_catalog_occupied.fill(false);
    draw_snapshot_catalog_count = 0;
    draw_token_catalog_occupied.fill(false);
    ordered_texture_delta_catalog_occupied.fill(false);
    vertex_snapshot_catalog_occupied.fill(false);
    vertex_snapshot_catalog_count = 0;
    texture_snapshot_catalog_occupied.fill(false);
    texture_snapshot_catalog_count = 0;
  }
  online_catalog_inserts_since_output = 0;
  online_snapshot_overflows_since_output = 0;
  g_primitive_reset_offered = 0;
  g_primitive_reset_title_eligible = 0;
  g_primitive_reset_matches = 0;
  g_primitive_reset_mismatches = 0;
  g_primitive_reset_ambiguous = 0;
  if (REXCVAR_GET(guest_native_output_triangle_probe)) {
    if (context.draw_test_triangle == nullptr) {
      REXLOG_ERROR(
          "THP8 native triangle requested without a backend graphics surface");
      return false;
    }
    return context.draw_test_triangle(context.command_context);
  }
  if (REXCVAR_GET(guest_native_output_clear_probe)) {
    if (context.clear_guest_output == nullptr) {
      REXLOG_ERROR("THP8 native output clear requested without a backend "
                   "command surface");
      return false;
    }
    constexpr float kMagenta[4] = {1.0f, 0.0f, 1.0f, 1.0f};
    return context.clear_guest_output(context.command_context, kMagenta);
  }
  return false;
}

} // namespace thps::native_draw_queue
