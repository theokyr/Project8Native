#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "render_handoff_census_runtime.h"

REXCVAR_DEFINE_BOOL(render_job_range_census, false, "Guest",
    "Passive family0 job allocation, publication and stack-pointer-load joins; "
    "requires render_handoff_census; no overwrite, release or scheduler authority")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::render_job_range::runtime {
namespace handoff = thps8::render_handoff::runtime;
using Raw = handoff::RawRecord;
using Op = handoff::RawOp;
using FpGuard = handoff::FpGuard;
constexpr std::uint32_t kManager = handoff::kManager;
constexpr std::uint64_t kBuildLimit = 8192;
inline std::uint64_t Cutoff() noexcept {
  return handoff::shared.job_cutoff.load(std::memory_order_acquire);
}

inline bool Enabled() noexcept {
  return REXCVAR_GET(render_job_range_census) && handoff::Enabled();
}
inline void Fail() noexcept {
  // Local observer failures cannot poison the pre-existing handoff observer.
  handoff::JobLose(4);
}
inline std::uint64_t CaptureCached(Raw raw) noexcept {
  if (handoff::FirstLoss() || handoff::JobLoss() || Cutoff() || !handoff::state.writer) return 0;
  raw.key.writer = handoff::state.writer;
  raw.capture_logger = handoff::state.capture_logger;
  auto reservation = handoff::shared.journal.Reserve();
  if (!reservation) { handoff::RecordJournalLoss(); return 0; }
  const auto ticket = reservation.ticket();
  if (!handoff::shared.journal.Publish(std::move(reservation), raw)) {
    handoff::RecordJournalLoss(); return 0;
  }
  return ticket;
}
inline thps8::render_handoff::MainOrigin Main() noexcept {
  const auto thread = handoff::Thread();
  const auto& pacing = fixed_iteration::state;
  std::uint32_t main = 0;
  if (!thread || !REXCVAR_GET(fixed_iteration_pacing) || pacing.disabled ||
      pacing.depth || !pacing.coordinator ||
      fixed_iteration::owner.load(std::memory_order_acquire) != thread ||
      !pacing.ticket.serial || !pacing.ticket.iteration ||
      !handoff::Read(0x827502F4, main) || !main || (main & 3)) return {};
  const auto snapshot = pacing.coordinator->Snapshot();
  if (snapshot.status != scheduler::BeginStatus::Busy || snapshot.ticket != pacing.ticket) return {};
  return {thread, pacing.ticket.iteration, pacing.ticket.serial, main};
}
class BuildScope;
struct State {
  BuildScope* current = nullptr;
  const PPCRegister* consumer_sp = nullptr;
  bool consumer_enabled = false;
  std::uint64_t invocation = 0;
  thps8::render_handoff::MainOrigin main{};
  const PPCRegister* main_context = nullptr;
  std::uint32_t snapshot_sp = 0;
  bool snapshot_active = false, main_enabled = false;
};
inline thread_local State state;
inline bool CachedMainLive(const PPCRegister* context_sp) noexcept {
  const auto& pacing = fixed_iteration::state;
  return state.main_enabled && state.snapshot_active && context_sp == state.main_context &&
      state.main.thread && !pacing.disabled && !pacing.depth &&
      fixed_iteration::owner.load(std::memory_order_acquire) == state.main.thread &&
      pacing.ticket.iteration == state.main.iteration && pacing.ticket.serial == state.main.ticket;
}
inline bool AdmitBuild() noexcept {
  auto admitted = handoff::shared.job_admissions.load(std::memory_order_relaxed);
  // Progress-only CAS: each failed comparison observes another admitted build.
  // The shared table, rather than an assumed one-thread count, bounds entries.
  for (unsigned attempt = 0; attempt < kBuildLimit; ++attempt) {
    if (Cutoff() || admitted >= kBuildLimit) return false;
    if (handoff::shared.job_admissions.compare_exchange_strong(admitted, admitted + 1,
            std::memory_order_relaxed, std::memory_order_relaxed)) return true;
  }
  return false;
}
inline void CloseWindow(const PPCContext& ctx, std::uint32_t host) noexcept {
  bool idle = false;
  if (!handoff::shared.job_close_requested.compare_exchange_strong(idle, true,
          std::memory_order_acq_rel, std::memory_order_relaxed)) return;
  if (handoff::FirstLoss() || handoff::JobLoss() || !handoff::state.writer) return;
  Raw raw;
  raw.op = Op::JobWindowClose; raw.key.kind = handoff::Kind::Count;
  raw.key.writer = handoff::state.writer; raw.capture_logger = handoff::state.capture_logger;
  raw.thread = state.main.thread; raw.main = state.main;
  raw.caller = static_cast<std::uint32_t>(ctx.lr); raw.entry_sp = ctx.r1.u32;
  raw.count = handoff::shared.job_admissions.load(std::memory_order_relaxed);
  raw.entry_valid = raw.owner_live = CachedMainLive(&ctx.r1);
  raw.host_csr = host; raw.guest_csr = ctx.fpscr.csr;
  auto reservation = handoff::shared.journal.Reserve();
  if (!reservation) { handoff::RecordJournalLoss(); return; }
  // Reserve FIRST. Until this ticket exists, existing physical hooks must
  // still capture; otherwise real pre-cutoff seams could silently disappear.
  // The unpublished ticket holds the reducer at its gap while stop is exposed.
  handoff::shared.job_cutoff.store(reservation.ticket(), std::memory_order_release);
  if (!handoff::shared.journal.Publish(std::move(reservation), raw)) handoff::RecordJournalLoss();
}
// Main calls 602F8 AFTER both task lists return. Its FA7F8 -> 29D88 -> C590
// preparation runs before 602F8's snapshot lock. Cache at this real enclosing
// entry, not at the already completed task-list scopes. The caller does not
// establish r3; r31 is the preserved Main identity used by SnapshotScope too.
inline void CacheMainAtSnapshotEntry(const PPCContext& ctx) noexcept {
  FpGuard fp;
  if (ctx.lr != 0x8222AAF0) return;
  if (!Enabled() || Cutoff()) return;
  handoff::shared.job_observed.store(true, std::memory_order_release);
  if (state.snapshot_active) { state.main_enabled = false; Fail(); return; }
  state.snapshot_active = true; state.main_enabled = false;
  state.main_context = &ctx.r1; state.snapshot_sp = ctx.r1.u32;
  state.main = Main();
  if (!state.main.thread || ctx.r31.u32 != state.main.main ||
      state.snapshot_sp < 1008 || (state.snapshot_sp & 15) ||
      !handoff::RegisterWriter()) return;
  state.main_enabled = true;
}
inline void FlushAtSnapshotReturn(const PPCContext& ctx) noexcept {
  FpGuard fp;
  if (ctx.lr != 0x8222AAF0) return;
  if (!state.snapshot_active) return;
  const bool participating = state.main_enabled;
  const bool valid = CachedMainLive(&ctx.r1) && ctx.r1.u32 == state.snapshot_sp &&
      ctx.r31.u32 == state.main.main;
  state.snapshot_active = false; state.main_enabled = false;
  if (!participating) return; // bootstrap/unadmitted boundary is not a lost capture
  if (!valid) { Fail(); return; }
  handoff::Drain();
}
class ConsumerScope {
 public:
  explicit ConsumerScope(const PPCContext& ctx) noexcept {
    FpGuard fp;
    previous_sp_ = state.consumer_sp; previous_enabled_ = state.consumer_enabled;
    state.consumer_sp = &ctx.r1;
    state.consumer_enabled = Enabled() && !previous_sp_ && !Cutoff();
    if (state.consumer_enabled) handoff::shared.job_observed.store(true, std::memory_order_release);
    if (previous_sp_ && previous_enabled_ && !Cutoff()) Fail();
  }
  ~ConsumerScope() {
    state.consumer_sp = previous_sp_; state.consumer_enabled = previous_enabled_;
  }
  ConsumerScope(const ConsumerScope&) = delete;
  ConsumerScope& operator=(const ConsumerScope&) = delete;
 private:
  const PPCRegister* previous_sp_ = nullptr;
  bool previous_enabled_ = false;
};

class BuildScope {
 public:
  explicit BuildScope(const PPCContext& ctx) noexcept {
    FpGuard fp;
    if (!state.main_enabled || !state.snapshot_active || Cutoff() || handoff::JobLoss()) return;
    const bool source = !state.current && CachedMainLive(&ctx.r1) && ctx.r3.u32 == kManager &&
        state.snapshot_sp >= 1008 && ctx.r1.u32 == state.snapshot_sp - 736 &&
        (ctx.lr == 0x8232A594 || ctx.lr == 0x8232A638 || ctx.lr == 0x8232A700);
    if (!AdmitBuild()) {
      if (!Cutoff()) {
        if (source) CloseWindow(ctx, fp.saved);
        else Fail(); // A real context failure cannot masquerade as a clean cap.
      }
      return;
    }
    enabled_ = true; context_sp_ = &ctx.r1;
    handoff::shared.job_observed.store(true, std::memory_order_release);
    previous_ = state.current; state.current = this;
    if (!handoff::state.writer) { invalid_ = true; Fail(); return; }
    if (previous_) previous_->invalid_ = true;
    raw_.op = Op::JobBuildEnter;
    raw_.key.kind = handoff::Kind::Count;
    raw_.key.invocation = ++state.invocation;
    raw_.thread = state.main.thread;
    raw_.caller = static_cast<std::uint32_t>(ctx.lr);
    raw_.entry_sp = ctx.r1.u32;
    raw_.head = ctx.r3.u32;
    raw_.allocators[0].address = ctx.r3.u32; // immutable entry manager, not a lease
    raw_.host_csr = fp.saved; raw_.guest_csr = ctx.fpscr.csr;
    raw_.main = state.main;
    raw_.entry_valid = source && !previous_ && CachedMainLive(context_sp_) && raw_.head == kManager &&
        state.snapshot_sp >= 1008 && raw_.entry_sp == state.snapshot_sp - 736 &&
        raw_.entry_sp >= 272 && !(raw_.entry_sp & 15) &&
        (raw_.caller == 0x8232A594 || raw_.caller == 0x8232A638 || raw_.caller == 0x8232A700);
    invalid_ = !raw_.entry_valid;
    Emit(raw_, fp.saved, ctx.fpscr.csr);
  }
  BuildScope(const BuildScope&) = delete;
  BuildScope& operator=(const BuildScope&) = delete;
  ~BuildScope() {
    FpGuard fp;
    if (!enabled_) return;
    if (!finished_) Finish(false, false, fp.saved, 0);
    state.current = previous_;
  }
  void Complete(const PPCContext& ctx) noexcept {
    FpGuard fp;
    if (!enabled_ || finished_) return;
    const bool abi = ctx.lr == raw_.caller && ctx.r1.u32 == raw_.entry_sp;
    if (&ctx.r1 != context_sp_ || !CachedMainLive(context_sp_) || state.main != raw_.main) invalid_ = true;
    Finish(true, abi, fp.saved, ctx.fpscr.csr);
  }
  void Begin(std::uint32_t sp, std::uint32_t allocator, std::uint32_t requested,
             std::uint32_t alignment, std::uint32_t manager,
             std::uint32_t host, std::uint32_t guest, const PPCRegister* context_sp) noexcept {
    const bool live = Live(sp, 144, context_sp) && !begun_ && !allocated_ &&
        manager == kManager && requested == 312 && alignment == 16 &&
        allocator && !(allocator & 3) && allocator <= UINT32_MAX - 359;
    if (!live) invalid_ = true;
    begun_ = true; allocator_ = allocator;
    auto r = raw_; r.op = Op::JobAllocateBegin; r.seam_sp = sp;
    r.address = allocator; r.count = requested; r.slot = alignment;
    r.args[0] = manager; r.seam_valid = live;
    Emit(r, host, guest);
  }
  void Reserve(std::uint32_t sp, std::uint32_t allocator, std::uint32_t returned,
               std::uint32_t rounded, std::uint32_t old_cursor,
               std::uint32_t new_cursor, std::uint32_t slot_bytes,
               std::uint32_t total, std::uint32_t host, std::uint32_t guest,
               const PPCRegister* context_sp) noexcept {
    // The unshared physical store belongs to FC340's frame below this exact
    // pending C5E4 call. No allocator metadata is read under its guest lock.
    if (!begun_ || allocated_ || sp != raw_.entry_sp - 272) return;
    auto expected = (std::uint64_t(old_cursor) + 15) & ~std::uint64_t(15);
    if (!(expected & 31)) expected += 16;
    const bool live = Live(sp, 272, context_sp) && !reserved_ && allocator == allocator_ &&
        rounded == 320 && !(slot_bytes & 3) && slot_bytes < 64 &&
        returned && returned == expected && old_cursor <= returned &&
        returned <= UINT32_MAX - rounded && new_cursor == returned + rounded &&
        total == new_cursor - old_cursor;
    if (!live) invalid_ = true;
    reserved_ = true; pointer_ = returned;
    auto r = raw_; r.op = Op::JobReserve; r.seam_sp = sp;
    r.address = allocator; r.head = returned; r.count = rounded; r.slot = slot_bytes;
    r.args = {old_cursor, new_cursor, total, 0}; r.seam_valid = live;
    Emit(r, host, guest);
  }
  void Allocated(std::uint32_t sp, std::uint32_t returned, std::uint32_t manager,
                 std::uint32_t host, std::uint32_t guest, const PPCRegister* context_sp) noexcept {
    const bool live = Live(sp, 144, context_sp) && begun_ && !allocated_ && manager == kManager &&
        ((reserved_ && returned == pointer_) || (!reserved_ && !returned));
    if (!live) invalid_ = true;
    allocated_ = true;
    auto r = raw_; r.op = Op::JobAllocateReturn; r.head = returned;
    r.address = allocator_; r.seam_sp = sp; r.args[0] = manager; r.seam_valid = live;
    Emit(r, host, guest);
  }
  void Publish(std::uint32_t sp, std::uint32_t job, std::uint32_t manager,
               std::uint32_t host, std::uint32_t guest, const PPCRegister* context_sp) noexcept {
    const bool live = Live(sp, 144, context_sp) && allocated_ && reserved_ && !published_ &&
        job == pointer_ && manager == kManager;
    if (!live) invalid_ = true;
    published_ = true;
    auto r = raw_; r.op = Op::JobPublish; r.head = job; r.address = allocator_;
    r.seam_sp = sp; r.args[0] = manager; r.seam_valid = live;
    Emit(r, host, guest);
  }
 private:
  bool Live(std::uint32_t sp, std::uint32_t frame, const PPCRegister* context_sp) const noexcept {
    return enabled_ && !finished_ && !invalid_ && !previous_ && state.current == this &&
        raw_.entry_sp >= frame && sp == raw_.entry_sp - frame &&
        context_sp == context_sp_;
  }
  void Emit(Raw r, std::uint32_t host, std::uint32_t guest) noexcept {
    r.host_csr = host; r.guest_csr = guest;
    r.owner_live = !invalid_ && state.current == this;
    if (!CaptureCached(r)) invalid_ = true;
  }
  void Finish(bool literal, bool abi, std::uint32_t host, std::uint32_t guest) noexcept {
    auto r = raw_; r.op = Op::JobBuildFinish;
    r.literal_normal_return = literal; r.return_abi_valid = abi;
    r.seam_valid = !invalid_; r.head = pointer_;
    Emit(r, host, guest); finished_ = true;
  }
  Raw raw_{};
  const PPCRegister* context_sp_ = nullptr;
  BuildScope* previous_ = nullptr;
  std::uint32_t allocator_ = 0, pointer_ = 0;
  bool enabled_ = false, invalid_ = false, finished_ = false;
  bool begun_ = false, reserved_ = false, allocated_ = false, published_ = false;
};

inline void AllocateBegin(std::uint32_t sp, std::uint32_t allocator, std::uint32_t requested,
                          std::uint32_t alignment, std::uint32_t manager, std::uint32_t guest,
                          const PPCRegister* context_sp) noexcept {
  FpGuard fp; if (!Cutoff() && state.current)
    state.current->Begin(sp, allocator, requested, alignment, manager, fp.saved, guest, context_sp);
}
inline void Reserved(std::uint32_t sp, std::uint32_t allocator, std::uint32_t returned,
                     std::uint32_t rounded, std::uint32_t old_cursor, std::uint32_t new_cursor,
                     std::uint32_t slot_bytes, std::uint32_t total, std::uint32_t guest,
                     const PPCRegister* context_sp) noexcept {
  FpGuard fp; if (!Cutoff() && state.current)
    state.current->Reserve(sp, allocator, returned, rounded, old_cursor, new_cursor,
                           slot_bytes, total, fp.saved, guest, context_sp);
}
inline void Allocated(std::uint32_t sp, std::uint32_t returned, std::uint32_t manager,
                      std::uint32_t guest, const PPCRegister* context_sp) noexcept {
  FpGuard fp; if (!Cutoff() && state.current)
    state.current->Allocated(sp, returned, manager, fp.saved, guest, context_sp);
}
inline void Published(std::uint32_t sp, std::uint32_t job, std::uint32_t manager,
                      std::uint32_t guest, const PPCRegister* context_sp) noexcept {
  FpGuard fp; if (!Cutoff() && state.current)
    state.current->Publish(sp, job, manager, fp.saved, guest, context_sp);
}
inline void Read(std::uint32_t sp, std::uint32_t job, std::uint32_t stack_cursor,
                 std::uint32_t remaining, std::uint32_t manager, std::uint32_t active,
                 std::uint32_t guest, const PPCRegister* context_sp) noexcept {
  FpGuard fp;
  if (!state.consumer_enabled || Cutoff()) return;
  auto* scope = handoff::state.current[static_cast<unsigned>(handoff::Kind::Consumer)];
  Raw r;
  if (context_sp != state.consumer_sp || !scope ||
      !scope->CopyObserverContextCached(r, sp, 336)) { Fail(); return; }
  r.op = Op::JobRead; r.head = job; r.seam_sp = sp;
  r.args = {stack_cursor, remaining, manager, active};
  // CC74 has loaded a numeric pointer from CBC0's private stack array. It
  // has NOT yet loaded the pointed-to job's 312 bytes. Do not dereference it.
  r.seam_valid = manager == kManager && active == handoff::kActive && remaining &&
      job && !(job & 15) && job <= UINT32_MAX - 311 && stack_cursor >= sp + 112 &&
      !(stack_cursor & 3) && stack_cursor < r.entry_sp &&
      std::uint64_t(stack_cursor) == std::uint64_t(sp) + 112 + 4 * (std::uint64_t(remaining) - 1);
  r.owner_live = r.seam_valid;
  r.host_csr = fp.saved; r.guest_csr = guest;
  CaptureCached(r);
}
} // namespace thps8::render_job_range::runtime
#endif
