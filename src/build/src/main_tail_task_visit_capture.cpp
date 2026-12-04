#include "main_tail_task_visit_capture.h"

#include <algorithm>

namespace thps8::main_tail_task_visit {
namespace {

struct State {
  std::atomic<bool> open{false};
  std::atomic<std::uint64_t> generation{0};
  std::atomic<std::uint64_t> next_ordinal{1};
  std::atomic<std::uint32_t> mutations{0};
  std::atomic<std::uint64_t> revision{0};
  std::atomic<std::uint64_t> intervals_opened{0}, intervals_closed{0};
  std::atomic<std::uint64_t> orphan_entries{0}, orphan_returns{0},
      orphan_opaque_entries{0}, orphan_opaque_returns{0}, orphan_boundaries{0};
  std::atomic<std::uint64_t> active_pre_task{0}, active_task{0},
      active_between{0}, active_opaque{0}, active_post_opaque{0};
  std::atomic<std::uint64_t> report_inflight{0}, report_accepted{0},
      report_rejected{0}, report_unavailable{0}, orphan_reports{0};
};
State g;
std::atomic_flag g_control = ATOMIC_FLAG_INIT;

struct Local {
  std::uint64_t generation = 0;
  std::uint64_t ordinal = 0;
  RelationToken thread = 0;
  std::uint32_t entries = 0, returns = 0, depth = 0;
  std::uint32_t expected = 0, unknown = 0;
  std::uint32_t opaque_entries = 0, opaque_returns = 0, opaque_depth = 0;
  std::uint32_t opaque_expected = 0, opaque_unknown = 0;
  bool thread_stable = true, task_thread_match = true,
       caller_stable = true, reentered = false, opaque_thread_match = true,
       opaque_caller_stable = true, opaque_reentered = false,
       task_before_opaque = true;
  CutoffState state = CutoffState::NoInterval;
};
thread_local Local tls;

class Mutation {
public:
  explicit Mutation(bool require_open) {
    if (require_open && !g.open.load(std::memory_order_acquire)) return;
    g.mutations.fetch_add(1, std::memory_order_acq_rel);
    if (require_open && !g.open.load(std::memory_order_acquire)) {
      g.mutations.fetch_sub(1, std::memory_order_release);
      return;
    }
    active_ = true;
  }
  ~Mutation() {
    if (!active_) return;
    g.revision.fetch_add(1, std::memory_order_release);
    g.mutations.fetch_sub(1, std::memory_order_release);
  }
  explicit operator bool() const { return active_; }
private:
  bool active_ = false;
};

class Control {
public:
  Control() { while (g_control.test_and_set(std::memory_order_acquire)) {} }
  ~Control() { g_control.clear(std::memory_order_release); }
};

void LeaveState(CutoffState state) {
  switch (state) {
  case CutoffState::PreTask: g.active_pre_task.fetch_sub(1); break;
  case CutoffState::TaskActive: g.active_task.fetch_sub(1); break;
  case CutoffState::BetweenTaskOpaque: g.active_between.fetch_sub(1); break;
  case CutoffState::OpaqueActive: g.active_opaque.fetch_sub(1); break;
  case CutoffState::PostOpaque: g.active_post_opaque.fetch_sub(1); break;
  case CutoffState::NoInterval: break;
  }
}
void EnterState(CutoffState state) {
  switch (state) {
  case CutoffState::PreTask: g.active_pre_task.fetch_add(1); break;
  case CutoffState::TaskActive: g.active_task.fetch_add(1); break;
  case CutoffState::BetweenTaskOpaque: g.active_between.fetch_add(1); break;
  case CutoffState::OpaqueActive: g.active_opaque.fetch_add(1); break;
  case CutoffState::PostOpaque: g.active_post_opaque.fetch_add(1); break;
  case CutoffState::NoInterval: break;
  }
}
void MoveState(CutoffState state) {
  LeaveState(tls.state);
  tls.state = state;
  EnterState(state);
}

} // namespace

EpochOpenResult OpenCaptureEpoch() noexcept {
  Control control;
  EpochOpenResult out{};
  if (g.open.load() || g.active_pre_task.load() || g.active_task.load() ||
      g.active_between.load() || g.active_opaque.load() ||
      g.active_post_opaque.load() || g.report_inflight.load() ||
      g.mutations.load()) {
    out.status = g.open.load() ? EpochOpenStatus::AlreadyOpen
                               : EpochOpenStatus::Busy;
    out.generation = g.generation.load();
    out.baseline = SnapshotCounters();
    return out;
  }
  out.generation = g.generation.fetch_add(1) + 1;
  g.next_ordinal.store(1);
  out.baseline = SnapshotCounters();
  out.status = EpochOpenStatus::Opened;
  g.open.store(true, std::memory_order_release);
  return out;
}

void SealCaptureEpoch() noexcept {
  Control control;
  Mutation mutation(false);
  g.open.store(false, std::memory_order_release);
}

void BeginInterval(RelationToken thread) noexcept {
  Mutation mutation(true);
  if (!mutation) return;
  if (tls.state != CutoffState::NoInterval) {
    tls.reentered = true;
    return;
  }
  tls = {.generation = g.generation.load(),
         .ordinal = g.next_ordinal.fetch_add(1),
         .thread = thread,
         .thread_stable = thread != 0,
         .state = CutoffState::PreTask};
  g.active_pre_task.fetch_add(1);
  g.intervals_opened.fetch_add(1);
}

void TaskEnter(TaskCaller caller, RelationToken thread) noexcept {
  Mutation mutation(tls.state == CutoffState::NoInterval);
  if (!mutation) return;
  if (tls.state == CutoffState::NoInterval) {
    g.orphan_entries.fetch_add(1);
    return;
  }
  if (thread == 0 || thread != tls.thread) tls.task_thread_match = false;
  if (tls.depth++ != 0) tls.reentered = true;
  ++tls.entries;
  if (caller == TaskCaller::ExpectedMainTail) ++tls.expected;
  else ++tls.unknown;
  if (tls.entries != 1 || caller != TaskCaller::ExpectedMainTail)
    tls.caller_stable = false;
  if (tls.state != CutoffState::PreTask && tls.state != CutoffState::TaskActive)
    tls.task_before_opaque = false;
  MoveState(CutoffState::TaskActive);
}

void TaskReturn(TaskCaller caller, RelationToken thread) noexcept {
  Mutation mutation(tls.state == CutoffState::NoInterval);
  if (!mutation) return;
  if (tls.state == CutoffState::NoInterval || tls.depth == 0) {
    g.orphan_returns.fetch_add(1);
    return;
  }
  if (thread == 0 || thread != tls.thread) tls.task_thread_match = false;
  if (caller != TaskCaller::ExpectedMainTail) tls.caller_stable = false;
  --tls.depth;
  ++tls.returns;
  if (tls.depth == 0) MoveState(CutoffState::BetweenTaskOpaque);
}

void OpaqueScanEnter(OpaqueCaller caller, RelationToken thread) noexcept {
  Mutation mutation(tls.state == CutoffState::NoInterval);
  if (!mutation) return;
  if (tls.state == CutoffState::NoInterval) {
    g.orphan_opaque_entries.fetch_add(1);
    return;
  }
  if (tls.state != CutoffState::BetweenTaskOpaque &&
      tls.state != CutoffState::OpaqueActive)
    tls.task_before_opaque = false;
  if (thread == 0 || thread != tls.thread) tls.opaque_thread_match = false;
  if (tls.opaque_depth++ != 0) tls.opaque_reentered = true;
  ++tls.opaque_entries;
  if (caller == OpaqueCaller::ExpectedMainTail) ++tls.opaque_expected;
  else ++tls.opaque_unknown;
  if (tls.opaque_entries != 1 || caller != OpaqueCaller::ExpectedMainTail)
    tls.opaque_caller_stable = false;
  MoveState(CutoffState::OpaqueActive);
}

void OpaqueScanReturn(OpaqueCaller caller, RelationToken thread) noexcept {
  Mutation mutation(tls.state == CutoffState::NoInterval);
  if (!mutation) return;
  if (tls.state == CutoffState::NoInterval || tls.opaque_depth == 0) {
    g.orphan_opaque_returns.fetch_add(1);
    return;
  }
  if (thread == 0 || thread != tls.thread) tls.opaque_thread_match = false;
  if (caller != OpaqueCaller::ExpectedMainTail)
    tls.opaque_caller_stable = false;
  --tls.opaque_depth;
  ++tls.opaque_returns;
  if (tls.opaque_depth == 0) MoveState(CutoffState::PostOpaque);
}

CaptureResult CloseIntervalAtBoundary(RelationToken thread) noexcept {
  Mutation mutation(tls.state == CutoffState::NoInterval);
  if (!mutation) return {};
  if (tls.state == CutoffState::NoInterval) {
    g.orphan_boundaries.fetch_add(1);
    return {};
  }
  Evidence evidence{
      .interval_ordinal = tls.ordinal,
      .task_entries = tls.entries,
      .task_returns = tls.returns,
      .expected_caller_entries = tls.expected,
      .unknown_caller_entries = tls.unknown,
      .opaque_entries = tls.opaque_entries,
      .opaque_returns = tls.opaque_returns,
      .expected_opaque_caller_entries = tls.opaque_expected,
      .unknown_opaque_caller_entries = tls.opaque_unknown,
      .interval_thread_stable = tls.thread_stable,
      .task_thread_match = tls.task_thread_match,
      .task_caller_stable = tls.caller_stable,
      .task_balanced = tls.depth == 0 && tls.entries == tls.returns,
      .reentered = tls.reentered,
      .opaque_thread_match = tls.opaque_thread_match,
      .opaque_caller_stable = tls.opaque_caller_stable,
      .opaque_balanced = tls.opaque_depth == 0 &&
                         tls.opaque_entries == tls.opaque_returns,
      .opaque_reentered = tls.opaque_reentered,
      .task_before_opaque = tls.task_before_opaque,
      .boundary_thread_match = thread != 0 && thread == tls.thread,
  };
  evidence.usable = evidence.interval_ordinal != 0 &&
                    evidence.interval_thread_stable &&
                    evidence.task_thread_match && evidence.task_caller_stable &&
                    evidence.task_balanced && !evidence.reentered &&
                    evidence.opaque_thread_match &&
                    evidence.opaque_caller_stable &&
                    evidence.opaque_balanced && !evidence.opaque_reentered &&
                    evidence.task_before_opaque &&
                    evidence.boundary_thread_match &&
                    evidence.task_entries == 1 && evidence.task_returns == 1 &&
                    evidence.expected_caller_entries == 1 &&
                    evidence.unknown_caller_entries == 0;
  evidence.usable = evidence.usable && evidence.opaque_entries == 1 &&
                    evidence.opaque_returns == 1 &&
                    evidence.expected_opaque_caller_entries == 1 &&
                    evidence.unknown_opaque_caller_entries == 0;
  LeaveState(tls.state);
  tls = {};
  g.intervals_closed.fetch_add(1);
  g.report_inflight.fetch_add(1);
  return {.evidence = evidence, .completed = true};
}

void CompleteCaptureReport(ReportDisposition disposition) noexcept {
  Mutation mutation(g.report_inflight.load() == 0);
  if (!mutation) return;
  auto count = g.report_inflight.load();
  while (count && !g.report_inflight.compare_exchange_weak(count, count - 1)) {}
  if (!count) { g.orphan_reports.fetch_add(1); return; }
  if (disposition == ReportDisposition::Accepted) g.report_accepted.fetch_add(1);
  else {
    g.report_rejected.fetch_add(1);
    if (disposition == ReportDisposition::Unavailable)
      g.report_unavailable.fetch_add(1);
  }
}

Counters SnapshotCounters() noexcept {
  Counters out{};
  out.delta_valid = false;
  for (int attempt = 0; attempt < 8; ++attempt) {
    out.generation = g.generation.load();
    out.epoch_open = g.open.load();
    const auto pre = g.active_pre_task.load(), task = g.active_task.load(),
               between = g.active_between.load(), opaque = g.active_opaque.load(),
               post = g.active_post_opaque.load();
    out.cutoff_pre_task = out.cutoff_pre_visit = pre;
    out.cutoff_task_active = out.cutoff_visit_active = task;
    out.cutoff_between_task_opaque = out.cutoff_post_visit = between;
    out.cutoff_opaque_active = opaque;
    out.cutoff_post_opaque = post;
    out.cutoff_no_interval = (pre + task + between + opaque + post == 0) ? 1 : 0;
    if (g.mutations.load(std::memory_order_acquire)) continue;
    const auto revision = g.revision.load(std::memory_order_acquire);
    out.intervals_opened = g.intervals_opened.load();
    out.intervals_closed = g.intervals_closed.load();
    out.orphan_task_entries = g.orphan_entries.load();
    out.orphan_task_returns = g.orphan_returns.load();
    out.orphan_opaque_entries = g.orphan_opaque_entries.load();
    out.orphan_opaque_returns = g.orphan_opaque_returns.load();
    out.orphan_boundary_closes = g.orphan_boundaries.load();
    out.report_inflight = g.report_inflight.load();
    out.report_accepted = g.report_accepted.load();
    out.report_rejected = g.report_rejected.load();
    out.report_unavailable = g.report_unavailable.load();
    out.orphan_report_completions = g.orphan_reports.load();
    if (!g.mutations.load(std::memory_order_acquire) &&
        revision == g.revision.load(std::memory_order_acquire)) {
      out.delta_valid = true;
      break;
    }
  }
  return out;
}

Counters DeltaCounters(Counters after, Counters before) noexcept {
  Counters out{};
  out.generation = after.generation;
  out.epoch_open = after.epoch_open;
  out.cutoff_no_interval = after.cutoff_no_interval;
  out.cutoff_pre_visit = after.cutoff_pre_visit;
  out.cutoff_visit_active = after.cutoff_visit_active;
  out.cutoff_post_visit = after.cutoff_post_visit;
  out.cutoff_pre_task = after.cutoff_pre_task;
  out.cutoff_task_active = after.cutoff_task_active;
  out.cutoff_between_task_opaque = after.cutoff_between_task_opaque;
  out.cutoff_opaque_active = after.cutoff_opaque_active;
  out.cutoff_post_opaque = after.cutoff_post_opaque;
  if (after.generation != before.generation) out.delta_valid = false;
#define DELTA(field) do { if (after.field < before.field) out.delta_valid=false; out.field=after.field-before.field; } while(false)
  DELTA(intervals_opened); DELTA(intervals_closed);
  DELTA(orphan_task_entries); DELTA(orphan_task_returns);
  DELTA(orphan_opaque_entries); DELTA(orphan_opaque_returns);
  DELTA(orphan_boundary_closes); DELTA(report_accepted);
  DELTA(report_rejected); DELTA(report_unavailable);
  DELTA(orphan_report_completions);
#undef DELTA
  out.report_inflight = after.report_inflight;
  out.delta_valid = out.delta_valid && after.delta_valid && before.delta_valid;
  return out;
}

Ingress::Ingress(DrainOwnerToken owner) noexcept : owner_(owner) {
  counters_.owner_bound = owner != 0;
}
BindStatus Ingress::BindBoundaryOwner(DrainOwnerToken owner) noexcept {
  std::lock_guard lock(mutex_);
  if (!owner) return BindStatus::InvalidOwner;
  if (owner_) return BindStatus::AlreadyBound;
  owner_ = owner; counters_.owner_bound = true; return BindStatus::Bound;
}
Admission Ingress::SubmitEvidence(Evidence evidence) noexcept {
  std::lock_guard lock(mutex_); ++counters_.submitted;
  if (closed_) { ++counters_.rejected_closed; return {AdmissionStatus::Closed,0}; }
  if (!evidence.usable) { ++counters_.invalid; return {AdmissionStatus::Invalid,0}; }
  if (size_ == kCapacity) { ++counters_.overflow; return {AdmissionStatus::QueueFull,0}; }
  evidence.sequence = next_sequence_++;
  queue_[(head_ + size_) % kCapacity] = evidence; ++size_; ++counters_.accepted;
  return {AdmissionStatus::Accepted, evidence.sequence};
}
void Ingress::Close() noexcept { std::lock_guard lock(mutex_); closed_=true; counters_.closed=true; }
DrainResult Ingress::Drain(DrainOwnerToken owner, std::span<Evidence> out) noexcept {
  std::lock_guard lock(mutex_);
  if (!owner_) return {DrainStatus::Unbound,0};
  if (!owner || owner != owner_) { ++counters_.wrong_owner_drains; return {DrainStatus::WrongOwner,0}; }
  const auto count=std::min(size_,out.size());
  for(std::size_t i=0;i<count;++i){out[i]=queue_[head_];head_=(head_+1)%kCapacity;}
  size_-=count;counters_.drained+=count;return {DrainStatus::Drained,count};
}
IngressCounters Ingress::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_); auto out=counters_;out.pending=size_;out.owner_bound=owner_!=0;out.closed=closed_;return out;
}

} // namespace thps8::main_tail_task_visit
