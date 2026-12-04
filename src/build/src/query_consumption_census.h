#pragma once

// Value-only witness of one cached traversal's consumption and query return.
// No arithmetic oracle, guest accesses, replay, scheduler credit, or last-writer
// attribution. Collector +32/+16 feed results; +4 is distinct publication state.
#include "triangle_primitive_census.h"

namespace thps8::query_consumption {
using Words = triangle_primitive::Words;
using Controls = triangle_primitive::Controls;
using Gate = triangle_primitive::Gate;
using Budget = triangle_primitive::Budget;
using triangle_primitive::Range;
using triangle_primitive::Serial;
using triangle_primitive::ValidStride;
inline constexpr unsigned kLimit = 128;
inline constexpr std::uint32_t kDefaultStride = 256;
inline constexpr std::uint32_t kConsumedPc = 0x8221B6D4; // AFTER cached call.
inline constexpr std::uint32_t kReturnLr = 0x820E50A8;

struct Identity {
  collision_query::TraversalOrigin origin{};
  std::uint64_t core_entry = 0, body_token = 0;
  std::uint32_t entry_sp = 0;
  bool operator==(const Identity&) const = default;
};
inline bool ValidIdentity(const Identity& id) noexcept {
  const auto& o = id.origin;
  return core_clock::Qualified(o.identity) && Serial(o.identity.iteration) &&
         Serial(o.identity.ticket) && Serial(o.query_id) && Serial(o.child_visit) &&
         Serial(o.object_visit) && Serial(id.core_entry) && Serial(id.body_token) &&
         Range(o.identity.component, 416, 16) &&
         o.query == o.identity.component + 192 && Range(o.cache, 52, 4) &&
         id.entry_sp > 1568 && Range(id.entry_sp - 1568, 1568, 16);
}
inline bool EntryMatches(const Identity& id, std::uint64_t caller,
                         std::uint32_t sp, std::uint32_t a3, std::uint32_t a4,
                         std::uint32_t a5, std::uint32_t a6,
                         std::uint32_t r30, std::uint32_t r31) noexcept {
  return ValidIdentity(id) && caller == kReturnLr && sp == id.entry_sp &&
         a3 == id.origin.query && a4 == 1 && !a5 && !a6 &&
         r30 == id.origin.query && r31 == id.origin.identity.component;
}
inline bool ConsumedMatches(const Identity& id, std::uint32_t pc,
                            std::uint32_t sp, std::uint32_t query,
                            std::uint32_t cache) noexcept {
  return ValidIdentity(id) && pc == kConsumedPc && sp == id.entry_sp - 1568 &&
         query == id.origin.query && cache == id.origin.cache;
}
inline bool ReturnMatches(const Identity& id, std::uint64_t caller,
                          std::uint32_t sp, std::uint32_t r30,
                          std::uint32_t r31) noexcept {
  return ValidIdentity(id) && caller == kReturnLr && sp == id.entry_sp &&
         r30 == id.origin.query && r31 == id.origin.identity.component;
}

struct Collector {
  Words normal{}; // C+16, including opaque W; final Q normal reconstructs W.
  Words start{}, end{}, unity{}; // B3C0 S+144/S+160 and guest 82035C30.
  std::uint64_t scalar_one_f64 = 0; // Actual retained f30, NOT a reread constant.
  std::uint32_t vtable = 0, published_fraction = 0, scratch_fraction = 0,
                opaque_id = 0, context = 0, flags = 0, owner = 0;
  // C+0/+4/+32/+36/+96/+112/+116. Context is the source's fresh-hit gate.
  Controls controls{};
  bool operator==(const Collector&) const = default;
};
struct Final {
  Words normal{}, point{}, point_mirror{}, normal_mirror{};
  std::uint32_t fraction = 0, fraction_mirror = 0, hit = 0, link = 0,
                flags = 0, owner = 0, resolved_owner = 0, result = 0;
  // Q+48/+64/+160/+176; Q+96/+144/+132byte/+192/+104word/+112/+136; raw r3.
  // On miss these raw result fields can be stale. Never decode them as inputs.
  Controls controls{};
  bool operator==(const Final&) const = default;
};
struct Record {
  Identity identity{};
  std::uint64_t invocation = 0, publication = 0;
  Collector collector{};
  Final final{};
  bool begun = false, consumed_seen = false, final_seen = false,
       normal_return = false, invalidated = false, nested = false;
  void Invalidate(bool reentry = false) noexcept {
    invalidated = true; nested |= reentry;
  }
  bool Begin(const Identity& id, std::uint64_t serial, std::uint64_t slot) noexcept {
    if (begun || invalidated || !ValidIdentity(id) || !Serial(serial) || slot > kLimit) {
      Invalidate(); return false;
    }
    identity = id; invocation = serial; publication = slot; begun = true;
    return true;
  }
  bool CaptureCollector(const Identity& live, const Collector& value) noexcept {
    if (!begun || consumed_seen || final_seen || normal_return || invalidated) {
      Invalidate(); return false;
    }
    collector = value; consumed_seen = true;
    if (live != identity) { Invalidate(); return false; }
    return true;
  }
  void Complete() noexcept {
    if (!begun || normal_return) Invalidate();
    if (begun) normal_return = true; // Literal return even after identity loss.
  }
  bool CaptureFinal(const Identity& live, const Final& value) noexcept {
    if (!begun || !normal_return || final_seen || invalidated) {
      Invalidate(); return false;
    }
    final = value; final_seen = true;
    if (live != identity) { Invalidate(); return false; }
    // No equality/predicate/FP-control gate: raw anomalies belong in the report.
    return true;
  }
  bool QualifiedPair(bool live) const noexcept {
    return begun && publication && publication <= kLimit && consumed_seen &&
           final_seen && normal_return && !invalidated && !nested && live;
  }
  bool SourceHit() const noexcept {
    return consumed_seen && collector.context != 0;
  }
  bool QualifiedFreshHit(bool live) const noexcept {
    // Use the source branch input, NOT expected output bits, so a bad Q+132 or
    // returned predicate remains a qualified raw mismatch rather than censorship.
    return QualifiedPair(live) && SourceHit();
  }
  const char* Outcome(bool live) const noexcept {
    if (nested) return "nested";
    if (invalidated || !live) return "invalid_identity";
    if (!normal_return) return "unwind";
    if (!final_seen) return "missing_final";
    if (!consumed_seen) return "cached_route_unobserved";
    return SourceHit() ? "fresh_hit" : "miss_stale_surface";
  }
};
} // namespace thps8::query_consumption
