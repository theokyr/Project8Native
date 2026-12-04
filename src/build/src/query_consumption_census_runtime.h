#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "query_consumption_census.h"
#include "collision_query_census_runtime.h"

REXCVAR_DEFINE_BOOL(query_consumption_census, false, "Guest",
    "Copy cached collector consumption and finalized query under live query scope; no last-writer or replay claim")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(query_consumption_census_stride, 256, "Guest",
    "First8 admitted query bodies then body multiples of stride1..1024; max128 rows")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::query_consumption::runtime {
namespace parent = collision_query::runtime;
using parent::FpGuard;
using parent::ReadOffset;
class Scope;
struct State {
  Scope* current = nullptr;
  Gate gate;
  Budget budget;
  std::uint64_t entries = 0, consumed = 0, finals = 0, normal = 0, lost = 0,
                qualified_pairs = 0, fresh_hits = 0, misses = 0, invalid = 0,
                rejected = 0, unmatched = 0, errors = 0, published = 0;
  bool saturated = false, suppression_reported = false;
};
inline thread_local State state;
inline bool Enabled() noexcept {
  return REXCVAR_GET(query_consumption_census) && parent::Enabled();
}
inline void Inc(std::uint64_t& counter) noexcept {
  collision_query::Increment(counter, state.saturated);
}
inline Controls CaptureControls(std::uint32_t host, std::uint32_t guest) noexcept {
  bool native = false;
#if (defined(__x86_64__) || defined(_M_X64)) && defined(SIMDE_X86_SSE4_1_NATIVE) && !defined(__FAST_MATH__)
  native = true;
#endif
  return {host, guest, native};
}
inline bool ReadWords(std::uint32_t address, std::uint32_t offset, Words& words) {
  for (unsigned lane = 0; lane < words.size(); ++lane)
    if (!ReadOffset(address, offset + lane * 4, words[lane])) return false;
  return true;
}

class Scope {
 public:
  // Root constructs this AFTER the existing BC60 BodyScope, so the input copy
  // and body lifetime are already established. This observer never mutates them.
  explicit Scope(const PPCContext& ctx) noexcept {
    if (!Enabled()) return;
    enabled_ = true;
    FpGuard fp;
    previous_ = state.current;
    if (previous_) previous_->record_.Invalidate(true);
    state.current = this;
    token_ = state.gate.Enter();
    state.saturated |= state.gate.saturated;
    Inc(state.entries);
    try {
      query_ = parent::state.query;
      Identity id;
      id.core_entry = parent::core::state.entries;
      id.body_token = token_; id.entry_sp = ctx.r1.u32;
      if (!token_ || !ValidStride(REXCVAR_GET(query_consumption_census_stride)) ||
          !query_ || !query_->CopyTraversalOrigin(id.origin) ||
          !EntryMatches(id, ctx.lr, ctx.r1.u32, ctx.r3.u32, ctx.r4.u32,
                         ctx.r5.u32, ctx.r6.u32, ctx.r30.u32, ctx.r31.u32)) {
        Inc(state.rejected); return;
      }
      const auto decision = state.budget.Next(REXCVAR_GET(query_consumption_census_stride));
      state.saturated |= state.budget.saturated;
      if (!decision.invocation || !record_.Begin(id, decision.invocation, decision.publication)) {
        record_.Invalidate(); Inc(state.rejected); return;
      }
      publish_ = decision.publication != 0;
      if (state.budget.suppressed && !state.suppression_reported) {
        state.suppression_reported = true;
        REXLOG_INFO("query-consumption-saturated: schema=1 limit=128 reserved={} "
                    "published={} suppressed={} contract=further_selected_query_bodies_suppressed",
                    state.budget.reserved, state.published, state.budget.suppressed);
      }
    } catch (...) { record_.Invalidate(); Inc(state.errors); }
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;
  ~Scope() {
    if (!enabled_) return;
    FpGuard fp;
    if (publish_) {
      bool live = false;
      try { live = Live(); }
      catch (...) { record_.Invalidate(); Inc(state.errors); }
      Inc(record_.normal_return ? state.normal : state.lost);
      if (record_.QualifiedPair(live)) {
        Inc(state.qualified_pairs);
        Inc(record_.SourceHit() ? state.fresh_hits : state.misses);
      } else Inc(state.invalid);
      try { Publish(live); Inc(state.published); }
      catch (...) { Inc(state.errors); }
    }
    state.current = previous_;
    state.gate.Exit();
    state.saturated |= state.gate.saturated;
    if (!state.gate.depth && (state.entries <= 4 || state.entries % 120 == 0))
      try { Summary(); } catch (...) { Inc(state.errors); }
  }
  void Consumed(std::uint32_t sp, std::uint32_t query, std::uint32_t cache,
                std::uint64_t scalar_one_f64, std::uint32_t guest_csr) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Identity live;
      Collector value;
      value.controls = CaptureControls(fp.saved, guest_csr);
      value.scalar_one_f64 = scalar_one_f64;
      if (!Live(&live) || !ConsumedMatches(live, kConsumedPc, sp, query, cache)) {
        record_.Invalidate(); Inc(state.rejected); return;
      }
      const auto collector = sp + 256;
      if (!ReadOffset(collector, 0, value.vtable) ||
          !ReadOffset(collector, 4, value.published_fraction) ||
          !ReadWords(collector, 16, value.normal) ||
          !ReadOffset(collector, 32, value.scratch_fraction) ||
          !ReadOffset(collector, 36, value.opaque_id) ||
          !ReadOffset(collector, 96, value.context) ||
          !ReadOffset(collector, 112, value.flags) ||
          !ReadOffset(collector, 116, value.owner) ||
          !ReadWords(sp, 144, value.start) || !ReadWords(sp, 160, value.end) ||
          !ReadWords(0x82035C30, 0, value.unity) || !Live(&live)) {
        record_.Invalidate(); Inc(state.rejected); return;
      }
      const bool seen = record_.consumed_seen;
      if (!record_.CaptureCollector(live, value)) Inc(state.rejected);
      if (!seen && record_.consumed_seen) Inc(state.consumed);
    } catch (...) { record_.Invalidate(); Inc(state.errors); }
  }
  // Must run after __imp__sub_8221BC60 returned but BEFORE BodyScope destruction.
  // Do not move this to E5048's outer return: Q+212 is cleared at E50B8.
  void Complete(const PPCContext& ctx) noexcept {
    if (!publish_) return;
    FpGuard fp;
    record_.Complete();
    try {
      Identity live;
      Final value;
      value.result = ctx.r3.u32;
      value.controls = CaptureControls(fp.saved, ctx.fpscr.csr);
      if (!Live(&live) || !ReturnMatches(live, ctx.lr, ctx.r1.u32, ctx.r30.u32, ctx.r31.u32)) {
        record_.Invalidate(); Inc(state.rejected); return;
      }
      const auto q = live.origin.query;
      std::uint32_t hit_word = 0;
      if (!ReadWords(q, 48, value.normal) || !ReadWords(q, 64, value.point) ||
          !ReadOffset(q, 96, value.fraction) || !ReadOffset(q, 144, value.fraction_mirror) ||
          !ReadWords(q, 160, value.point_mirror) || !ReadWords(q, 176, value.normal_mirror) ||
          !ReadOffset(q, 132, hit_word) || !ReadOffset(q, 192, value.link) ||
          !ReadOffset(q, 104, value.flags) || !ReadOffset(q, 112, value.owner) ||
          !ReadOffset(q, 136, value.resolved_owner) || !Live(&live)) {
        record_.Invalidate(); Inc(state.rejected); return;
      }
      value.hit = hit_word >> 24;
      const bool seen = record_.final_seen;
      if (!record_.CaptureFinal(live, value)) Inc(state.rejected);
      if (!seen && record_.final_seen) Inc(state.finals);
    } catch (...) { record_.Invalidate(); Inc(state.errors); }
  }

 private:
  bool Live(Identity* copy = nullptr) {
    collision_query::TraversalOrigin origin;
    const bool live = record_.begun && !record_.invalidated &&
        state.current == this && state.gate.Matches(token_) &&
        query_ && parent::state.query == query_ &&
        parent::core::state.entries == record_.identity.core_entry &&
        query_->CopyTraversalOrigin(origin) && origin == record_.identity.origin;
    if (live && copy) *copy = record_.identity;
    return live;
  }
  void Publish(bool live) {
    const auto& id = record_.identity;
    const auto& o = id.origin;
    const auto& c = o.identity;
    const auto& in = record_.collector;
    const auto& out = record_.final;
    REXLOG_INFO(
        "query-consumption-census: schema=1 publication={} id={} body_token={} "
        "thread={:016X} core_entry={} query_id={} child_visit={} object_visit={} "
        "iteration={} ticket={} core={:08X} state={:08X} object={:08X} "
        "core_vtable={:08X} core_type={:08X} object_vtable={:08X} query={:08X} cache={:08X} "
        "entry_sp={:08X} body_sp={:08X} collector={:08X} consumed_seen={} final_seen={} "
        "normal_return={} invalidated={} nested={} identity_live={} qualified_pair={} "
        "source_hit={} qualified_fresh_hit={} outcome={} collector_vtable={:08X} "
        "published_fraction={:08X} scratch_fraction={:08X} collector_normal={} "
        "collector_opaque_id={:08X} collector_context={:08X} collector_flags={:08X} "
        "collector_owner={:08X} segment_start={} segment_end={} unity={} scalar_one_f64={:016X} "
        "query_normal={} query_point={} query_fraction={:08X} query_fraction_mirror={:08X} "
        "query_point_mirror={} query_normal_mirror={} query_hit={:08X} query_link={:08X} "
        "query_flags={:08X} query_owner={:08X} query_resolved_owner={:08X} result_r3={:08X} "
        "consumed_host_csr={:08X} consumed_guest_csr={:08X} consumed_native_backend={} "
        "final_host_csr={:08X} final_guest_csr={:08X} final_native_backend={} stride={} "
        "contract=cached_scratch_to_query_not_last_publication_or_world_replay",
        record_.publication, record_.invocation, id.body_token, c.thread, id.core_entry,
        o.query_id, o.child_visit, o.object_visit, c.iteration, c.ticket, c.component,
        c.state, c.object, c.vtable, c.type, c.object_vtable, o.query, o.cache,
        id.entry_sp, id.entry_sp - 1568, id.entry_sp - 1312,
        record_.consumed_seen, record_.final_seen, record_.normal_return,
        record_.invalidated, record_.nested, live, record_.QualifiedPair(live),
        record_.SourceHit(), record_.QualifiedFreshHit(live), record_.Outcome(live),
        in.vtable, in.published_fraction, in.scratch_fraction, parent::HexWords(in.normal),
        in.opaque_id, in.context, in.flags, in.owner, parent::HexWords(in.start),
        parent::HexWords(in.end), parent::HexWords(in.unity), in.scalar_one_f64,
        parent::HexWords(out.normal), parent::HexWords(out.point), out.fraction,
        out.fraction_mirror, parent::HexWords(out.point_mirror), parent::HexWords(out.normal_mirror),
        out.hit, out.link, out.flags, out.owner, out.resolved_owner, out.result,
        in.controls.host, in.controls.guest, in.controls.native_backend,
        out.controls.host, out.controls.guest, out.controls.native_backend,
        REXCVAR_GET(query_consumption_census_stride));
  }
  static void Summary() {
    REXLOG_INFO("query-consumption-summary: schema=1 entries={} admitted={} consumed={} "
        "finals={} normal={} lost={} qualified_pairs={} fresh_hits={} misses={} invalid={} "
        "rejected={} unmatched={} errors={} selected={} reserved={} published={} "
        "suppressed={} skipped_sampling={} stride={} counter_saturated={} "
        "sampling=first8_then_admitted_body_mod_stride",
        state.entries, state.budget.admitted, state.consumed, state.finals, state.normal,
        state.lost, state.qualified_pairs, state.fresh_hits, state.misses, state.invalid,
        state.rejected, state.unmatched, state.errors, state.budget.selected,
        state.budget.reserved, state.published, state.budget.suppressed, state.budget.skipped,
        REXCVAR_GET(query_consumption_census_stride), state.saturated);
  }
  Scope* previous_ = nullptr;
  parent::QueryScope* query_ = nullptr;
  Record record_{};
  std::uint64_t token_ = 0;
  bool enabled_ = false, publish_ = false;
};
inline void Consumed(std::uint32_t sp, std::uint32_t query, std::uint32_t cache,
                     std::uint64_t scalar_one_f64, std::uint32_t guest_csr) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->Consumed(sp, query, cache, scalar_one_f64, guest_csr);
  else Inc(state.unmatched);
}
} // namespace thps8::query_consumption::runtime
#endif
