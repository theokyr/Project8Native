#pragma once

// Passive value-state witness, not a collector implementation or query replay.
// No SDK, guest memory access, callbacks, floating arithmetic or borrowed pointers.
// Snapshot-bound seams: image c42cb78144c2ef40d97615279525f71c746ad647124f1293eb962711ee27fb0f,
// 8245E280 logical dispatch BEFORE 8245E350; physical hook AFTER 8245E34C
// (mtctr r10) avoids SDK duplicate-PC last-hook-wins. Store AFTER 8220125C.
// Shared labels 8245E354 / 82201260 alone prove neither dispatch nor publication.
#include "triangle_primitive_census.h"

namespace thps8::collector_publication {
namespace primitive = triangle_primitive;
using Words = primitive::Words;
using Controls = primitive::Controls;
using Gate = primitive::Gate;
// Runtime calls Next only for successfully bound, sampled primitive accepts.
// These counts are not totals for all triangle calls, hits or collector stores.
using Budget = primitive::Budget;
using Decision = primitive::Decision;
using primitive::Serial;
using primitive::Range;
using primitive::ValidStride;
inline constexpr unsigned kLimit = primitive::kLimit;
inline constexpr std::uint32_t kDefaultStride = primitive::kDefaultStride;
inline constexpr std::uint32_t kDispatchPc = 0x8245E350;
inline constexpr std::uint32_t kDispatchReturn = 0x8245E354;
inline constexpr std::uint32_t kCollectorTarget = 0x82200FD0;
inline constexpr std::uint32_t kStorePc = 0x8220125C;

struct Identity {
  primitive::Identity parent{};
  std::uint64_t primitive_invocation = 0, primitive_generation = 0,
                child_token = 0;
  bool operator==(const Identity&) const = default;
};
inline bool ValidIdentity(const Identity& id) noexcept {
  return primitive::ValidIdentity(id.parent) && Serial(id.primitive_invocation) &&
         Serial(id.primitive_generation) && Serial(id.child_token) &&
         id.parent.frame_sp > 896 &&
         Range(id.parent.frame_sp - 896, 688, 16);
  // The copied primitive parent requires only collector+4 / word alignment.
  // Do not impose the known target's vector layout on unknown dispatch targets.
}

// Call while the primitive's exact parent is still live, then transfer the
// value into that pending child24 invocation. The runtime must invalidate it
// on any intervening child/primitive invocation, nesting or parent generation
// change; expiry cannot be inferred from guest addresses or a latest-row join.
// Failed binding never overwrites a previously captured historical value.
inline bool BindPrimitive(Identity& out, const primitive::Record& record,
                          const primitive::Identity& pending,
                          std::uint64_t generation, std::uint64_t child_token,
                          bool primitive_live) noexcept {
  const Identity value{pending, record.invocation, generation, child_token};
  if (!record.Qualified(primitive_live) || record.identity != pending ||
      !(record.output.predicate & 255) || !ValidIdentity(value)) return false;
  // E280 tests nonzero, not equality to 1. Preserve unexpected predicate/depth
  // as raw evidence rather than concealing a mismatch as an identity failure.
  out = value;
  return true;
}

struct Hit {
  Words normal{};
  std::uint32_t fraction = 0, opaque_id = 0, primitive_index = 0;
  // H+16, H+20 and H+32 respectively. No inferred equality between IDs.
  bool operator==(const Hit&) const = default;
};
struct Dispatch {
  std::uint32_t target = 0; // Actual loaded CTR target, never a constructor guess.
  primitive::Output primitive{}; // Untransformed completed primitive snapshot.
  Hit hit{}; // H after E280's record+8 normal transform, before callback.
  std::uint32_t collector_fraction = 0; // collector+4, NOT scratch collector+32.
  Controls controls{};
  bool operator==(const Dispatch&) const = default;
};
struct Store {
  Words normal{}; // collector+16 at the actual final store witness.
  std::uint32_t published_fraction = 0, scratch_fraction = 0, opaque_id = 0,
                ultimate_context = 0, hit_fraction = 0, ultimate_context_register = 0;
  // collector+4/+32/+36/+96 and contemporaneous H+16. Ultimate context is
  // opaque provenance, not an authority to dereference an expired record.
  // Keep r28 independently: an unexpected C+96/r28 mismatch is raw evidence.
  Controls controls{};
  bool operator==(const Store&) const = default;
};

inline bool DispatchMatches(const Identity& id, std::uint32_t pc,
                            std::uint32_t sp, std::uint32_t a3,
                            std::uint32_t a4, std::uint32_t a5,
                            std::uint32_t target) noexcept {
  return ValidIdentity(id) && pc == kDispatchPc &&
         sp == id.parent.frame_sp - 208 && a3 == id.parent.collector &&
         a4 == id.parent.record && a5 == id.parent.frame_sp - 112 &&
         Range(target, 4, 4);
}
inline bool StoreMatches(const Identity& id, std::uint32_t pc,
                         std::uint32_t sp, std::uint32_t r27,
                         std::uint32_t r24, std::uint32_t r29) noexcept {
  return ValidIdentity(id) && pc == kStorePc &&
         Range(id.parent.collector, 100, 16) &&
         sp == id.parent.frame_sp - 896 && r27 == id.parent.collector &&
         r24 == id.parent.frame_sp - 96 && r29 == id.parent.frame_sp - 112;
}

struct Record {
  Identity identity{};
  std::uint64_t invocation = 0, publication = 0, token = 0;
  primitive::Output primitive_output{}; // Available even if dispatch is missing.
  Dispatch dispatch{};
  Store store{};
  bool begun = false, dispatch_seen = false, callback_seen = false, store_seen = false,
       callback_normal = false, dispatch_normal = false, child_normal = false,
       invalidated = false, nested = false;

  void Invalidate(bool reentry = false) noexcept {
    invalidated = true; nested |= reentry;
  }
  bool BeginAcceptance(const Identity& value, std::uint64_t serial,
                       std::uint64_t slot, std::uint64_t generation,
                       const primitive::Output& output) noexcept {
    if (begun || invalidated || nested || callback_normal || dispatch_normal || child_normal ||
        !ValidIdentity(value) || !Serial(serial) || !Serial(generation) ||
        slot > kLimit || !(output.predicate & 255)) {
      Invalidate(); return false;
    }
    identity = value; invocation = serial; publication = slot; token = generation;
    // Slot zero may track an unsampled invocation, but cannot qualify a
    // publication. Runtime must never log it as a reserved sampled row.
    primitive_output = output; begun = true;
    return true;
  }
  bool Matches(std::uint64_t generation, const Identity& live) const noexcept {
    return begun && !invalidated && !nested && generation == token &&
           Serial(generation) && live == identity;
  }
  bool CaptureDispatch(std::uint64_t generation, const Identity& live,
                       const Dispatch& input, std::uint32_t pc, std::uint32_t sp,
                       std::uint32_t a3, std::uint32_t a4, std::uint32_t a5) noexcept {
    if (!Matches(generation, live) || dispatch_seen || callback_seen ||
        callback_normal || dispatch_normal || child_normal ||
        !DispatchMatches(identity, pc, sp, a3, a4, a5, input.target)) {
      Invalidate(); return false;
    }
    dispatch = input; dispatch_seen = true;
    return true;
  }
  // Convenience for consumers already at the exact dispatch seam. Prefer
  // BeginAcceptance + CaptureDispatch when missing-dispatch rows are required.
  bool Begin(const Identity& value, std::uint64_t serial, std::uint64_t slot,
             std::uint64_t generation, const Dispatch& input) noexcept {
    return BeginAcceptance(value, serial, slot, generation, input.primitive) &&
           CaptureDispatch(generation, value, input, kDispatchPc,
                           value.parent.frame_sp - 208, value.parent.collector,
                           value.parent.record, value.parent.frame_sp - 112);
  }
  bool CallbackEntry(std::uint64_t generation, const Identity& live,
                     std::uint64_t caller, std::uint32_t target,
                     std::uint32_t sp, std::uint32_t a3, std::uint32_t a4,
                     std::uint32_t a5) noexcept {
    if (!Matches(generation, live) || !dispatch_seen || callback_seen || callback_normal ||
        dispatch_normal || child_normal || caller != kDispatchReturn || target != dispatch.target ||
        !DispatchMatches(identity, kDispatchPc, sp, a3, a4, a5, target)) {
      Invalidate(); return false;
    }
    callback_seen = true;
    return true; // Unknown targets remain visible, but can never prove this store.
  }
  bool CaptureStore(std::uint64_t generation, const Identity& live,
                    const Store& value, std::uint32_t pc, std::uint32_t sp,
                    std::uint32_t r27, std::uint32_t r24,
                    std::uint32_t r29) noexcept {
    if (!Matches(generation, live) || !callback_seen || store_seen ||
        callback_normal || dispatch_normal || child_normal || dispatch.target != kCollectorTarget ||
        !StoreMatches(identity, pc, sp, r27, r24, r29)) {
      Invalidate(); return false;
    }
    store = value; store_seen = true;
    // Deliberately no fraction/normal/ID/CSR equality gate. Callbacks may change
    // scratch values; this is the observed final store, not an arithmetic oracle.
    return true;
  }
  void CallbackComplete(std::uint64_t generation, const Identity& live) noexcept {
    if (!Matches(generation, live) || !callback_seen || callback_normal ||
        dispatch_normal || child_normal) Invalidate();
    callback_normal = true; // Literal wrapper return retained even if identity lost.
  }
  void DispatchComplete(std::uint64_t generation, const Identity& live) noexcept {
    if (!Matches(generation, live) || !dispatch_seen || dispatch_normal || child_normal ||
        (callback_seen && !callback_normal)) Invalidate();
    dispatch_normal = true; // AFTER actual bctrl, never generic label E354.
  }
  void ChildComplete(std::uint64_t generation, const Identity& live) noexcept {
    if (!Matches(generation, live) || child_normal ||
        (dispatch_seen && !dispatch_normal)) Invalidate();
    child_normal = true;
  }
  bool QualifiedPublication(bool identity_live) const noexcept {
    return begun && publication && publication <= kLimit &&
           dispatch_seen && callback_seen && store_seen && callback_normal &&
           dispatch_normal && child_normal && !invalidated && !nested && identity_live &&
           dispatch.target == kCollectorTarget;
  }
  const char* Outcome(bool identity_live) const noexcept {
    if (nested) return "nested";
    if (invalidated || !identity_live) return "invalid_identity";
    if (!child_normal) return "child_unwind";
    if (!dispatch_seen) return "missing_dispatch";
    if (dispatch.target != kCollectorTarget) return "unsupported_target";
    if (!dispatch_normal) return "dispatch_unwind";
    if (!callback_seen) return "missing_callback";
    if (!callback_normal) return "callback_unwind";
    if (!store_seen) return "no_publication_store";
    return "published";
  }
};
} // namespace thps8::collector_publication
