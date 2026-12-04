#include "title_state_spine.h"

#include <atomic>
#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {

using namespace thps8::state;
constexpr WriterToken kWriter = WriterToken::FromOpaqueIdentity(0x1000);
constexpr WriterToken kOtherWriter = WriterToken::FromOpaqueIdentity(0x2000);

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void TestMonotonicSnapshotsAndDomains() {
  TitleStateSpine spine(kWriter);
  const auto initial = spine.Current();
  const auto phase =
      spine.Reduce(PhaseObservation{TitlePhase::Gameplay}, kWriter);
  const auto camera = spine.Reduce(
      IdentityObservation{StateDomain::Camera, DomainIdentity{42}}, kWriter);
  Check(phase.accepted && camera.accepted, "valid observations accepted");
  Check(initial->snapshot_generation < phase.snapshot->snapshot_generation &&
            phase.snapshot->snapshot_generation <
                camera.snapshot->snapshot_generation,
        "snapshot generations increase");
  Check(phase.snapshot->domains[static_cast<std::size_t>(StateDomain::Phase)]
                .generation == 1,
        "phase domain advances independently");
  Check(camera.snapshot->domains[static_cast<std::size_t>(StateDomain::Camera)]
                .generation == 1,
        "camera domain advances independently");
  Check(!phase.snapshot->domains[static_cast<std::size_t>(StateDomain::Camera)]
             .identity,
        "old immutable snapshot is unchanged");
  const auto trace = spine.Read({});
  Check(trace.events.size() == 4,
        "two state changes publish two edges and two snapshots");
  Check(trace.events[0].kind == EventKind::PhaseChanged &&
            trace.events[0].snapshot_generation_before == 0 &&
            trace.events[0].snapshot_generation_after == 1,
        "phase edge names its exact before/after snapshot generations");
  Check(trace.events[1].kind == EventKind::SnapshotPublished &&
            trace.events[1].snapshot_generation_before == 0 &&
            trace.events[1].snapshot_generation_after == 1,
        "snapshot publication names the same transition span");
}

void TestSuspensionIsNotHistoryReset() {
  TitleStateSpine spine(kWriter);
  const auto suspended = spine.Reduce(SchedulerSuspensionObservation{
      true, SchedulerSuspensionReason::OsSuspend}, kWriter);
  Check(suspended.snapshot->history_generation == 0,
        "scheduler suspension does not reset history");
  const auto reset = spine.Reduce(
      HistoryResetObservation{HistoryResetReason::CameraProjectionCut}, kWriter);
  Check(reset.snapshot->history_generation == 1,
        "history reset advances history generation");
  Check(reset.snapshot->scheduler_suspended,
        "history reset does not alter scheduler suspension");
}

void TestCompleteHistoryResetTaxonomy() {
  static_assert(kHistoryResetReasons.size() == 22);
  TitleStateSpine spine(kWriter, 128);
  Generation expected = 0;
  for (const auto reason : kHistoryResetReasons) {
    const auto result = spine.Reduce(HistoryResetObservation{reason}, kWriter);
    Check(result.accepted &&
              result.snapshot->history_generation == ++expected,
          "every mandated history-reset reason advances history exactly once");
  }
}

void TestContinuousMotionDoesNotResetHistory() {
  TitleStateSpine spine(kWriter);
  const auto pose =
      spine.Reduce(ContinuousStateObservation{StateDomain::Skater}, kWriter);
  const auto fov =
      spine.Reduce(ContinuousStateObservation{StateDomain::Camera}, kWriter);
  Check(pose.snapshot->history_generation == 0 &&
            fov.snapshot->history_generation == 0,
        "ordinary pose/FOV/camera motion preserves history");
}

void TestInvalidObservationsAreExplicit() {
  TitleStateSpine spine(kWriter);
  const auto result =
      spine.Reduce(SchedulerSuspensionObservation{true, {}}, kWriter);
  Check(!result.accepted &&
            result.diagnostic == DiagnosticCode::SuspensionReasonMissing,
        "invalid observation returns a typed diagnostic");
  const auto trace = spine.Read({});
  Check(trace.events.size() == 1 &&
            trace.events.front().kind == EventKind::InvalidObservation &&
            trace.events.front().diagnostic ==
                DiagnosticCode::SuspensionReasonMissing,
        "owner-thread invalid observation is traced");

  const auto bad_reason = spine.Reduce(HistoryResetObservation{
      static_cast<HistoryResetReason>(255)}, kWriter);
  Check(!bad_reason.accepted &&
            bad_reason.diagnostic == DiagnosticCode::InvalidHistoryResetReason,
        "unknown reset reason is rejected explicitly");
}

void TestBatchReductionIsAtomic() {
  TitleStateSpine spine(kWriter);
  const auto before = spine.Current();
  const auto cursor = spine.TailCursor();
  const std::array<Observation, 2> invalid_batch{
      HistoryResetObservation{HistoryResetReason::PauseTransition},
      PhaseObservation{static_cast<TitlePhase>(255)}};
  const auto rejected = spine.ReduceBatch(invalid_batch, kWriter);
  Check(!rejected.accepted && rejected.failed_index == 1 &&
            rejected.diagnostic == DiagnosticCode::InvalidPhase,
        "batch reports the invalid second observation");
  Check(spine.Current() == before &&
            spine.Current()->history_generation == 0 &&
            spine.Current()->snapshot_generation == 0,
        "failed batch rolls back snapshots and generations");
  Check(spine.Read(cursor).events.empty(),
        "failed batch rolls back reset and diagnostic events");

  const std::array<Observation, 2> valid_batch{
      HistoryResetObservation{HistoryResetReason::PauseTransition},
      PhaseObservation{TitlePhase::PauseOrModal}};
  const auto accepted = spine.ReduceBatch(valid_batch, kWriter);
  Check(accepted.accepted && accepted.reductions.size() == 2 &&
            accepted.snapshot->history_generation == 1 &&
            accepted.snapshot->phase == TitlePhase::PauseOrModal,
        "valid reset and phase commit together in order");
}

void TestZeroWriterCannotConstructSpine() {
  bool rejected = false;
  try {
    TitleStateSpine spine(WriterToken::FromOpaqueIdentity(0));
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  Check(rejected, "spine construction requires a nonzero proven writer");
}

void TestWriterTokenSurvivesHostThreadMigration() {
  TitleStateSpine spine(kWriter);
  ReduceResult migrated;
  std::thread other([&] {
    migrated = spine.Reduce(PhaseObservation{TitlePhase::Frontend}, kWriter);
  });
  other.join();
  Check(migrated.accepted &&
            migrated.snapshot->phase == TitlePhase::Frontend,
        "same guest writer token is accepted after host-thread migration");

  const auto wrong =
      spine.Reduce(PhaseObservation{TitlePhase::Gameplay}, kOtherWriter);
  const auto zero = spine.Reduce(
      PhaseObservation{TitlePhase::Gameplay},
      WriterToken::FromOpaqueIdentity(0));
  Check(!wrong.accepted && wrong.diagnostic == DiagnosticCode::WrongWriter &&
            !zero.accepted && zero.diagnostic == DiagnosticCode::WrongWriter,
        "different and zero writer tokens fail closed");
  Check(spine.Current()->phase == TitlePhase::Frontend,
        "rejected writer tokens cannot mutate state");
}

void TestBoundedTraceGapAndResync() {
  TitleStateSpine spine(kWriter, 3);
  const EventCursor stale{1};
  Check(spine.Reduce(PhaseObservation{TitlePhase::Frontend}, kWriter).accepted,
        "frontend observation fills bounded trace");
  Check(spine.Reduce(PhaseObservation{TitlePhase::Loading}, kWriter).accepted,
        "loading observation fills bounded trace");
  Check(spine.Reduce(PhaseObservation{TitlePhase::Gameplay}, kWriter).accepted,
        "gameplay observation fills bounded trace");
  const auto read = spine.Read(stale);
  Check(read.gap.has_value(), "overwritten cursor reports a trace gap");
  Check(read.gap->resync_snapshot == spine.Current(),
        "trace gap provides immutable resync snapshot");
  Check(read.cursor.next == read.gap->next_after_resync,
        "trace gap cursor resumes after the resync point");
}

void TestCoherentConsumerReadAndPagination() {
  TitleStateSpine spine(kWriter, 16);
  Check(spine.Reduce(PhaseObservation{TitlePhase::Frontend}, kWriter).accepted,
        "frontend observation accepted for consumer read");
  Check(spine.Reduce(PhaseObservation{TitlePhase::Gameplay}, kWriter).accepted,
        "gameplay observation accepted for consumer read");

  const auto first = spine.ReadConsumer({}, 2);
  Check(first.snapshot && first.snapshot->snapshot_generation == 2,
        "consumer read includes the snapshot captured with its trace");
  Check(first.trace.events.size() == 2 &&
            first.trace.events.front().event_generation == 1 &&
            first.trace.events.back().snapshot_generation_after <=
                first.snapshot->snapshot_generation,
        "zero cursor starts at oldest and events cannot be newer than snapshot");
  Check(first.trace.events.back().snapshot_generation_after == 1 &&
            first.snapshot->snapshot_generation == 2,
        "truncated page retains the current snapshot from the read cut");

  const auto trace_peek = spine.Read({}, 0);
  const auto consumer_peek = spine.ReadConsumer({}, 0);
  Check(trace_peek.events.empty() && !trace_peek.gap &&
            trace_peek.cursor.next == 1 &&
            consumer_peek.trace.events.empty() &&
            !consumer_peek.trace.gap &&
            consumer_peek.trace.cursor.next == 1,
        "zero-sized zero-cursor reads resolve to the oldest retained event");

  const auto second = spine.ReadConsumer(first.trace.cursor, 2);
  Check(second.trace.events.size() == 2 &&
            second.trace.events.front().event_generation ==
                first.trace.cursor.next &&
            second.trace.cursor.next ==
                second.trace.events.back().event_generation + 1,
        "consumer trace preserves bounded pagination semantics");

  const auto none = spine.ReadConsumer(second.trace.cursor, 0);
  Check(none.trace.events.empty() &&
            !none.trace.gap &&
            none.trace.cursor.next == second.trace.cursor.next,
        "zero-sized consumer read preserves the existing cursor policy");
}

void TestConsumerOverflowResyncAndRetainedImmutability() {
  TitleStateSpine spine(kWriter, 3);
  const auto retained = spine.ReadConsumer({});
  Check(retained.snapshot->snapshot_generation == 0,
        "initial consumer snapshot is retained");
  for (const auto phase : {TitlePhase::Frontend, TitlePhase::Loading,
                           TitlePhase::Gameplay}) {
    Check(spine.Reduce(PhaseObservation{phase}, kWriter).accepted,
          "phase accepted while overflowing consumer trace");
  }

  const auto overflow = spine.ReadConsumer({1});
  Check(overflow.trace.gap.has_value(),
        "consumer read reports overwritten trace range");
  Check(overflow.trace.gap->resync_snapshot == overflow.snapshot,
        "consumer overflow resync uses the exact captured snapshot object");
  Check(overflow.trace.cursor.next ==
            overflow.trace.gap->next_after_resync,
        "consumer overflow cursor resumes after coherent resync");
  Check(retained.snapshot->snapshot_generation == 0 &&
            retained.snapshot->phase == TitlePhase::Unknown,
        "previous consumer result remains immutable after later reductions");

  const auto retained_page = spine.ReadConsumer({}, 1);
  const auto retained_event = retained_page.trace.events.front();
  Check(spine.Reduce(PhaseObservation{TitlePhase::PauseOrModal}, kWriter)
            .accepted,
        "later phase accepted after retaining consumer event copy");
  Check(retained_page.trace.events.size() == 1 &&
            retained_page.trace.events.front().event_generation ==
                retained_event.event_generation &&
            retained_page.trace.events.front().kind == retained_event.kind,
        "consumer events are copied and remain immutable after trace eviction");

  const auto stale_peek = spine.ReadConsumer({1}, 0);
  Check(stale_peek.trace.events.empty() && !stale_peek.trace.gap &&
            stale_peek.trace.cursor.next == 1,
        "zero-sized stale read peeks without synthesizing an overflow gap");
}

void TestConcurrentConsumerReadsRemainCoherent() {
  TitleStateSpine spine(kWriter, 64);
  std::atomic<bool> producer_done = false;
  std::atomic<bool> coherent = true;
  std::thread producer([&] {
    for (std::size_t i = 0; i < 200; ++i) {
      const auto phase = (i & 1) == 0 ? TitlePhase::Frontend
                                      : TitlePhase::Gameplay;
      if (!spine.Reduce(PhaseObservation{phase}, kWriter).accepted) {
        coherent = false;
      }
    }
    producer_done = true;
  });

  EventCursor cursor{};
  do {
    const auto read = spine.ReadConsumer(cursor, 7);
    if (!read.snapshot) {
      coherent = false;
      break;
    }
    for (const auto& event : read.trace.events) {
      if (event.snapshot_generation_after >
          read.snapshot->snapshot_generation) {
        coherent = false;
      }
    }
    if (read.trace.gap &&
        read.trace.gap->resync_snapshot != read.snapshot) {
      coherent = false;
    }
    cursor = read.trace.cursor;
  } while (!producer_done.load());
  producer.join();
  Check(coherent.load(),
        "concurrent consumer reads never combine events with an older snapshot");
}

void TestShutdownOrdering() {
  TitleStateSpine spine(kWriter);
  const auto stopping =
      spine.Reduce(ShutdownObservation{ShutdownState::Stopping}, kWriter);
  Check(stopping.accepted && stopping.snapshot->history_generation == 1,
        "shutdown begins with a history reset");
  const auto completed =
      spine.Reduce(ShutdownObservation{ShutdownState::Stopped}, kWriter);
  Check(completed.accepted &&
            completed.snapshot->shutdown == ShutdownState::Stopped,
        "shutdown completes only after stopping");
  const auto late =
      spine.Reduce(PhaseObservation{TitlePhase::Gameplay}, kWriter);
  Check(!late.accepted &&
            late.diagnostic == DiagnosticCode::ObservationAfterShutdown,
        "post-shutdown observations are rejected");

  const auto trace = spine.Read({});
  std::size_t reset = trace.events.size();
  std::size_t started = trace.events.size();
  std::size_t stopped = trace.events.size();
  for (std::size_t i = 0; i < trace.events.size(); ++i) {
    reset = trace.events[i].kind == EventKind::HistoryReset ? i : reset;
    started = trace.events[i].kind == EventKind::ShutdownStarted ? i : started;
    stopped = trace.events[i].kind == EventKind::ShutdownCompleted ? i : stopped;
  }
  Check(reset < started && started < stopped,
        "shutdown trace orders reset, start, then completion");
}

}  // namespace

int main() {
  TestMonotonicSnapshotsAndDomains();
  TestSuspensionIsNotHistoryReset();
  TestCompleteHistoryResetTaxonomy();
  TestContinuousMotionDoesNotResetHistory();
  TestInvalidObservationsAreExplicit();
  TestBatchReductionIsAtomic();
  TestZeroWriterCannotConstructSpine();
  TestWriterTokenSurvivesHostThreadMigration();
  TestBoundedTraceGapAndResync();
  TestCoherentConsumerReadAndPagination();
  TestConsumerOverflowResyncAndRetainedImmutability();
  TestConcurrentConsumerReadsRemainCoherent();
  TestShutdownOrdering();
  std::cout << "title state spine tests passed\n";
  return 0;
}
