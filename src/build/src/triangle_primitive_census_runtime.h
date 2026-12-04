#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "triangle_primitive_census.h"
#include "collision_query_census_runtime.h"

REXCVAR_DEFINE_BOOL(
    triangle_primitive_census, false, "Guest",
    "Observe bounded live triangle primitive IO; requires query and traversal "
    "censuses; no guest mutation, collector publication or replay")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(
    triangle_primitive_census_stride, 256, "Guest",
    "Capture first8 admitted primitives then invocation multiples of stride1..1024")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::triangle_primitive::runtime {
namespace parent = collision_query::runtime;
namespace traversal = collision_query::traversal::runtime;
using parent::FpGuard;
using parent::ReadOffset;
class Scope;
struct State {
  Scope *current = nullptr;
  Gate gate;
  Budget budget;
  std::uint64_t entries = 0, normal = 0, lost = 0, rejected = 0,
                unmatched = 0, errors = 0, inputs = 0, outputs = 0,
                qualified = 0, invalid = 0, nested = 0, published = 0;
  bool saturated = false;
};
inline thread_local State state;
inline bool Enabled() noexcept {
  return REXCVAR_GET(triangle_primitive_census) && parent::Enabled() &&
         traversal::Enabled();
}
inline void Inc(std::uint64_t &value) noexcept {
  collision_query::Increment(value, state.saturated);
}
inline Controls CaptureControls(std::uint32_t host, std::uint32_t guest) noexcept {
  bool native = false;
#if (defined(__x86_64__) || defined(_M_X64)) && defined(SIMDE_X86_SSE4_1_NATIVE) && !defined(__FAST_MATH__)
  native = true;
#endif
  return {host, guest, native};
}
inline bool ReadWords(std::uint32_t address, std::uint32_t offset, Words &words) {
  for (unsigned lane = 0; lane < words.size(); ++lane)
    if (!ReadOffset(address, offset + lane * 4, words[lane])) return false;
  return true;
}
inline bool ReadHit(std::uint32_t hit, Hit &value, std::uint32_t &depth) {
  // +20 is unrelated caller storage. The primitive's depth-zero index is +32.
  return ReadWords(hit, 0, value.normal) && ReadOffset(hit, 16, value.fraction) &&
         ReadOffset(hit, 32, value.index) && ReadOffset(hit, 64, depth);
}

class Scope {
 public:
  explicit Scope(const PPCContext &ctx) noexcept {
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
      frame_ = traversal::state.frame;
      Identity identity;
      if (!token_ || !ValidStride(REXCVAR_GET(triangle_primitive_census_stride)) ||
          !frame_ || !frame_->CopyTriangleIdentity(identity) ||
          !EntryMatches(identity, ctx.lr, ctx.ctr.u32, ctx.r1.u32,
                        ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                        ctx.r24.u32, ctx.r30.u32, ctx.r31.u32)) {
        Inc(state.rejected);
        return;
      }
      const auto decision = state.budget.Next(REXCVAR_GET(triangle_primitive_census_stride));
      state.saturated |= state.budget.saturated;
      if (!decision.invocation) {
        Inc(state.rejected);
        return;
      }
      if (!record_.Begin(identity, decision.invocation, decision.publication)) {
        Inc(state.rejected);
        return;
      }
      publish_ = decision.publication != 0;
      if (!publish_ && state.budget.suppressed == 1 && !suppression_reported_) {
        suppression_reported_ = true;
        REXLOG_INFO(
            "triangle-primitive-saturated: schema=1 limit=128 reserved={} "
            "published={} suppressed={} skipped_sampling={} stride={} "
            "sampling=first8_then_primitive_mod_stride "
            "contract=further_selected_primitive_rows_suppressed",
            state.budget.reserved, state.published, state.budget.suppressed,
            state.budget.skipped, REXCVAR_GET(triangle_primitive_census_stride));
      }
    } catch (...) {
      record_.Invalidate();
      Inc(state.errors);
    }
  }
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;
  ~Scope() {
    if (!enabled_) return;
    FpGuard fp;
    if (publish_) {
      bool live = false;
      try { live = Live(); }
      catch (...) { record_.Invalidate(); Inc(state.errors); }
      Inc(record_.normal_return ? state.normal : state.lost);
      if (record_.nested) Inc(state.nested);
      if (record_.Qualified(live)) Inc(state.qualified);
      else Inc(state.invalid);
      try { Publish(live); Inc(state.published); }
      catch (...) { Inc(state.errors); }
    }
    state.current = previous_;
    state.gate.Exit();
    state.saturated |= state.gate.saturated;
    if (!state.gate.depth && (state.entries <= 4 || state.entries % 120 == 0))
      try { Summary(); } catch (...) { Inc(state.errors); }
  }
  void Complete(const PPCContext &ctx) noexcept {
    if (!publish_) return;
    FpGuard fp;
    record_.Complete();  // Literal wrapper return, not collector publication.
    try {
      const auto &id = record_.identity;
      const auto entry_sp = id.frame_sp - 208;
      if (!Live() || ctx.lr != 0x8245E2DC || ctx.r1.u32 != entry_sp ||
          ctx.r3.u32 != entry_sp + 80 || ctx.r24.u32 != id.t ||
          ctx.r30.u32 != id.record || ctx.r31.u32 != id.collector)
        record_.Invalidate();
    } catch (...) { record_.Invalidate(); Inc(state.errors); }
  }
  void Before(std::uint32_t sp, std::uint32_t out, std::uint32_t segment,
              std::uint32_t child, std::uint32_t hit, std::uint32_t guest_csr) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Input input;
      Identity identity;
      input.controls = CaptureControls(fp.saved, guest_csr);
      bool live = Live() && SeamMatches(record_.identity, sp, out, segment, child, hit);
      if (live) {
        live = ReadWords(child, 16, input.vertices[0]) &&
               ReadWords(child, 32, input.vertices[1]) &&
               ReadWords(child, 48, input.vertices[2]) &&
               ReadWords(segment, 0, input.endpoints[0]) &&
               ReadWords(segment, 16, input.endpoints[1]) &&
               ReadHit(hit, input.initial, input.depth) && Live(&identity);
      }
      if (!live) { record_.Invalidate(); Inc(state.rejected); return; }
      const bool seen = record_.input_seen;
      if (!record_.CaptureInput(identity, input)) Inc(state.rejected);
      if (!seen && record_.input_seen) Inc(state.inputs);
    } catch (...) { record_.Invalidate(); Inc(state.errors); }
  }
  void After(std::uint32_t sp, std::uint32_t out, std::uint32_t segment,
             std::uint32_t child, std::uint32_t hit, std::uint32_t result,
             std::uint32_t predicate, std::uint32_t guest_csr) noexcept {
    if (!publish_) return;
    FpGuard fp;
    try {
      Output output;
      Identity identity;
      output.controls = CaptureControls(fp.saved, guest_csr);
      output.predicate = predicate;
      std::uint32_t stored = 0;
      bool live = Live() && SeamMatches(record_.identity, sp, out, segment, child, hit) &&
                  result == out && ReadOffset(out, 0, stored) &&
                  (stored >> 24) == (predicate & 255) &&
                  ReadHit(hit, output.result, output.depth) && Live(&identity);
      if (!live) { record_.Invalidate(); Inc(state.rejected); return; }
      const bool seen = record_.output_seen;
      if (!record_.CaptureOutput(identity, output)) Inc(state.rejected);
      if (!seen && record_.output_seen) Inc(state.outputs);
    } catch (...) { record_.Invalidate(); Inc(state.errors); }
  }

  // V306 copy-only handoff while this exact primitive scope is still alive.
  // The consumer owns its child-call latch; no latest-global result is exposed.
  // Failure does not alter V304 counters, admission or historical snapshots.
  bool CopyAcceptance(Record &copy, std::uint64_t &generation) noexcept {
    FpGuard fp;
    try {
      if (!publish_ || !record_.Qualified(Live())) return false;
      copy = record_;
      generation = token_;
      return true;
    } catch (...) { return false; }
  }

 private:
  bool Live(Identity *copy = nullptr) {
    Identity live;
    const bool matches = record_.begun && state.current == this && state.gate.Matches(token_) &&
           frame_ && traversal::state.frame == frame_ &&
           frame_->CopyTriangleIdentity(live) && live == record_.identity;
    if (matches && copy) *copy = live;
    return matches;
  }
  void Publish(bool live) {
    const auto &id = record_.identity;
    const auto &origin = id.origin;
    const auto &core = origin.identity;
    const auto &in = record_.input;
    const auto &out = record_.output;
    REXLOG_INFO(
        "triangle-primitive-census: schema=1 publication={} id={} thread={:016X} "
        "core_entry={} leaf_id={} frame_id={} parent_frame_id={} frame_depth={} "
        "chain_id={} query_id={} child_visit={} object_visit={} iteration={} ticket={} "
        "core={:08X} state={:08X} object={:08X} core_vtable={:08X} core_type={:08X} "
        "object_vtable={:08X} query={:08X} cache={:08X} frame_sp={:08X} t={:08X} "
        "k={:08X} record={:08X} leaf={:08X} child={:08X} collector={:08X} metadata={:08X} "
        "resource16={:08X} resource20={:08X} stride={} input_seen={} output_seen={} "
        "normal_return={} invalidated={} nested={} identity_live={} qualified={} outcome={} "
        "v0={} v1={} v2={} start={} end={} normal_before={} fraction_before={:08X} "
        "index_before={:08X} depth_before={:08X} host_csr_before={:08X} guest_csr_before={:08X} "
        "native_backend_before={} normal_after={} fraction_after={:08X} index_after={:08X} "
        "depth_after={:08X} predicate={:08X} host_csr_after={:08X} guest_csr_after={:08X} "
        "native_backend_after={} contract=raw_primitive_io_not_collector_publication_or_query_replay",
        record_.publication, record_.invocation, core.thread, id.core_entry, id.leaf_id,
        id.frame_id, id.parent_frame_id, id.frame_depth, id.chain_id, origin.query_id,
        origin.child_visit, origin.object_visit, core.iteration, core.ticket, core.component,
        core.state, core.object, core.vtable, core.type, core.object_vtable, origin.query,
        origin.cache, id.frame_sp, id.t, id.k, id.record, id.leaf, id.child, id.collector,
        id.metadata, id.resource16, id.resource20, REXCVAR_GET(triangle_primitive_census_stride),
        record_.input_seen, record_.output_seen, record_.normal_return, record_.invalidated,
        record_.nested, live, record_.Qualified(live), record_.Outcome(live),
        parent::HexWords(in.vertices[0]), parent::HexWords(in.vertices[1]),
        parent::HexWords(in.vertices[2]), parent::HexWords(in.endpoints[0]),
        parent::HexWords(in.endpoints[1]), parent::HexWords(in.initial.normal),
        in.initial.fraction, in.initial.index, in.depth, in.controls.host, in.controls.guest,
        in.controls.native_backend, parent::HexWords(out.result.normal), out.result.fraction,
        out.result.index, out.depth, out.predicate, out.controls.host, out.controls.guest,
        out.controls.native_backend);
  }
  static void Summary() {
    REXLOG_INFO(
        "triangle-primitive-summary: schema=1 entries={} admitted={} normal={} lost={} "
        "rejected={} unmatched={} errors={} inputs={} outputs={} qualified={} invalid={} "
        "nested={} skipped_sampling={} selected={} reserved={} published={} suppressed={} "
        "stride={} counter_saturated={} sampling=first8_then_primitive_mod_stride",
        state.entries, state.budget.admitted, state.normal, state.lost, state.rejected,
        state.unmatched, state.errors, state.inputs, state.outputs, state.qualified,
        state.invalid, state.nested, state.budget.skipped, state.budget.selected,
        state.budget.reserved, state.published, state.budget.suppressed,
        REXCVAR_GET(triangle_primitive_census_stride), state.saturated);
  }
  inline static thread_local bool suppression_reported_ = false;
  Scope *previous_ = nullptr;
  traversal::FrameScope *frame_ = nullptr;
  Record record_;
  std::uint64_t token_ = 0;
  bool enabled_ = false, publish_ = false;
};

inline void Before(std::uint32_t sp, std::uint32_t out, std::uint32_t segment,
                   std::uint32_t child, std::uint32_t hit, std::uint32_t guest_csr) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->Before(sp, out, segment, child, hit, guest_csr);
  else Inc(state.unmatched);
}
inline void After(std::uint32_t sp, std::uint32_t out, std::uint32_t segment,
                  std::uint32_t child, std::uint32_t hit, std::uint32_t result,
                  std::uint32_t predicate, std::uint32_t guest_csr) noexcept {
  if (!Enabled()) return;
  if (state.current) state.current->After(sp, out, segment, child, hit, result, predicate, guest_csr);
  else Inc(state.unmatched);
}
} // namespace thps8::triangle_primitive::runtime
#endif
