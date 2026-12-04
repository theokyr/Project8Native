#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "collision_query_census.h"
#include "triangle_primitive_census.h"
#include "core_displacement_census_runtime.h"
#include <string>

REXCVAR_DEFINE_BOOL(
    collision_query_census, false, "Guest",
    "Observe bounded state0 E5048 query inputs and selected dependencies; "
    "requires core probe or fixed delta, pacing and phase probe; no replay")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(
    collision_query_census_stride, 8, "Guest",
    "Observe first8 admitted queries then query multiples of stride1..1024")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::collision_query::runtime {
namespace core = core_clock::runtime;
using FpGuard = displacement::runtime::HostFpGuard;
class ChildScope;
class QueryScope;
class ShapeScope;
struct State {
  ChildScope *child = nullptr;
  QueryScope *query = nullptr;
  ShapeScope *shape = nullptr;
  ObjectVisit object_visit;
  unsigned child_depth = 0, query_depth = 0, body_depth = 0, shape_depth = 0;
  std::uint64_t child_entries = 0, child_admitted = 0, query_entries = 0,
                admitted = 0, normal = 0, lost = 0, rejected = 0, unmatched = 0,
                errors = 0, input_captured = 0, identity_invalid = 0,
                raw_selected = 0, shape_selected = 0, skipped_sampling = 0;
  displacement::Budget budget;
  bool saturated = false;
};
inline thread_local State state;
inline void Inc(std::uint64_t &value) noexcept {
  Increment(value, state.saturated);
}
inline bool Enabled() noexcept { return REXCVAR_GET(collision_query_census); }
class ObjectVisitScope {
public:
  ObjectVisitScope(std::uint64_t caller, std::uint32_t object) noexcept
      : enabled_(Enabled()) {
    if (enabled_) {
      state.object_visit.Enter(caller, object);
      state.saturated |= state.object_visit.saturated;
    }
  }
  ~ObjectVisitScope() {
    if (enabled_) {
      state.object_visit.Exit();
      state.saturated |= state.object_visit.saturated;
    }
  }

private:
  bool enabled_;
};
inline bool ReadOffset(std::uint32_t address, std::uint32_t offset,
                       std::uint32_t &value) {
  return address && address <= UINT32_MAX - offset &&
         core::Read(address + offset, value);
}
inline std::string Hex(std::uint32_t value) {
  std::string result(8, '0');
  constexpr char digits[] = "0123456789ABCDEF";
  for (unsigned i = 0; i < 8; ++i)
    result[7 - i] = digits[(value >> (4 * i)) & 15];
  return result;
}
template <std::size_t N>
inline std::string HexWords(const std::array<std::uint32_t, N> &values) {
  std::string result;
  for (auto value : values) {
    if (!result.empty())
      result += ',';
    result += Hex(value);
  }
  return result;
}
inline std::string ShapeWords(const Targets<Target> &targets) {
  std::string result;
  for (auto value : targets.values) {
    if (!result.empty())
      result += ',';
    result +=
        Hex(value.object) + ':' + Hex(value.vtable) + ':' + Hex(value.target);
  }
  return result;
}

class ChildScope {
public:
  ChildScope(std::uint64_t caller, std::uint32_t component) noexcept {
    if (!Enabled())
      return;
    enabled_ = true;
    FpGuard fp;
    ++state.child_depth;
    Inc(state.child_entries);
    if (state.child)
      state.child->valid_ = false;
    try {
      core_clock::Identity live;
      core_scope_ = core::state.current;
      if (!displacement::ValidStride(
              REXCVAR_GET(collision_query_census_stride)) ||
          !CoreEntryMatches(core::state.entries, core::state.entries) ||
          !core_scope_ || !core_scope_->CopyIdentity(identity_) ||
          identity_.component != component ||
          !core::CaptureIdentity(component, live) ||
          !displacement::ChildAdmitted(
              caller, state.child_depth, identity_, live,
              main_iteration_phase::IsObjectUpdatePhase()) ||
          !state.object_visit.Matches(state.object_visit.generation,
                                      identity_.object)) {
        Inc(state.rejected);
        return;
      }
      valid_ = true;
      object_visit_ = state.object_visit.generation;
      core_entry_ = core::state.entries;
      Inc(state.child_admitted);
      visit_ = state.child_admitted;
      state.child = this;
    } catch (...) {
      Inc(state.errors);
    }
  }
  ~ChildScope() {
    if (!enabled_)
      return;
    if (state.child == this)
      state.child = nullptr;
    --state.child_depth;
  }
  bool Live() {
    core_clock::Identity expected, live;
    return valid_ && state.child == this && state.child_depth == 1 &&
           CoreEntryMatches(core_entry_, core::state.entries) &&
           state.object_visit.Matches(object_visit_, identity_.object) &&
           core::state.current == core_scope_ &&
           core_scope_->CopyIdentity(expected) && expected == identity_ &&
           main_iteration_phase::IsObjectUpdatePhase() &&
           core::CaptureIdentity(identity_.component, live) &&
           live == identity_;
  }
  core_clock::Identity identity_{};
  std::uint64_t visit_ = 0, object_visit_ = 0;

private:
  core::Scope *core_scope_ = nullptr;
  std::uint64_t core_entry_ = 0;
  bool enabled_ = false, valid_ = false;
};

class QueryScope {
public:
  QueryScope(std::uint64_t caller, std::uint32_t component) noexcept {
    if (!Enabled())
      return;
    enabled_ = true;
    FpGuard fp;
    ++state.query_depth;
    Inc(state.query_entries);
    if (state.query)
      state.query->life_.Invalidate();
    try {
      child_ = state.child;
      if (state.query_depth != 1 || !QueryCaller(caller) || !child_ ||
          !child_->Live() || !QueryAddress(component) ||
          component != child_->identity_.component) {
        Inc(state.rejected);
        return;
      }
      identity_ = child_->identity_;
      query_ = component + 192;
      origin_ = std::uint32_t(caller);
      visit_ = child_->visit_;
      object_visit_ = child_->object_visit_;
      Inc(state.admitted);
      id_ = state.admitted;
      eligible_ = true;
      state.query = this;
    } catch (...) {
      Inc(state.errors);
    }
  }
  ~QueryScope() {
    if (!enabled_)
      return;
    FpGuard fp;
    if (eligible_) {
      if (life_.returned)
        Inc(state.normal);
      else
        Inc(state.lost);
      bool identity_valid = false, current_state_valid = false;
      std::uint32_t current_state = 0;
      try {
        identity_valid = Live();
        if (identity_valid)
          current_state_valid = ReadOffset(identity_.state, 24, current_state);
      } catch (...) {
        Inc(state.errors);
      }
      if (!identity_valid)
        Inc(state.identity_invalid);
      try {
        Publish(identity_valid, current_state_valid, current_state);
      } catch (...) {
        Inc(state.errors);
      }
      state.query = nullptr;
    }
    --state.query_depth;
    if (!state.query_depth &&
        (state.query_entries <= 4 || state.query_entries % 120 == 0)) {
      try {
        Summary();
      } catch (...) {
        Inc(state.errors);
      }
    }
  }
  void Complete(std::uint32_t result) noexcept {
    if (eligible_)
      life_.Complete(result);
  }
  bool Live() {
    return eligible_ && !life_.invalidated && state.query == this &&
           state.query_depth == 1 && state.child == child_ &&
           child_->visit_ == visit_ && child_->Live() &&
           child_->identity_ == identity_;
  }
  bool BodyLive() {
    std::uint32_t cache = 0;
    return Live() && body_active_ && state.body_depth == 1 && life_.input &&
           ReadOffset(query_, 212, cache) && cache == cache_;
  }
  bool CopyTraversalOrigin(TraversalOrigin &result) {
    if (!BodyLive())
      return false;
    result = {identity_, id_, visit_, object_visit_, query_, cache_};
    return true;
  }
  void Invalidate() noexcept { life_.Invalidate(); }
  void Inputs(std::uint64_t caller, std::uint32_t query) noexcept {
    FpGuard fp;
    try {
      if (!Live() || state.body_depth != 1 || caller != 0x820E50A8 ||
          query != query_ || life_.input) {
        Invalidate();
        Inc(state.rejected);
        return;
      }
      for (unsigned lane = 0; lane < 4; ++lane)
        if (!ReadOffset(query_, lane * 4, start_[lane]) ||
            !ReadOffset(query_, 16 + lane * 4, end_[lane])) {
          Inc(state.rejected);
          return;
        }
      if (!ReadOffset(query_, 32, callback_) ||
          !ReadOffset(query_, 212, cache_)) {
        Inc(state.rejected);
        return;
      }
      life_.input = true;
      body_active_ = true;
      Inc(state.input_captured);
    } catch (...) {
      Invalidate();
      Inc(state.errors);
    }
  }
  void Raw(std::uint32_t query, std::uint32_t target) noexcept {
    FpGuard fp;
    try {
      if (!BodyLive() || query != query_ || !target) {
        Invalidate();
        Inc(state.rejected);
        return;
      }
      raw_.Add(target);
      Inc(state.raw_selected);
      state.saturated |= raw_.saturated;
    } catch (...) {
      Invalidate();
      Inc(state.errors);
    }
  }
  void Shape(Target target) noexcept {
    shapes_.Add(target);
    Inc(state.shape_selected);
    state.saturated |= shapes_.saturated;
  }
  std::uint32_t query_ = 0, cache_ = 0;
  bool body_active_ = false;

private:
  void Publish(bool identity_valid, bool current_state_valid,
               std::uint32_t current_state) {
    const auto stride = REXCVAR_GET(collision_query_census_stride);
    if (!displacement::SelectedPair(id_, stride)) {
      Inc(state.skipped_sampling);
      return;
    }
    const auto decision = state.budget.Next();
    if (state.budget.suppressed == UINT64_MAX)
      state.saturated = true;
    if (decision == displacement::Budget::Decision::Saturated) {
      REXLOG_INFO("collision-query-census-saturated: schema=1 limit=256 "
                  "published={} suppressed={} stride={} skipped_sampling={} "
                  "contract=further_selected_query_records_suppressed",
                  state.budget.published, state.budget.suppressed, stride,
                  state.skipped_sampling);
      return;
    }
    if (decision != displacement::Budget::Decision::Publish)
      return;
    REXLOG_INFO(
        "collision-query-census: schema=1 publication={} query_id={} "
        "child_visit={} object_visit={} iteration={} ticket={} core={:08X} "
        "object={:08X} "
        "query={:08X} origin_lr={:08X} stride={} skipped_sampling={} "
        "sampling=first8_then_query_mod_stride input_valid={} start_bits={} "
        "end_bits={} callback_initial={:08X} cache={:08X} normal_return={} "
        "identity_valid={} result_r3={:08X} current_state_valid={} "
        "current_state={} raw_selected={} raw_stored={} raw_overflow={} "
        "raw_targets={} shape_selected={} shape_stored={} shape_overflow={} "
        "shape_targets={} outcome={} counter_saturated={} "
        "contract=selected_dependencies_not_callback_or_motion_completion",
        state.budget.published, id_, visit_, object_visit_, identity_.iteration,
        identity_.ticket, identity_.component, identity_.object, query_,
        origin_, stride, state.skipped_sampling, life_.input, HexWords(start_),
        HexWords(end_), callback_, cache_, life_.returned, identity_valid,
        life_.result, current_state_valid, current_state, raw_.selected,
        raw_.stored, raw_.overflow, HexWords(raw_.values), shapes_.selected,
        shapes_.stored, shapes_.overflow, ShapeWords(shapes_),
        life_.Outcome(identity_valid), state.saturated);
  }
  static void Summary() {
    REXLOG_INFO("collision-query-census-summary: schema=1 child_entries={} "
                "child_admitted={} query_entries={} admitted={} normal={} "
                "lost={} rejected={} unmatched={} errors={} input_captured={} "
                "identity_invalid={} raw_selected={} shape_selected={} "
                "published={} suppressed={} skipped_sampling={} stride={} "
                "counter_saturated={} sampling=first8_then_query_mod_stride",
                state.child_entries, state.child_admitted, state.query_entries,
                state.admitted, state.normal, state.lost, state.rejected,
                state.unmatched, state.errors, state.input_captured,
                state.identity_invalid, state.raw_selected,
                state.shape_selected, state.budget.published,
                state.budget.suppressed, state.skipped_sampling,
                REXCVAR_GET(collision_query_census_stride), state.saturated);
  }
  ChildScope *child_ = nullptr;
  core_clock::Identity identity_{};
  Lifecycle life_;
  Words start_{}, end_{};
  Targets<std::uint32_t> raw_;
  Targets<Target> shapes_;
  std::uint64_t id_ = 0, visit_ = 0, object_visit_ = 0;
  std::uint32_t origin_ = 0, callback_ = 0;
  bool enabled_ = false, eligible_ = false;
};

class BodyScope {
public:
  BodyScope(std::uint64_t caller, std::uint32_t query) noexcept {
    if (!Enabled())
      return;
    enabled_ = true;
    ++state.body_depth;
    owner_ = state.query;
    if (owner_)
      owner_->Inputs(caller, query);
    else
      Inc(state.unmatched);
  }
  ~BodyScope() {
    if (!enabled_)
      return;
    if (owner_)
      owner_->body_active_ = false;
    --state.body_depth;
  }

private:
  QueryScope *owner_ = nullptr;
  bool enabled_ = false;
};

class ShapeScope {
public:
  // Optional V301 reader. Failure here never changes V299 admission/counters.
  bool TraversalLive(const TraversalOrigin &origin) {
    TraversalOrigin live;
    std::uint32_t aggregate = 0;
    return valid_ && state.shape == this && state.shape_depth == 1 &&
           state.query == owner_ && owner_->CopyTraversalOrigin(live) &&
           live == origin && ReadOffset(owner_->cache_, 48, aggregate) &&
           aggregate == aggregate_;
  }
  bool CopyTraversalOrigin(const PPCContext &ctx, TraversalOrigin &origin) {
    std::uint32_t candidate = 0, leaf = 0, vtable = 0;
    return owner_ && owner_->CopyTraversalOrigin(origin) &&
           TraversalLive(origin) && ctx.lr == 0x8248D838 &&
           ctx.ctr.u32 == 0x82458198 && ctx.r1.u32 == stack_ - 192 &&
           ctx.r4.u32 == stack_ - 112 && ctx.r6.u32 == collector_ &&
           ReadOffset(ctx.r31.u32, 0, candidate) && candidate == ctx.r5.u32 &&
           ReadOffset(candidate, 0, leaf) && leaf == ctx.r3.u32 &&
           ReadOffset(leaf, 0, vtable) && vtable == 0x82037C98;
  }
  ShapeScope(const PPCContext &ctx) noexcept {
    if (!Enabled())
      return;
    enabled_ = true;
    FpGuard fp;
    ++state.shape_depth;
    if (state.shape)
      state.shape->valid_ = false;
    try {
      owner_ = state.query;
      std::uint32_t aggregate = 0;
      if (state.shape_depth != 1 || !owner_ || !owner_->BodyLive() ||
          ctx.r31.u32 != owner_->query_ || ctx.r30.u32 != owner_->cache_ ||
          !ShapeArguments(ctx.lr, ctx.r1.u32, ctx.r4.u32, ctx.r5.u32) ||
          !ReadOffset(owner_->cache_, 48, aggregate) ||
          ctx.r3.u32 != aggregate) {
        if (owner_) {
          owner_->Invalidate();
          Inc(state.rejected);
        } else
          Inc(state.unmatched);
        return;
      }
      aggregate_ = aggregate;
      stack_ = ctx.r1.u32;
      collector_ = ctx.r5.u32;
      valid_ = true;
      state.shape = this;
    } catch (...) {
      if (owner_)
        owner_->Invalidate();
      Inc(state.errors);
    }
  }
  ~ShapeScope() {
    if (!enabled_)
      return;
    if (state.shape == this)
      state.shape = nullptr;
    --state.shape_depth;
  }
  void Selected(std::uint32_t object, std::uint32_t segment,
                std::uint32_t candidate, std::uint32_t collector,
                std::uint32_t target) noexcept {
    FpGuard fp;
    try {
      std::uint32_t aggregate = 0, candidate_object = 0, vtable = 0;
      if (!valid_ || state.shape != this || state.shape_depth != 1 ||
          state.query != owner_ || !owner_->BodyLive() ||
          !ReadOffset(owner_->cache_, 48, aggregate) ||
          aggregate != aggregate_ || segment != stack_ - 112 ||
          collector != collector_ || !target ||
          !ReadOffset(candidate, 0, candidate_object) ||
          candidate_object != object || !ReadOffset(object, 0, vtable)) {
        valid_ = false;
        owner_->Invalidate();
        Inc(state.rejected);
        return;
      }
      // r11 is the already-loaded dispatch authority. A later vtable read is
      // telemetry only: never replace/rederive the target from that snapshot.
      owner_->Shape({object, vtable, target});
    } catch (...) {
      valid_ = false;
      owner_->Invalidate();
      Inc(state.errors);
    }
  }

private:
  QueryScope *owner_ = nullptr;
  std::uint32_t aggregate_ = 0, stack_ = 0, collector_ = 0;
  bool enabled_ = false, valid_ = false;
};
inline void RawSelected(std::uint32_t query, std::uint32_t target) noexcept {
  if (!Enabled())
    return;
  if (state.query)
    state.query->Raw(query, target);
  else
    Inc(state.unmatched);
}
inline void ShapeSelected(std::uint32_t object, std::uint32_t segment,
                          std::uint32_t candidate, std::uint32_t collector,
                          std::uint32_t target) noexcept {
  if (!Enabled())
    return;
  if (state.shape)
    state.shape->Selected(object, segment, candidate, collector, target);
  else {
    if (state.query)
      state.query->Invalidate();
    Inc(state.unmatched);
  }
}
} // namespace thps8::collision_query::runtime

REXCVAR_DEFINE_BOOL(collision_traversal_census, false, "Guest",
                    "Observe bounded actual leaf traversal dependencies; "
                    "requires collision query census; no replay")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(
    collision_traversal_census_stride, 256, "Guest",
    "Observe first8 admitted leaves then leaf multiples of stride1..65536")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::collision_query::traversal::runtime {
namespace parent = collision_query::runtime;
using parent::FpGuard;
using parent::ReadOffset;
class LeafScope;
class SetupScope;
class FrameScope;
struct Counts {
  std::uint64_t chains = 0, frames = 0, frame_lost = 0, rejected = 0,
                errors = 0, pending_lost = 0, feedback = 0;
  std::array<std::uint64_t, 4> selected{}, returned{};
};
struct State {
  LeafScope *leaf = nullptr;
  SetupScope *setup = nullptr;
  FrameScope *frame = nullptr;
  unsigned leaf_depth = 0, setup_depth = 0, frame_depth = 0;
  std::uint64_t entries = 0, admitted = 0, normal = 0, lost = 0, invalid = 0,
                rejected = 0, unmatched = 0, errors = 0, frames = 0,
                frame_normal = 0, frame_lost = 0, chains = 0, feedback = 0,
                pending_lost = 0, chain_published = 0, skipped = 0,
                chain_overflow = 0;
  std::array<std::uint64_t, 4> selected{}, returned{};
  LeafBudget budget;
  bool saturated = false;
};
inline thread_local State state;
inline bool Enabled() noexcept {
  return REXCVAR_GET(collision_traversal_census);
}
inline void Inc(std::uint64_t &v) noexcept { Increment(v, state.saturated); }
inline std::string DecimalCounts(const std::array<std::uint64_t, 4> &values) {
  std::string result;
  for (auto value : values) {
    if (!result.empty())
      result += ',';
    result += std::to_string(value);
  }
  return result;
}
inline std::string ChainTargets(const Chain &chain) {
  std::string result;
  for (auto value : chain.targets) {
    if (!result.empty())
      result += ',';
    result += parent::Hex(value.object) + ':' + parent::Hex(value.vtable) +
              ':' + parent::Hex(value.target);
  }
  return result;
}

class LeafScope {
  friend class FrameScope;
public:
  LeafScope(const PPCContext &ctx) noexcept {
    if (!Enabled())
      return;
    enabled_ = true;
    FpGuard fp;
    ++state.leaf_depth;
    Inc(state.entries);
    if (state.leaf)
      state.leaf->Invalidate();
    try {
      shape_ = parent::state.shape;
      if (!parent::Enabled() || state.leaf_depth != 1 || !shape_ ||
          !ValidStride(REXCVAR_GET(collision_traversal_census_stride)) ||
          !FrameAddress(ctx.r1.u32, 256 + 192 + 1232) ||
          !shape_->CopyTraversalOrigin(ctx, origin_) ||
          !ReadOffset(ctx.r3.u32, 16, resource16_) ||
          !ReadOffset(ctx.r3.u32, 20, resource20_) || !resource16_ ||
          resource16_ > UINT32_MAX - 12 || !resource20_ ||
          !ReadOffset(ctx.r5.u32, 8, metadata_)) {
        Inc(state.rejected);
        return;
      }
      leaf_ = ctx.r3.u32;
      segment_ = ctx.r4.u32;
      candidate_ = ctx.r5.u32;
      collector_ = ctx.r6.u32;
      slot_ = ctx.r31.u32;
      stack_ = ctx.r1.u32;
      t_ = stack_ - 160;
      k_ = stack_ - 176;
      id_ = ReserveSerial(state.admitted, state.saturated);
      if (!id_) {
        Inc(state.rejected);
        return;
      }
      eligible_ = valid_ = true;
      state.leaf = this;
      if (SampleLeaf(id_, REXCVAR_GET(collision_traversal_census_stride))) {
        publish_ = state.budget.Admit();
        state.saturated |= state.budget.saturated;
        if (publish_)
          publication_ = state.budget.published;
        else if (state.budget.suppressed == 1)
          REXLOG_INFO(
              "collision-traversal-saturated: schema=1 limit=128 "
              "leaf_published={} leaf_suppressed={} skipped_sampling={} "
              "stride={} contract=further_selected_leaf_bundles_suppressed",
              state.budget.published, state.budget.suppressed, state.skipped,
              REXCVAR_GET(collision_traversal_census_stride));
      } else
        Inc(state.skipped);
    } catch (...) {
      Invalidate();
      Inc(state.errors);
    }
  }
  ~LeafScope() {
    if (!enabled_)
      return;
    FpGuard fp;
    if (eligible_) {
      if (returned_)
        Inc(state.normal);
      else
        Inc(state.lost);
      bool identity = false;
      try {
        identity = Live();
      } catch (...) {
        Inc(state.errors);
        Inc(counts_.errors);
      }
      if (!identity)
        Inc(state.invalid);
      try {
        if (publish_)
          Publish(identity);
      } catch (...) {
        Inc(state.errors);
      }
      state.leaf = nullptr;
    }
    --state.leaf_depth;
    if (!state.leaf_depth && (state.entries <= 4 || state.entries % 120 == 0))
      try {
        Summary();
      } catch (...) {
        Inc(state.errors);
      }
  }
  void Complete() noexcept {
    if (eligible_)
      returned_ = true;
  }
  void Invalidate() noexcept { valid_ = false; }
  void Reject(bool error = false) noexcept {
    Invalidate();
    Inc(error ? state.errors : state.rejected);
    Inc(error ? counts_.errors : counts_.rejected);
  }
  bool Live() {
    std::uint32_t leaf = 0, candidate = 0, vtable = 0, a = 0, b = 0, meta = 0;
    return eligible_ && valid_ && state.leaf == this && state.leaf_depth == 1 &&
           parent::state.shape == shape_ && shape_->TraversalLive(origin_) &&
           ReadOffset(slot_, 0, candidate) && candidate == candidate_ &&
           ReadOffset(candidate_, 0, leaf) && leaf == leaf_ &&
           ReadOffset(leaf_, 0, vtable) && vtable == 0x82037C98 &&
           ReadOffset(leaf_, 16, a) && a == resource16_ &&
           ReadOffset(leaf_, 20, b) && b == resource20_ &&
           ReadOffset(candidate_, 8, meta) && meta == metadata_;
  }
  bool SetupArguments(const PPCContext &ctx) {
    std::uint32_t a = 0, b = 0, c = 0, d = 0;
    return Live() && ctx.lr == 0x82458240 && ctx.r1.u32 == stack_ - 256 &&
           ctx.r3.u32 == t_ && ctx.r4.u32 == resource16_ &&
           ctx.r5.u32 == resource20_ && ctx.r6.u32 == segment_ &&
           ctx.r7.u32 == k_ && ctx.r8.u32 == collector_ &&
           ReadOffset(k_, 0, a) && a == resource16_ && ReadOffset(k_, 4, b) &&
           !b && ReadOffset(k_, 8, c) && c == metadata_ &&
           ReadOffset(k_, 12, d) && d == candidate_;
  }
  bool TraversalLive() {
    std::uint32_t a = 0, b = 0, c = 0, d = 0, e = 0, f = 0, g = 0, h = 0;
    return Live() && ReadOffset(t_, 16, a) && a == resource20_ &&
           ReadOffset(t_, 92, b) && b == collector_ && ReadOffset(t_, 96, c) &&
           c == k_ && ReadOffset(t_, 100, d) && d == resource16_ &&
           ReadOffset(k_, 0, e) && e == resource16_ && ReadOffset(k_, 4, f) &&
           !f && ReadOffset(k_, 8, g) && g == metadata_ &&
           ReadOffset(k_, 12, h) && h == candidate_;
  }
  Chain *NewChain(Chain &fallback, std::uint64_t frame,
                  std::uint64_t parent_frame, unsigned depth,
                  std::uint32_t key) noexcept {
    const auto serial = ReserveSerial(state.chains, state.saturated);
    if (!serial)
      return nullptr;
    Inc(counts_.chains);
    Chain *record = &fallback;
    if (publish_) {
      if (stored_ < records_.size())
        record = &records_[stored_++];
      else {
        Inc(overflow_);
        Inc(state.chain_overflow);
      }
    }
    *record = {};
    record->id = serial;
    record->ordinal = counts_.chains;
    record->frame = frame;
    record->parent_frame = parent_frame;
    record->depth = depth;
    record->key = key;
    return record;
  }
  Counts counts_;
  std::uint32_t stack_ = 0, t_ = 0, k_ = 0, resource16_ = 0, resource20_ = 0,
                segment_ = 0, collector_ = 0, metadata_ = 0;
  bool setup_returned_ = false;

private:
  void Publish(bool identity) {
    for (unsigned i = 0; i < stored_; ++i) {
      const auto &c = records_[i];
      Inc(state.chain_published);
      REXLOG_INFO(
          "collision-traversal-chain: schema=1 publication={} "
          "leaf_publication={} leaf_id={} query_id={} child_visit={} "
          "object_visit={} iteration={} ticket={} core={:08X} object={:08X} "
          "query={:08X} leaf={:08X} t={:08X} k={:08X} resource16={:08X} "
          "resource20={:08X} collector={:08X} chain_id={} chain={} frame_id={} "
          "parent_frame={} depth={} key={:08X} selected_mask={} "
          "returned_mask={} targets={} return_r3={} returned_child={:08X} "
          "collector_before_valid={} collector_before_bits={:08X} "
          "feedback_seen={} feedback_bits={:08X} invalidated={} "
          "contract=selected_calls_and_local_returns_not_query_or_motion_"
          "completion",
          state.chain_published, publication_, id_, origin_.query_id,
          origin_.child_visit, origin_.object_visit, origin_.identity.iteration,
          origin_.identity.ticket, origin_.identity.component,
          origin_.identity.object, origin_.query, leaf_, t_, k_, resource16_,
          resource20_, collector_, c.id, c.ordinal, c.frame, c.parent_frame,
          c.depth, c.key, c.selected, c.returned, ChainTargets(c),
          parent::HexWords(c.return_r3), c.child, c.collector_before_valid,
          c.collector_before, c.feedback, c.feedback_bits, c.invalidated);
    }
    REXLOG_INFO(
        "collision-traversal-leaf: schema=1 publication={} leaf_id={} "
        "query_id={} child_visit={} object_visit={} iteration={} ticket={} "
        "core={:08X} object={:08X} query={:08X} shape_frame={:08X} leaf={:08X} "
        "candidate={:08X} collector={:08X} resource16={:08X} resource20={:08X} "
        "t={:08X} k={:08X} stride={} normal_return={} setup_returned={} "
        "identity_valid={} chains={} stored={} chain_overflow={} frames={} "
        "frame_lost={} rejected={} errors={} pending_lost={} "
        "selected_counts={} returned_counts={} feedback_count={} "
        "counter_saturated={} sampling=first8_then_leaf_mod_stride "
        "contract=leaf_return_not_whole_query_or_motion_completion",
        publication_, id_, origin_.query_id, origin_.child_visit,
        origin_.object_visit, origin_.identity.iteration,
        origin_.identity.ticket, origin_.identity.component,
        origin_.identity.object, origin_.query, stack_, leaf_, candidate_,
        collector_, resource16_, resource20_, t_, k_,
        REXCVAR_GET(collision_traversal_census_stride), returned_,
        setup_returned_, identity, counts_.chains, stored_, overflow_,
        counts_.frames, counts_.frame_lost, counts_.rejected, counts_.errors,
        counts_.pending_lost, DecimalCounts(counts_.selected),
        DecimalCounts(counts_.returned), counts_.feedback, state.saturated);
  }
  static void Summary() {
    REXLOG_INFO(
        "collision-traversal-summary: schema=1 leaf_entries={} admitted={} "
        "normal={} lost={} invalid={} rejected={} unmatched={} errors={} "
        "frames={} frame_normal={} frame_lost={} chains={} selected_counts={} "
        "returned_counts={} feedback_count={} pending_lost={} "
        "leaf_published={} chain_published={} leaf_suppressed={} "
        "skipped_sampling={} chain_overflow={} stride={} counter_saturated={} "
        "sampling=first8_then_leaf_mod_stride",
        state.entries, state.admitted, state.normal, state.lost, state.invalid,
        state.rejected, state.unmatched, state.errors, state.frames,
        state.frame_normal, state.frame_lost, state.chains,
        DecimalCounts(state.selected), DecimalCounts(state.returned),
        state.feedback, state.pending_lost, state.budget.published,
        state.chain_published, state.budget.suppressed, state.skipped,
        state.chain_overflow, REXCVAR_GET(collision_traversal_census_stride),
        state.saturated);
  }
  parent::ShapeScope *shape_ = nullptr;
  TraversalOrigin origin_;
  std::array<Chain, LeafBudget::kChains> records_{};
  std::uint64_t id_ = 0, publication_ = 0, overflow_ = 0;
  unsigned stored_ = 0;
  std::uint32_t leaf_ = 0, candidate_ = 0, slot_ = 0;
  bool enabled_ = false, eligible_ = false, valid_ = false, publish_ = false,
       returned_ = false;
};

class SetupScope {
public:
  SetupScope(const PPCContext &ctx) noexcept {
    if (!Enabled())
      return;
    enabled_ = true;
    ++state.setup_depth;
    FpGuard fp;
    leaf_ = state.leaf;
    try {
      if (!leaf_) {
        Inc(state.unmatched);
        return;
      }
      if (state.setup_depth != 1 || state.setup ||
          !leaf_->SetupArguments(ctx)) {
        leaf_->Reject();
        return;
      }
      valid_ = true;
      state.setup = this;
    } catch (...) {
      if (leaf_)
        leaf_->Reject(true);
      else
        Inc(state.errors);
    }
  }
  ~SetupScope() {
    if (!enabled_)
      return;
    if (state.setup == this)
      state.setup = nullptr;
    --state.setup_depth;
  }
  void Complete() noexcept {
    if (valid_)
      leaf_->setup_returned_ = true;
  }
  bool Live() {
    return valid_ && state.setup == this && state.setup_depth == 1 &&
           state.leaf == leaf_ && leaf_->TraversalLive();
  }
  LeafScope *leaf_ = nullptr;

private:
  bool enabled_ = false, valid_ = false;
};

class FrameScope {
public:
  FrameScope(const PPCContext &ctx) noexcept {
    if (!Enabled())
      return;
    enabled_ = true;
    FpGuard fp;
    previous_ = state.frame;
    if (previous_)
      previous_->RetirePending();
    state.frame = this;
    ++state.frame_depth;
    setup_ = state.setup;
    leaf_ = state.leaf;
    try {
      if (!leaf_ || !setup_) {
        Inc(state.unmatched);
        return;
      }
      bool route = false;
      if (!previous_) {
        std::uint32_t stream = 0;
        route =
            ctx.lr == 0x824A5D18 && ctx.r1.u32 == leaf_->stack_ - 448 &&
            ctx.r4.u32 == ctx.r1.u32 + 80 && ctx.r6.u32 == ctx.r1.u32 + 112 &&
            ReadOffset(leaf_->resource20_, 32, stream) && ctx.r5.u32 == stream;
      } else {
        route = previous_->valid_ && previous_->leaf_ == leaf_ &&
                RecursiveNode(ctx.lr, ctx.r5.u32, ctx.r31.u32, ctx.r27.u32,
                              ctx.r28.u32) &&
                ctx.r1.u32 == previous_->stack_ && ctx.r4.u32 == ctx.r25.u32 &&
                ctx.r6.u32 == ctx.r1.u32 + 192;
      }
      if (!route || state.frame_depth > 64 || !FrameAddress(ctx.r1.u32, 1232) ||
          ctx.r3.u32 != leaf_->t_ || !setup_->Live()) {
        leaf_->Reject();
        return;
      }
      stack_ = ctx.r1.u32 - 1232;
      id_ = ReserveSerial(state.frames, state.saturated);
      if (!id_) {
        leaf_->Reject();
        return;
      }
      Inc(leaf_->counts_.frames);
      valid_ = true;
    } catch (...) {
      if (leaf_)
        leaf_->Reject(true);
      else
        Inc(state.errors);
    }
  }
  ~FrameScope() {
    if (!enabled_)
      return;
    RetirePending();
    if (valid_) {
      if (returned_)
        Inc(state.frame_normal);
      else {
        Inc(state.frame_lost);
        Inc(leaf_->counts_.frame_lost);
      }
    }
    state.frame = previous_;
    --state.frame_depth;
  }
  void Complete() noexcept { returned_ = true; }
  void RetirePending() noexcept {
    if (chain_ && chain_->HasPending()) {
      chain_->Retire();
      if (leaf_)
        leaf_->Invalidate();
    }
    SyncPendingLoss();
  }
  bool Own(std::uint32_t sp, std::uint32_t t) const noexcept {
    return valid_ && state.frame == this && sp == stack_ && leaf_ &&
           t == leaf_->t_;
  }
  bool Live(std::uint32_t sp, std::uint32_t t) {
    return Own(sp, t) && state.leaf == leaf_ && state.setup == setup_ &&
           setup_->Live();
  }
  // V304 read-only value handoff. Failure must never reject, retire or
  // invalidate the existing traversal census or any of its parent scopes.
  bool CopyTriangleIdentity(triangle_primitive::Identity &result) {
    if (!leaf_ || !Live(stack_, leaf_->t_) || !chain_ || chain_->invalidated ||
        chain_->pending != unsigned(Kind::Child24) + 1 ||
        !(chain_->returned & Bit(Kind::Provider)) || !chain_->child)
      return false;
    const auto &target = chain_->targets[unsigned(Kind::Child24)];
    std::uint32_t child = 0, key = 0, metadata = 0, k = 0, vtable = 0, field = 0;
    if (target.object != chain_->child || target.target != 0x8245E280 ||
        target.vtable != 0x820377C8 || stack_ > UINT32_MAX - 236 ||
        !ReadOffset(chain_->child, 0, vtable) || vtable != target.vtable ||
        !ReadOffset(stack_, 224, child) || child != chain_->child ||
        !ReadOffset(stack_, 228, key) || key != chain_->key ||
        !ReadOffset(stack_, 232, metadata) || metadata != leaf_->metadata_ ||
        !ReadOffset(stack_, 236, k) || k != leaf_->k_ ||
        !ReadOffset(leaf_->t_, 88, field) || field)
      return false;
    triangle_primitive::Identity value;
    value.origin = leaf_->origin_;
    value.core_entry = parent::core::state.entries;
    value.leaf_id = leaf_->id_;
    value.frame_id = id_;
    value.parent_frame_id = previous_ ? previous_->id_ : 0;
    value.frame_depth = state.frame_depth;
    value.chain_id = chain_->id;
    value.frame_sp = stack_;
    value.t = leaf_->t_;
    value.k = leaf_->k_;
    value.record = stack_ + 224;
    value.leaf = leaf_->leaf_;
    value.child = chain_->child;
    value.collector = leaf_->collector_;
    value.metadata = leaf_->metadata_;
    value.resource16 = leaf_->resource16_;
    value.resource20 = leaf_->resource20_;
    if (!triangle_primitive::ValidIdentity(value)) return false;
    result = value;
    return true;
  }
  void Selected(Kind kind, std::uint32_t sp, std::uint32_t t, std::uint32_t key,
                std::uint32_t a3, std::uint32_t a4, std::uint32_t a5,
                std::uint32_t a6, std::uint32_t a7,
                std::uint32_t target) noexcept {
    FpGuard fp;
    try {
      if (!Live(sp, t)) {
        Reject();
        return;
      }
      if (!chain_)
        chain_ = leaf_->NewChain(local_, id_, previous_ ? previous_->id_ : 0,
                                 state.frame_depth, key);
      if (!chain_) {
        Reject();
        return;
      }
      if (chain_->key != key) {
        Reject();
        return;
      }
      std::uint32_t object = 0, vtable = 0, field = 0;
      bool args = false;
      switch (kind) {
      case Kind::Filter:
        object = a4;
        args = a3 == sp + 80 && a5 == t + 32 && a6 == leaf_->resource16_ &&
               a7 == key && ReadOffset(t, 68, field) && field == object;
        break;
      case Kind::Provider:
        object = a3;
        args = a3 == leaf_->resource16_ + 12 && a4 == key && a5 == sp + 544;
        break;
      case Kind::Child20:
        object = a4;
        args = a3 == sp + 81 && a5 == t + 32 && ReadOffset(t, 88, field) &&
               field && a6 == field;
        break;
      case Kind::Child24: {
        object = a3;
        std::uint32_t child = 0, kkey = 0, meta = 0, k = 0;
        args = a4 == t + 32 && a5 == sp + 224 && a6 == leaf_->collector_ &&
               ReadOffset(t, 88, field) && !field && ReadOffset(a5, 0, child) &&
               child == object && ReadOffset(a5, 4, kkey) && kkey == key &&
               ReadOffset(a5, 8, meta) && meta == leaf_->metadata_ &&
               ReadOffset(a5, 12, k) && k == leaf_->k_;
        if (args)
          chain_->collector_before_valid =
              ReadOffset(leaf_->collector_, 4, chain_->collector_before);
        break;
      }
      }
      if (!args || !ReadOffset(object, 0, vtable) ||
          !chain_->Select(kind, {object, vtable, target})) {
        Reject();
        return;
      }
      Inc(state.selected[unsigned(kind)]);
      Inc(leaf_->counts_.selected[unsigned(kind)]);
    } catch (...) {
      Reject(true);
    }
  }
  void Returned(Kind kind, std::uint32_t sp, std::uint32_t t, std::uint32_t key,
                std::uint32_t value) noexcept {
    FpGuard fp;
    try {
      // Record literal normal return before rechecking mutable resource
      // identity. A failed recheck retires the link, but never rewrites this
      // historical bit.
      if (!Own(sp, t) || !chain_ || chain_->key != key ||
          !chain_->Returned(kind, value)) {
        Reject();
        return;
      }
      Inc(state.returned[unsigned(kind)]);
      Inc(leaf_->counts_.returned[unsigned(kind)]);
      if (!Live(sp, t))
        Reject();
    } catch (...) {
      Reject(true);
    }
  }
  void Feedback(std::uint32_t sp, std::uint32_t t, std::uint32_t key,
                std::uint32_t collector) noexcept {
    FpGuard fp;
    try {
      std::uint32_t bits = 0;
      if (!Live(sp, t) || !chain_ || chain_->key != key ||
          collector != leaf_->collector_ || !ReadOffset(t, 84, bits) ||
          !chain_->Feedback(bits)) {
        Reject();
        return;
      }
      Inc(state.feedback);
      Inc(leaf_->counts_.feedback);
    } catch (...) {
      Reject(true);
    }
  }

private:
  void SyncPendingLoss() noexcept {
    while (chain_ && counted_pending_ < chain_->retired_pending) {
      ++counted_pending_;
      Inc(state.pending_lost);
      if (leaf_)
        Inc(leaf_->counts_.pending_lost);
    }
  }
  void Reject(bool error = false) noexcept {
    RetirePending();
    if (chain_)
      chain_->Retire();
    SyncPendingLoss();
    if (leaf_)
      leaf_->Reject(error);
    else
      Inc(error ? state.errors : state.unmatched);
  }
  FrameScope *previous_ = nullptr;
  SetupScope *setup_ = nullptr;
  LeafScope *leaf_ = nullptr;
  Chain local_, *chain_ = nullptr;
  std::uint64_t id_ = 0;
  std::uint32_t stack_ = 0;
  unsigned counted_pending_ = 0;
  bool enabled_ = false, valid_ = false, returned_ = false;
};
inline void Selected(Kind kind, std::uint32_t sp, std::uint32_t t,
                     std::uint32_t key, std::uint32_t a3, std::uint32_t a4,
                     std::uint32_t a5, std::uint32_t a6, std::uint32_t a7,
                     std::uint32_t target) noexcept {
  if (!Enabled())
    return;
  if (state.frame)
    state.frame->Selected(kind, sp, t, key, a3, a4, a5, a6, a7, target);
  else
    Inc(state.unmatched);
}
inline void Returned(Kind kind, std::uint32_t sp, std::uint32_t t,
                     std::uint32_t key, std::uint32_t value) noexcept {
  if (!Enabled())
    return;
  if (state.frame)
    state.frame->Returned(kind, sp, t, key, value);
  else
    Inc(state.unmatched);
}
inline void Feedback(std::uint32_t sp, std::uint32_t t, std::uint32_t key,
                     std::uint32_t collector) noexcept {
  if (!Enabled())
    return;
  if (state.frame)
    state.frame->Feedback(sp, t, key, collector);
  else
    Inc(state.unmatched);
}
} // namespace thps8::collision_query::traversal::runtime
#endif
