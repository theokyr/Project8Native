#include "main_handoff_capture.h"

#include <algorithm>

namespace thps8::main_handoff {
namespace {

static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
static_assert(std::atomic<RelationToken>::is_always_lock_free);

struct ScopeState {
  CaptureIngress *capture = nullptr;
  RelationToken thread = 0;
  RelationToken ring_owner = 0;
  std::uint32_t depth = 0;
  std::uint32_t df50_depth = 0;
  std::uint32_t df50_entries = 0;
  std::uint32_t df50_returns = 0;
  std::uint32_t producer_all = 0;
  std::uint32_t producer_path_a = 0;
  std::uint32_t producer_path_b = 0;
  std::uint32_t producer_unknown = 0;
  std::uint32_t producer_same_thread = 0;
  std::uint32_t producer_other_thread = 0;
  std::uint32_t producer_same_owner = 0;
  std::uint32_t producer_other_owner = 0;
  bool thread_stable = true;
  bool coordinator_exclusive = true;
  bool df50_thread_match = true;
  bool df50_owner_stable = true;
  bool producer_epoch_stable = true;
  bool nested = false;
  std::uint64_t coordinator_collision_revision = 0;
  std::uint64_t generation = 0;
  std::uint32_t ack_entries = 0;
  std::uint32_t ack_returns = 0;
  std::uint32_t ack_expected = 0;
  std::uint32_t ack_unknown = 0;
  bool ack_balanced = false;
  bool ack_caller_stable = false;
  bool ack_thread_match = false;
  bool ack_before_coordinator = false;
  bool ack_reentered = false;
  bool ack_attached = false;
};

thread_local ScopeState g_scope;

struct ProcessCapture {
  std::atomic<bool> epoch_open{false};
  std::atomic<std::uint64_t> generation{0};
  std::atomic<std::uint32_t> mutation_active{0};
  std::atomic<std::uint64_t> mutation_revision{0};
  std::atomic<RelationToken> coordinator_thread{0};
  std::atomic<RelationToken> ring_owner{0};
  std::atomic<std::uint32_t> active_coordinators{0};
  std::atomic<std::uint64_t> coordinator_collision_revision{0};
  std::atomic<std::uint32_t> active_writers{0};
  std::atomic<std::uint32_t> revision{0};
  std::atomic<std::uint32_t> producer[10]{};
  std::atomic<std::uint64_t> entries{0};
  std::atomic<std::uint64_t> returns{0};
  std::atomic<std::uint64_t> nested{0};
  std::atomic<std::uint64_t> orphan_return{0};
  std::atomic<std::uint64_t> orphan_df_entry{0};
  std::atomic<std::uint64_t> orphan_df_return{0};
  std::atomic<std::uint64_t> active_ack{0};
  std::atomic<std::uint64_t> pending_ack{0};
  std::atomic<std::uint64_t> ack_entries{0};
  std::atomic<std::uint64_t> ack_returns{0};
  std::atomic<std::uint64_t> ack_expected{0};
  std::atomic<std::uint64_t> ack_unknown{0};
  std::atomic<std::uint64_t> ack_attached{0};
  std::atomic<std::uint64_t> ack_superseded{0};
  std::atomic<std::uint64_t> coordinator_without_ack{0};
  std::atomic<std::uint64_t> orphan_ack_return{0};
  std::atomic<std::uint64_t> ack_reentries{0};
  std::atomic<std::uint64_t> ack_cross_thread{0};
  std::atomic<std::uint64_t> ack_generation_mismatch{0};
  std::atomic<std::uint32_t> report_active_writers{0};
  std::atomic<std::uint64_t> report_revision{0};
  std::atomic<std::uint64_t> report_inflight{0};
  std::atomic<std::uint64_t> report_accepted{0};
  std::atomic<std::uint64_t> report_rejected{0};
  std::atomic<std::uint64_t> report_unavailable{0};
  std::atomic<std::uint64_t> orphan_report_completions{0};
};

ProcessCapture g_process;
thread_local ScopeState g_process_scope;
struct AckState {
  GuestThreadToken thread = 0;
  AckCaller caller = AckCaller::Unknown;
  std::uint32_t depth = 0;
  std::uint64_t generation = 0;
  bool caller_stable = true;
  bool thread_stable = true;
  bool reentered = false;
  bool pending = false;
};
thread_local AckState g_ack_scope;
std::atomic_flag g_epoch_control = ATOMIC_FLAG_INIT;

class EpochControlGuard {
public:
  EpochControlGuard() noexcept {
    while (g_epoch_control.test_and_set(std::memory_order_acquire)) {}
  }
  ~EpochControlGuard() { g_epoch_control.clear(std::memory_order_release); }
};

class MutationGuard {
public:
  explicit MutationGuard(bool require_open) noexcept {
    if (require_open && !g_process.epoch_open.load(std::memory_order_acquire))
      return;
    g_process.mutation_active.fetch_add(1, std::memory_order_acq_rel);
    if (require_open && !g_process.epoch_open.load(std::memory_order_acquire)) {
      g_process.mutation_active.fetch_sub(1, std::memory_order_release);
      return;
    }
    active_ = true;
  }
  ~MutationGuard() {
    if (!active_) return;
    g_process.mutation_revision.fetch_add(1, std::memory_order_release);
    g_process.mutation_active.fetch_sub(1, std::memory_order_release);
  }
  explicit operator bool() const noexcept { return active_; }
private:
  bool active_ = false;
};

struct ProcessEpochs {
  std::array<std::uint32_t, 8> values{};
  bool stable = false;
};

ProcessEpochs LoadProcessEpochs() noexcept {
  ProcessEpochs result{};
  for (unsigned attempt = 0; attempt < 8; ++attempt) {
    if (g_process.active_writers.load(std::memory_order_acquire) != 0)
      continue;
    const auto before = g_process.revision.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < result.values.size(); ++i)
      result.values[i] = g_process.producer[i].load(std::memory_order_relaxed);
    const auto after = g_process.revision.load(std::memory_order_acquire);
    if (before == after &&
        g_process.active_writers.load(std::memory_order_acquire) == 0) {
      result.stable = true;
      break;
    }
  }
  return result;
}

void FillEpochStart(ScopeState &scope,
                    const std::array<std::uint32_t, 8> &epochs) noexcept {
  scope.producer_all = epochs[0];
  scope.producer_path_a = epochs[1];
  scope.producer_path_b = epochs[2];
  scope.producer_unknown = epochs[3];
  scope.producer_same_thread = epochs[4];
  scope.producer_other_thread = epochs[5];
  scope.producer_same_owner = epochs[6];
  scope.producer_other_owner = epochs[7];
}

Evidence FinishEvidence(const ScopeState &scope,
                        const std::array<std::uint32_t, 8> &e) noexcept {
  Evidence out{
      .ack_entries = scope.ack_entries,
      .ack_returns = scope.ack_returns,
      .ack_expected = scope.ack_expected,
      .ack_unknown = scope.ack_unknown,
      .df50_entries = scope.df50_entries,
      .df50_returns = scope.df50_returns,
      .producer_publications = WrapDelta(e[0], scope.producer_all),
      .producer_path_a = WrapDelta(e[1], scope.producer_path_a),
      .producer_path_b = WrapDelta(e[2], scope.producer_path_b),
      .producer_unknown = WrapDelta(e[3], scope.producer_unknown),
      .producer_same_thread = WrapDelta(e[4], scope.producer_same_thread),
      .producer_other_thread = WrapDelta(e[5], scope.producer_other_thread),
      .producer_same_owner = WrapDelta(e[6], scope.producer_same_owner),
      .producer_other_owner = WrapDelta(e[7], scope.producer_other_owner),
      .coordinator_thread_stable = scope.thread_stable,
      .coordinator_exclusive = scope.coordinator_exclusive,
      .df50_thread_match = scope.df50_thread_match,
      .df50_owner_stable = scope.df50_owner_stable,
      .df50_balanced = scope.df50_depth == 0 &&
                       scope.df50_entries == scope.df50_returns,
      .producer_epoch_stable = scope.producer_epoch_stable,
      .ack_balanced = scope.ack_balanced,
      .ack_caller_stable = scope.ack_caller_stable,
      .ack_thread_match = scope.ack_thread_match,
      .ack_before_coordinator = scope.ack_before_coordinator,
      .ack_reentered = scope.ack_reentered,
      .ack_attached = scope.ack_attached,
      .nested_scope = scope.nested,
  };
  out.usable = out.coordinator_thread_stable && out.coordinator_exclusive &&
               out.df50_thread_match &&
               out.df50_owner_stable && out.df50_balanced &&
               out.df50_entries != 0 && out.producer_epoch_stable &&
               out.ack_attached && out.ack_entries == 1 &&
               out.ack_returns == 1 && out.ack_expected == 1 &&
               out.ack_unknown == 0 && out.ack_balanced &&
               out.ack_caller_stable && out.ack_thread_match &&
               out.ack_before_coordinator && !out.ack_reentered &&
               !out.nested_scope &&
               out.producer_publications ==
                   out.producer_path_a + out.producer_path_b +
                       out.producer_unknown &&
               out.producer_publications ==
                   out.producer_same_thread + out.producer_other_thread &&
               out.producer_publications ==
                   out.producer_same_owner + out.producer_other_owner;
  return out;
}

} // namespace

EpochOpenResult OpenCaptureEpoch() noexcept {
  EpochControlGuard control;
  EpochOpenResult result{};
  result.generation = g_process.generation.load(std::memory_order_acquire);
  if (g_process.active_coordinators.load(std::memory_order_acquire) != 0 ||
      g_process.active_ack.load(std::memory_order_acquire) != 0 ||
      g_process.active_writers.load(std::memory_order_acquire) != 0 ||
      g_process.report_inflight.load(std::memory_order_acquire) != 0 ||
      g_process.mutation_active.load(std::memory_order_acquire) != 0) {
    result.status = EpochOpenStatus::Busy;
    result.baseline = SnapshotCaptureCounters();
    return result;
  }
  if (g_process.epoch_open.load(std::memory_order_acquire)) {
    result.status = EpochOpenStatus::AlreadyOpen;
    result.baseline = SnapshotCaptureCounters();
    return result;
  }

  // Two phase open: publish the new generation and freeze its baseline while
  // taps still observe a closed epoch, then make the epoch visible last.
  result.generation =
      g_process.generation.fetch_add(1, std::memory_order_relaxed) + 1;
  result.baseline = SnapshotCaptureCounters();
  result.status = EpochOpenStatus::Opened;
  g_process.epoch_open.store(true, std::memory_order_release);
  return result;
}

void SealCaptureEpoch() noexcept {
  EpochControlGuard control;
  MutationGuard mutation(false);
  g_process.epoch_open.store(false, std::memory_order_release);
}

void CaptureAckEnter(AckCaller caller, GuestThreadToken thread) noexcept {
  MutationGuard mutation(true);
  if (!mutation) return;
  if (g_ack_scope.depth != 0) {
    ++g_ack_scope.depth;
    g_ack_scope.reentered = true;
    if (caller != g_ack_scope.caller) g_ack_scope.caller_stable = false;
    if (thread == 0 || thread != g_ack_scope.thread)
      g_ack_scope.thread_stable = false;
    g_process.ack_reentries.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (g_ack_scope.pending) {
    g_ack_scope.pending = false;
    g_process.pending_ack.fetch_sub(1, std::memory_order_relaxed);
    g_process.ack_superseded.fetch_add(1, std::memory_order_relaxed);
  }
  g_ack_scope = {.thread = thread,
                 .caller = caller,
                 .depth = 1,
                 .generation =
                     g_process.generation.load(std::memory_order_relaxed),
                 .thread_stable = thread != 0};
  g_process.active_ack.fetch_add(1, std::memory_order_relaxed);
  g_process.ack_entries.fetch_add(1, std::memory_order_relaxed);
  (caller == AckCaller::Expected ? g_process.ack_expected
                                 : g_process.ack_unknown)
      .fetch_add(1, std::memory_order_relaxed);
}

void CaptureAckReturn(AckCaller caller, GuestThreadToken thread) noexcept {
  MutationGuard mutation(g_ack_scope.depth == 0);
  if (!mutation) return;
  if (g_ack_scope.depth == 0) {
    g_process.orphan_ack_return.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (!g_process.epoch_open.load(std::memory_order_acquire)) {
    g_ack_scope = {};
    return;
  }
  if (caller != g_ack_scope.caller) g_ack_scope.caller_stable = false;
  if (thread == 0 || thread != g_ack_scope.thread)
    g_ack_scope.thread_stable = false;
  if (--g_ack_scope.depth != 0) return;
  if (!g_ack_scope.thread_stable)
    g_process.ack_cross_thread.fetch_add(1, std::memory_order_relaxed);
  g_ack_scope.pending = true;
  g_process.active_ack.fetch_sub(1, std::memory_order_relaxed);
  g_process.pending_ack.fetch_add(1, std::memory_order_relaxed);
  g_process.ack_returns.fetch_add(1, std::memory_order_relaxed);
}

void CaptureCoordinatorEnter(RelationToken thread) noexcept {
  MutationGuard mutation(true);
  if (!mutation) return;
  if (g_process_scope.depth != 0) {
    ++g_process_scope.depth;
    g_process_scope.nested = true;
    if (thread == 0 || thread != g_process_scope.thread)
      g_process_scope.thread_stable = false;
    g_process.nested.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  g_process_scope = {.thread = thread,
                     .depth = 1,
                     .thread_stable = thread != 0,
                     .generation =
                         g_process.generation.load(std::memory_order_relaxed)};
  if (g_ack_scope.pending) {
    g_ack_scope.pending = false;
    g_process.pending_ack.fetch_sub(1, std::memory_order_relaxed);
    if (g_ack_scope.generation == g_process_scope.generation) {
      g_process_scope.ack_entries = 1;
      g_process_scope.ack_returns = 1;
      g_process_scope.ack_expected =
          g_ack_scope.caller == AckCaller::Expected ? 1u : 0u;
      g_process_scope.ack_unknown =
          g_ack_scope.caller == AckCaller::Unknown ? 1u : 0u;
      g_process_scope.ack_balanced = true;
      g_process_scope.ack_caller_stable = g_ack_scope.caller_stable;
      g_process_scope.ack_thread_match =
          g_ack_scope.thread_stable && thread != 0 &&
          thread == g_ack_scope.thread;
      g_process_scope.ack_before_coordinator = true;
      g_process_scope.ack_reentered = g_ack_scope.reentered;
      g_process_scope.ack_attached = true;
      if (g_ack_scope.thread_stable &&
          !g_process_scope.ack_thread_match)
        g_process.ack_cross_thread.fetch_add(1, std::memory_order_relaxed);
      g_process.ack_attached.fetch_add(1, std::memory_order_relaxed);
    } else {
      g_process.ack_generation_mismatch.fetch_add(1,
                                                  std::memory_order_relaxed);
      g_process.ack_superseded.fetch_add(1, std::memory_order_relaxed);
      g_process.coordinator_without_ack.fetch_add(1,
                                                  std::memory_order_relaxed);
    }
  } else {
    g_process.coordinator_without_ack.fetch_add(1, std::memory_order_relaxed);
  }
  // Pending facts are copied above; clearing the TLS state cannot affect the
  // completed interval or leak a guest token into serialized evidence.
  g_ack_scope = {};
  const auto collision_before =
      g_process.coordinator_collision_revision.load(std::memory_order_acquire);
  const auto prior_coordinators =
      g_process.active_coordinators.fetch_add(1, std::memory_order_acq_rel);
  g_process_scope.coordinator_exclusive = prior_coordinators == 0;
  if (prior_coordinators != 0)
    g_process.coordinator_collision_revision.fetch_add(
        1, std::memory_order_acq_rel);
  g_process_scope.coordinator_collision_revision = collision_before;
  const auto epochs = LoadProcessEpochs();
  FillEpochStart(g_process_scope, epochs.values);
  g_process_scope.producer_epoch_stable = epochs.stable;
  g_process.coordinator_thread.store(thread, std::memory_order_relaxed);
  g_process.ring_owner.store(0, std::memory_order_relaxed);
  g_process.entries.fetch_add(1, std::memory_order_relaxed);
}

CaptureResult CaptureCoordinatorReturn(RelationToken thread) noexcept {
  MutationGuard mutation(g_process_scope.depth == 0);
  if (!mutation) return {};
  if (g_process_scope.depth == 0) {
    g_process.orphan_return.fetch_add(1, std::memory_order_relaxed);
    return {};
  }
  if (thread == 0 || thread != g_process_scope.thread)
    g_process_scope.thread_stable = false;
  if (--g_process_scope.depth != 0)
    return {};
  const auto epochs = LoadProcessEpochs();
  g_process_scope.producer_epoch_stable &= epochs.stable;
  auto evidence = FinishEvidence(g_process_scope, epochs.values);
  if (g_process.coordinator_collision_revision.load(std::memory_order_acquire) !=
      g_process_scope.coordinator_collision_revision)
    evidence.coordinator_exclusive = evidence.usable = false;
  if (g_process.active_coordinators.fetch_sub(1, std::memory_order_acq_rel) != 1)
    evidence.coordinator_exclusive = evidence.usable = false;
  g_process_scope = {};
  g_process.coordinator_thread.store(0, std::memory_order_relaxed);
  g_process.ring_owner.store(0, std::memory_order_relaxed);
  g_process.report_active_writers.fetch_add(1, std::memory_order_acq_rel);
  g_process.returns.fetch_add(1, std::memory_order_relaxed);
  g_process.report_inflight.fetch_add(1, std::memory_order_relaxed);
  g_process.report_revision.fetch_add(1, std::memory_order_release);
  g_process.report_active_writers.fetch_sub(1, std::memory_order_release);
  return {.evidence = evidence, .completed = true};
}

void CompleteCaptureReport(ReportDisposition disposition) noexcept {
  MutationGuard mutation(
      g_process.report_inflight.load(std::memory_order_acquire) == 0);
  if (!mutation) return;
  g_process.report_active_writers.fetch_add(1, std::memory_order_acq_rel);
  auto inflight = g_process.report_inflight.load(std::memory_order_relaxed);
  while (inflight != 0 &&
         !g_process.report_inflight.compare_exchange_weak(
             inflight, inflight - 1, std::memory_order_relaxed,
             std::memory_order_relaxed)) {}
  if (inflight == 0) {
    g_process.orphan_report_completions.fetch_add(1,
                                                  std::memory_order_relaxed);
  } else {
    switch (disposition) {
    case ReportDisposition::Accepted:
      g_process.report_accepted.fetch_add(1, std::memory_order_relaxed);
      break;
    case ReportDisposition::Rejected:
      g_process.report_rejected.fetch_add(1, std::memory_order_relaxed);
      break;
    case ReportDisposition::Unavailable:
      g_process.report_rejected.fetch_add(1, std::memory_order_relaxed);
      g_process.report_unavailable.fetch_add(1, std::memory_order_relaxed);
      break;
    }
  }
  g_process.report_revision.fetch_add(1, std::memory_order_release);
  g_process.report_active_writers.fetch_sub(1, std::memory_order_release);
}

void CaptureDf50Enter(RelationToken thread, RelationToken ring_owner) noexcept {
  MutationGuard mutation(g_process_scope.depth == 0);
  if (!mutation) return;
  if (g_process_scope.depth == 0) {
    g_process.orphan_df_entry.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  ++g_process_scope.df50_depth;
  ++g_process_scope.df50_entries;
  if (thread == 0 || thread != g_process_scope.thread)
    g_process_scope.df50_thread_match = false;
  if (ring_owner == 0 || (g_process_scope.ring_owner != 0 &&
                          ring_owner != g_process_scope.ring_owner))
    g_process_scope.df50_owner_stable = false;
  if (g_process_scope.ring_owner == 0)
    g_process_scope.ring_owner = ring_owner;
  g_process.ring_owner.store(g_process_scope.ring_owner,
                             std::memory_order_relaxed);
}

void CaptureDf50Return(RelationToken thread, RelationToken ring_owner) noexcept {
  MutationGuard mutation(g_process_scope.df50_depth == 0);
  if (!mutation) return;
  if (g_process_scope.depth == 0 || g_process_scope.df50_depth == 0) {
    g_process.orphan_df_return.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  --g_process_scope.df50_depth;
  ++g_process_scope.df50_returns;
  if (thread == 0 || thread != g_process_scope.thread)
    g_process_scope.df50_thread_match = false;
  if (ring_owner == 0 || ring_owner != g_process_scope.ring_owner)
    g_process_scope.df50_owner_stable = false;
}

void CaptureProducerPublished(ProducerCaller caller, RelationToken thread,
                              RelationToken ring_owner) noexcept {
  MutationGuard mutation(true);
  if (!mutation) return;
  g_process.active_writers.fetch_add(1, std::memory_order_acq_rel);
  g_process.producer[0].fetch_add(1, std::memory_order_relaxed);
  g_process.producer[caller == ProducerCaller::PathA   ? 1
                     : caller == ProducerCaller::PathB ? 2
                                                        : 3]
      .fetch_add(1, std::memory_order_relaxed);
  const auto coordinator =
      g_process.coordinator_thread.load(std::memory_order_relaxed);
  g_process.producer[thread != 0 && coordinator != 0 && thread == coordinator
                         ? 4
                         : 5]
      .fetch_add(1, std::memory_order_relaxed);
  const auto owner = g_process.ring_owner.load(std::memory_order_relaxed);
  g_process.producer[ring_owner != 0 && owner != 0 && ring_owner == owner ? 6
                                                                          : 7]
      .fetch_add(1, std::memory_order_relaxed);
  g_process.producer[
      g_process.active_coordinators.load(std::memory_order_relaxed) != 0 ? 8
                                                                         : 9]
      .fetch_add(1, std::memory_order_relaxed);
  g_process.revision.fetch_add(1, std::memory_order_release);
  g_process.active_writers.fetch_sub(1, std::memory_order_release);
}

CaptureCounters SnapshotCaptureCounters() noexcept {
  CaptureCounters out{};
  out.delta_valid = false;
  for (unsigned attempt = 0; attempt < 8; ++attempt) {
    out.generation = g_process.generation.load(std::memory_order_acquire);
    out.active_coordinators =
        g_process.active_coordinators.load(std::memory_order_acquire);
    out.active_writers =
        g_process.active_writers.load(std::memory_order_acquire);
    out.active_acknowledgements =
        g_process.active_ack.load(std::memory_order_acquire);
    out.pending_acknowledgements =
        g_process.pending_ack.load(std::memory_order_acquire);
    out.report_inflight =
        g_process.report_inflight.load(std::memory_order_acquire);
    out.epoch_open = g_process.epoch_open.load(std::memory_order_acquire);
    if (g_process.mutation_active.load(std::memory_order_acquire) != 0 ||
        g_process.active_writers.load(std::memory_order_acquire) != 0 ||
        g_process.report_active_writers.load(std::memory_order_acquire) != 0)
      continue;
    const auto mutation_revision =
        g_process.mutation_revision.load(std::memory_order_acquire);
    const auto producer_revision =
        g_process.revision.load(std::memory_order_acquire);
    const auto report_revision =
        g_process.report_revision.load(std::memory_order_acquire);
    out.coordinator_entries = g_process.entries.load(std::memory_order_relaxed);
    out.coordinator_returns = g_process.returns.load(std::memory_order_relaxed);
    out.nested_entries = g_process.nested.load(std::memory_order_relaxed);
    out.orphan_coordinator_returns =
        g_process.orphan_return.load(std::memory_order_relaxed);
    out.orphan_df50_entries =
        g_process.orphan_df_entry.load(std::memory_order_relaxed);
    out.orphan_df50_returns =
        g_process.orphan_df_return.load(std::memory_order_relaxed);
    out.ack_entries = g_process.ack_entries.load(std::memory_order_relaxed);
    out.ack_returns = g_process.ack_returns.load(std::memory_order_relaxed);
    out.ack_expected = g_process.ack_expected.load(std::memory_order_relaxed);
    out.ack_unknown = g_process.ack_unknown.load(std::memory_order_relaxed);
    out.ack_attached = g_process.ack_attached.load(std::memory_order_relaxed);
    out.ack_superseded_pending =
        g_process.ack_superseded.load(std::memory_order_relaxed);
    out.coordinator_without_ack =
        g_process.coordinator_without_ack.load(std::memory_order_relaxed);
    out.orphan_ack_returns =
        g_process.orphan_ack_return.load(std::memory_order_relaxed);
    out.ack_reentries =
        g_process.ack_reentries.load(std::memory_order_relaxed);
    out.ack_cross_thread =
        g_process.ack_cross_thread.load(std::memory_order_relaxed);
    out.ack_generation_mismatch =
        g_process.ack_generation_mismatch.load(std::memory_order_relaxed);
    out.producer_publications =
        g_process.producer[0].load(std::memory_order_relaxed);
    out.producer_path_a =
        g_process.producer[1].load(std::memory_order_relaxed);
    out.producer_path_b =
        g_process.producer[2].load(std::memory_order_relaxed);
    out.producer_unknown =
        g_process.producer[3].load(std::memory_order_relaxed);
    out.producer_inside_active_coordinator =
        g_process.producer[8].load(std::memory_order_relaxed);
    out.producer_outside_coordinator =
        g_process.producer[9].load(std::memory_order_relaxed);
    out.report_inflight =
        g_process.report_inflight.load(std::memory_order_relaxed);
    out.report_accepted =
        g_process.report_accepted.load(std::memory_order_relaxed);
    out.report_rejected =
        g_process.report_rejected.load(std::memory_order_relaxed);
    out.report_unavailable =
        g_process.report_unavailable.load(std::memory_order_relaxed);
    out.orphan_report_completions =
        g_process.orphan_report_completions.load(std::memory_order_relaxed);
    out.epoch_open = g_process.epoch_open.load(std::memory_order_relaxed);
    if (mutation_revision ==
            g_process.mutation_revision.load(std::memory_order_acquire) &&
        producer_revision ==
            g_process.revision.load(std::memory_order_acquire) &&
        report_revision ==
            g_process.report_revision.load(std::memory_order_acquire) &&
        g_process.mutation_active.load(std::memory_order_acquire) == 0 &&
        g_process.active_writers.load(std::memory_order_acquire) == 0 &&
        g_process.report_active_writers.load(std::memory_order_acquire) == 0) {
      out.delta_valid = true;
      break;
    }
  }
  return out;
}

CaptureCounters DeltaCaptureCounters(CaptureCounters after,
                                     CaptureCounters before) noexcept {
  CaptureCounters out{};
  out.generation = after.generation;
  out.active_coordinators = after.active_coordinators;
  out.active_writers = after.active_writers;
  out.active_acknowledgements = after.active_acknowledgements;
  out.pending_acknowledgements = after.pending_acknowledgements;
  out.report_inflight = after.report_inflight;
  out.epoch_open = after.epoch_open;
  if (after.generation != before.generation)
    out.delta_valid = false;
#define THPS_DELTA(field)                                                       \
  do {                                                                          \
    if (after.field < before.field) out.delta_valid = false;                     \
    out.field = after.field - before.field;                                      \
  } while (false)
  THPS_DELTA(coordinator_entries);
  THPS_DELTA(coordinator_returns);
  THPS_DELTA(nested_entries);
  THPS_DELTA(orphan_coordinator_returns);
  THPS_DELTA(orphan_df50_entries);
  THPS_DELTA(orphan_df50_returns);
  THPS_DELTA(ack_entries);
  THPS_DELTA(ack_returns);
  THPS_DELTA(ack_expected);
  THPS_DELTA(ack_unknown);
  THPS_DELTA(ack_attached);
  THPS_DELTA(ack_superseded_pending);
  THPS_DELTA(coordinator_without_ack);
  THPS_DELTA(orphan_ack_returns);
  THPS_DELTA(ack_reentries);
  THPS_DELTA(ack_cross_thread);
  THPS_DELTA(ack_generation_mismatch);
  THPS_DELTA(producer_publications);
  THPS_DELTA(producer_path_a);
  THPS_DELTA(producer_path_b);
  THPS_DELTA(producer_unknown);
  THPS_DELTA(producer_inside_active_coordinator);
  THPS_DELTA(producer_outside_coordinator);
  THPS_DELTA(report_accepted);
  THPS_DELTA(report_rejected);
  THPS_DELTA(report_unavailable);
  THPS_DELTA(orphan_report_completions);
#undef THPS_DELTA
  out.delta_valid = out.delta_valid && after.delta_valid && before.delta_valid;
  return out;
}

CaptureIngress::CaptureIngress(DrainOwnerToken owner) noexcept
    : boundary_owner_(owner) {
  counters_.owner_bound = owner != 0;
}

BindStatus CaptureIngress::BindBoundaryOwner(DrainOwnerToken owner) noexcept {
  std::lock_guard lock(mutex_);
  if (owner == 0)
    return BindStatus::InvalidOwner;
  if (boundary_owner_ != 0)
    return BindStatus::AlreadyBound;
  boundary_owner_ = owner;
  counters_.owner_bound = true;
  return BindStatus::Bound;
}

Admission CaptureIngress::SubmitEvidence(Evidence evidence) noexcept {
  return Submit(evidence);
}

CaptureIngress::ProducerEpochs CaptureIngress::LoadProducerEpochs() const noexcept {
  ProducerEpochs out{};
  for (unsigned attempt = 0; attempt < 8; ++attempt) {
    if (producer_active_writers_.load(std::memory_order_acquire) != 0)
      continue;
    const auto before = producer_revision_.load(std::memory_order_acquire);
    out.all = producer_all_.load(std::memory_order_relaxed);
    out.path_a = producer_path_a_.load(std::memory_order_relaxed);
    out.path_b = producer_path_b_.load(std::memory_order_relaxed);
    out.unknown = producer_unknown_.load(std::memory_order_relaxed);
    out.same_thread = producer_same_thread_.load(std::memory_order_relaxed);
    out.other_thread = producer_other_thread_.load(std::memory_order_relaxed);
    out.same_owner = producer_same_owner_.load(std::memory_order_relaxed);
    out.other_owner = producer_other_owner_.load(std::memory_order_relaxed);
    if (before == producer_revision_.load(std::memory_order_acquire) &&
        producer_active_writers_.load(std::memory_order_acquire) == 0) {
      out.stable = true;
      break;
    }
  }
  return out;
}

void CaptureIngress::CoordinatorEnter(RelationToken thread) noexcept {
  if (g_scope.capture == this && g_scope.depth != 0) {
    ++g_scope.depth;
    g_scope.nested = true;
    nested_entries_.fetch_add(1, std::memory_order_relaxed);
    if (thread == 0 || thread != g_scope.thread)
      g_scope.thread_stable = false;
    return;
  }
  if (g_scope.depth != 0) {
    // A second capture instance cannot steal another live TLS scope.
    nested_entries_.fetch_add(1, std::memory_order_relaxed);
    return;
  }

  const auto epochs = LoadProducerEpochs();
  g_scope = {
      .capture = this,
      .thread = thread,
      .depth = 1,
      .producer_all = epochs.all,
      .producer_path_a = epochs.path_a,
      .producer_path_b = epochs.path_b,
      .producer_unknown = epochs.unknown,
      .producer_same_thread = epochs.same_thread,
      .producer_other_thread = epochs.other_thread,
      .producer_same_owner = epochs.same_owner,
      .producer_other_owner = epochs.other_owner,
      .thread_stable = thread != 0,
      .producer_epoch_stable = epochs.stable,
  };
  coordinator_thread_.store(thread, std::memory_order_relaxed);
  current_ring_owner_.store(0, std::memory_order_relaxed);
  coordinator_entries_.fetch_add(1, std::memory_order_relaxed);
}

Admission CaptureIngress::CoordinatorReturn(RelationToken thread) noexcept {
  if (g_scope.capture != this || g_scope.depth == 0) {
    orphan_coordinator_returns_.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard lock(mutex_);
    ++counters_.coordinator_returns;
    ++counters_.invalid;
    return {AdmissionStatus::Invalid, 0};
  }
  if (thread == 0 || thread != g_scope.thread)
    g_scope.thread_stable = false;
  if (--g_scope.depth != 0)
    return {AdmissionStatus::Invalid, 0};

  const auto epochs = LoadProducerEpochs();
  Evidence evidence{
      .df50_entries = g_scope.df50_entries,
      .df50_returns = g_scope.df50_returns,
      .producer_publications = WrapDelta(epochs.all, g_scope.producer_all),
      .producer_path_a = WrapDelta(epochs.path_a, g_scope.producer_path_a),
      .producer_path_b = WrapDelta(epochs.path_b, g_scope.producer_path_b),
      .producer_unknown = WrapDelta(epochs.unknown, g_scope.producer_unknown),
      .producer_same_thread =
          WrapDelta(epochs.same_thread, g_scope.producer_same_thread),
      .producer_other_thread =
          WrapDelta(epochs.other_thread, g_scope.producer_other_thread),
      .producer_same_owner =
          WrapDelta(epochs.same_owner, g_scope.producer_same_owner),
      .producer_other_owner =
          WrapDelta(epochs.other_owner, g_scope.producer_other_owner),
      .coordinator_thread_stable = g_scope.thread_stable,
      .coordinator_exclusive = true,
      .df50_thread_match = g_scope.df50_thread_match,
      .df50_owner_stable = g_scope.df50_owner_stable,
      .df50_balanced = g_scope.df50_depth == 0 &&
                       g_scope.df50_entries == g_scope.df50_returns,
      .producer_epoch_stable =
          g_scope.producer_epoch_stable && epochs.stable,
      .nested_scope = g_scope.nested,
  };
  evidence.usable = evidence.coordinator_thread_stable &&
                    evidence.coordinator_exclusive &&
                    evidence.df50_thread_match && evidence.df50_owner_stable &&
                    evidence.df50_balanced && evidence.df50_entries != 0 &&
                    evidence.producer_epoch_stable &&
                    !evidence.nested_scope &&
                    evidence.producer_publications ==
                        evidence.producer_path_a + evidence.producer_path_b +
                            evidence.producer_unknown &&
                    evidence.producer_publications ==
                        evidence.producer_same_thread +
                            evidence.producer_other_thread &&
                    evidence.producer_publications ==
                        evidence.producer_same_owner +
                            evidence.producer_other_owner;

  coordinator_thread_.store(0, std::memory_order_relaxed);
  current_ring_owner_.store(0, std::memory_order_relaxed);
  g_scope = {};
  return Submit(evidence);
}

void CaptureIngress::Df50Enter(RelationToken thread,
                               RelationToken ring_owner) noexcept {
  if (g_scope.capture != this || g_scope.depth == 0) {
    orphan_df50_entries_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  ++g_scope.df50_depth;
  ++g_scope.df50_entries;
  if (thread == 0 || thread != g_scope.thread)
    g_scope.df50_thread_match = false;
  if (ring_owner == 0 ||
      (g_scope.ring_owner != 0 && ring_owner != g_scope.ring_owner))
    g_scope.df50_owner_stable = false;
  if (g_scope.ring_owner == 0)
    g_scope.ring_owner = ring_owner;
  current_ring_owner_.store(g_scope.ring_owner, std::memory_order_relaxed);
}

void CaptureIngress::Df50Return(RelationToken thread,
                                RelationToken ring_owner) noexcept {
  if (g_scope.capture != this || g_scope.depth == 0 ||
      g_scope.df50_depth == 0) {
    orphan_df50_returns_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  --g_scope.df50_depth;
  ++g_scope.df50_returns;
  if (thread == 0 || thread != g_scope.thread)
    g_scope.df50_thread_match = false;
  if (ring_owner == 0 || ring_owner != g_scope.ring_owner)
    g_scope.df50_owner_stable = false;
}

void CaptureIngress::ProducerPublished(ProducerCaller caller,
                                       RelationToken thread,
                                       RelationToken ring_owner) noexcept {
  producer_active_writers_.fetch_add(1, std::memory_order_acq_rel);
  producer_all_.fetch_add(1, std::memory_order_relaxed);
  switch (caller) {
  case ProducerCaller::PathA:
    producer_path_a_.fetch_add(1, std::memory_order_relaxed);
    break;
  case ProducerCaller::PathB:
    producer_path_b_.fetch_add(1, std::memory_order_relaxed);
    break;
  case ProducerCaller::Unknown:
    producer_unknown_.fetch_add(1, std::memory_order_relaxed);
    break;
  }
  const auto coordinator = coordinator_thread_.load(std::memory_order_relaxed);
  (thread != 0 && coordinator != 0 && thread == coordinator
       ? producer_same_thread_
       : producer_other_thread_)
      .fetch_add(1, std::memory_order_relaxed);
  const auto owner = current_ring_owner_.load(std::memory_order_relaxed);
  (ring_owner != 0 && owner != 0 && ring_owner == owner ? producer_same_owner_
                                                        : producer_other_owner_)
      .fetch_add(1, std::memory_order_relaxed);
  producer_revision_.fetch_add(1, std::memory_order_release);
  producer_active_writers_.fetch_sub(1, std::memory_order_release);
}

Admission CaptureIngress::Submit(Evidence evidence) noexcept {
  std::lock_guard lock(mutex_);
  // The ingress sees only completed outer coordinator intervals. Keep its
  // terminal balance local to that contract; process-static orphan/nesting
  // diagnostics remain available through SnapshotCaptureCounters().
  ++counters_.coordinator_entries;
  ++counters_.coordinator_returns;
  if (closed_) {
    ++counters_.rejected_closed;
    return {AdmissionStatus::Closed, 0};
  }
  if (!evidence.usable) {
    ++counters_.invalid;
    return {AdmissionStatus::Invalid, 0};
  }
  if (size_ == kCapacity) {
    ++counters_.overflow;
    return {AdmissionStatus::QueueFull, 0};
  }
  evidence.sequence = next_sequence_++;
  queue_[(head_ + size_) % kCapacity] = evidence;
  ++size_;
  ++counters_.accepted;
  return {AdmissionStatus::Accepted, evidence.sequence};
}

void CaptureIngress::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
  counters_.closed = true;
}

DrainResult CaptureIngress::Drain(DrainOwnerToken owner,
                                  std::span<Evidence> destination) noexcept {
  std::lock_guard lock(mutex_);
  if (boundary_owner_ == 0)
    return {DrainStatus::Unbound, 0};
  if (owner == 0 || owner != boundary_owner_) {
    ++counters_.wrong_owner_drains;
    return {DrainStatus::WrongOwner, 0};
  }
  const auto count = std::min(size_, destination.size());
  for (std::size_t index = 0; index < count; ++index) {
    destination[index] = queue_[head_];
    head_ = (head_ + 1) % kCapacity;
  }
  size_ -= count;
  counters_.drained += count;
  return {DrainStatus::Drained, count};
}

Counters CaptureIngress::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  auto result = counters_;
  result.nested_entries = nested_entries_.load(std::memory_order_relaxed);
  result.orphan_coordinator_returns =
      orphan_coordinator_returns_.load(std::memory_order_relaxed);
  result.orphan_df50_entries =
      orphan_df50_entries_.load(std::memory_order_relaxed);
  result.orphan_df50_returns =
      orphan_df50_returns_.load(std::memory_order_relaxed);
  result.pending = size_;
  result.owner_bound = boundary_owner_ != 0;
  result.closed = closed_;
  return result;
}

std::size_t CaptureIngress::Pending() const noexcept {
  std::lock_guard lock(mutex_);
  return size_;
}

bool CaptureIngress::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}

} // namespace thps8::main_handoff
