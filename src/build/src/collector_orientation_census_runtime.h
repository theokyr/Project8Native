#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "collector_orientation_census.h"
#include "collector_writer_census_runtime.h"

REXCVAR_DEFINE_BOOL(collector_orientation_census, false, "Guest",
    "Copy natural FD0 type and actual orientation comparison; no return override")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(collector_orientation_census_stride, 256, "Guest",
    "First8 live sampled-writer callbacks then callback modulo stride1..1024; max128 rows")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::collector_orientation::runtime {
namespace parent = collector_writer::runtime;
using parent::FpGuard;
using parent::ReadOffset;
using parent::ReadWords;
using parent::ReadSnapshot;
using parent::CaptureControls;
class Scope;
struct State {
  Scope* current = nullptr;
  Gate gate;
  Budget budget;
  std::uint64_t entries = 0, published = 0, qualified = 0, invalid = 0,
                normal = 0, lost = 0, types = 0, decisions = 0, less = 0,
                rejected = 0, unmatched = 0, errors = 0;
  bool saturated = false, suppression_reported = false;
};
inline thread_local State state;
inline bool Enabled() noexcept {
  return REXCVAR_GET(collector_orientation_census) && parent::Enabled();
}
inline void Inc(std::uint64_t& value) noexcept {
  collision_query::Increment(value, state.saturated);
}
inline std::array<std::uint32_t, 7> Fields(const Snapshot& s) noexcept {
  return {s.vtable, s.published_fraction, s.scratch_fraction, s.opaque_id, s.context, s.flags, s.owner};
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
      owner_ = parent::state.current; callback_ = parent::state.callback;
      Identity id; Callback cb; Words context{};
      id.token = token_;
      if (!token_ || !ValidStride(REXCVAR_GET(collector_orientation_census_stride)) ||
          !owner_ || !callback_ || !callback_->CopyObservation(id.parent, cb)) {
        Inc(state.rejected); return;
      }
      id.callback_ordinal = cb.ordinal;
      if (!ValidIdentity(id, cb) || ctx.lr != cb.caller || ctx.r1.u32 != cb.entry_sp ||
          ctx.r3.u32 != collector_writer::CollectorAddress(id.parent) ||
          ctx.r4.u32 != cb.record || ctx.r5.u32 != cb.hit_address ||
          !ReadWords(cb.record, 0, context)) { Inc(state.rejected); return; }
      const auto decision = state.budget.Next(REXCVAR_GET(collector_orientation_census_stride));
      state.saturated |= state.budget.saturated;
      if (!decision.invocation || !record_.Begin(id, cb, context, decision.invocation, decision.publication)) {
        record_.Invalidate(); Inc(state.rejected); return;
      }
      publish_ = decision.publication != 0;
      if (!Live()) { record_.Invalidate(); Inc(state.rejected); return; }
      if (state.budget.suppressed && !state.suppression_reported) {
        state.suppression_reported = true;
        REXLOG_INFO("collector-orientation-saturated: schema=1 limit=128 reserved={} published={} suppressed={}",
                    state.budget.reserved, state.published, state.budget.suppressed);
      }
    } catch (...) { Error(); }
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;
  ~Scope() {
    if (!enabled_) return;
    FpGuard fp;
    if (publish_) {
      bool live = false;
      // Writer's normal-return check has now run, but its CallbackScope and
      // query owner still live. Never call its completed callback accessor.
      try { live = Live(nullptr, false); } catch (...) { Error(); }
      Inc(record_.normal_return ? state.normal : state.lost);
      Inc(record_.Qualified(live) ? state.qualified : state.invalid);
      try { Publish(live); Inc(state.published); } catch (...) { Inc(state.errors); }
    }
    state.current = previous_; state.gate.Exit(); state.saturated |= state.gate.saturated;
    if (!state.gate.depth && (state.entries <= 4 || state.entries % 120 == 0))
      try { Summary(); } catch (...) { Inc(state.errors); }
  }
  void Type(std::uint32_t sp, std::uint32_t collector, std::uint32_t fraction,
            std::uint32_t hit, std::uint32_t context, std::uint32_t type,
            std::uint32_t guest) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Identity live;
      if (!Seam(live, sp, collector, fraction, hit) || context != record_.entry.record ||
          !record_.Type(live, type, CaptureControls(fp.saved, guest))) { Fail(); return; }
      Inc(state.types);
    } catch (...) { Error(); }
  }
  void Decision(std::uint32_t sp, std::uint32_t collector, std::uint32_t fraction,
                std::uint32_t hit, std::uint64_t dot, std::uint64_t threshold,
                std::uint32_t cr6, std::uint32_t guest) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Identity live;
      if (!Seam(live, sp, collector, fraction, hit) ||
          !record_.Decision(live, {dot, threshold, cr6, CaptureControls(fp.saved, guest)})) {
        Fail(); return;
      }
      Inc(state.decisions); if (record_.Less()) Inc(state.less);
    } catch (...) { Error(); }
  }
  void Store(bool publication, std::uint32_t sp, std::uint32_t collector,
             std::uint32_t fraction, std::uint32_t hit, std::uint32_t ultimate,
             std::uint32_t guest) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Identity live; Snapshot value;
      if (!Seam(live, sp, collector, fraction, hit) ||
          !ReadSnapshot(collector, value, fp.saved, guest) || !Live(&live)) { Fail(); return; }
      if (!(publication ? record_.Published(live, value, ultimate) : record_.Scratch(live, value))) Fail();
    } catch (...) { Error(); }
  }
  void Complete(const PPCContext& ctx) noexcept {
    if (!publish_) return;
    FpGuard fp;
    record_.Complete();
    try {
      Identity live; Snapshot value;
      if (!Live(&live) || ctx.lr != record_.entry.caller || ctx.r1.u32 != record_.entry.entry_sp ||
          !ReadSnapshot(collector_writer::CollectorAddress(live.parent), value, fp.saved, ctx.fpscr.csr) ||
          !Live(&live) || !record_.After(live, value)) Fail();
    } catch (...) { Error(); }
  }
 private:
  bool Live(Identity* copy = nullptr, bool require_callback = true) {
    collector_writer::Identity parent_id; Callback cb;
    bool live = record_.begun && !record_.invalidated && state.current == this &&
        state.gate.Matches(token_) && owner_ && callback_ && parent::state.current == owner_ &&
        parent::state.callback == callback_ && owner_->Live(&parent_id) && parent_id == record_.identity.parent;
    if (live && require_callback)
      live = callback_->CopyObservation(parent_id, cb) && parent_id == record_.identity.parent &&
             cb.ordinal == record_.identity.callback_ordinal && cb.caller == record_.entry.caller &&
             cb.entry_sp == record_.entry.entry_sp && cb.record == record_.entry.record &&
             cb.hit_address == record_.entry.hit_address && cb.entered_target == record_.entry.entered_target;
    if (live && copy) *copy = record_.identity;
    return live;
  }
  bool Seam(Identity& live, std::uint32_t sp, std::uint32_t collector,
            std::uint32_t fraction, std::uint32_t hit) {
    return Live(&live) && collector_writer::StoreMatches(live.parent, record_.entry, sp, collector, fraction, hit);
  }
  void Fail() noexcept { record_.Invalidate(); Inc(state.rejected); }
  void Error() noexcept { record_.Invalidate(); Inc(state.errors); }
  void Publish(bool live) {
    const auto& id = record_.identity; const auto& p = id.parent;
    const auto& o = p.origin; const auto& c = o.identity; const auto& cb = record_.entry;
    const auto& d = record_.comparison;
    REXLOG_INFO("collector-orientation-census: schema=1 id={} publication={} token={} "
        "writer_body_token={} callback_ordinal={} thread={:016X} core_entry={} query_id={} "
        "child_visit={} object_visit={} iteration={} ticket={} core={:08X} state={:08X} object={:08X} "
        "core_vtable={:08X} core_type={:08X} object_vtable={:08X} query={:08X} cache={:08X} "
        "query_entry_sp={:08X} collector={:08X} callback_sp={:08X} caller={:08X} "
        "record={:08X} hit={:08X} entered_target={:08X} entry_ctr={:08X} context_words={} "
        "hit_normal={} hit_fraction={:08X} hit_opaque_id={:08X} scratch_seen={} type_seen={} "
        "type={:08X} decision_seen={} dot_f64={:016X} threshold_f64={:016X} cr6={:08X} comparison_lt={} "
        "publication_seen={} ultimate={:08X} normal_return={} after_seen={} invalidated={} nested={} "
        "identity_live={} qualified={} outcome={} before_normal={} before_fields={} "
        "scratch_normal={} scratch_fields={} published_normal={} published_fields={} after_normal={} after_fields={} "
        "before_host_csr={:08X} before_guest_csr={:08X} before_native_backend={} "
        "type_host_csr={:08X} type_guest_csr={:08X} type_native_backend={} "
        "decision_host_csr={:08X} decision_guest_csr={:08X} decision_native_backend={} "
        "scratch_host_csr={:08X} scratch_guest_csr={:08X} scratch_native_backend={} "
        "published_host_csr={:08X} published_guest_csr={:08X} published_native_backend={} "
        "after_host_csr={:08X} after_guest_csr={:08X} after_native_backend={} stride={} "
        "contract=sampled_live_writer_callback_actual_type_and_fcmpu_not_normal_or_world_oracle",
        record_.invocation, record_.publication, id.token, p.body_token, id.callback_ordinal,
        c.thread, p.core_entry, o.query_id, o.child_visit, o.object_visit, c.iteration, c.ticket,
        c.component, c.state, c.object, c.vtable, c.type, c.object_vtable, o.query, o.cache,
        p.entry_sp, collector_writer::CollectorAddress(p), cb.entry_sp, cb.caller, cb.record,
        cb.hit_address, cb.entered_target, cb.entry_ctr, collision_query::runtime::HexWords(record_.context_words),
        collision_query::runtime::HexWords(cb.hit.normal), cb.hit.fraction, cb.hit.opaque_id,
        record_.scratch_seen, record_.type_seen, record_.type, record_.decision_seen,
        d.dot_f64, d.threshold_f64, d.cr6, record_.Less(), record_.publication_seen, record_.ultimate,
        record_.normal_return, record_.after_seen, record_.invalidated, record_.nested,
        live, record_.Qualified(live), record_.Outcome(live),
        collision_query::runtime::HexWords(cb.before.normal), collision_query::runtime::HexWords(Fields(cb.before)),
        collision_query::runtime::HexWords(record_.scratch.normal), collision_query::runtime::HexWords(Fields(record_.scratch)),
        collision_query::runtime::HexWords(record_.published.normal), collision_query::runtime::HexWords(Fields(record_.published)),
        collision_query::runtime::HexWords(record_.after.normal), collision_query::runtime::HexWords(Fields(record_.after)),
        cb.before.controls.host, cb.before.controls.guest, cb.before.controls.native_backend,
        record_.type_controls.host, record_.type_controls.guest, record_.type_controls.native_backend,
        d.controls.host, d.controls.guest, d.controls.native_backend,
        record_.scratch.controls.host, record_.scratch.controls.guest, record_.scratch.controls.native_backend,
        record_.published.controls.host, record_.published.controls.guest, record_.published.controls.native_backend,
        record_.after.controls.host, record_.after.controls.guest, record_.after.controls.native_backend,
        REXCVAR_GET(collector_orientation_census_stride));
  }
  static void Summary() {
    REXLOG_INFO("collector-orientation-summary: schema=1 entries={} admitted={} selected={} reserved={} "
        "published={} qualified={} invalid={} normal={} lost={} types={} decisions={} less={} "
        "rejected={} unmatched={} errors={} suppressed={} skipped_sampling={} stride={} counter_saturated={} "
        "sampling=first8_then_matching_writer_callback_mod_parent_query_sample_intersection",
        state.entries, state.budget.admitted, state.budget.selected, state.budget.reserved,
        state.published, state.qualified, state.invalid, state.normal, state.lost, state.types,
        state.decisions, state.less, state.rejected, state.unmatched, state.errors,
        state.budget.suppressed, state.budget.skipped, REXCVAR_GET(collector_orientation_census_stride), state.saturated);
  }
  Scope* previous_ = nullptr;
  parent::Scope* owner_ = nullptr;
  parent::CallbackScope* callback_ = nullptr;
  Record record_{};
  std::uint64_t token_ = 0;
  bool enabled_ = false, publish_ = false;
};
inline void Type(std::uint32_t sp, std::uint32_t collector, std::uint32_t fraction,
                 std::uint32_t hit, std::uint32_t context, std::uint32_t type,
                 std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->Type(sp, collector, fraction, hit, context, type, guest);
  else Inc(state.unmatched);
}
inline void Decision(std::uint32_t sp, std::uint32_t collector, std::uint32_t fraction,
                     std::uint32_t hit, std::uint64_t dot, std::uint64_t threshold,
                     std::uint32_t cr6, std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->Decision(sp, collector, fraction, hit, dot, threshold, cr6, guest);
  else Inc(state.unmatched);
}
inline void Scratch(std::uint32_t sp, std::uint32_t collector, std::uint32_t fraction,
                    std::uint32_t hit, std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->Store(false, sp, collector, fraction, hit, 0, guest);
  else Inc(state.unmatched);
}
inline void Published(std::uint32_t sp, std::uint32_t collector, std::uint32_t fraction,
                      std::uint32_t hit, std::uint32_t ultimate, std::uint32_t guest) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->Store(true, sp, collector, fraction, hit, ultimate, guest);
  else Inc(state.unmatched);
}
} // namespace thps8::collector_orientation::runtime
#endif
