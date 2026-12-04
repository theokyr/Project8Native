#pragma once

// Constant-storage, query-owned observation of known FD0 callback writers.
// No sampled primitive join, arbitrary-writer closure, replay or winner claim.
#include "query_consumption_census.h"

namespace thps8::collector_writer {
using Identity = query_consumption::Identity;
using Words = query_consumption::Words;
using Controls = query_consumption::Controls;
using Gate = query_consumption::Gate;
using Budget = query_consumption::Budget;
using query_consumption::Range;
using query_consumption::Serial;
using query_consumption::ValidIdentity;
using query_consumption::ValidStride;
inline constexpr unsigned kLimit = 128;
inline constexpr std::uint32_t kArmPc = 0x8221B6D0; // AFTER load, BEFORE B6D4 call.
inline constexpr std::uint32_t kScratchPc = 0x82201018; // AFTER grouped C16/32/36 writes.
inline constexpr std::uint32_t kPublishedPc = 0x8220125C;
inline constexpr std::uint32_t kCallback = 0x82200FD0;
inline constexpr std::uint32_t kVtable = 0x8201151C;
inline std::uint32_t CollectorAddress(const Identity& id) noexcept {
  return id.entry_sp - 1312;
}
struct Snapshot {
  Words normal{};
  std::uint32_t vtable = 0, published_fraction = 0, scratch_fraction = 0,
                opaque_id = 0, context = 0, flags = 0, owner = 0;
  Controls controls{};
  bool operator==(const Snapshot&) const = default;
};
struct Hit {
  Words normal{};
  std::uint32_t fraction = 0, opaque_id = 0;
  bool operator==(const Hit&) const = default;
};
struct Callback {
  std::uint64_t ordinal = 0;
  std::uint32_t caller = 0, entry_sp = 0, record = 0, hit_address = 0,
                entered_target = 0, entry_ctr = 0, ultimate_register = 0;
  Hit hit{};
  Snapshot before{}, scratch{}, publication{}, after{};
  bool scratch_seen = false, publication_seen = false, after_seen = false,
       normal_return = false, lost = false;
};
inline bool ArmMatches(const Identity& id, std::uint32_t sp, std::uint32_t query,
                       std::uint32_t cache, std::uint32_t segment,
                       std::uint32_t collector) noexcept {
  return ValidIdentity(id) && sp == id.entry_sp - 1568 &&
         query == id.origin.query && cache == id.origin.cache &&
         segment == sp + 144 && collector == CollectorAddress(id);
}
inline bool CallbackMatches(const Identity& id, const Callback& cb) noexcept {
  return ValidIdentity(id) && Range(cb.entry_sp, 1, 16) && cb.entry_sp > 688 &&
         cb.entry_sp < id.entry_sp - 1568 && Range(cb.entry_sp - 688, 688, 16) &&
         Range(cb.record, 16, 4) && Range(cb.hit_address, 24, 16) &&
         cb.caller && !(cb.caller & 3) && cb.entered_target == kCallback;
}
inline bool StoreMatches(const Identity& id, const Callback& cb, std::uint32_t sp,
                         std::uint32_t collector, std::uint32_t fraction,
                         std::uint32_t hit) noexcept {
  return CallbackMatches(id, cb) && sp == cb.entry_sp - 688 &&
         collector == CollectorAddress(id) && hit == cb.hit_address && fraction == hit + 16;
}
struct Record {
  Identity identity{};
  std::uint64_t invocation = 0, publication = 0, callbacks = 0, normal_callbacks = 0,
                lost_callbacks = 0, scratch_writes = 0, publication_writes = 0,
                scratch_only = 0, no_scratch = 0, selections = 0, unknown_targets = 0;
  std::uint32_t last_selected_target = 0;
  Snapshot initial{}, consumed{};
  query_consumption::Final final{};
  Callback active{}, last_callback{}, last_scratch{}, last_publication{};
  bool begun = false, armed = false, consumed_seen = false, final_seen = false,
       normal_return = false, invalidated = false, nested = false, saturated = false;
  void Invalidate(bool reentry = false) noexcept { invalidated = true; nested |= reentry; }
  bool Increment(std::uint64_t& value) noexcept {
    if (value >= UINT64_MAX - 1) { saturated = true; Invalidate(); return false; }
    ++value; return true;
  }
  bool Begin(const Identity& id, std::uint64_t serial, std::uint64_t slot) noexcept {
    if (begun || invalidated || !ValidIdentity(id) || !Serial(serial) || slot > kLimit) {
      Invalidate(); return false;
    }
    identity = id; invocation = serial; publication = slot; begun = true; return true;
  }
  bool Open(const Identity& live, const Snapshot& value) noexcept {
    if (!begun || armed || consumed_seen || normal_return || invalidated || live != identity) {
      Invalidate(); return false;
    }
    initial = value; armed = true; return true;
  }
  bool Interval(const Identity& live) const noexcept {
    return begun && armed && !consumed_seen && !normal_return && !invalidated && live == identity;
  }
  bool Select(const Identity& live, std::uint32_t target) noexcept {
    if (!Interval(live) || !target) { Invalidate(); return false; }
    if (!Increment(selections)) return false;
    last_selected_target = target;
    if (target != kCallback) { Increment(unknown_targets); Invalidate(); return false; }
    return true;
  }
  std::uint64_t EnterCallback(const Identity& live, Callback value) noexcept {
    if (!Interval(live) || active.ordinal || !CallbackMatches(identity, value)) {
      Invalidate(active.ordinal != 0); return 0;
    }
    if (!Increment(callbacks)) return 0;
    value.ordinal = callbacks; active = value; last_callback = active; return callbacks;
  }
  bool Scratch(const Identity& live, std::uint64_t ordinal, const Snapshot& value) noexcept {
    if (!Interval(live) || !ordinal || ordinal != active.ordinal || active.scratch_seen ||
        active.publication_seen || !Increment(scratch_writes)) {
      Invalidate(); return false;
    }
    active.scratch = value; active.scratch_seen = true;
    last_scratch = active; last_callback = active; return true;
  }
  bool Publish(const Identity& live, std::uint64_t ordinal, const Snapshot& value,
               std::uint32_t ultimate) noexcept {
    if (!Interval(live) || !ordinal || ordinal != active.ordinal || !active.scratch_seen ||
        active.publication_seen || !Increment(publication_writes)) {
      Invalidate(); return false;
    }
    active.publication = value; active.publication_seen = true; active.ultimate_register = ultimate;
    last_publication = active; last_scratch = active; last_callback = active; return true;
  }
  void ExitCallback(std::uint64_t ordinal, bool normal, bool live,
                    const Snapshot* after = nullptr) noexcept {
    if (!ordinal || ordinal != active.ordinal) { Invalidate(); return; }
    active.normal_return = normal; active.lost = !normal;
    Increment(normal ? normal_callbacks : lost_callbacks);
    if (normal && live && after && !invalidated) { active.after = *after; active.after_seen = true; }
    if (!normal || !live || !after) Invalidate();
    if (normal && active.scratch_seen && !active.publication_seen) Increment(scratch_only);
    if (normal && !active.scratch_seen) Increment(no_scratch);
    last_callback = active;
    if (last_scratch.ordinal == ordinal) last_scratch = active;
    if (last_publication.ordinal == ordinal) last_publication = active;
    active = {}; // No previous accepted/writer state is resurrected.
  }
  bool Consume(const Identity& live, const Snapshot& value) noexcept {
    if (!Interval(live) || active.ordinal) { Invalidate(); return false; }
    consumed = value; consumed_seen = true; return true;
  }
  void Complete() noexcept {
    if (!begun || normal_return || active.ordinal) Invalidate();
    if (begun) normal_return = true;
  }
  bool Final(const Identity& live, const query_consumption::Final& value) noexcept {
    if (!begun || !normal_return || final_seen || invalidated || live != identity) {
      Invalidate(); return false;
    }
    final = value; final_seen = true; return true;
  }
  bool Qualified(bool live) const noexcept {
    return begun && publication && publication <= kLimit && armed && consumed_seen &&
           final_seen && normal_return && !invalidated && !nested && !saturated && live &&
           !active.ordinal && callbacks == normal_callbacks;
  }
  const char* Outcome(bool live) const noexcept {
    if (nested) return "nested";
    if (unknown_targets) return "unknown_dispatch_target";
    if (saturated) return "counter_saturated";
    if (invalidated || !live) return "invalid_identity_or_event_loss";
    if (!normal_return) return "query_unwind";
    if (!armed) return "cached_route_unobserved";
    if (!consumed_seen || !final_seen) return "missing_consumption_or_final";
    return "known_callback_interval";
  }
};
} // namespace thps8::collector_writer
