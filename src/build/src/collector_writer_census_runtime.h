#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "collector_writer_census.h"
#include "query_consumption_census_runtime.h"

REXCVAR_DEFINE_BOOL(collector_writer_census, false, "Guest",
    "Copy every known FD0 writer in selected cached query intervals; not arbitrary-writer closure")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(collector_writer_census_stride, 256, "Guest",
    "First8 admitted bodies then body modulo stride1..1024; max128 rows, no within-query sampling")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::collector_writer::runtime {
namespace parent = collision_query::runtime;
using parent::FpGuard;
using parent::ReadOffset;
using query_consumption::runtime::CaptureControls;
using query_consumption::runtime::ReadWords;
class Scope;
class CallbackScope;
struct State {
  Scope* current = nullptr;
  CallbackScope* callback = nullptr;
  Gate gate;
  Budget budget;
  std::uint64_t entries = 0, published = 0, qualified = 0, invalid = 0,
                rejected = 0, unmatched = 0, errors = 0;
  bool saturated = false, suppression_reported = false;
};
inline thread_local State state;
inline bool Enabled() noexcept {
  return REXCVAR_GET(collector_writer_census) && parent::Enabled();
}
inline void Inc(std::uint64_t& value) noexcept { collision_query::Increment(value, state.saturated); }
inline bool ReadSnapshot(std::uint32_t collector, Snapshot& value,
                         std::uint32_t host, std::uint32_t guest) {
  value.controls = CaptureControls(host, guest);
  return Range(collector, 120, 16) && ReadOffset(collector, 0, value.vtable) &&
      ReadWords(collector, 16, value.normal) &&
      ReadOffset(collector, 4, value.published_fraction) &&
      ReadOffset(collector, 32, value.scratch_fraction) &&
      ReadOffset(collector, 36, value.opaque_id) && ReadOffset(collector, 96, value.context) &&
      ReadOffset(collector, 112, value.flags) && ReadOffset(collector, 116, value.owner);
}

class Scope {
 public:
  explicit Scope(const PPCContext& ctx) noexcept {
    if (!Enabled()) return;
    enabled_ = true;
    FpGuard fp;
    previous_ = state.current;
    if (previous_) previous_->record_.Invalidate(true);
    state.current = this; token_ = state.gate.Enter();
    state.saturated |= state.gate.saturated; Inc(state.entries);
    try {
      query_ = parent::state.query;
      Identity id;
      id.core_entry = parent::core::state.entries;
      id.body_token = token_; id.entry_sp = ctx.r1.u32;
      if (!token_ || !ValidStride(REXCVAR_GET(collector_writer_census_stride)) || !query_ ||
          !query_->CopyTraversalOrigin(id.origin) ||
          !query_consumption::EntryMatches(id, ctx.lr, ctx.r1.u32, ctx.r3.u32, ctx.r4.u32,
                                           ctx.r5.u32, ctx.r6.u32, ctx.r30.u32, ctx.r31.u32)) {
        Inc(state.rejected); return;
      }
      const auto decision = state.budget.Next(REXCVAR_GET(collector_writer_census_stride));
      state.saturated |= state.budget.saturated;
      if (!decision.invocation || !record_.Begin(id, decision.invocation, decision.publication)) {
        record_.Invalidate(); Inc(state.rejected); return;
      }
      publish_ = decision.publication != 0;
      if (state.budget.suppressed && !state.suppression_reported) {
        state.suppression_reported = true;
        REXLOG_INFO("collector-writer-saturated: schema=1 limit=128 reserved={} published={} suppressed={}",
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
      try { live = Live(); } catch (...) { record_.Invalidate(); Inc(state.errors); }
      Inc(record_.Qualified(live) ? state.qualified : state.invalid);
      try { Publish(live); Inc(state.published); } catch (...) { Inc(state.errors); }
    }
    state.current = previous_; state.gate.Exit(); state.saturated |= state.gate.saturated;
    if (!state.gate.depth && (state.entries <= 4 || state.entries % 120 == 0))
      try { Summary(); } catch (...) { Inc(state.errors); }
  }
  bool Interested(std::uint32_t collector) const noexcept {
    return publish_ && record_.begun && collector == CollectorAddress(record_.identity);
  }
  void Invalidate(bool nested = false) noexcept { record_.Invalidate(nested); }
  bool Live(Identity* copy = nullptr) {
    collision_query::TraversalOrigin origin;
    const bool live = record_.begun && !record_.invalidated && state.current == this &&
        state.gate.Matches(token_) && query_ && parent::state.query == query_ &&
        parent::core::state.entries == record_.identity.core_entry &&
        query_->CopyTraversalOrigin(origin) && origin == record_.identity.origin;
    if (live && copy) *copy = record_.identity;
    return live;
  }
  void Arm(std::uint32_t sp, std::uint32_t query, std::uint32_t cache,
           std::uint32_t aggregate, std::uint32_t segment, std::uint32_t collector,
           std::uint32_t guest) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Identity live; Snapshot value; std::uint32_t actual = 0, target = 0;
      if (!Live(&live) || !ArmMatches(live, sp, query, cache, segment, collector) ||
          !ReadOffset(cache, 48, actual) || actual != aggregate ||
          !ReadSnapshot(collector, value, fp.saved, guest) || !Live(&live) ||
          !record_.Open(live, value)) { Fail(); return; }
      if (value.vtable != kVtable || !ReadOffset(value.vtable, 0, target) || target != kCallback)
        Fail(); // Preserve initial raw snapshot, but unsupported dispatch cannot qualify.
    } catch (...) { Error(); }
  }
  void Selected(std::uint32_t sp, std::uint32_t collector, std::uint32_t record,
                std::uint32_t hit, std::uint32_t target, std::uint32_t guest) noexcept {
    if (!Interested(collector)) return;
    FpGuard fp;
    (void)guest; // No arithmetic/capture at this selected-target-only seam.
    try {
      Identity live; std::uint32_t vt = 0, actual = 0;
      if (!Live(&live) || !Range(sp, 132, 16) || hit != sp + 96 ||
          !Range(record, 16, 4) || !ReadOffset(collector, 0, vt) ||
          !ReadOffset(vt, 0, actual) || actual != target || !Live(&live) ||
          !record_.Select(live, target)) Fail();
    } catch (...) { Error(); }
  }
  std::uint64_t EnterCallback(const PPCContext& ctx, Callback& copy) noexcept {
    FpGuard fp;
    try {
      Identity live; Callback value;
      value.caller = static_cast<std::uint32_t>(ctx.lr); value.entry_sp = ctx.r1.u32;
      value.record = ctx.r4.u32; value.hit_address = ctx.r5.u32;
      value.entered_target = kCallback; // Literal strong wrapper, NOT borrowed CTR authority.
      value.entry_ctr = ctx.ctr.u32; // Opaque for direct calls; E350 selections are separate telemetry.
      if (!Live(&live) || ctx.lr > UINT32_MAX || !CallbackMatches(live, value) ||
          !ReadSnapshot(ctx.r3.u32, value.before, fp.saved, ctx.fpscr.csr) ||
          !ReadWords(value.hit_address, 0, value.hit.normal) ||
          !ReadOffset(value.hit_address, 16, value.hit.fraction) ||
          !ReadOffset(value.hit_address, 20, value.hit.opaque_id) || !Live(&live)) {
        Fail(); return 0;
      }
      if (value.before.vtable != kVtable) { Fail(); return 0; }
      const auto ordinal = record_.EnterCallback(live, value);
      if (!ordinal) { Fail(); return 0; }
      copy = record_.active; return ordinal;
    } catch (...) { Error(); return 0; }
  }
  void Store(std::uint64_t ordinal, const Callback& callback, bool publication,
             std::uint32_t sp, std::uint32_t collector, std::uint32_t fraction,
             std::uint32_t hit, std::uint32_t ultimate, std::uint32_t guest,
             std::uint32_t host) noexcept {
    FpGuard fp;
    try {
      Identity live; Snapshot value;
      if (!Live(&live) || !StoreMatches(live, callback, sp, collector, fraction, hit) ||
          !ReadSnapshot(collector, value, host, guest) || !Live(&live)) { Fail(); return; }
      if (value.vtable != kVtable) { Fail(); return; }
      const bool okay = publication ? record_.Publish(live, ordinal, value, ultimate)
                                    : record_.Scratch(live, ordinal, value);
      if (!okay) Fail();
    } catch (...) { Error(); }
  }
  void ExitCallback(std::uint64_t ordinal, const Callback& callback,
                    const PPCContext* returned) noexcept {
    FpGuard fp;
    Snapshot after; bool live = false;
    try {
      Identity id;
      live = returned && returned->lr == callback.caller &&
          returned->r1.u32 == callback.entry_sp && Live(&id) &&
          ReadSnapshot(CollectorAddress(id), after, fp.saved, returned->fpscr.csr) &&
          after.vtable == kVtable && Live(&id);
    } catch (...) { Error(); }
    record_.ExitCallback(ordinal, returned != nullptr, live, live ? &after : nullptr);
  }
  void Consumed(std::uint32_t sp, std::uint32_t query, std::uint32_t cache,
                std::uint32_t guest) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Identity live; Snapshot value;
      if (!Live(&live) || !query_consumption::ConsumedMatches(live, 0x8221B6D4, sp, query, cache) ||
          !ReadSnapshot(sp + 256, value, fp.saved, guest) || !Live(&live) ||
          !record_.Consume(live, value)) { Fail(); return; }
      if (value.vtable != kVtable) Fail();
    } catch (...) { Error(); }
  }
  void Complete(const PPCContext& ctx) noexcept {
    if (!publish_) return;
    FpGuard fp;
    record_.Complete();
    try {
      Identity live; query_consumption::Final value;
      if (!Live(&live) || !query_consumption::ReturnMatches(live, ctx.lr, ctx.r1.u32,
                                                           ctx.r30.u32, ctx.r31.u32)) { Fail(); return; }
      const auto q = live.origin.query;
      std::uint32_t hit = 0;
      value.result = ctx.r3.u32; value.controls = CaptureControls(fp.saved, ctx.fpscr.csr);
      if (!ReadWords(q, 48, value.normal) || !ReadWords(q, 64, value.point) ||
          !ReadWords(q, 160, value.point_mirror) || !ReadWords(q, 176, value.normal_mirror) ||
          !ReadOffset(q, 96, value.fraction) || !ReadOffset(q, 144, value.fraction_mirror) ||
          !ReadOffset(q, 132, hit) || !ReadOffset(q, 192, value.link) ||
          !ReadOffset(q, 104, value.flags) || !ReadOffset(q, 112, value.owner) ||
          !ReadOffset(q, 136, value.resolved_owner) || !Live(&live)) { Fail(); return; }
      value.hit = hit >> 24;
      if (!record_.Final(live, value)) Fail();
    } catch (...) { Error(); }
  }
 private:
  void Fail() noexcept { record_.Invalidate(); Inc(state.rejected); }
  void Error() noexcept { record_.Invalidate(); Inc(state.errors); }
  void SnapshotRow(const char* stage, const Snapshot& value, std::uint64_t ordinal) {
    REXLOG_INFO("collector-writer-snapshot: schema=1 id={} publication={} body_token={} query_id={} "
        "stage={} ordinal={} normal={} vtable={:08X} published_fraction={:08X} "
        "scratch_fraction={:08X} opaque_id={:08X} context={:08X} flags={:08X} owner={:08X} "
        "host_csr={:08X} guest_csr={:08X} native_backend={}",
        record_.invocation, record_.publication, record_.identity.body_token, record_.identity.origin.query_id,
        stage, ordinal, parent::HexWords(value.normal), value.vtable, value.published_fraction,
        value.scratch_fraction, value.opaque_id, value.context, value.flags, value.owner,
        value.controls.host, value.controls.guest, value.controls.native_backend);
  }
  void CallbackRow(const char* role, const Callback& cb) {
    REXLOG_INFO("collector-writer-callback: schema=1 id={} publication={} body_token={} query_id={} "
        "role={} ordinal={} caller={:08X} entry_sp={:08X} record={:08X} hit={:08X} target={:08X} entry_ctr={:08X} "
        "hit_normal={} hit_fraction={:08X} hit_opaque_id={:08X} "
        "scratch_seen={} publication_seen={} after_seen={} normal_return={} lost={} ultimate_register={:08X}",
        record_.invocation, record_.publication, record_.identity.body_token, record_.identity.origin.query_id,
        role, cb.ordinal, cb.caller, cb.entry_sp, cb.record, cb.hit_address, cb.entered_target, cb.entry_ctr,
        parent::HexWords(cb.hit.normal), cb.hit.fraction, cb.hit.opaque_id,
        cb.scratch_seen, cb.publication_seen, cb.after_seen, cb.normal_return, cb.lost, cb.ultimate_register);
  }
  void Publish(bool live) {
    const auto& id = record_.identity; const auto& o = id.origin; const auto& c = o.identity;
    const auto& f = record_.final;
    REXLOG_INFO("collector-writer-census: schema=1 id={} publication={} body_token={} query_id={} "
        "thread={:016X} core_entry={} child_visit={} object_visit={} iteration={} ticket={} "
        "core={:08X} state={:08X} object={:08X} core_vtable={:08X} core_type={:08X} object_vtable={:08X} "
        "query={:08X} cache={:08X} entry_sp={:08X} collector={:08X} callbacks={} normal_callbacks={} "
        "lost_callbacks={} scratch_writes={} publication_writes={} scratch_only={} no_scratch={} "
        "selections={} unknown_targets={} last_selected_target={:08X} last_callback={} last_scratch={} "
        "last_publication={} armed={} consumed_seen={} final_seen={} normal_return={} invalidated={} "
        "nested={} saturated={} identity_live={} qualified={} outcome={} query_normal={} query_point={} "
        "query_fraction={:08X} query_fraction_mirror={:08X} query_hit={:08X} query_link={:08X} "
        "query_flags={:08X} query_owner={:08X} result_r3={:08X} final_host_csr={:08X} "
        "final_guest_csr={:08X} final_native_backend={} stride={} "
        "contract=all_observed_FD0_entries_and_proven_E350_selections_not_arbitrary_writer_or_winner_proof",
        record_.invocation, record_.publication, id.body_token, o.query_id, c.thread, id.core_entry,
        o.child_visit, o.object_visit, c.iteration, c.ticket, c.component, c.state, c.object,
        c.vtable, c.type, c.object_vtable, o.query, o.cache, id.entry_sp, CollectorAddress(id),
        record_.callbacks, record_.normal_callbacks, record_.lost_callbacks, record_.scratch_writes,
        record_.publication_writes, record_.scratch_only, record_.no_scratch, record_.selections,
        record_.unknown_targets, record_.last_selected_target, record_.last_callback.ordinal,
        record_.last_scratch.ordinal, record_.last_publication.ordinal, record_.armed,
        record_.consumed_seen, record_.final_seen, record_.normal_return, record_.invalidated,
        record_.nested, record_.saturated, live, record_.Qualified(live), record_.Outcome(live),
        parent::HexWords(f.normal), parent::HexWords(f.point), f.fraction, f.fraction_mirror,
        f.hit, f.link, f.flags, f.owner, f.result, f.controls.host, f.controls.guest,
        f.controls.native_backend, REXCVAR_GET(collector_writer_census_stride));
    SnapshotRow("initial", record_.initial, 0);
    SnapshotRow("consumed", record_.consumed, 0);
    CallbackRow("last_callback", record_.last_callback);
    CallbackRow("last_scratch", record_.last_scratch);
    CallbackRow("last_publication", record_.last_publication);
    SnapshotRow("last_callback_before", record_.last_callback.before, record_.last_callback.ordinal);
    SnapshotRow("last_callback_after", record_.last_callback.after, record_.last_callback.ordinal);
    SnapshotRow("last_scratch_store", record_.last_scratch.scratch, record_.last_scratch.ordinal);
    SnapshotRow("last_scratch_after", record_.last_scratch.after, record_.last_scratch.ordinal);
    SnapshotRow("last_publication_store", record_.last_publication.publication, record_.last_publication.ordinal);
    SnapshotRow("last_publication_after", record_.last_publication.after, record_.last_publication.ordinal);
  }
  static void Summary() {
    REXLOG_INFO("collector-writer-summary: schema=1 entries={} admitted={} selected={} reserved={} "
        "published={} qualified={} invalid={} rejected={} unmatched={} errors={} suppressed={} "
        "skipped_sampling={} stride={} counter_saturated={} sampling=first8_then_body_mod_no_callback_sampling",
        state.entries, state.budget.admitted, state.budget.selected, state.budget.reserved,
        state.published, state.qualified, state.invalid, state.rejected, state.unmatched,
        state.errors, state.budget.suppressed, state.budget.skipped,
        REXCVAR_GET(collector_writer_census_stride), state.saturated);
  }
  Scope* previous_ = nullptr;
  parent::QueryScope* query_ = nullptr;
  Record record_{};
  std::uint64_t token_ = 0;
  bool enabled_ = false, publish_ = false;
};

class CallbackScope {
 public:
  explicit CallbackScope(const PPCContext& ctx) noexcept {
    if (!Enabled() || !state.current) return;
    FpGuard fp;
    previous_ = state.callback;
    if (previous_) previous_->Invalidate();
    owner_ = state.current;
    if (!owner_->Interested(ctx.r3.u32)) { owner_ = nullptr; return; }
    enabled_ = true; state.callback = this;
    ordinal_ = owner_->EnterCallback(ctx, callback_);
  }
  CallbackScope(const CallbackScope&) = delete;
  CallbackScope& operator=(const CallbackScope&) = delete;
  ~CallbackScope() {
    if (!enabled_) return;
    FpGuard fp;
    if (ordinal_ && !completed_) owner_->ExitCallback(ordinal_, callback_, nullptr);
    state.callback = previous_;
  }
  void Invalidate() noexcept { if (owner_) owner_->Invalidate(true); }
  // Read-only identity for a nested observer. The caller preserves FP state;
  // this never grants authority after the actual callback scope has retired.
  bool CopyObservation(Identity& id, Callback& callback) {
    if (!enabled_ || completed_ || !ordinal_ || !owner_ ||
        state.callback != this || state.current != owner_ || !owner_->Live(&id))
      return false;
    callback = callback_;
    return true;
  }
  void Complete(const PPCContext& ctx) noexcept {
    if (!enabled_) return;
    FpGuard fp;
    if (completed_) { owner_->Invalidate(); return; }
    completed_ = true;
    if (ordinal_) owner_->ExitCallback(ordinal_, callback_, &ctx);
  }
  void Store(bool publication, std::uint32_t sp, std::uint32_t collector,
             std::uint32_t fraction, std::uint32_t hit, std::uint32_t ultimate,
             std::uint32_t guest) noexcept {
    FpGuard fp;
    if (!owner_ || !ordinal_ || completed_ || state.current != owner_ || state.callback != this) {
      if (owner_) owner_->Invalidate();
      Inc(state.rejected); return;
    }
    owner_->Store(ordinal_, callback_, publication, sp, collector, fraction, hit, ultimate, guest, fp.saved);
  }
 private:
  Scope* owner_ = nullptr;
  CallbackScope* previous_ = nullptr;
  Callback callback_{};
  std::uint64_t ordinal_ = 0;
  bool enabled_ = false, completed_ = false;
};
inline void Arm(std::uint32_t sp, std::uint32_t query, std::uint32_t cache,
                std::uint32_t aggregate, std::uint32_t segment, std::uint32_t collector,
                std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->Arm(sp, query, cache, aggregate, segment, collector, guest);
  else Inc(state.unmatched);
}
inline void Selected(std::uint32_t sp, std::uint32_t collector, std::uint32_t record,
                     std::uint32_t hit, std::uint32_t target, std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->Selected(sp, collector, record, hit, target, guest);
  else Inc(state.unmatched);
}
inline void Scratch(std::uint32_t sp, std::uint32_t collector, std::uint32_t fraction,
                    std::uint32_t hit, std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.callback) state.callback->Store(false, sp, collector, fraction, hit, 0, guest);
  else if (state.current && state.current->Interested(collector)) { state.current->Invalidate(); Inc(state.unmatched); }
}
inline void Published(std::uint32_t sp, std::uint32_t collector, std::uint32_t fraction,
                      std::uint32_t hit, std::uint32_t ultimate, std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.callback) state.callback->Store(true, sp, collector, fraction, hit, ultimate, guest);
  else if (state.current && state.current->Interested(collector)) { state.current->Invalidate(); Inc(state.unmatched); }
}
inline void Consumed(std::uint32_t sp, std::uint32_t query, std::uint32_t cache,
                     std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->Consumed(sp, query, cache, guest);
  else Inc(state.unmatched);
}
} // namespace thps8::collector_writer::runtime
#endif
