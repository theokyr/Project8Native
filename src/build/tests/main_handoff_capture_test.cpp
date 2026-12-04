#include "main_handoff_capture.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <type_traits>
#include <thread>
#include <vector>

namespace {

using namespace thps8::main_handoff;

constexpr DrainOwnerToken kDrainOwner = 0xA11u;
constexpr RelationToken kMainThread = 0xB22u;
constexpr RelationToken kProducerThread = 0xC33u;
constexpr RelationToken kRing = 0xD44u;

void StageExpectedAck(RelationToken thread = kMainThread) {
  CaptureAckEnter(AckCaller::Expected, thread);
  CaptureAckReturn(AckCaller::Expected, thread);
}

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

Admission SubmitValid(CaptureIngress &capture, ProducerCaller caller,
                      RelationToken producer_thread = kProducerThread,
                      RelationToken producer_owner = kRing) {
  capture.CoordinatorEnter(kMainThread);
  capture.Df50Enter(kMainThread, kRing);
  capture.ProducerPublished(caller, producer_thread, producer_owner);
  capture.Df50Return(kMainThread, kRing);
  return capture.CoordinatorReturn(kMainThread);
}

void TestCallerClosureAndWrapSafeDelta() {
  Check(ClassifyProducerCaller(0x8234E110u) == ProducerCaller::PathA &&
            ClassifyProducerCaller(0x8234E430u) == ProducerCaller::PathB &&
            ClassifyProducerCaller(0x8234E114u) == ProducerCaller::Unknown,
        "the producer caller closure admits only the two proven return LRs");
  Check(WrapDelta(2u, 0xFFFFFFFEu) == 4u,
        "unsigned producer epochs retain modular deltas across wrap");
  Check(ClassifyAckCaller(0x8235C8C4u) == AckCaller::Expected &&
            ClassifyAckCaller(0x8235C8C8u) == AckCaller::Unknown,
        "the acknowledgement caller closure admits only its proven LR");
}

void TestProcessStaticFacadeCompletesPointerFreeInterval() {
  const auto before = SnapshotCaptureCounters();
  StageExpectedAck();
  CaptureCoordinatorEnter(kMainThread);
  CaptureDf50Enter(kMainThread, kRing);
  CaptureProducerPublished(ProducerCaller::PathA, kProducerThread, kRing);
  CaptureDf50Return(kMainThread, kRing);
  const auto result = CaptureCoordinatorReturn(kMainThread);
  Check(result.completed && result.evidence.usable &&
            result.evidence.df50_entries == 1 &&
            result.evidence.df50_returns == 1 &&
            result.evidence.producer_path_a == 1 &&
            result.evidence.producer_other_thread == 1 &&
            result.evidence.producer_same_owner == 1 &&
            result.evidence.ack_attached && result.evidence.ack_entries == 1 &&
            result.evidence.ack_returns == 1 &&
            result.evidence.ack_expected == 1 &&
            result.evidence.ack_balanced &&
            result.evidence.ack_caller_stable &&
            result.evidence.ack_thread_match &&
            result.evidence.ack_before_coordinator &&
            !result.evidence.ack_reentered,
        "process-static taps complete one pointer-free E0B8 interval");
  const auto after = SnapshotCaptureCounters();
  Check(after.coordinator_entries == before.coordinator_entries + 1 &&
            after.coordinator_returns == before.coordinator_returns + 1,
        "process-static capture counts the completed outer scope");

  CaptureIngress ingress(kDrainOwner);
  Check(ingress.SubmitEvidence(result.evidence).status ==
            AdmissionStatus::Accepted,
        "completed process-static evidence crosses ingress once");
  const auto ingress_counters = ingress.SnapshotCounters();
  Check(ingress_counters.coordinator_entries == 1 &&
            ingress_counters.coordinator_returns == 1 &&
            ingress_counters.AdmissionEquationValid(),
        "SubmitEvidence balances one completed coordinator entry and return");
}

void TestFifoCallerAndRelationFacts() {
  CaptureIngress capture(kDrainOwner);
  Check(SubmitValid(capture, ProducerCaller::PathA).status ==
            AdmissionStatus::Accepted,
        "valid PathA interval is accepted");
  Check(SubmitValid(capture, ProducerCaller::PathB, kMainThread).status ==
            AdmissionStatus::Accepted,
        "valid PathB interval is accepted");

  std::array<Evidence, 2> evidence{};
  const auto drain = capture.Drain(kDrainOwner, evidence);
  Check(drain.status == DrainStatus::Drained && drain.count == 2 &&
            evidence[0].sequence == 1 && evidence[1].sequence == 2,
        "bounded ingress drains accepted observations in FIFO order");
  Check(evidence[0].producer_path_a == 1 &&
            evidence[0].producer_path_b == 0 &&
            evidence[0].producer_other_thread == 1 &&
            evidence[0].producer_same_owner == 1,
        "PathA preserves only closed caller/thread/owner relations");
  Check(evidence[1].producer_path_b == 1 &&
            evidence[1].producer_same_thread == 1 && evidence[1].usable,
        "PathB and same-thread relations remain distinct and usable");
  const auto counters = capture.SnapshotCounters();
  Check(counters.AdmissionEquationValid() && counters.QueueEquationValid() &&
            counters.pending == 0 && counters.drained == 2,
        "admission and queue terminal equations close after drain");
}

void TestPrebindAndWrongOwnerDrain() {
  CaptureIngress capture;
  Check(SubmitValid(capture, ProducerCaller::PathA).status ==
            AdmissionStatus::Accepted,
        "capture may accept before the trusted drain owner is bound");
  std::array<Evidence, 1> evidence{};
  Check(capture.Drain(kDrainOwner, evidence).status == DrainStatus::Unbound &&
            capture.Pending() == 1,
        "prebind drain fails closed without consuming FIFO evidence");
  Check(capture.BindBoundaryOwner(0) == BindStatus::InvalidOwner &&
            capture.BindBoundaryOwner(kDrainOwner) == BindStatus::Bound &&
            capture.BindBoundaryOwner(kDrainOwner) ==
                BindStatus::AlreadyBound,
        "owner binding is nonzero and at most once");
  Check(capture.Drain(kDrainOwner + 1, evidence).status ==
            DrainStatus::WrongOwner &&
            capture.Pending() == 1,
        "wrong-owner drain is counted and cannot consume evidence");
  Check(capture.Drain(kDrainOwner, evidence).count == 1,
        "the bound owner drains the retained prebind record");
}

void TestNestingAndOrphansFailClosed() {
  CaptureIngress capture(kDrainOwner);
  Check(capture.CoordinatorReturn(kMainThread).status ==
            AdmissionStatus::Invalid,
        "orphan coordinator return is invalid");
  capture.Df50Enter(kMainThread, kRing);
  capture.Df50Return(kMainThread, kRing);

  capture.CoordinatorEnter(kMainThread);
  capture.CoordinatorEnter(kMainThread);
  capture.Df50Enter(kMainThread, kRing);
  capture.Df50Return(kMainThread, kRing);
  Check(capture.CoordinatorReturn(kMainThread).status ==
            AdmissionStatus::Invalid,
        "nested inner return does not publish");
  Check(capture.CoordinatorReturn(kMainThread).status ==
            AdmissionStatus::Invalid &&
            capture.Pending() == 0,
        "nested outer interval is marked invalid rather than normalized");

  const auto counters = capture.SnapshotCounters();
  Check(counters.nested_entries == 1 &&
            counters.orphan_coordinator_returns == 1 &&
            counters.orphan_df50_entries == 1 &&
            counters.orphan_df50_returns == 1 && counters.invalid == 2,
        "nesting and every orphan class retain separate bounded accounting");
  Check(counters.AdmissionEquationValid() && counters.QueueEquationValid(),
        "invalid nesting/orphans preserve terminal equations");
}

void TestOwnerAndThreadMismatchesAreInvalid() {
  CaptureIngress capture(kDrainOwner);
  capture.CoordinatorEnter(kMainThread);
  capture.Df50Enter(kProducerThread, kRing);
  capture.ProducerPublished(ProducerCaller::Unknown, kProducerThread,
                            kRing + 1);
  capture.Df50Return(kMainThread, kRing + 1);
  Check(capture.CoordinatorReturn(kMainThread).status ==
            AdmissionStatus::Invalid &&
            capture.Pending() == 0,
        "DF50 thread/owner contradictions fail closed before ingress");
}

void TestOverflowCloseAndEquations() {
  CaptureIngress capture(kDrainOwner);
  for (std::size_t index = 0; index < CaptureIngress::kCapacity; ++index)
    Check(SubmitValid(capture, ProducerCaller::PathA).status ==
              AdmissionStatus::Accepted,
          "records through bounded capacity are accepted");
  Check(SubmitValid(capture, ProducerCaller::PathA).status ==
            AdmissionStatus::QueueFull,
        "the first record beyond capacity is accounted as overflow");
  capture.Close();
  capture.Close();
  Check(SubmitValid(capture, ProducerCaller::PathA).status ==
            AdmissionStatus::Closed,
        "post-close publication is rejected without reopening ingress");
  std::array<Evidence, CaptureIngress::kCapacity> evidence{};
  Check(capture.Drain(kDrainOwner, evidence).count == evidence.size(),
        "close preserves already accepted records for terminal drain");
  const auto counters = capture.SnapshotCounters();
  Check(counters.closed && counters.accepted == CaptureIngress::kCapacity &&
            counters.overflow == 1 && counters.rejected_closed == 1 &&
            counters.pending == 0 && counters.AdmissionEquationValid() &&
            counters.QueueEquationValid(),
        "overflow, post-close and drain partitions close exactly");
}

void TestPointerPrivacyContract() {
  static_assert(std::is_trivially_copyable_v<Evidence>);
  static_assert(std::is_standard_layout_v<Evidence>);
  Check(sizeof(Evidence) <= 112,
        "serialized evidence is a compact fixed relation record");
  Evidence evidence{};
  Check(evidence.sequence == 0 && !evidence.usable,
        "default evidence contains no raw identity or accidental validity");
}

void TestConcurrentProducerSnapshotsAreNeverTorn() {
  const auto before = SnapshotCaptureCounters();
  std::atomic<bool> start{false};
  constexpr int kWriters = 4;
  constexpr int kWrites = 20000;
  std::vector<std::thread> writers;
  std::atomic<bool> reader_stop{false};
  std::atomic<bool> torn_snapshot{false};
  std::thread reader([&] {
    while (!reader_stop.load(std::memory_order_acquire)) {
      const auto snapshot = SnapshotCaptureCounters();
      if (snapshot.delta_valid &&
          (snapshot.producer_publications != snapshot.producer_path_a +
                                                 snapshot.producer_path_b +
                                                 snapshot.producer_unknown ||
           snapshot.producer_publications !=
               snapshot.producer_inside_active_coordinator +
                   snapshot.producer_outside_coordinator))
        torn_snapshot.store(true, std::memory_order_relaxed);
    }
  });
  for (int writer = 0; writer < kWriters; ++writer) {
    writers.emplace_back([&, writer] {
      while (!start.load(std::memory_order_acquire)) {}
      for (int index = 0; index < kWrites; ++index)
        CaptureProducerPublished((writer & 1) ? ProducerCaller::PathA
                                              : ProducerCaller::PathB,
                                 kProducerThread + writer, kRing);
    });
  }
  start.store(true, std::memory_order_release);
  for (int interval = 0; interval < 2000; ++interval) {
    StageExpectedAck();
    CaptureCoordinatorEnter(kMainThread);
    CaptureDf50Enter(kMainThread, kRing);
    CaptureDf50Return(kMainThread, kRing);
    const auto result = CaptureCoordinatorReturn(kMainThread);
    Check(result.completed, "concurrent reader completes its outer interval");
    if (result.evidence.usable) {
      Check(result.evidence.producer_publications ==
                    result.evidence.producer_path_a +
                        result.evidence.producer_path_b +
                        result.evidence.producer_unknown &&
                result.evidence.producer_publications ==
                    result.evidence.producer_same_thread +
                        result.evidence.producer_other_thread &&
                result.evidence.producer_publications ==
                    result.evidence.producer_same_owner +
                        result.evidence.producer_other_owner,
            "a usable concurrent snapshot cannot contain torn partitions");
    }
  }
  for (auto &writer : writers) writer.join();
  reader_stop.store(true, std::memory_order_release);
  reader.join();
  const auto delta =
      DeltaCaptureCounters(SnapshotCaptureCounters(), before);
  Check(!torn_snapshot.load(std::memory_order_relaxed) && delta.delta_valid &&
            delta.producer_publications == kWriters * kWrites &&
            delta.producer_path_a + delta.producer_path_b +
                    delta.producer_unknown ==
                delta.producer_publications &&
            delta.producer_inside_active_coordinator +
                    delta.producer_outside_coordinator ==
                delta.producer_publications,
        "multi-writer final counters retain every publication exactly");
}

CaptureResult CompleteBareInterval() {
  StageExpectedAck();
  CaptureCoordinatorEnter(kMainThread);
  CaptureDf50Enter(kMainThread, kRing);
  CaptureDf50Return(kMainThread, kRing);
  return CaptureCoordinatorReturn(kMainThread);
}

void TestAckShapeAndExactEquations() {
  const auto before = SnapshotCaptureCounters();
  constexpr std::uint64_t kIntervals = 5500;
  for (std::uint64_t index = 0; index < kIntervals; ++index) {
    const auto result = CompleteBareInterval();
    Check(result.completed && result.evidence.usable &&
              result.evidence.ack_attached &&
              result.evidence.ack_entries == 1 &&
              result.evidence.ack_returns == 1 &&
              result.evidence.ack_expected == 1 &&
              result.evidence.ack_unknown == 0,
          "each canonical acknowledgement attaches to exactly one interval");
    CompleteCaptureReport(ReportDisposition::Rejected);
  }
  const auto delta =
      DeltaCaptureCounters(SnapshotCaptureCounters(), before);
  Check(delta.delta_valid && delta.ack_entries == kIntervals &&
            delta.ack_returns == kIntervals &&
            delta.ack_attached == kIntervals &&
            delta.coordinator_entries == kIntervals &&
            delta.active_acknowledgements == 0 &&
            delta.pending_acknowledgements == 0 &&
            delta.AckEntryEquationValid() &&
            delta.AckPendingEquationValid() &&
            delta.AckCoordinatorEquationValid(),
        "5,500 canonical intervals retain exact acknowledgement equations");
}

void TestAckCutoffsAndFaultsFailClosed() {
  const auto before = SnapshotCaptureCounters();

  CaptureAckEnter(AckCaller::Expected, kMainThread);
  const auto active = DeltaCaptureCounters(SnapshotCaptureCounters(), before);
  Check(active.delta_valid && active.active_acknowledgements == 1 &&
            active.pending_acknowledgements == 0 &&
            active.AckEntryEquationValid(),
        "an active acknowledgement is an explicit pre-handoff cutoff");
  CaptureAckReturn(AckCaller::Expected, kMainThread);
  const auto pending = DeltaCaptureCounters(SnapshotCaptureCounters(), before);
  Check(pending.delta_valid && pending.active_acknowledgements == 0 &&
            pending.pending_acknowledgements == 1 &&
            pending.AckPendingEquationValid(),
        "a returned acknowledgement remains explicitly pending before E0B8");
  CaptureCoordinatorEnter(kMainThread);
  const auto attached_active =
      DeltaCaptureCounters(SnapshotCaptureCounters(), before);
  Check(attached_active.delta_valid &&
            attached_active.active_coordinators == 1 &&
            attached_active.ack_attached == 1 &&
            attached_active.pending_acknowledgements == 0,
        "outermost E0B8 consumes and freezes the pending acknowledgement");
  CaptureDf50Enter(kMainThread, kRing);
  CaptureDf50Return(kMainThread, kRing);
  const auto attached_result = CaptureCoordinatorReturn(kMainThread);
  Check(attached_result.completed && attached_result.evidence.usable,
        "the attached acknowledgement completes through the sole publisher");
  CompleteCaptureReport(ReportDisposition::Rejected);

  CaptureCoordinatorEnter(kMainThread);
  CaptureDf50Enter(kMainThread, kRing);
  CaptureDf50Return(kMainThread, kRing);
  const auto missing = CaptureCoordinatorReturn(kMainThread);
  Check(missing.completed && !missing.evidence.ack_attached &&
            !missing.evidence.usable,
        "an E0B8 interval without a pending acknowledgement fails closed");
  CompleteCaptureReport(ReportDisposition::Rejected);

  CaptureAckEnter(AckCaller::Expected, kMainThread);
  CaptureAckEnter(AckCaller::Unknown, kProducerThread);
  CaptureAckReturn(AckCaller::Unknown, kProducerThread);
  CaptureAckReturn(AckCaller::Unknown, kProducerThread);
  CaptureCoordinatorEnter(kMainThread);
  CaptureDf50Enter(kMainThread, kRing);
  CaptureDf50Return(kMainThread, kRing);
  const auto reentered = CaptureCoordinatorReturn(kMainThread);
  Check(reentered.completed && reentered.evidence.ack_reentered &&
            !reentered.evidence.ack_caller_stable &&
            !reentered.evidence.ack_thread_match &&
            !reentered.evidence.usable,
        "reentry, caller drift and cross-thread return remain explicit faults");
  CompleteCaptureReport(ReportDisposition::Rejected);

  StageExpectedAck();
  StageExpectedAck();
  CaptureCoordinatorEnter(kMainThread);
  CaptureDf50Enter(kMainThread, kRing);
  CaptureDf50Return(kMainThread, kRing);
  Check(CaptureCoordinatorReturn(kMainThread).completed,
        "the newest pending acknowledgement remains observable");
  CompleteCaptureReport(ReportDisposition::Rejected);
  CaptureAckReturn(AckCaller::Expected, kMainThread);

  const auto delta =
      DeltaCaptureCounters(SnapshotCaptureCounters(), before);
  Check(delta.delta_valid && delta.coordinator_without_ack == 1 &&
            delta.ack_reentries == 1 && delta.ack_cross_thread != 0 &&
            delta.ack_superseded_pending == 1 &&
            delta.orphan_ack_returns == 1 &&
            delta.active_acknowledgements == 0 &&
            delta.pending_acknowledgements == 0 &&
            delta.AckEntryEquationValid() &&
            delta.AckPendingEquationValid() &&
            delta.AckCoordinatorEquationValid(),
        "missing, reentry, cross-thread, superseded and orphan faults close exactly");
}

void TestCompletedReportPartition() {
  while (SnapshotCaptureCounters().report_inflight != 0)
    CompleteCaptureReport(ReportDisposition::Rejected);
  const auto before = SnapshotCaptureCounters();
  Check(CompleteBareInterval().completed, "accepted report interval completes");
  CompleteCaptureReport(ReportDisposition::Accepted);
  Check(CompleteBareInterval().completed, "rejected report interval completes");
  CompleteCaptureReport(ReportDisposition::Rejected);
  Check(CompleteBareInterval().completed,
        "unavailable report interval completes");
  CompleteCaptureReport(ReportDisposition::Unavailable);
  const auto delta =
      DeltaCaptureCounters(SnapshotCaptureCounters(), before);
  Check(delta.delta_valid && delta.coordinator_returns == 3 &&
            delta.report_accepted == 1 && delta.report_rejected == 2 &&
            delta.report_unavailable == 1 && delta.report_inflight == 0 &&
            delta.ReportEquationValid(),
        "completed reports partition exactly into accepted/rejected/inflight");

  const auto drained = SnapshotCaptureCounters();
  CompleteCaptureReport(ReportDisposition::Rejected);
  const auto orphan_delta =
      DeltaCaptureCounters(SnapshotCaptureCounters(), drained);
  Check(orphan_delta.delta_valid &&
            orphan_delta.orphan_report_completions == 1,
        "completion without an in-flight result is counted separately");
}

void TestOverlappingCoordinatorsInvalidateBothSpans() {
  std::atomic<int> entered{0};
  std::array<CaptureResult, 2> results{};
  std::array<std::thread, 2> threads;
  for (int index = 0; index < 2; ++index) {
    threads[index] = std::thread([&, index] {
      const auto thread = kMainThread + index;
      StageExpectedAck(thread);
      CaptureCoordinatorEnter(thread);
      entered.fetch_add(1, std::memory_order_release);
      while (entered.load(std::memory_order_acquire) != 2) {}
      CaptureDf50Enter(thread, kRing);
      CaptureDf50Return(thread, kRing);
      results[index] = CaptureCoordinatorReturn(thread);
    });
  }
  for (auto &thread : threads) thread.join();
  Check(results[0].completed && results[1].completed &&
            !results[0].evidence.coordinator_exclusive &&
            !results[1].evidence.coordinator_exclusive &&
            !results[0].evidence.usable && !results[1].evidence.usable,
        "overlapping E0B8 scopes invalidate every affected span");
}

void TestEpochSealCensorsActiveWorkAndReopensSafely() {
  StageExpectedAck();
  CaptureCoordinatorEnter(kMainThread);
  CaptureDf50Enter(kMainThread, kRing);
  SealCaptureEpoch();
  const auto sealed_active = SnapshotCaptureCounters();
  Check(sealed_active.delta_valid && !sealed_active.epoch_open &&
            sealed_active.active_coordinators == 1,
        "nonblocking seal exposes an active coordinator as terminal censorship");
  Check(OpenCaptureEpoch().status == EpochOpenStatus::Busy,
        "an active sealed generation cannot be reopened underneath its scope");
  CaptureDf50Return(kMainThread, kRing);
  const auto result = CaptureCoordinatorReturn(kMainThread);
  Check(result.completed,
        "a coordinator already active at seal may finish without blocking");
  CompleteCaptureReport(ReportDisposition::Rejected);

  const auto sealed = SnapshotCaptureCounters();
  CaptureCoordinatorEnter(kMainThread);
  CaptureDf50Enter(kMainThread, kRing);
  CaptureDf50Return(kMainThread, kRing);
  CaptureProducerPublished(ProducerCaller::PathA, kProducerThread, kRing);
  CaptureAckEnter(AckCaller::Expected, kMainThread);
  CaptureAckReturn(AckCaller::Expected, kMainThread);
  CompleteCaptureReport(ReportDisposition::Accepted);
  const auto after_noops = SnapshotCaptureCounters();
  Check(after_noops.delta_valid &&
            after_noops.coordinator_entries == sealed.coordinator_entries &&
            after_noops.producer_publications ==
                sealed.producer_publications &&
            after_noops.ack_entries == sealed.ack_entries &&
            after_noops.ack_returns == sealed.ack_returns &&
            after_noops.orphan_report_completions ==
                sealed.orphan_report_completions,
        "all new post-seal taps are no-ops and leave terminal counters frozen");

  const auto prior_generation = sealed.generation;
  Check(OpenCaptureEpoch().status == EpochOpenStatus::Opened,
        "a quiescent sealed epoch reopens for a new title lifetime");
  const auto reopened = SnapshotCaptureCounters();
  Check(reopened.delta_valid && reopened.epoch_open &&
            reopened.generation == prior_generation + 1,
        "reopen advances the capture generation exactly once");
  const auto reopened_result = CompleteBareInterval();
  Check(reopened_result.completed,
        "the reopened generation accepts new coordinator capture");
  CompleteCaptureReport(ReportDisposition::Accepted);
  SealCaptureEpoch();
}

void TestAckCannotCrossCaptureGeneration() {
  Check(OpenCaptureEpoch().status == EpochOpenStatus::Opened,
        "generation fixture opens an acknowledgement epoch");
  StageExpectedAck();
  const auto staged = SnapshotCaptureCounters();
  Check(staged.pending_acknowledgements == 1,
        "generation fixture stages one pending acknowledgement");
  SealCaptureEpoch();
  Check(OpenCaptureEpoch().status == EpochOpenStatus::Opened,
        "a pending old-generation acknowledgement does not block reopen");
  CaptureCoordinatorEnter(kMainThread);
  CaptureDf50Enter(kMainThread, kRing);
  CaptureDf50Return(kMainThread, kRing);
  const auto result = CaptureCoordinatorReturn(kMainThread);
  CompleteCaptureReport(ReportDisposition::Rejected);
  const auto after = SnapshotCaptureCounters();
  Check(result.completed && !result.evidence.ack_attached &&
            !result.evidence.usable &&
            after.ack_generation_mismatch ==
                staged.ack_generation_mismatch + 1 &&
            after.ack_superseded_pending ==
                staged.ack_superseded_pending + 1 &&
            after.pending_acknowledgements == 0,
        "a stale pending acknowledgement is censored and never attaches");
  SealCaptureEpoch();
}

void TestSealRacesWithActiveCaptureMutations() {
  Check(OpenCaptureEpoch().status == EpochOpenStatus::Opened,
        "race fixture opens a fresh generation");
  std::atomic<bool> coordinator_ready{false};
  std::atomic<bool> release_coordinator{false};
  std::atomic<bool> producer_started{false};
  std::atomic<bool> stop_producer{false};
  CaptureResult result{};
  std::thread coordinator([&] {
    StageExpectedAck();
    CaptureCoordinatorEnter(kMainThread);
    CaptureDf50Enter(kMainThread, kRing);
    coordinator_ready.store(true, std::memory_order_release);
    while (!release_coordinator.load(std::memory_order_acquire)) {}
    CaptureDf50Return(kMainThread, kRing);
    result = CaptureCoordinatorReturn(kMainThread);
  });
  std::thread producer([&] {
    producer_started.store(true, std::memory_order_release);
    while (!stop_producer.load(std::memory_order_acquire))
      CaptureProducerPublished(ProducerCaller::PathA, kProducerThread, kRing);
  });
  while (!coordinator_ready.load(std::memory_order_acquire) ||
         !producer_started.load(std::memory_order_acquire)) {}
  SealCaptureEpoch();
  stop_producer.store(true, std::memory_order_release);
  producer.join();
  const auto censored = SnapshotCaptureCounters();
  Check(!censored.epoch_open && censored.active_coordinators == 1,
        "seal racing producer/DF50 leaves the active scope explicitly censored");
  release_coordinator.store(true, std::memory_order_release);
  coordinator.join();
  Check(result.completed, "racing pre-seal coordinator may finish");
  CompleteCaptureReport(ReportDisposition::Rejected);
  const auto terminal = SnapshotCaptureCounters();
  Check(terminal.delta_valid && !terminal.epoch_open &&
            terminal.active_coordinators == 0 && terminal.active_writers == 0 &&
            terminal.report_inflight == 0,
        "raced generation reaches a coherent censored-free terminal snapshot");
}

void TestOpenReturnsThePreVisibilityBaseline() {
  const auto closed_before = SnapshotCaptureCounters();
  std::atomic<bool> stop{false};
  std::atomic<std::uint64_t> attempts{0};
  std::atomic<std::uint64_t> completed{0};
  std::atomic<bool> opened_visible{false};
  std::atomic<std::uint64_t> post_open_producers{0};
  std::thread coordinator([&] {
    while (!stop.load(std::memory_order_acquire)) {
      const auto result = CompleteBareInterval();
      if (result.completed) {
        completed.fetch_add(1, std::memory_order_relaxed);
        CompleteCaptureReport(ReportDisposition::Rejected);
      }
      attempts.fetch_add(1, std::memory_order_release);
    }
  });
  std::thread producer([&] {
    while (!stop.load(std::memory_order_acquire)) {
      CaptureProducerPublished(ProducerCaller::PathB, kProducerThread, kRing);
      if (opened_visible.load(std::memory_order_acquire))
        post_open_producers.fetch_add(1, std::memory_order_release);
      attempts.fetch_add(1, std::memory_order_release);
    }
  });
  while (attempts.load(std::memory_order_acquire) < 2000) {}
  const auto opened = OpenCaptureEpoch();
  Check(opened.status == EpochOpenStatus::Opened &&
            opened.baseline.delta_valid && !opened.baseline.epoch_open &&
            opened.baseline.generation == opened.generation &&
            opened.baseline.coordinator_entries ==
                closed_before.coordinator_entries &&
            opened.baseline.producer_publications ==
                closed_before.producer_publications,
        "two-phase open returns a baseline untouched by pre-visible taps");
  opened_visible.store(true, std::memory_order_release);
  while (completed.load(std::memory_order_acquire) < 50 ||
         post_open_producers.load(std::memory_order_acquire) < 50) {}
  stop.store(true, std::memory_order_release);
  coordinator.join();
  producer.join();
  SealCaptureEpoch();
  const auto delta =
      DeltaCaptureCounters(SnapshotCaptureCounters(), opened.baseline);
  Check(delta.delta_valid && delta.coordinator_returns != 0 &&
            delta.producer_publications != 0 && delta.ReportEquationValid() &&
            delta.report_inflight == 0,
        "every accepted post-open mutation appears after the returned baseline");
}

} // namespace

int main() {
  Check(OpenCaptureEpoch().status == EpochOpenStatus::Opened,
        "the title lifetime opens one capture epoch");
  TestCallerClosureAndWrapSafeDelta();
  TestProcessStaticFacadeCompletesPointerFreeInterval();
  TestFifoCallerAndRelationFacts();
  TestPrebindAndWrongOwnerDrain();
  TestNestingAndOrphansFailClosed();
  TestOwnerAndThreadMismatchesAreInvalid();
  TestOverflowCloseAndEquations();
  TestPointerPrivacyContract();
  TestConcurrentProducerSnapshotsAreNeverTorn();
  TestAckShapeAndExactEquations();
  TestAckCutoffsAndFaultsFailClosed();
  TestOverlappingCoordinatorsInvalidateBothSpans();
  TestCompletedReportPartition();
  TestEpochSealCensorsActiveWorkAndReopensSafely();
  TestAckCannotCrossCaptureGeneration();
  TestSealRacesWithActiveCaptureMutations();
  TestOpenReturnsThePreVisibilityBaseline();
  std::cout << "main handoff capture tests passed\n";
  return 0;
}
