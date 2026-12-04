#pragma once
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "render_handoff_capture_journal.h"
#include "render_handoff_capture_reducer.h"
#include "core_displacement_census_runtime.h"
#include <array>
#include <atomic>
#include <initializer_list>
#include <string>
#include <rex/thread.h>

REXCVAR_DEFINE_BOOL(render_handoff_census, false, "Guest",
    "Passive distinct snapshot/list handoff and observed allocator slot census; "
    "no guest writes, replay, resource-lifetime or scheduler completion authority")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(render_handoff_census_stride, 32, "Guest",
    "First8 scope entries then invocation multiples1..1024 plus invalid Consumer finishes; max2048 rows")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::render_handoff::runtime {
using FpGuard = displacement::runtime::HostFpGuard;
constexpr std::uint32_t kManager = 0x827EB030, kListLock = 0x827EAFF4;
constexpr std::uint32_t kSnapshotLock = 0x827EFFA0, kGlobalBase = 0x827F0000;
constexpr std::uint32_t kActive = 0x827F0050, kStaging = 0x827F3B60;
constexpr std::uint32_t kSource = 0x827F7660, kSnapshotBytes = 15104;
constexpr std::uint64_t kRowLimit = 2048, kInvocationLimit = 65536;
using Kind = capture::Kind;
using RawOp = capture::RawOp;
using RawRecord = capture::RawRecord;
using Event = capture::ReducedEvent;
using AllocatorSet = capture::AllocatorSet;
constexpr std::size_t kJournalCapacity = 262144, kDrainBatch = 64;
using CaptureJournal = capture::Journal<RawRecord, kJournalCapacity>;
// Root's initial V318 64-bit measurement: RawRecord 208 B; journal 56,623,136 B
// (~54 MiB); reducer 889,384 B; ReducedEvent 2280 B, TLS pending 291,840 B.
// Output-only DTO additions require root to remeasure the latter two layouts.
// Admission reservation is capacity-dependent strong-CAS progress, NOT a
// fixed-small-step or real-time bound. This budget targets the 75-second fixture
// but is not a promise of complete capture; actual raw capacity loss stays fatal.
static_assert(sizeof(RawRecord) <= 256);
static_assert(sizeof(CaptureJournal) <= 72 * 1024 * 1024);
// Schema3 first-loss receipt (retains schema2's codes, adds journal failures).
// The packed atomic word is the WHOLE record:
// reason in high16, site in low16. Site high8 is the operation below; low8 is
// Kind+1 for a scope or zero for a non-scope operation. Zero means no loss.
enum class LossReason : std::uint16_t {
  ClaimContention = 1, QueueCapacity = 2, RowCapacity = 3, InvocationCapacity = 4,
  InvalidStride = 5, NestedScope = 6, DuplicateBegin = 7, DuplicateCommit = 8,
  InvalidKind = 9, MissingScope = 10, CaptureException = 11, PublishException = 12,
  SequenceWrap = 13, AllocatorEpochWrap = 14,
  JournalCapacity = 15, JournalTicketWrap = 16, JournalAbandon = 17,
  JournalInvalidReservation = 18, JournalDuplicatePublication = 19,
  JournalExternal = 20, WriterCapacity = 21, ReducerFailure = 22,
};
enum class LossSite : std::uint16_t {
  ReadEpoch = 1, ScopeBegin = 2, ScopeCommit = 3, ListEntry = 4,
  DiscardEntry = 5, ConsumerEntry = 6, ScopeFinish = 7, AllocatorReuse = 8,
  AllocatorInvalidate = 9, RowAdmission = 10, Queue = 11, ScopeConstruction = 12,
  EnterDispatch = 13, BeginDispatch = 14, CommitDispatch = 15, CurrentScope = 16,
  Stamp = 17, AllocatorEpoch = 18, Publish = 19,
  Journal = 20, WriterRegistration = 21, Reduction = 22,
};
constexpr std::uint16_t Site(LossSite site, Kind kind = Kind::Count) noexcept {
  return (static_cast<std::uint16_t>(site) << 8) |
      (kind == Kind::Count ? 0 : static_cast<std::uint16_t>(kind) + 1);
}
// Fixed monotone bitmap: no counter wrap, no releases, no shared model claim.
// A losing fetch_or learns an additional set bit. Thus <=64 attempts per word
// either reserve a unique bit or establish that word is full, even under races.
struct AtomicRowBudget {
  static_assert(kRowLimit % 64 == 0);
  std::array<std::atomic<std::uint64_t>, kRowLimit / 64> words{};
  bool Reserve() noexcept {
    for (auto& word : words) {
      auto seen = word.load(std::memory_order_relaxed);
      for (unsigned attempt = 0; attempt < 64; ++attempt) {
        const auto available = ~seen;
        if (!available) break;
        const auto bit = available & (~available + 1);
        const auto prior = word.fetch_or(bit, std::memory_order_relaxed);
        if (!(prior & bit)) return true;
        seen = prior | bit;
      }
    }
    return false;
  }
};
class Scope;
struct Shared {
  std::atomic<std::uint32_t> first_loss{0};
  std::atomic<std::uint32_t> next_writer{0};
  AtomicRowBudget rows;
  // Independent side-observer output seals; never poison handoff accounting.
  std::atomic<std::uint32_t> job_loss{0}, job_rows{0};
  std::atomic<std::uint32_t> job_admissions{0};
  std::atomic<bool> job_close_requested{false};
  std::atomic<std::uint64_t> job_cutoff{0};
  std::atomic<bool> job_observed{false};
  CaptureJournal journal;
  capture::Reducer reducer;
};
inline Shared shared;
static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
static_assert(std::atomic<bool>::is_always_lock_free);
struct ThreadState {
  std::array<Scope*, static_cast<unsigned>(Kind::Count)> current{};
  std::array<std::uint64_t, static_cast<unsigned>(Kind::Count)> invocations{};
  std::array<Event, 128> pending{};
  std::array<Event, kDrainBatch> job_pending{};
  unsigned job_pending_count = 0;
  unsigned pending_count = 0;
  std::uint32_t writer = 0;
  std::uint64_t capture_logger = 0;
  bool loss_reported = false;
  bool job_loss_reported = false, job_shared_loss_reported = false;
};
inline thread_local ThreadState state;

inline bool Enabled() noexcept { return REXCVAR_GET(render_handoff_census); }
inline void RecordLoss(LossReason reason, std::uint16_t site) noexcept {
  const auto packed = (static_cast<std::uint32_t>(reason) << 16) | site;
  std::uint32_t empty = 0;
  // Exactly one immutable winning code; there is no separately mutable payload
  // for a concurrent loser to overwrite. Winner is CAS order, not wall time.
  (void)shared.first_loss.compare_exchange_strong(empty, packed,
      std::memory_order_release, std::memory_order_relaxed);
}
inline std::uint32_t FirstLoss() noexcept {
  return shared.first_loss.load(std::memory_order_acquire);
}
// Job-only loss: 1 output rows, 2 deferred queue, 3 side model,
// 4 capture context/capacity, 5 output exception. Shared loss keeps old codes.
inline void JobLose(std::uint32_t reason) noexcept {
  std::uint32_t empty = 0;
  (void)shared.job_loss.compare_exchange_strong(empty, reason,
      std::memory_order_release, std::memory_order_relaxed);
}
inline std::uint32_t JobLoss() noexcept { return shared.job_loss.load(std::memory_order_acquire); }
inline std::uint32_t JobRow() noexcept {
  auto used = shared.job_rows.load(std::memory_order_relaxed);
  for (unsigned n = 0; n < kRowLimit; ++n) {
    if (used >= kRowLimit) return 0;
    if (shared.job_rows.compare_exchange_strong(used, used + 1,
            std::memory_order_relaxed, std::memory_order_relaxed)) return used + 1;
  }
  return 0;
}
inline void Lose(LossReason reason, std::uint16_t site) noexcept {
  RecordLoss(reason, site);
  shared.journal.Fail();
}
inline void RecordJournalLoss() noexcept {
  const auto failure = shared.journal.FirstFailure();
  if (failure != capture::Failure::None)
    RecordLoss(static_cast<LossReason>(14 + static_cast<std::uint32_t>(failure)), Site(LossSite::Journal));
}
inline bool RegisterWriter() noexcept {
  if (state.writer) return true;
  auto candidate = shared.next_writer.load(std::memory_order_relaxed);
  // Permanent TLS incarnation IDs: never match/recycle an XThread address.
  // Strong-CAS retries prove registration progress, bounded by kMaxWriters.
  for (std::uint32_t attempt = 0; attempt < capture::Reducer::kMaxWriters; ++attempt) {
    if (FirstLoss()) return false;
    if (candidate >= capture::Reducer::kMaxWriters) break;
    if (shared.next_writer.compare_exchange_strong(candidate, candidate + 1,
            std::memory_order_relaxed, std::memory_order_relaxed)) {
      state.writer = candidate + 1;
      state.capture_logger = rex::thread::current_thread_system_id();
      return true;
    }
  }
  Lose(LossReason::WriterCapacity, Site(LossSite::WriterRegistration));
  return false;
}
inline std::uint64_t Capture(RawRecord raw) noexcept {
  if (FirstLoss() || !RegisterWriter()) return 0;
  std::uint32_t stride = 0;
  if (raw.op == RawOp::AllocatorReuse) {
    stride = REXCVAR_GET(render_handoff_census_stride);
    if (!stride || stride > 1024) {
      Lose(LossReason::InvalidStride, Site(LossSite::AllocatorReuse)); return 0;
    }
  }
  raw.key.writer = state.writer;
  raw.capture_logger = state.capture_logger;
  auto reservation = shared.journal.Reserve();
  if (!reservation) { RecordJournalLoss(); return 0; }
  const auto ticket = reservation.ticket();
  if (raw.op == RawOp::AllocatorReuse) {
    raw.selected = ticket <= 8 || ticket % stride == 0;
  }
  if (!shared.journal.Publish(std::move(reservation), raw)) { RecordJournalLoss(); return 0; }
  return ticket;
}
inline std::uint64_t Thread() noexcept {
  auto* t = rex::system::XThread::IsInThread() ? rex::system::XThread::GetCurrentThread() : nullptr;
  return t && t->is_guest_thread() ? reinterpret_cast<std::uintptr_t>(t) : 0;
}
inline bool Read(std::uint32_t address, std::uint32_t& value) noexcept {
  try { return core_clock::runtime::Read(address, value); }
  catch (...) { return false; }
}
// Checked reads occur only at wrapper entry, before the original acquires its
// locks. No translated host pointer survives this helper or any retail call.
inline bool ReadAllocators(AllocatorSet& values) noexcept {
  for (unsigned i = 0; i < values.size(); ++i) {
    auto& v = values[i];
    if (!Read(kManager + 4 + 4 * i, v.address) || !v.address || (v.address & 3) ||
        v.address > UINT32_MAX - 263 || !Read(v.address + 256, v.count) ||
        !Read(v.address + 260, v.slot) || !v.count || v.count > kMaxSlots || v.slot >= v.count) return false;
  }
  return true;
}
inline MainOrigin CaptureMain(const PPCContext& ctx) noexcept {
  MainOrigin origin;
  const auto thread = Thread();
  const auto& pacing = fixed_iteration::state;
  std::uint32_t main = 0;
  if (ctx.lr != 0x8222AAF0 || !thread || !REXCVAR_GET(fixed_iteration_pacing) ||
      pacing.disabled || pacing.depth || !pacing.coordinator ||
      fixed_iteration::owner.load(std::memory_order_acquire) != thread ||
      !pacing.ticket.serial || !pacing.ticket.iteration ||
      !Read(0x827502F4, main) || main != ctx.r31.u32 || !main || (main & 3)) return origin;
  // Cached, owner-thread-only observation. No time sampling or coordinator
  // ObserveForPublication/Begin/Complete occurs here or on the worker.
  const auto snapshot = pacing.coordinator->Snapshot();
  if (snapshot.status != scheduler::BeginStatus::Busy || snapshot.ticket != pacing.ticket)
    return origin;
  return {thread, pacing.ticket.iteration, pacing.ticket.serial, main};
}
inline bool MainLive(const MainOrigin& origin) noexcept {
  const auto& pacing = fixed_iteration::state;
  if (!origin.thread || Thread() != origin.thread || pacing.disabled || pacing.depth ||
      !pacing.coordinator || fixed_iteration::owner.load(std::memory_order_acquire) != origin.thread ||
      pacing.ticket.iteration != origin.iteration || pacing.ticket.serial != origin.ticket) return false;
  const auto snapshot = pacing.coordinator->Snapshot();
  return snapshot.status == scheduler::BeginStatus::Busy && snapshot.ticket == pacing.ticket;
}
inline const char* Name(Kind kind) noexcept {
  switch (kind) {
  case Kind::Snapshot: return "snapshot";
  case Kind::Adoption: return "adoption";
  case Kind::List: return "list";
  case Kind::Take: return "take";
  case Kind::Discard: return "discard";
  case Kind::Consumer: return "consumer";
  default: return "unknown";
  }
}
inline const char* EventName(const Event& event) noexcept {
  if (event.op == RawOp::AllocatorReuse) return "allocator_reuse";
  if (event.op == RawOp::AllocatorInvalidate) return "allocator_invalidate";
  return Name(event.kind);
}
inline void Queue(const Event& event) noexcept {
  if (state.pending_count == state.pending.size()) {
    Lose(LossReason::QueueCapacity, Site(LossSite::Queue)); return;
  }
  state.pending[state.pending_count++] = event;
}
inline std::string LeaseWords(const LeaseSet& leases) {
  std::string out;
  for (const auto& lease : leases) {
    if (!out.empty()) out += ',';
    out += std::to_string(lease.allocator) + ':' + std::to_string(lease.slot) + ':' +
        std::to_string(lease.slot_count) + ':' + std::to_string(lease.binding) + ':' +
        std::to_string(lease.generation) + ':' + std::to_string(lease.known);
  }
  return out;
}
inline void QueueJob(const Event& event) noexcept {
  if (JobLoss()) return;
  if (state.job_pending_count >= state.job_pending.size()) { JobLose(2); return; }
  state.job_pending[state.job_pending_count++] = event;
}
inline std::string JobWords(std::initializer_list<std::uint64_t> words) {
  std::string text;
  for (const auto word : words) {
    if (!text.empty()) text += ',';
    text += std::to_string(word);
  }
  return text;
}
inline std::string JobLease(const Lease& l) {
  return JobWords({l.allocator, l.slot, l.slot_count, l.binding, l.generation, l.known});
}
template <typename T, std::size_t N>
inline std::string JobArray(const std::array<T, N>& words) {
  std::string text;
  for (const auto word : words) {
    if (!text.empty()) text += ',';
    text += std::to_string(word);
  }
  return text;
}
inline void Publish(const Event& e) {
  REXLOG_INFO("render-handoff-census: schema=4 kind={} sequence={} invocation={} "
      "writer={} capture_logger={} enter_sequence={} read_begin_sequence={} read_end_sequence={} "
      "begin_sequence={} commit_sequence={} stride={} logical_limit=2048 "
      "consumer_sampling=first8_stride_or_invalid_finish retained_invalid_consumer={} "
      "thread={:016X} caller={:08X} entry_sp={:08X} seam_sp={:08X} "
      "main={:08X} iteration={} ticket={} token={} generation={} head={:08X} "
      "entry_valid={} readable={} begin_seen={} commit_seen={} accepted={} "
      "normal_return={} literal_normal_return={} return_abi_valid={} owner_live={} "
      "poisoned={} consumer_seen={} leases={} "
      "arg0={:08X} arg1={:08X} arg2={:08X} arg3={:08X} "
      "host_entry={:08X} guest_entry={:08X} host_seam={:08X} guest_seam={:08X} "
      "host_return={:08X} guest_return={:08X} credited_steps=0 "
      "contract=observed_separate_handoffs_not_resource_lifetime_gpu_completion_or_render_authority",
      EventName(e), e.sequence, e.invocation, e.writer, e.capture_logger,
      e.enter_sequence, e.read_begin_sequence, e.read_end_sequence, e.begin_sequence, e.commit_sequence,
      REXCVAR_GET(render_handoff_census_stride), e.retained_invalid_consumer,
      e.thread, e.caller, e.entry_sp, e.seam_sp,
      e.main.main, e.main.iteration, e.main.ticket, e.token.serial, e.token.generation, e.head,
      e.entry_valid, e.readable, e.begin_seen, e.commit_seen, e.accepted,
      e.normal_return, e.literal_normal_return, e.return_abi_valid, e.owner_live,
      e.poisoned, e.consumer_seen, LeaseWords(e.leases),
      e.args[0], e.args[1], e.args[2], e.args[3], e.host_entry, e.guest_entry,
      e.host_seam, e.guest_seam, e.host_return, e.guest_return);
  REXLOG_INFO("render-handoff-state: schema=4 sequence={} writer={} capture_logger={} staging={} staging_known={} "
      "active_snapshot={} snapshot_publication={} snapshot_known={} "
      "pending_list={} pending_head={:08X} pending_known={} "
      "active_list={} list_publication={} active_head={:08X} list_known={} "
      "events={} started={} committed={} aborted={} snapshot_publications={} "
      "snapshot_adoptions={} list_publications={} list_adoptions={} "
      "superseded_snapshots={} superseded_lists={} duplicate_adoptions={} discards={} "
      "consumer_entries={} consumer_returns={} consumer_invalid={} allocator_reuses={} "
      "allocator_invalidations={} unknown={} capacity_loss={} poisoned={} counters_are_prefix=true",
      e.sequence, e.writer, e.capture_logger, e.staging.token.generation, e.staging.valid,
      e.active_snapshot.token.generation, e.active_snapshot.source_generation, e.active_snapshot.valid,
      e.pending_list.token.generation, e.pending_list.head, e.pending_list.valid,
      e.active_list.token.generation, e.active_list.source_generation, e.active_list.head, e.active_list.valid,
      e.counters.events, e.counters.started, e.counters.committed, e.counters.aborted,
      e.counters.snapshot_publications, e.counters.snapshot_adoptions, e.counters.list_publications,
      e.counters.list_adoptions, e.counters.superseded_snapshots, e.counters.superseded_lists,
      e.counters.duplicate_adoptions, e.counters.discards, e.counters.consumer_entries,
      e.counters.consumer_returns, e.counters.consumer_invalid, e.counters.allocator_reuses,
      e.counters.allocator_invalidations, e.counters.unknown, e.counters.capacity_loss, e.poisoned);
  if (e.consumer_seen) {
    const auto& c = e.consumer;
    // These two six-row snapshots address each ORIGINAL held slot, not the
    // allocator's currently selected slot. Explicit observed/fresh/valid masks
    // distinguish unknown placeholders from a genuinely observed epoch zero.
    // They are copied reducer evidence only: no guest reads or recomputation.
    REXLOG_INFO("render-handoff-consumer: schema=4 sequence={} writer={} capture_logger={} serial={} "
        "thread={:016X} invocation={} caller={:08X} head={:08X} "
        "snapshot_adoption={} snapshot_publication={} list_adoption={} list_publication={} "
        "snapshot_thread={:016X} snapshot_main={:08X} snapshot_iteration={} snapshot_ticket={} "
        "list_thread={:016X} list_main={:08X} list_iteration={} list_ticket={} "
        "snapshot_known={} list_known={} head_matches={} origins_equal={} "
        "leases_known={} leases_unchanged={} snapshot_unchanged={} list_unchanged={} "
        "normal_return={} invalidated={} leases={} "
        "held_entry={} held_finish={} "
        "held_entry_observed_mask={} held_finish_observed_mask={} "
        "held_entry_fresh_mask={} held_finish_fresh_mask={} "
        "held_entry_valid_mask={} held_finish_valid_mask={} "
        "held_binding_changed_mask={} held_generation_changed_mask={} "
        "entry_invalidated={} entry_leases_unchanged={} finish_leases_unchanged={} credited_steps=0 "
        "resource_safe=false gpu_complete=false",
        e.sequence, e.writer, e.capture_logger, c.serial, c.worker.thread, c.worker.invocation, c.worker.caller, c.head,
        c.snapshot_adoption, c.snapshot_publication, c.list_adoption, c.list_publication,
        c.snapshot_origin.thread, c.snapshot_origin.main, c.snapshot_origin.iteration, c.snapshot_origin.ticket,
        c.list_origin.thread, c.list_origin.main, c.list_origin.iteration, c.list_origin.ticket,
        c.snapshot_known, c.list_known, c.head_matches, c.origins_equal, c.leases_known,
        c.leases_unchanged, c.snapshot_unchanged, c.list_unchanged, c.normal_return,
        c.invalidated, LeaseWords(c.leases), LeaseWords(c.held_entry), LeaseWords(c.held_finish),
        c.held_entry_observed_mask, c.held_finish_observed_mask,
        c.held_entry_fresh_mask, c.held_finish_fresh_mask,
        c.held_entry_valid_mask, c.held_finish_valid_mask,
        c.held_binding_changed_mask, c.held_generation_changed_mask,
        c.entry_invalidated, c.entry_leases_unchanged, c.finish_leases_unchanged);
  }
}
// Invoke only after a wrapper's original returns normally with restored LR/SP.
// An unwind can still hold guest locks: its destructor queues, NEVER drains.
inline void PublishJob(const Event& e, std::uint32_t publication) {
  if (e.job_end) {
    const auto& c = e.consumer;
    REXLOG_INFO("render-job-range-end: schema=2 publication={} sequence={} writer={} "
        "capture_logger={} thread={:016X} invocation={} stride={} output_limit=2048 "
        "sampling=consumer_first8_or_stride serial={} reads={} caller={:08X} entry_sp={:08X} "
        "head={:08X} list_adoption={} list_publication={} list_origin={} held={} held_finish={} "
        "consumer_flags={} receipt_flags={} shared_loss={:08X} local_loss={} credited_steps=0 "
        "contract=pointer_load_range_join_not_overwrite_release_or_render_permission",
        publication, e.sequence, e.writer, e.capture_logger, e.thread, e.invocation,
        REXCVAR_GET(render_handoff_census_stride), c.serial, e.job_reads, e.caller, e.entry_sp,
        c.head, c.list_adoption, c.list_publication,
        JobWords({c.list_origin.thread,c.list_origin.iteration,c.list_origin.ticket,c.list_origin.main}),
        JobLease(c.leases[0]), JobLease(c.held_finish[0]),
        JobWords({c.list_known,c.entry_invalidated,c.normal_return,c.invalidated,c.list_unchanged,
                  c.leases_unchanged,c.finish_leases_unchanged}),
        JobWords({e.entry_valid,e.literal_normal_return,e.return_abi_valid,e.owner_live,e.consumer_seen}),
        FirstLoss(), JobLoss());
    return;
  }
  const auto& j = e.job; const auto& r = j.allocation; const auto& p = r.producer;
  const auto& c = j.event.consumer; const auto& a = r.reservation; const auto& n = j.counters;
  REXLOG_INFO("render-job-range-read: schema=2 publication={} sequence={} writer={} "
      "capture_logger={} thread={:016X} invocation={} stride={} output_limit=2048 "
      "sampling=consumer_first8_or_stride serial={} ordinal={} caller={:08X} entry_sp={:08X} "
      "seam_sp={:08X} pointer={:08X} args={} host={:08X} guest={:08X} "
      "head={:08X} list_adoption={} list_publication={} list_origin={} held={} read_lease={} "
      "consumer_flags={} event_valid={} allocation_id={} producer={} stage_tickets={} "
      "reservation={} pointers={} begin_lease={} reserved_lease={} return_lease={} publish_lease={} "
      "allocation_flags={} result_flags={} address_candidates={} candidate_count={} counters={} "
      "shared_loss={:08X} local_loss={} credited_steps=0 "
      "contract=pointer_load_range_join_not_overwrite_release_or_render_permission",
      publication,e.sequence,e.writer,e.capture_logger,e.thread,e.invocation,
      REXCVAR_GET(render_handoff_census_stride),c.serial,c.ordinal,e.caller,e.entry_sp,e.seam_sp,
      j.event.pointer,JobWords({e.args[0],e.args[1],e.args[2],e.args[3]}),e.host_seam,e.guest_seam,
      c.head,c.list_adoption,c.list_publication,
      JobWords({c.list_origin.thread,c.list_origin.iteration,c.list_origin.ticket,c.list_origin.main}),
      JobLease(c.held),JobLease(j.read_lease),
      JobWords({c.current,c.list_known,c.list_current,c.entry_invalidated}),j.event.valid,r.id,
      JobWords({p.key.writer,p.key.invocation,p.main.thread,p.main.iteration,p.main.ticket,p.main.main,
                p.caller,p.entry_sp,p.manager,p.valid}),
      JobWords({r.enter_ticket,r.begin_ticket,r.reserve_ticket,r.return_ticket,r.publish_ticket,r.finish_ticket}),
      JobWords({a.allocator,a.returned,a.rounded,a.oldcursor,a.newcursor,a.slot_bytes,a.total}),
      JobWords({r.allocator,r.returned,r.published}),JobLease(r.begin_lease),JobLease(r.reserved_lease),
      JobLease(r.return_lease),JobLease(r.publish_lease),
      JobWords({r.allocation_seen,r.reservation_seen,r.return_seen,r.publish_seen,r.finished,r.normal,
                r.invalidated,r.range_matches,r.lease_matches,r.overlap,r.allocation_failed,r.missing}),
      JobWords({j.candidate_known,j.matched,j.consumer_held_matches,j.read_lease_matches,j.consumer_current,
                j.ambiguous,j.unknown,j.poisoned}),j.address_candidates,j.candidate_count,
      JobWords({n.builds,n.allocation_begins,n.reservations,n.allocation_returns,n.publishes,n.build_finishes,
                n.reads,n.matches,n.unknown,n.mismatches,n.missing,n.overlaps,n.failures,n.capacity_loss}),
      FirstLoss(),JobLoss());
}
inline void PublishJobWindow(const Event& e, std::uint32_t publication, bool drained) {
  const auto& w = e.job_window;
  const auto& close = e.job_close_summary;
  const auto& n = close.counters;
  REXLOG_INFO("render-job-range-{}: schema=2 publication={} sequence={} writer={} "
      "capture_logger={} thread={:016X} caller={:08X} entry_sp={:08X} origin={} "
      "close_ticket={} drain_ticket={} admission_limit=8192 admitted_builds={} "
      "selected_reads={} selected_consumers={} selected_ends={} "
      "pending_mask={:016X} pending_selected_mask={:016X} pending_invocations={} "
      "active_builds={} active_writer_mask={:016X} active_record_ids={} "
      "ignored_after_close={} closed={} drained={} poisoned={} counters={} "
      "stride={} output_limit=2048 sampling=consumer_first8_or_stride "
      "reason=build_admission_capacity shared_loss={:08X} local_loss={} credited_steps=0 "
      "contract=ordered_capture_cutoff_not_resource_release_or_scheduling",
      drained ? "drain" : "close", publication,e.sequence,e.writer,e.capture_logger,e.thread,
      e.caller,e.entry_sp,JobWords({e.main.thread,e.main.iteration,e.main.ticket,e.main.main}),
      w.close_ticket,w.drain_ticket,w.admitted_builds,w.selected_reads,w.selected_consumers,w.selected_ends,
      w.pending_mask,w.pending_selected_mask,JobArray(w.pending_invocations),
      close.active_builds,close.active_writer_mask,JobArray(close.active_record_ids),
      w.ignored_after_close,w.closed,w.drained,close.poisoned,
      JobWords({n.builds,n.allocation_begins,n.reservations,n.allocation_returns,n.publishes,n.build_finishes,
                n.reads,n.matches,n.unknown,n.mismatches,n.missing,n.overlaps,n.failures,n.capacity_loss}),
      REXCVAR_GET(render_handoff_census_stride),FirstLoss(),JobLoss());
}
inline void Drain() noexcept {
  FpGuard fp;
  // The only model execution site. TryDrain claims once, stops at a not-ready
  // ticket, and performs at most kDrainBatch records. Busy/Gap are deferral.
  // Logging happens AFTER releasing the reducer claim; records retain capture
  // writer/logger identities even when this emitter is another host thread.
  (void)shared.journal.TryDrain(kDrainBatch, [](std::uint64_t ticket, const RawRecord& raw) noexcept {
    if (FirstLoss()) { shared.reducer.Poison(); shared.journal.Fail(); return; }
    const auto event = shared.reducer.Reduce(ticket, raw);
    if (shared.reducer.Failed()) {
      Lose(LossReason::ReducerFailure, Site(LossSite::Reduction));
      return;
    }
    if (event.emit) Queue(event);
    if (shared.reducer.JobFailed()) JobLose(3);
    if (event.job_emit || event.job_close || event.job_drained) QueueJob(event);
  });
  RecordJournalLoss();
  for (unsigned i = 0; i < state.pending_count; ++i) {
    if (!shared.rows.Reserve()) {
      Lose(LossReason::RowCapacity, Site(LossSite::RowAdmission)); break;
    }
    try { Publish(state.pending[i]); }
    catch (...) { Lose(LossReason::PublishException, Site(LossSite::Publish)); }
  }
  state.pending_count = 0;
  for (unsigned i = 0; i < state.job_pending_count; ++i) {
    if (JobLoss()) break;
    const auto& event = state.job_pending[i];
    // One raw transition may owe both a selected End and a Drain (or Close
    // and immediate Drain). Each literal output consumes the unchanged budget.
    const auto publish = [&](unsigned kind) {
      if (JobLoss()) return;
      const auto publication = JobRow();
      if (!publication) { JobLose(1); return; }
      try {
        if (!kind) PublishJob(event, publication);
        else PublishJobWindow(event, publication, kind == 2);
      } catch (...) { JobLose(5); }
    };
    if (event.job_emit) publish(0);
    if (event.job_close) publish(1);
    if (event.job_drained) publish(2);
  }
  state.job_pending_count = 0;
  const auto first_loss = FirstLoss();
  if (first_loss && !state.loss_reported) {
    state.loss_reported = true;
    try { REXLOG_INFO("render-handoff-loss: schema=3 loss=true further_qualification=false "
                     "packed_code={:08X} reason={} site={} "
                     "contract=contention_capacity_wrap_or_capture_failure",
                     first_loss, first_loss >> 16, first_loss & 0xFFFF); } catch (...) {}
  }
  if (shared.job_observed.load(std::memory_order_acquire)) {
    const auto local = JobLoss();
    if ((local && !state.job_loss_reported) || (first_loss && !state.job_shared_loss_reported)) {
      state.job_loss_reported |= local != 0; state.job_shared_loss_reported |= first_loss != 0;
      try { REXLOG_INFO("render-job-range-loss: schema=2 local_loss={} shared_loss={:08X} "
          "reserved_rows={} output_limit=2048 further_qualification=false ordered_loss_boundary=false "
          "contract=immutable_seals_not_complete_tail",
          local,first_loss,shared.job_rows.load(std::memory_order_relaxed)); } catch (...) {}
    }
  }
}

class Scope {
 public:
  Scope(Kind kind, const PPCContext& ctx) noexcept : kind_(kind) {
    FpGuard fp;
    if (!Enabled()) return;
    enabled_ = true;
    const unsigned index = static_cast<unsigned>(kind);
    previous_ = state.current[index];
    state.current[index] = this;
    if (previous_) Lose(LossReason::NestedScope, Site(LossSite::ScopeConstruction, kind_));
    auto& invocation = state.invocations[index];
    if (invocation == kInvocationLimit) {
      Lose(LossReason::InvocationCapacity, Site(LossSite::ScopeConstruction, kind_)); return;
    }
    entry_.key.kind = kind;
    entry_.key.invocation = ++invocation;
    entry_.thread = Thread();
    entry_.caller = static_cast<std::uint32_t>(ctx.lr);
    entry_.entry_sp = ctx.r1.u32;
    entry_.host_csr = fp.saved;
    entry_.guest_csr = ctx.fpscr.csr;
    const auto stride = REXCVAR_GET(render_handoff_census_stride);
    if (!stride || stride > 1024) {
      Lose(LossReason::InvalidStride, Site(LossSite::ScopeConstruction, kind_)); return;
    }
    entry_.selected = invocation <= 8 || invocation % stride == 0;
    if (!RegisterWriter()) return;
    entry_.key.writer = state.writer;
    entry_.capture_logger = state.capture_logger;
    try { Enter(ctx); }
    catch (...) { Lose(LossReason::CaptureException, Site(LossSite::ScopeConstruction, kind_)); }
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;
  ~Scope() {
    FpGuard fp;
    if (!enabled_) return;
    if (!finished_) Finish(false, false, 0, 0);
    state.current[static_cast<unsigned>(kind_)] = previous_;
  }
  void Complete(const PPCContext& ctx) noexcept {
    FpGuard fp;
    if (!enabled_ || finished_) return;
    const bool normal = ctx.lr == entry_.caller && ctx.r1.u32 == entry_.entry_sp;
    Finish(true, normal, fp.saved, ctx.fpscr.csr);
    if (normal && entry_.entry_valid && !previous_) Drain();
  }
  bool Matches(std::uint32_t sp, std::uint32_t frame) const noexcept {
    return enabled_ && !finished_ && !previous_ &&
        state.current[static_cast<unsigned>(kind_)] == this &&
        entry_.entry_sp >= frame && sp == entry_.entry_sp - frame;
  }
  void Begin(std::uint32_t sp, bool seam, std::uint32_t head,
             std::array<std::uint32_t, 4> args, std::uint32_t host,
             std::uint32_t guest) noexcept {
    seam_attempted_ = true;
    if (begin_seen_ || commit_seen_) {
      Lose(LossReason::DuplicateBegin, Site(LossSite::ScopeBegin, kind_)); return;
    }
    begin_seen_ = true; head_ = head;
    EnsureEntered();
    auto raw = entry_;
    raw.op = RawOp::Begin; raw.seam_sp = sp; raw.head = head; raw.args = args;
    raw.host_csr = host; raw.guest_csr = guest;
    raw.seam_valid = seam; raw.owner_live = OwnerLive();
    Capture(raw);
  }
  void Commit(bool seam, std::uint32_t host, std::uint32_t guest) noexcept {
    seam_attempted_ = true;
    if (!begin_seen_ || commit_seen_) {
      Lose(LossReason::DuplicateCommit, Site(LossSite::ScopeCommit, kind_)); return;
    }
    commit_seen_ = true;
    EnsureEntered();
    auto raw = entry_;
    raw.op = RawOp::Commit; raw.head = head_;
    raw.host_csr = host; raw.guest_csr = guest;
    raw.seam_valid = seam; raw.owner_live = OwnerLive();
    Capture(raw);
  }
  const MainOrigin& Main() const noexcept { return entry_.main; }
  std::uint32_t Head() const noexcept { return head_; }
  bool MainValid() const noexcept { return enabled_ && !finished_ && entry_.entry_valid && MainLive(entry_.main); }
  // Value-only side-observer context. This neither samples time nor touches
  // the reducer, its consumer token, or the original handoff lifecycle.
  bool CopyObserverContextCached(RawRecord& value, std::uint32_t sp,
                                 std::uint32_t frame) const noexcept {
    if (!Matches(sp, frame) || !entry_.entry_valid) return false;
    value = entry_;
    return true;
  }

 private:
  bool OwnerLive() const noexcept {
    return (kind_ == Kind::Snapshot || kind_ == Kind::List)
        ? MainLive(entry_.main) : Thread() == entry_.thread && entry_.thread;
  }
  void EnsureEntered() noexcept {
    if (entered_) return;
    auto raw = entry_;
    raw.op = RawOp::Enter;
    entered_ = Capture(raw) != 0;
  }
  void ReadEntry(const PPCContext& ctx) noexcept {
    // Receipt publication brackets the checked reads themselves. ALL-address
    // allocator tap records in this interval invalidate the reducer's bracket.
    // No translated pointer survives a read or retail callback. No claims about
    // physical writes whose producer has not reached its post-store tap.
    auto raw = entry_;
    raw.op = RawOp::ReadBegin;
    if (!Capture(raw)) return;
    AllocatorSet words{};
    std::uint32_t head = 0;
    bool readable = false;
    if (kind_ == Kind::List) {
      readable = ctx.lr == 0x823603BC && ctx.r3.u32 == kManager && ReadAllocators(words);
    } else {
      readable = entry_.entry_valid && Read(kManager + 100, head) && ReadAllocators(words);
    }
    raw.op = RawOp::ReadEnd;
    raw.allocators = words; raw.head = head; raw.readable = readable;
    Capture(raw);
  }
  void Enter(const PPCContext& ctx) {
    entry_.entry_valid = entry_.thread && !previous_;
    switch (kind_) {
    case Kind::Snapshot:
      entry_.main = CaptureMain(ctx);
      entry_.entry_valid &= entry_.main.thread != 0;
      break;
    case Kind::Adoption:
      entry_.entry_valid &= ctx.lr == 0x8234E038 || ctx.lr == 0x8234E17C;
      break;
    case Kind::List: {
      auto* parent = state.current[static_cast<unsigned>(Kind::Snapshot)];
      entry_.entry_valid &= ctx.lr == 0x823603BC && ctx.r3.u32 == kManager &&
          parent && parent->MainValid() && parent->Main().thread == entry_.thread;
      if (parent) entry_.main = parent->Main();
      break;
    }
    case Kind::Take:
      entry_.entry_valid &= ctx.lr == 0x8234E150 && ctx.r3.u32 == kManager;
      break;
    case Kind::Discard:
      entry_.entry_valid &= ctx.lr == 0x8234E44C && ctx.r3.u32 == kManager;
      break;
    case Kind::Consumer:
      entry_.entry_valid &= ctx.lr == 0x8234EA1C && ctx.r3.u32 == kManager;
      break;
    default: Lose(LossReason::InvalidKind, Site(LossSite::EnterDispatch, kind_)); return;
    }
    entry_.owner_live = OwnerLive();
    // Worker polls publish their stored entry descriptor lazily at first seam
    // (or abnormal Finish). Its journal ticket is descriptor append order,
    // NEVER a literal wrapper-entry timestamp. Clean polls produce no records.
    if (kind_ != Kind::Adoption && kind_ != Kind::Take) EnsureEntered();
    if (kind_ == Kind::List || kind_ == Kind::Consumer) ReadEntry(ctx);
  }
  void Finish(bool literal, bool abi, std::uint32_t host, std::uint32_t guest) noexcept {
    const bool normal = literal && abi;
    const bool owner_live = OwnerLive();
    // Retain the V317 audited no-transfer omission. Every entry still advances
    // invocation accounting/caps; selected no-transfer bundles are intentionally
    // absent, never fabricated as zero-sequence model prefixes.
    if ((kind_ == Kind::Adoption || kind_ == Kind::Take) && normal &&
        entry_.entry_valid && !previous_ && owner_live &&
        state.current[static_cast<unsigned>(kind_)] == this && !seam_attempted_ &&
        !begin_seen_ && !commit_seen_ && !entered_) {
      finished_ = true;
      return;
    }
    EnsureEntered();
    auto raw = entry_;
    raw.op = RawOp::Finish;
    raw.literal_normal_return = literal; raw.return_abi_valid = abi;
    raw.owner_live = owner_live; raw.host_csr = host; raw.guest_csr = guest;
    Capture(raw);
    finished_ = true;
  }
  Kind kind_;
  Scope* previous_ = nullptr;
  RawRecord entry_{};
  std::uint32_t head_ = 0;
  bool enabled_ = false, finished_ = false, entered_ = false;
  bool seam_attempted_ = false, begin_seen_ = false, commit_seen_ = false;
};

#define THPS_RENDER_HANDOFF_SCOPE(Name, KindName) \
  class Name final : public Scope { \
   public: explicit Name(const PPCContext& ctx) noexcept : Scope(Kind::KindName, ctx) {} \
  }
THPS_RENDER_HANDOFF_SCOPE(SnapshotPublishScope, Snapshot);
THPS_RENDER_HANDOFF_SCOPE(SnapshotAdoptScope, Adoption);
THPS_RENDER_HANDOFF_SCOPE(ListPublishScope, List);
THPS_RENDER_HANDOFF_SCOPE(ListTakeScope, Take);
THPS_RENDER_HANDOFF_SCOPE(ListDiscardScope, Discard);
THPS_RENDER_HANDOFF_SCOPE(ConsumerScope, Consumer);
#undef THPS_RENDER_HANDOFF_SCOPE

inline Scope* Current(Kind kind) noexcept {
  auto* scope = state.current[static_cast<unsigned>(kind)];
  if (!scope) Lose(LossReason::MissingScope, Site(LossSite::CurrentScope, kind));
  return scope;
}
inline void SnapshotCopyBegin(std::uint32_t sp, std::uint32_t dst, std::uint32_t src,
    std::uint32_t bytes, std::uint32_t lock, std::uint32_t guest) noexcept {
  FpGuard fp;
  if (!Enabled()) return;
  if (auto* s = Current(Kind::Snapshot)) s->Begin(sp,
      s->Matches(sp, 144) && dst == kStaging && src == kSource && bytes == kSnapshotBytes &&
      lock == kSnapshotLock, 0, {dst, src, bytes, lock}, fp.saved, guest);
}
inline void SnapshotCopyCommit(std::uint32_t sp, std::uint32_t global_base,
    std::uint32_t value, std::uint32_t lock, std::uint32_t guest) noexcept {
  FpGuard fp;
  if (!Enabled()) return;
  if (auto* s = Current(Kind::Snapshot)) s->Commit(s->Matches(sp, 144) &&
      global_base == kGlobalBase && value == 1 && lock == kSnapshotLock, fp.saved, guest);
}
inline void AdoptionCopyBegin(std::uint32_t sp, std::uint32_t dst, std::uint32_t src,
    std::uint32_t bytes, std::uint32_t global_base, std::uint32_t lock,
    std::uint32_t active, std::uint32_t guest) noexcept {
  FpGuard fp;
  if (!Enabled()) return;
  if (auto* s = Current(Kind::Adoption)) s->Begin(sp, s->Matches(sp, 128) &&
      dst == kActive && active == kActive && src == kStaging && bytes == kSnapshotBytes &&
      global_base == kGlobalBase && lock == kSnapshotLock, 0, {dst, src, bytes, lock}, fp.saved, guest);
}
inline void AdoptionCopyCommit(std::uint32_t sp, std::uint32_t active,
    std::uint32_t zero, std::uint32_t lock, std::uint32_t guest) noexcept {
  FpGuard fp;
  if (!Enabled()) return;
  if (auto* s = Current(Kind::Adoption)) s->Commit(s->Matches(sp, 128) &&
      active == kActive && !zero && lock == kSnapshotLock, fp.saved, guest);
}
inline void ListCopyBegin(std::uint32_t sp, std::uint32_t manager, std::uint32_t head,
    std::uint32_t zero, std::uint32_t lock, std::uint32_t guest) noexcept {
  FpGuard fp;
  if (!Enabled()) return;
  if (auto* s = Current(Kind::List)) s->Begin(sp, s->Matches(sp, 208) &&
      manager == kManager && !zero && lock == kListLock, head,
      {manager, head, zero, lock}, fp.saved, guest);
}
inline void ListCopyCommit(std::uint32_t sp, std::uint32_t manager, std::uint32_t head,
    std::uint32_t lock, std::uint32_t guest) noexcept {
  FpGuard fp;
  if (!Enabled()) return;
  if (auto* s = Current(Kind::List)) s->Commit(s->Matches(sp, 208) &&
      manager == kManager && head == s->Head() && lock == kListLock, fp.saved, guest);
}
inline void TakeCopyBegin(std::uint32_t sp, std::uint32_t manager, std::uint32_t head,
    std::uint32_t zero, std::uint32_t lock, std::uint32_t guest) noexcept {
  FpGuard fp;
  if (!Enabled()) return;
  if (auto* s = Current(Kind::Take)) s->Begin(sp, s->Matches(sp, 112) &&
      manager == kManager && !zero && lock == kListLock, head,
      {manager, head, zero, lock}, fp.saved, guest);
}
inline void TakeCopyCommit(std::uint32_t sp, std::uint32_t manager,
    std::uint32_t zero, std::uint32_t lock, std::uint32_t guest) noexcept {
  FpGuard fp;
  if (!Enabled()) return;
  if (auto* s = Current(Kind::Take)) s->Commit(s->Matches(sp, 112) &&
      manager == kManager && !zero && lock == kListLock, fp.saved, guest);
}
inline void AllocatorReuse(std::uint32_t allocator, std::uint32_t newslot,
                            std::uint32_t guest) noexcept {
  FpGuard fp;
  if (!Enabled()) return;
  const auto stride = REXCVAR_GET(render_handoff_census_stride);
  if (!stride || stride > 1024) {
    Lose(LossReason::InvalidStride, Site(LossSite::AllocatorReuse)); return;
  }
  // Capture EVERY tap, even currently unwatched addresses. Only the reducer
  // can decide watched membership after interpreting preceding read receipts.
  RawRecord raw;
  raw.op = RawOp::AllocatorReuse; raw.thread = Thread();
  raw.address = allocator; raw.slot = newslot;
  raw.host_csr = fp.saved; raw.guest_csr = guest;
  Capture(raw);
}
inline void AllocatorInvalidate(std::uint32_t allocator, std::uint32_t reason,
                                 std::uint32_t guest) noexcept {
  FpGuard fp;
  if (!Enabled()) return;
  RawRecord raw;
  raw.op = RawOp::AllocatorInvalidate; raw.thread = Thread();
  raw.address = allocator; raw.args = {allocator, reason, 0, 0}; raw.selected = true;
  raw.host_csr = fp.saved; raw.guest_csr = guest;
  Capture(raw);
}
}  // namespace thps8::render_handoff::runtime
#endif
