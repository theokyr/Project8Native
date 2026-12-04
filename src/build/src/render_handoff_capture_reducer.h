#pragma once

// Serialized, value-only interpretation of the Journal's contiguous ticket
// prefix. Capture supplies observations, never reducer tokens or guest spans.
// No observation here is a scheduling, resource-lifetime, or GPU certificate.
#include "render_handoff_census.h"
#include "render_job_range_census.h"
#include <array>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace thps8::render_handoff::capture {
enum class Kind : unsigned { Snapshot, Adoption, List, Take, Discard, Consumer, Count };
enum class RawOp : unsigned {
  Enter, ReadBegin, ReadEnd, Begin, Commit, Finish, AllocatorReuse, AllocatorInvalidate,
  JobBuildEnter, JobAllocateBegin, JobReserve, JobAllocateReturn,
  JobPublish, JobBuildFinish, JobRead, JobWindowClose
};
struct ScopeKey {
  std::uint32_t writer = 0;
  Kind kind = Kind::Count;
  std::uint64_t invocation = 0;
  bool operator==(const ScopeKey&) const = default;
};
struct AllocatorWords { std::uint32_t address = 0, count = 0, slot = 0; };
using AllocatorSet = std::array<AllocatorWords, kAllocatorCount>;
struct RawRecord {
  RawOp op = RawOp::Enter;
  ScopeKey key{};
  std::uint64_t thread = 0, capture_logger = 0;
  MainOrigin main{};
  std::uint32_t caller = 0, entry_sp = 0, seam_sp = 0, head = 0;
  std::uint32_t address = 0, count = 0, slot = 0, host_csr = 0, guest_csr = 0;
  std::array<std::uint32_t, 4> args{};
  AllocatorSet allocators{};
  bool entry_valid = false, readable = false, seam_valid = false, owner_live = false;
  bool selected = false, literal_normal_return = false, return_abi_valid = false;
};
struct JobWindow {
  std::uint64_t close_ticket = 0, drain_ticket = 0;
  std::uint64_t selected_reads = 0, selected_consumers = 0, selected_ends = 0;
  std::uint64_t pending_mask = 0, pending_selected_mask = 0, ignored_after_close = 0;
  std::array<std::uint64_t, 64> pending_invocations{};
  std::uint32_t admitted_builds = 0;
  bool closed = false, drained = false;
};
struct ReducedEvent {
  Kind kind = Kind::Count;
  RawOp op = RawOp::Enter;
  std::uint32_t writer = 0;
  std::uint64_t sequence = 0, invocation = 0, thread = 0, capture_logger = 0;
  std::uint64_t enter_sequence = 0, read_begin_sequence = 0, read_end_sequence = 0;
  std::uint64_t begin_sequence = 0, commit_sequence = 0;
  std::uint32_t caller = 0, entry_sp = 0, seam_sp = 0, head = 0;
  MainOrigin main{};
  Token token{};
  LeaseSet leases{};
  Consumer consumer{};
  Generation staging{}, active_snapshot{}, pending_list{}, active_list{};
  Counters counters{};
  std::array<std::uint32_t, 4> args{};
  std::uint32_t host_entry = 0, guest_entry = 0, host_seam = 0, guest_seam = 0;
  std::uint32_t host_return = 0, guest_return = 0;
  bool entry_valid = false, readable = false, begin_seen = false, commit_seen = false;
  bool accepted = false, normal_return = false, poisoned = false, consumer_seen = false;
  bool literal_normal_return = false, return_abi_valid = false, owner_live = false;
  bool emit = false, retained_invalid_consumer = false;
  // Independent side-observer output. Never charged to the handoff row budget.
  render_job_range::Result job{};
  std::uint32_t job_reads = 0;
  bool job_emit = false, job_end = false;
  bool job_close = false, job_drained = false;
  render_job_range::CloseSummary job_close_summary{};
  JobWindow job_window{};
};
static_assert(std::is_trivially_copyable_v<RawRecord>);
static_assert(sizeof(RawRecord) <= 256);
static_assert(std::is_trivially_copyable_v<ReducedEvent>);

class Reducer {
 public:
  static constexpr std::uint32_t kMaxWriters = 64;
  static constexpr std::uint64_t kMaxInvocations = 65536;
  explicit Reducer(Limits limits = {}) noexcept : census_(limits) {}
  bool Failed() const noexcept { return failed_ || census_.Snapshot().poisoned; }
  void Poison() noexcept { failed_ = true; census_.Poison(); jobs_.Poison(); }
  bool JobFailed() const noexcept { return jobs_.Failed(); }
  CensusSnapshot Snapshot() const noexcept { return census_.Snapshot(); }
  std::uint64_t LastTicket() const noexcept { return last_ticket_; }

  // Called only by the Journal's successful drain claimant, in capture-ticket
  // order. A malformed/missing record is permanent loss; there is no reset.
  ReducedEvent Reduce(std::uint64_t ticket, const RawRecord& r) noexcept {
    ReducedEvent result;
    if (Failed()) { Poison(); result.poisoned = true; return result; }
    if (!ticket || last_ticket_ == UINT64_MAX || ticket != last_ticket_ + 1) return Fatal();
    last_ticket_ = ticket;
    if (!r.key.writer || r.key.writer > kMaxWriters || !r.capture_logger) return Fatal();
    auto& writer = writers_[r.key.writer - 1];
    if (!writer.seen) {
      // A numeric guest-thread address is not an incarnation. A fresh writer
      // reusing it cannot inherit the previous writer's origins or invocations.
      for (const auto& other : writers_)
        if (r.thread && other.seen && other.thread == r.thread) return Fatal();
      writer.seen = true; writer.thread = r.thread; writer.logger = r.capture_logger;
    } else if (writer.thread != r.thread || writer.logger != r.capture_logger) return Fatal();

    if (r.op >= RawOp::JobBuildEnter && r.op <= RawOp::JobWindowClose)
      return Job(ticket, r, writer);

    if (r.op == RawOp::AllocatorReuse || r.op == RawOp::AllocatorInvalidate) {
      if (r.key.kind != Kind::Count || r.key.invocation) return Fatal();
      // Count ALL physical addresses, including ones not yet bound. Otherwise
      // a first-binding read could straddle a mutation and invent a fresh lease.
      if (allocator_epoch_ == UINT64_MAX) return Fatal();
      ++allocator_epoch_;
      bool watched = false;
      std::uint32_t count = r.count;
      for (const auto& a : census_.Snapshot().allocators) {
        if (a.address && a.address == r.address) {
          watched = true;
          if (!count) count = a.slot_count;
        }
      }
      const bool accepted = watched && r.op == RawOp::AllocatorReuse
          ? census_.ReuseAllocator(r.address, count, r.slot) : false;
      if (watched && r.op == RawOp::AllocatorInvalidate) census_.InvalidateAllocator(r.address);
      result.kind = Kind::Count; result.op = r.op; result.writer = r.key.writer;
      result.thread = r.thread; result.capture_logger = r.capture_logger;
      result.args = r.op == RawOp::AllocatorReuse
          ? std::array<std::uint32_t, 4>{r.address, r.slot, count, 0}
          : std::array<std::uint32_t, 4>{r.address, r.args[1], 0, 0};
      result.host_seam = r.host_csr; result.guest_seam = r.guest_csr;
      result.leases = census_.CaptureLeases();
      result.accepted = accepted; result.emit = r.selected && watched;
      Stamp(result, ticket); return result;
    }
    const auto index = static_cast<unsigned>(r.key.kind);
    if (index >= static_cast<unsigned>(Kind::Count) || !r.key.invocation ||
        r.key.invocation > kMaxInvocations) return Fatal();
    auto& scope = writer.scopes[index];
    if (r.op == RawOp::Enter) {
      if (scope.active || r.key.invocation <= scope.last_invocation) return Fatal();
      scope = {}; scope.active = true; scope.last_invocation = r.key.invocation;
      scope.selected = r.selected;
      auto& e = scope.event;
      e.kind = r.key.kind; e.writer = r.key.writer; e.invocation = r.key.invocation;
      e.thread = r.thread; e.capture_logger = r.capture_logger;
      e.enter_sequence = ticket; e.caller = r.caller; e.entry_sp = r.entry_sp;
      e.main = r.main; e.head = r.head; e.entry_valid = r.entry_valid;
      e.host_entry = r.host_csr; e.guest_entry = r.guest_csr;
      if (e.entry_valid && (!r.thread || ((e.kind == Kind::Snapshot || e.kind == Kind::List) &&
          r.main.thread != r.thread))) return Fatal();
      if (e.kind == Kind::Discard) {
        e.accepted = census_.Discard(e.entry_valid ? Worker(scope) : WorkerOrigin{});
        e.begin_seen = true; e.begin_sequence = ticket;
      }
    } else {
      if (!scope.active || r.key.invocation != scope.last_invocation) return Fatal();
      auto& e = scope.event;
      if (r.op == RawOp::ReadBegin) {
        if ((e.kind != Kind::List && e.kind != Kind::Consumer) ||
            scope.read_started || e.begin_seen || e.consumer_seen) return Fatal();
        scope.read_started = true; scope.read_epoch = allocator_epoch_;
        e.read_begin_sequence = ticket;
      } else if (r.op == RawOp::ReadEnd) {
        if (!scope.read_started || scope.read_ended || e.begin_seen || e.consumer_seen) return Fatal();
        scope.read_ended = true; e.read_end_sequence = ticket;
        e.readable = r.readable && scope.read_epoch == allocator_epoch_;
        if (e.kind == Kind::List) {
          if (e.readable) {
            bool binding_changed = false;
            for (unsigned i = 0; i < kAllocatorCount; ++i) {
              const auto& a = r.allocators[i];
              const auto before = census_.Snapshot().allocators[i];
              census_.ObserveAllocator(i, a.address, a.count, a.slot);
              const auto after = census_.Snapshot().allocators[i];
              binding_changed |= before.binding != after.binding || before.bound != after.bound;
            }
            if (binding_changed) {
              if (allocator_epoch_ == UINT64_MAX) return Fatal();
              ++allocator_epoch_;
            }
            e.leases = census_.CaptureLeases();
          } else e.entry_valid = false;
        } else {
          e.head = r.head;
          e.leases = ObservedLeases(r.allocators, e.readable);
          e.consumer = census_.CaptureConsumer(e.entry_valid ? Worker(scope) : WorkerOrigin{},
                                               e.head, e.leases);
          e.consumer_seen = true; e.begin_sequence = ticket;
        }
      } else if (r.op == RawOp::Begin) {
        if (index >= static_cast<unsigned>(Kind::Discard) || e.begin_seen || e.commit_seen ||
            (e.kind == Kind::List && !scope.read_ended)) return Fatal();
        e.begin_seen = true; e.begin_sequence = ticket; e.seam_sp = r.seam_sp;
        e.head = r.head; e.args = r.args; e.host_seam = r.host_csr; e.guest_seam = r.guest_csr;
        e.owner_live = r.owner_live;
        const bool valid = e.entry_valid && r.seam_valid && r.owner_live;
        switch (e.kind) {
        case Kind::Snapshot: e.token = census_.SnapshotBegin(valid ? e.main : MainOrigin{}); break;
        case Kind::Adoption: e.token = census_.AdoptionBegin(valid ? Worker(scope) : WorkerOrigin{}); break;
        case Kind::List: e.token = census_.ListPublishBegin(valid ? e.main : MainOrigin{}, e.head, e.leases); break;
        case Kind::Take: e.token = census_.TakeBegin(valid ? Worker(scope) : WorkerOrigin{}, e.head); break;
        default: return Fatal();
        }
      } else if (r.op == RawOp::Commit) {
        if (index >= static_cast<unsigned>(Kind::Discard) || !e.begin_seen || e.commit_seen) return Fatal();
        e.commit_seen = true; e.commit_sequence = ticket; e.owner_live = r.owner_live;
        e.host_seam = r.host_csr; e.guest_seam = r.guest_csr;
        if (!r.seam_valid || !e.entry_valid || !r.owner_live) Abort(scope);
        else switch (e.kind) {
        case Kind::Snapshot: e.accepted = census_.SnapshotCommit(e.token); break;
        case Kind::Adoption: e.accepted = census_.AdoptionCommit(e.token); break;
        case Kind::List: e.accepted = census_.ListPublishCommit(e.token); break;
        case Kind::Take: e.accepted = census_.TakeCommit(e.token); break;
        default: return Fatal();
        }
      } else if (r.op == RawOp::Finish) {
        if ((e.kind == Kind::List || e.kind == Kind::Consumer) && !scope.read_ended) return Fatal();
        e.literal_normal_return = r.literal_normal_return; e.return_abi_valid = r.return_abi_valid;
        e.normal_return = r.literal_normal_return && r.return_abi_valid;
        e.owner_live = r.owner_live; e.host_return = r.host_csr; e.guest_return = r.guest_csr;
        if (e.kind == Kind::Discard && e.normal_return && e.entry_valid) e.commit_seen = true;
        if (!e.normal_return || !e.owner_live || (e.begin_seen && !e.commit_seen)) Abort(scope);
        if (e.kind == Kind::Consumer && e.consumer_seen)
          e.consumer = census_.FinishConsumer(e.consumer, e.normal_return && e.owner_live, census_.CaptureLeases());
        // Audited empty worker polls have no transfer to report. Their raw
        // lifecycle remains in the Journal and never skips reducer ordering.
        const bool empty_poll = (e.kind == Kind::Adoption || e.kind == Kind::Take) &&
            e.normal_return && e.entry_valid && e.owner_live && !e.begin_seen && !e.commit_seen;
        // Preserve every finalized invalid consumer in addition to ordinary
        // stride selection. This changes output only, not raw capture, Census
        // transitions, or the publisher's existing fatal row-capacity bound.
        // Different origins alone are deliberately not an invalidity reason.
        const bool invalid_consumer = e.kind == Kind::Consumer && e.consumer_seen && e.consumer.invalidated;
        e.retained_invalid_consumer = !scope.selected && invalid_consumer;
        e.emit = (scope.selected || invalid_consumer) && !empty_poll;
        e.job_end = e.kind == Kind::Consumer && scope.job_reads && scope.selected;
        e.job_emit = e.job_end;
        e.job_reads = scope.job_reads;
        if (e.kind == Kind::Consumer && scope.job_reads) {
          if (scope.selected) ++job_window_.selected_ends;
          if (job_window_.closed) {
            const auto bit = std::uint64_t(1) << (r.key.writer - 1);
            if (!(job_window_.pending_mask & bit) ||
                job_window_.pending_invocations[r.key.writer - 1] != r.key.invocation) {
              jobs_.Poison();
            } else {
              job_window_.pending_mask &= ~bit;
              job_window_.pending_selected_mask &= ~bit;
              job_window_.pending_invocations[r.key.writer - 1] = 0;
              if (!job_window_.pending_mask && !job_window_.drained) {
                job_window_.drained = true; job_window_.drain_ticket = ticket;
                e.job_drained = true;
              }
            }
          }
        }
        e.job_window = job_window_;
        if (e.job_drained) e.job_close_summary = jobs_.close_summary();
        scope.active = false;
      } else return Fatal();
    }
    scope.event.op = r.op; Stamp(scope.event, ticket);
    result = scope.event;
    // Earlier transitions only accumulate state; sampling controls completed
    // output rows, never capture, mutation, reads, or token resolution.
    if (r.op != RawOp::Finish) result.emit = false;
    return result;
  }

 private:
  struct Scope {
    ReducedEvent event{};
    std::uint64_t last_invocation = 0, read_epoch = 0;
    std::uint32_t job_reads = 0;
    bool active = false, selected = false, read_started = false, read_ended = false;
  };
  struct Writer {
    std::uint64_t thread = 0, logger = 0;
    bool seen = false;
    std::array<Scope, static_cast<unsigned>(Kind::Count)> scopes{};
  };
  ReducedEvent Job(std::uint64_t ticket, const RawRecord& r, Writer& writer) noexcept {
    namespace job = render_job_range;
    ReducedEvent out;
    out.op = r.op; out.kind = r.key.kind; out.writer = r.key.writer;
    out.sequence = ticket; out.invocation = r.key.invocation;
    out.thread = r.thread; out.capture_logger = r.capture_logger;
    out.caller = r.caller; out.entry_sp = r.entry_sp; out.seam_sp = r.seam_sp;
    out.main = r.main;
    out.head = r.head; out.args = r.args;
    out.host_seam = r.host_csr; out.guest_seam = r.guest_csr;
    if (jobs_.Failed()) return out;
    if (r.op == RawOp::JobWindowClose) {
      if (r.key.kind != Kind::Count || r.key.invocation || !r.entry_valid || !r.owner_live ||
          !r.thread || r.main.thread != r.thread || !Valid(r.main) ||
          (r.caller != 0x8232A594 && r.caller != 0x8232A638 && r.caller != 0x8232A700) ||
          !Range(r.entry_sp, 4, 16) || r.entry_sp < 272 ||
          r.count != render_job_range::kMaxBuilds) {
        jobs_.Poison(); return out;
      }
      out.job_close_summary = jobs_.Close(ticket);
      if (jobs_.Failed()) return out;
      job_window_.closed = true; job_window_.close_ticket = ticket;
      job_window_.admitted_builds = r.count;
      for (unsigned i = 0; i < writers_.size(); ++i) {
        const auto& scope = writers_[i].scopes[static_cast<unsigned>(Kind::Consumer)];
        if (!scope.active || !scope.job_reads) continue;
        const auto bit = std::uint64_t(1) << i;
        job_window_.pending_mask |= bit;
        if (scope.selected) job_window_.pending_selected_mask |= bit;
        job_window_.pending_invocations[i] = scope.last_invocation;
      }
      out.job_close = true;
      if (!job_window_.pending_mask) {
        job_window_.drained = true; job_window_.drain_ticket = ticket;
        out.job_drained = true;
      }
      out.job_window = job_window_;
      return out;
    }
    if (jobs_.Closed()) {
      // The raw reservation may have raced the capture-side stop. It must be
      // published to avoid a journal hole, but cannot extend this window.
      ++job_window_.ignored_after_close;
      return out;
    }
    const auto snapshot = census_.Snapshot();
    job::Event input;
    input.ticket = ticket;
    input.valid = r.entry_valid && r.owner_live;
    input.normal = r.literal_normal_return && r.return_abi_valid;
    input.pointer = r.head;
    if (r.op == RawOp::JobRead) {
      if (r.key.kind != Kind::Consumer || !r.key.invocation) { jobs_.Poison(); return out; }
      auto& scope = writer.scopes[static_cast<unsigned>(Kind::Consumer)];
      const auto& e = scope.event;
      if (!scope.active || scope.last_invocation != r.key.invocation ||
          !scope.read_ended || !e.consumer_seen || r.thread != e.thread ||
          r.caller != e.caller || r.entry_sp != e.entry_sp || scope.job_reads >= job::kMaxReads) {
        jobs_.Poison(); return out;
      }
      const auto& c = e.consumer;
      if (scope.selected) {
        ++job_window_.selected_reads;
        if (!scope.job_reads) ++job_window_.selected_consumers;
      }
      input.op = job::Op::Read;
      input.valid &= r.seam_valid;
      input.consumer = {{r.key.writer, r.key.invocation}, c.serial,
          c.list_adoption, c.list_publication, c.list_origin, c.leases[0],
          c.head, r.caller, r.entry_sp, ++scope.job_reads,
          e.entry_valid && e.consumer_seen, c.list_known,
          snapshot.active_list.valid && snapshot.active_list.token.generation == c.list_adoption &&
              snapshot.active_list.source_generation == c.list_publication &&
              snapshot.active_list.head == c.head && snapshot.active_list.origin == c.list_origin,
          c.entry_invalidated};
      out.job_reads = scope.job_reads;
      out.job_emit = scope.selected;
    } else {
      if (r.key.kind != Kind::Count) { jobs_.Poison(); return out; }
      if (r.entry_valid && (!r.thread || r.main.thread != r.thread)) {
        jobs_.Poison(); return out;
      }
      input.producer = {{r.key.writer, r.key.invocation}, r.main, r.caller,
          r.entry_sp, r.allocators[0].address, r.entry_valid};
      input.valid &= r.op == RawOp::JobBuildEnter || r.seam_valid;
      switch (r.op) {
      case RawOp::JobBuildEnter: input.op = job::Op::BuildEnter; break;
      case RawOp::JobAllocateBegin:
        input.op = job::Op::AllocationBegin; input.pointer = r.address; break;
      case RawOp::JobReserve:
        input.op = job::Op::Reserve;
        input.reservation = {r.address, r.head, r.count, r.args[0], r.args[1], r.slot, r.args[2]};
        break;
      case RawOp::JobAllocateReturn: input.op = job::Op::AllocationReturn; break;
      case RawOp::JobPublish: input.op = job::Op::Publish; break;
      case RawOp::JobBuildFinish: input.op = job::Op::BuildFinish; break;
      default: jobs_.Poison(); return out;
      }
    }
    out.job = jobs_.Observe(input, snapshot.allocators[0]);
    return out;
  }
  static WorkerOrigin Worker(const Scope& scope) noexcept {
    return {scope.event.thread, scope.event.invocation, scope.event.caller};
  }
  LeaseSet ObservedLeases(const AllocatorSet& values, bool readable) const noexcept {
    auto leases = census_.CaptureLeases();
    for (unsigned i = 0; i < kAllocatorCount; ++i) {
      if (!readable || leases[i].allocator != values[i].address ||
          leases[i].slot_count != values[i].count || leases[i].slot != values[i].slot)
        leases[i].known = false;
    }
    return leases;
  }
  void Abort(Scope& scope) noexcept {
    auto& e = scope.event;
    switch (e.kind) {
    case Kind::Snapshot: census_.SnapshotAbort(e.token); break;
    case Kind::Adoption: census_.AdoptionAbort(e.token); break;
    case Kind::List: census_.ListPublishAbort(e.token); break;
    case Kind::Take: census_.TakeAbort(e.token); break;
    default: break;
    }
    e.accepted = false;
  }
  void Stamp(ReducedEvent& event, std::uint64_t ticket) noexcept {
    const auto state = census_.Snapshot();
    event.sequence = ticket; event.staging = state.staging; event.active_snapshot = state.active_snapshot;
    event.pending_list = state.pending_list; event.active_list = state.active_list;
    event.counters = state.counters; event.poisoned = Failed();
  }
  ReducedEvent Fatal() noexcept { Poison(); ReducedEvent result; result.poisoned = true; return result; }
  Census census_;
  render_job_range::Model jobs_;
  JobWindow job_window_{};
  std::array<Writer, kMaxWriters> writers_{};
  std::uint64_t last_ticket_ = 0, allocator_epoch_ = 0;
  bool failed_ = false;
};
} // namespace thps8::render_handoff::capture
