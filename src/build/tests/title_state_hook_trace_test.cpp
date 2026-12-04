#include "title_state_hook_trace.h"
#include "camera_lifecycle_capture.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

using namespace thps8::hooks::trace;
namespace guest = thps8::guest;
namespace frontend_readiness = thps8::frontend_readiness;

void CloseEmptyGuestQueue(HookTraceRecorder& recorder) {
  guest::QueueSnapshot terminal{};
  terminal.owner_bound = true;
  terminal.sealed = true;
  recorder.GuestQueueTerminalSnapshot(terminal, 0);
}

void Check(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  std::exit(1);
}

std::size_t Count(std::string_view haystack, std::string_view needle) {
  std::size_t count = 0;
  for (std::size_t at = 0; (at = haystack.find(needle, at)) != std::string::npos;
       at += needle.size()) {
    ++count;
  }
  return count;
}

std::string_view JsonUnsignedValue(std::string_view json,
                                   std::string_view field) {
  const auto at = json.find(field);
  if (at == std::string_view::npos) return {};
  const auto begin = at + field.size();
  const auto end = json.find_first_of(",}", begin);
  return json.substr(begin, end - begin);
}

ThreadObservation MainThread() {
  return {.guest_identity = 0x11112222,
          .host_identity = 0x77778888,
          .thread_state_bound = true,
          .xthread_bound = true,
          .is_guest_thread = true,
          .is_main_thread = true,
          .name_class = ThreadNameClass::MainXThread};
}

void TestDispatcherWrapperV21SnapshotIsDeterministicPrivateAndOverwriteOnly() {
  static_assert(kHookTraceVersion == 60);
  HookTraceRecorder recorder({"build-wrapper", "media-wrapper",
                              "evidence-wrapper"});
  auto zero = recorder.Serialize();
  Check(zero.find("\"version\":60") != std::string::npos &&
            zero.find("\"dispatcher_wrapper_engagement_observed\":false") !=
                std::string::npos &&
            zero.find("\"dispatcher_wrapper_entries\":0") !=
                std::string::npos,
        "zero wrapper accounting is explicit absence, not clean engagement");

  recorder.DispatcherWrapperLifecycleSnapshot(
      {.entries = 9,
       .returns = 8,
       .expected_collector_entries = 4,
       .known_direct_entries = 3,
       .other_entries = 2});
  recorder.DispatcherWrapperLifecycleSnapshot(
      {.entries = 3,
       .returns = 3,
       .expected_collector_entries = 1,
       .known_direct_entries = 1,
       .other_entries = 1});
  const auto first = recorder.Serialize();
  Check(first == recorder.Serialize(),
        "wrapper snapshot serialization is deterministic");
  Check(first.find("\"dispatcher_wrapper_engagement_observed\":true") !=
                std::string::npos &&
            first.find("\"dispatcher_wrapper_entries\":3") !=
                std::string::npos &&
            first.find("\"dispatcher_wrapper_returns\":3") !=
                std::string::npos &&
            first.find("\"dispatcher_wrapper_expected_collector_entries\":1") !=
                std::string::npos &&
            first.find("\"dispatcher_wrapper_known_direct_entries\":1") !=
                std::string::npos &&
            first.find("\"dispatcher_wrapper_other_entries\":1") !=
                std::string::npos &&
            first.find("\"dispatcher_wrapper_class_equation_valid\":true") !=
                std::string::npos &&
            first.find("\"dispatcher_wrapper_balance_valid\":true") !=
                std::string::npos,
        "latest coherent wrapper snapshot overwrites earlier values");
  Check(first.find("82323e98") == std::string::npos &&
            first.find("8234ae28") == std::string::npos,
        "wrapper trace contains no LR or raw identity");
}

frontend_readiness::CaptureSnapshot CleanWitnessCapture(bool value) {
  (void)value;
  return {.phase = frontend_readiness::CapturePhase::Captured,
          .counters = {.calls = 1,
                       .capture_attempts = 1,
                       .captured = 1,
                       .originals = 1,
                       .original_returns = 1,
                       .observations = 1}};
}

frontend_readiness::IngressCounters CleanWitnessIngress() {
  return {.submissions = 1,
          .accepted = 1,
          .drain_calls = 1,
          .drained = 1,
          .producer_same = 1,
          .submission_partition_valid = true,
          .retention_balance_valid = true,
          .producer_partition_valid = true};
}

FrontendWitnessPrebindCounters CleanWitnessPrebind() {
  return {.observed = 1,
          .retained = 1,
          .replayed = 1,
          .observation_partition_valid = true,
          .retention_balance_valid = true};
}

std::string WitnessFixture(
    bool value, frontend_readiness::ProducerClass producer,
    frontend_readiness::CaptureSnapshot capture = CleanWitnessCapture(false),
    frontend_readiness::IngressCounters ingress = CleanWitnessIngress(),
    FrontendWitnessPrebindCounters prebind = CleanWitnessPrebind(),
    std::size_t deliveries = 1, bool terminal = true) {
  HookTraceRecorder recorder(
      {"build-witness", "media-witness", "evidence-witness"});
  for (std::size_t index = 0; index < deliveries; ++index) {
    auto boundary = recorder.BeginBoundary(MainThread(), 10 + index);
    recorder.OriginalReturned(boundary);
    recorder.FrontendWitnessObserved(
        boundary,
        {.evidence = {.disposition =
                          value
                              ? frontend_readiness::WitnessDisposition::CapturedTrue
                              : frontend_readiness::WitnessDisposition::CapturedFalse,
                      .exact_candidate = true,
                      .stable_owner_state = true,
                      .receiver_matches_state = true,
                      .canonical_result = true,
                      .value = value},
         .sequence = index + 1,
         .producer_class = producer});
    recorder.EndBoundary(boundary);
  }
  if (terminal)
    recorder.FrontendWitnessTerminalSnapshot(capture, true, ingress, prebind);
  return recorder.Serialize();
}

void TestFrontendWitnessV40GateIsExactPrivateAndNonPoisoning() {
  using namespace frontend_readiness;
  for (const bool value : {false, true}) {
    const auto trace = WitnessFixture(value, ProducerClass::SameOwner);
    Check(trace.find("\"version\":60") != std::string::npos &&
              trace.find("\"engaged\":true") != std::string::npos &&
              trace.find("\"witness_gate_valid\":true") !=
                  std::string::npos &&
              trace.find("\"result_valid\":true") != std::string::npos,
          "both canonical boolean results pass the exact witness gate");
    Check(trace.find(value ? "\"result\":true" : "\"result\":false") !=
              std::string::npos,
          "the canonical boolean result is retained");
    Check(trace.find("8214B330") == std::string::npos &&
              trace.find("82731994") == std::string::npos &&
              trace.find("private_producer") == std::string::npos &&
              trace.find("owner_token") == std::string::npos &&
              trace.find("guest_base") == std::string::npos,
          "witness serialization contains no LR, address, token or base");
    Check(trace == WitnessFixture(value, ProducerClass::SameOwner),
          "witness serialization is deterministic");
  }

  HookTraceRecorder absent({"build-absent", "media-absent", "evidence-absent"});
  const auto absent_trace = absent.Serialize();
  Check(absent_trace.find("\"engaged\":false") != std::string::npos &&
            absent_trace.find("\"witness_gate_valid\":false") !=
                std::string::npos &&
            absent_trace.find("\"evidence_complete\":true") !=
                std::string::npos,
        "an unrelated unengaged fixture is explicit absence and nonpoisoning");
}

void TestFrontendWitnessV40RecurrentPassThroughPreservesRetailBalance() {
  using namespace frontend_readiness;
  auto recurrent = CleanWitnessCapture(true);
  recurrent.counters.calls = 230;
  recurrent.counters.repeats = 229;
  recurrent.counters.captured_terminal_passthroughs = 229;
  recurrent.counters.originals = 230;
  recurrent.counters.original_returns = 230;
  const auto accepted = WitnessFixture(true, ProducerClass::SameOwner,
                                       recurrent);
  Check(accepted.find("\"capture_calls\":230") != std::string::npos &&
            accepted.find("\"capture_repeats\":229") != std::string::npos &&
            accepted.find("\"capture_equations_valid\":true") !=
                std::string::npos &&
            accepted.find("\"witness_gate_valid\":true") !=
                std::string::npos,
        "one captured witness plus 229 terminal pass-throughs is valid");

  auto second_route = CleanWitnessCapture(false);
  second_route.counters.calls = 160;
  second_route.counters.repeats = 159;
  second_route.counters.captured_terminal_passthroughs = 159;
  second_route.counters.originals = 160;
  second_route.counters.original_returns = 160;
  const auto second_accepted = WitnessFixture(
      false, ProducerClass::SameOwner, second_route);
  Check(second_accepted.find("\"capture_calls\":160") != std::string::npos &&
            second_accepted.find("\"capture_repeats\":159") !=
                std::string::npos &&
            second_accepted.find("\"witness_gate_valid\":true") !=
                std::string::npos,
        "second artifact shape preserves the recurrent witness gate");

  recurrent.counters.originals = 229;
  const auto missing_original = WitnessFixture(
      true, ProducerClass::SameOwner, recurrent);
  Check(missing_original.find("\"capture_equations_valid\":false") !=
                std::string::npos &&
            missing_original.find("\"witness_gate_valid\":false") !=
                std::string::npos &&
            missing_original.find("\"evidence_complete\":false") !=
                std::string::npos,
        "recurrent gate fails closed when any call lacks one retail original");

  auto failed_terminal = CleanWitnessCapture(true);
  failed_terminal.counters.calls = 2;
  failed_terminal.counters.repeats = 1;
  failed_terminal.counters.failed_terminal_passthroughs = 1;
  failed_terminal.counters.originals = 2;
  failed_terminal.counters.original_returns = 2;
  const auto failed_terminal_trace = WitnessFixture(
      true, ProducerClass::SameOwner, failed_terminal);
  Check(failed_terminal_trace.find("\"capture_equations_valid\":true") !=
                std::string::npos &&
            failed_terminal_trace.find("\"witness_gate_valid\":false") !=
                std::string::npos,
        "failed-terminal pass-through cannot be treated as harmless");

  auto faulted = CleanWitnessCapture(true);
  faulted.counters.calls = 2;
  faulted.counters.repeats = 1;
  faulted.counters.captured_terminal_passthroughs = 1;
  faulted.counters.originals = 2;
  faulted.counters.original_returns = 1;
  faulted.counters.original_faults = 1;
  const auto faulted_trace = WitnessFixture(true, ProducerClass::SameOwner,
                                            faulted);
  Check(faulted_trace.find("\"capture_equations_valid\":true") !=
                std::string::npos &&
            faulted_trace.find("\"witness_gate_valid\":false") !=
                std::string::npos,
        "throwing post-capture retail call fails the terminal gate");

  auto inflight = CleanWitnessCapture(true);
  inflight.counters.calls = 2;
  inflight.counters.repeats = 1;
  inflight.counters.captured_terminal_passthroughs = 1;
  inflight.counters.originals = 2;
  inflight.counters.original_returns = 1;
  inflight.counters.original_inflight = 1;
  const auto inflight_trace = WitnessFixture(true, ProducerClass::SameOwner,
                                             inflight);
  Check(inflight_trace.find("\"capture_equations_valid\":true") !=
                std::string::npos &&
            inflight_trace.find("\"witness_gate_valid\":false") !=
                std::string::npos,
        "in-flight post-capture retail call fails the terminal gate");
}

void TestFrontendWitnessV40FailuresCannotFalseComplete() {
  using namespace frontend_readiness;
  const auto rejected = [](const std::string &trace, const char *reason) {
    Check(trace.find("\"engaged\":true") != std::string::npos &&
              trace.find("\"witness_gate_valid\":false") !=
                  std::string::npos &&
              trace.find("\"evidence_complete\":false") !=
                  std::string::npos,
          reason);
  };

  rejected(WitnessFixture(true, ProducerClass::SameOwner,
                          CleanWitnessCapture(true), CleanWitnessIngress(),
                          CleanWitnessPrebind(), 1, false),
           "missing terminal snapshot fails closed");
  rejected(WitnessFixture(true, ProducerClass::SameOwner,
                          CleanWitnessCapture(true), CleanWitnessIngress(),
                          CleanWitnessPrebind(), 2),
           "duplicate boundary delivery fails closed");

  for (const auto producer : {ProducerClass::OtherOwner,
                              ProducerClass::ZeroOwner})
    rejected(WitnessFixture(true, producer),
             "non-owner producer relation fails closed");

  auto capture = CleanWitnessCapture(true);
  capture.phase = CapturePhase::Failed;
  capture.counters.captured = 0;
  capture.counters.failed = 1;
  rejected(WitnessFixture(true, ProducerClass::SameOwner, capture),
           "failed capture precondition cannot promote");
  capture = CleanWitnessCapture(true);
  capture.counters.reentries = 1;
  capture.counters.calls = 2;
  capture.counters.originals = 2;
  rejected(WitnessFixture(true, ProducerClass::SameOwner, capture),
           "reentry cannot promote");

  for (const int fault : {0, 1, 2, 3}) {
    auto ingress = CleanWitnessIngress();
    auto prebind = CleanWitnessPrebind();
    if (fault == 0) {
      ingress.pending = 1;
      ingress.retention_balance_valid = false;
    } else if (fault == 1) {
      ingress.shutdown_censored = 1;
      ingress.losses = 1;
      ingress.retention_balance_valid = false;
    } else if (fault == 2) {
      ingress.full_losses = 1;
      ingress.transport_losses = 1;
      ingress.losses = 1;
      ingress.submission_partition_valid = false;
    } else {
      prebind.replayed = 0;
      prebind.pending = 1;
    }
    rejected(WitnessFixture(true, ProducerClass::SameOwner,
                            CleanWitnessCapture(true), ingress, prebind),
             "pending, censorship, loss and equation faults fail closed");
  }
}

struct ClearCaptureFixture {
  std::uint32_t owner = 0x7000;
  std::uint32_t slot = 0x9000;
  bool reads_available = true;
  std::optional<thps8::camera_lifecycle::Observation> observation;
};

bool ReadClearSlot(void* opaque, std::uint32_t address, void* destination,
                   std::size_t size) {
  auto& fixture = *static_cast<ClearCaptureFixture*>(opaque);
  if (!fixture.reads_available ||
      address != fixture.owner + thps8::camera_lifecycle::kCameraSlotOffset ||
      size != 4) {
    return false;
  }
  auto* bytes = static_cast<std::uint8_t*>(destination);
  bytes[0] = static_cast<std::uint8_t>(fixture.slot >> 24);
  bytes[1] = static_cast<std::uint8_t>(fixture.slot >> 16);
  bytes[2] = static_cast<std::uint8_t>(fixture.slot >> 8);
  bytes[3] = static_cast<std::uint8_t>(fixture.slot);
  return true;
}

void ClearToZero(void* opaque, void*, std::uint8_t*) {
  static_cast<ClearCaptureFixture*>(opaque)->slot = 0;
}

void RetainClearObservation(
    void* opaque, thps8::camera_lifecycle::Observation observation,
    std::uint32_t, thps8::camera_continuity::CheckedSlot,
    thps8::camera_continuity::CheckedSlot, std::uint32_t,
    thps8::camera_continuity::BoundaryOwner) {
  static_cast<ClearCaptureFixture*>(opaque)->observation = observation;
}

thps8::camera_lifecycle::Observation CaptureStandaloneClear(
    bool reads_available) {
  ClearCaptureFixture fixture;
  fixture.reads_available = reads_available;
  thps8::camera_lifecycle::ResetScopesForTest();
  const thps8::camera_lifecycle::CaptureOps ops{
      .original_context = &fixture,
      .original = &ClearToZero,
      .read_context = &fixture,
      .read = &ReadClearSlot,
      .sink_context = &fixture,
      .sink = &RetainClearObservation};
  thps8::camera_lifecycle::CaptureClearHelper(
      ops, nullptr, nullptr, fixture.owner, 0x82396CBCu, 1);
  Check(fixture.observation.has_value(),
        "actual clear-helper capture publishes standalone observation");
  return *fixture.observation;
}

void TestDeterministicBoundedFixture() {
  TestFrontendWitnessV40GateIsExactPrivateAndNonPoisoning();
  TestFrontendWitnessV40RecurrentPassThroughPreservesRetailBalance();
  TestFrontendWitnessV40FailuresCannotFalseComplete();
  HookTraceRecorder recorder({"build-abc", "media:ntsc-u", "deck-fixture"},
                             {.cadence_window_boundaries = 2,
                              .max_observation_records = 32});
  const auto thread = MainThread();

  auto first = recorder.BeginBoundary(thread, 1000);
  recorder.OriginalReturned(first);
  recorder.PredicateObserved(first, false, 0, 1);
  recorder.QueueObserved(first, 0, 0);
  recorder.EndBoundary(first);

  auto second = recorder.BeginBoundary(thread, 17000);
  recorder.OriginalReturned(second);
  recorder.PredicateObserved(second, false, 1, 2);
  recorder.CommandAdmitted(second, 0xABCDEF01, 7, 1);
  const CompletionObservation completed{0xABCDEF01,
                                        CompletionStatus::Success, true};
  recorder.QueueObserved(second, 1, 0, {&completed, 1});
  recorder.EndBoundary(second);

  auto third = recorder.BeginBoundary(thread, 33000);
  recorder.OriginalReturned(third);
  recorder.PredicateObserved(third, true, 2, 3);
  recorder.QueueObserved(third, 0, 0);
  recorder.EndBoundary(third);

  auto fourth = recorder.BeginBoundary(thread, 49000);
  recorder.OriginalReturned(fourth);
  recorder.PredicateObserved(fourth, true, 3, 4);
  recorder.QueueObserved(fourth, 0, 0);
  recorder.EndBoundary(fourth);

  guest::QueueSnapshot queue_terminal{};
  queue_terminal.owner_bound = true;
  queue_terminal.sealed = true;
  queue_terminal.counters.admission_attempts = 1;
  queue_terminal.counters.admitted = 1;
  queue_terminal.counters.completed = 1;
  queue_terminal.counters.completed_success = 1;
  queue_terminal.counters.completed_mode_none = 1;
  recorder.GuestQueueTerminalSnapshot(queue_terminal, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(thread, 0);
  const auto first_serialization = recorder.Serialize();
  const auto second_serialization = recorder.Serialize();
  Check(first_serialization == second_serialization,
        "serialization is deterministic");
  Check(Count(first_serialization, "\"record\":\"thread_bind\"") == 1,
        "thread binding is recorded once");
  Check(Count(first_serialization, "\"record\":\"cadence_window\"") == 2,
        "cadence is aggregated into windows");
  Check(Count(first_serialization, "\"record\":\"predicate_edge\"") == 2,
        "only initial and changed predicates are recorded");
  Check(Count(first_serialization, "\"record\":\"queue_drain\"") == 1 &&
            Count(first_serialization,
                  "\"record\":\"command_admitted\"") == 1 &&
            Count(first_serialization, "\"record\":\"command_completed\"") ==
                1,
        "admission, nonzero drain, and completion are recorded");
  Check(first_serialization.find("\"order_violations\":0") !=
            std::string::npos &&
            first_serialization.find("\"original_first\":true") !=
                std::string::npos &&
            first_serialization.find("\"original_returns\":4") !=
                std::string::npos &&
            first_serialization.find("\"open_boundaries\":0") !=
                std::string::npos,
        "original-first aggregate invariants close cleanly");
  Check(first_serialization.find("\"guest_exited\":true") !=
            std::string::npos &&
            first_serialization.find("\"shutdown_clean\":true") !=
                std::string::npos &&
            first_serialization.find("\"exit_outstanding\":0") !=
                std::string::npos,
        "shutdown completion is tied to guest exit");
  Check(first_serialization.find("286335522") == std::string::npos &&
            first_serialization.find("2004322440") == std::string::npos &&
            first_serialization.find("2882400001") == std::string::npos &&
            first_serialization.find("0x") == std::string::npos,
        "raw thread and command identities are never serialized");
}

void TestViolationsAndRecordCapAreExplicit() {
  HookTraceRecorder recorder({"build-1", "media-1", "bad-order"},
                             {.cadence_window_boundaries = 1,
                              .max_observation_records = 1});
  const auto boundary = recorder.BeginBoundary(MainThread(), 10);
  recorder.PredicateObserved(boundary, true, 0, 1);
  recorder.EndBoundary(boundary);
  recorder.BeginShutdown(1);
  recorder.GuestThreadExited(MainThread(), 1);
  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"order_violations\":2") != std::string::npos,
        "pre-original observation and incomplete boundary are counted");
  Check(serialized.find("\"dropped_records\":") != std::string::npos &&
            serialized.find("\"dropped_records\":0") == std::string::npos,
        "bounded-record loss is explicit in the terminal summary");
}

void TestTraceLossAndThreadMismatchPreventCleanShutdown() {
  HookTraceRecorder dropped({"build-loss", "media-loss", "drop-fixture"},
                            {.cadence_window_boundaries = 1,
                             .max_observation_records = 1});
  auto boundary = dropped.BeginBoundary(MainThread(), 10);
  dropped.OriginalReturned(boundary);
  dropped.QueueObserved(boundary, 0, 0);
  dropped.EndBoundary(boundary);
  dropped.BeginShutdown(0);
  dropped.GuestThreadExited(MainThread(), 0);
  auto serialized = dropped.Serialize();
  Check(serialized.find("\"dropped_records\":0") == std::string::npos &&
            serialized.find("\"shutdown_clean\":false") !=
                std::string::npos,
        "dropped trace records prevent a clean shutdown claim");

  HookTraceRecorder mismatch({"build-thread", "media-thread",
                              "mismatch-fixture"});
  boundary = mismatch.BeginBoundary(MainThread(), 10);
  mismatch.OriginalReturned(boundary);
  mismatch.EndBoundary(boundary);
  auto other = MainThread();
  other.guest_identity += 1;
  boundary = mismatch.BeginBoundary(other, 20);
  mismatch.OriginalReturned(boundary);
  mismatch.EndBoundary(boundary);
  mismatch.BeginShutdown(0);
  mismatch.GuestThreadExited(MainThread(), 0);
  serialized = mismatch.Serialize();
  Check(serialized.find("\"thread_mismatches\":1") != std::string::npos &&
            serialized.find("\"shutdown_clean\":false") !=
                std::string::npos,
        "thread mismatch prevents a clean shutdown claim");
}

void TestFrontendUnavailableReasonsAreBoundedAndComplete() {
  HookTraceRecorder recorder({"build-2", "media-2", "frontend-unavailable"},
                             {.cadence_window_boundaries = 100,
                              .max_observation_records = 3});
  constexpr FrontendUnavailableReason reasons[] = {
      FrontendUnavailableReason::ReadFailure,
      FrontendUnavailableReason::ReadBudgetExhausted,
      FrontendUnavailableReason::NullPointer,
      FrontendUnavailableReason::MisalignedPointer,
      FrontendUnavailableReason::AddressOverflow,
      FrontendUnavailableReason::TornSnapshot,
      FrontendUnavailableReason::InvalidHashBits,
      FrontendUnavailableReason::LookupMiss,
      FrontendUnavailableReason::CycleDetected,
      FrontendUnavailableReason::EntryBudgetExhausted,
  };

  std::uint64_t time = 100;
  for (const auto reason : reasons) {
    const auto boundary = recorder.BeginBoundary(MainThread(), time++);
    recorder.OriginalReturned(boundary);
    recorder.FrontendUnavailableObserved(boundary, reason);
    recorder.FrontendUnavailableObserved(boundary, reason);
    recorder.EndBoundary(boundary);
  }

  // A successful read closes the unavailable run. Recurrence of the same
  // reason after that recovery is a new edge, while totals remain lossless.
  auto recovered = recorder.BeginBoundary(MainThread(), time++);
  recorder.OriginalReturned(recovered);
  recorder.PredicateObserved(recovered, true, 4, 5);
  recorder.EndBoundary(recovered);
  auto recurred = recorder.BeginBoundary(MainThread(), time);
  recorder.OriginalReturned(recurred);
  recorder.FrontendUnavailableObserved(
      recurred, FrontendUnavailableReason::EntryBudgetExhausted);
  recorder.EndBoundary(recurred);

  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"version\":60") != std::string::npos,
        "the schema addition deliberately bumps the trace version");
  Check(Count(serialized, "\"record\":\"frontend_unavailable_edge\"") == 2,
        "edge records obey the global observation cap instead of logging frames");
  Check(serialized.find("\"frontend_unavailable_total\":21") !=
            std::string::npos &&
            serialized.find("\"frontend_unavailable_edges\":11") !=
                std::string::npos,
        "all unavailable outcomes and deterministic reason edges are counted");
  constexpr std::string_view expected_counts[] = {
      "\"read_failure\":2", "\"read_budget_exhausted\":2",
      "\"null_pointer\":2", "\"misaligned_pointer\":2",
      "\"address_overflow\":2", "\"torn_snapshot\":2",
      "\"invalid_hash_bits\":2", "\"lookup_miss\":2",
      "\"cycle_detected\":2", "\"entry_budget_exhausted\":3",
  };
  for (const auto expected : expected_counts) {
    Check(serialized.find(expected) != std::string::npos,
          "every closed unavailable reason has an exact summary count");
  }
  Check(serialized.find("\"dropped_records\":0") == std::string::npos,
        "dropped edge detail is explicit while summary counts remain complete");

  bool none_rejected = false;
  try {
    recorder.FrontendUnavailableObserved(
        recurred, FrontendUnavailableReason::None);
  } catch (const std::invalid_argument&) {
    none_rejected = true;
  }
  bool unknown_rejected = false;
  try {
    recorder.FrontendUnavailableObserved(
        recurred, static_cast<FrontendUnavailableReason>(255));
  } catch (const std::invalid_argument&) {
    unknown_rejected = true;
  }
  Check(none_rejected && unknown_rejected,
        "non-unavailable and unknown reasons fail closed");
}

void TestPhaseClaimTraceIsOrderedExactAndPointerFree() {
  HookTraceRecorder recorder({"build-claim", "media-claim", "claim-fixture"});
  const auto boundary = recorder.BeginBoundary(MainThread(), 100);
  recorder.OriginalReturned(boundary);
  recorder.PhaseClaimObserved(
      boundary,
      {.source_sequence = 9,
       .reason = PauseProjectionReason::PauseGameAsserted,
       .asserted = true,
       .claim_submitted = true,
       .claim_accepted = true,
       .claim_state_changed = true,
       .transaction_committed = true,
       .claim_diagnostic = thps8::state::ClaimDiagnostic::None,
       .resolution = thps8::state::PhaseResolution::Agreed,
       .reset_requested = true,
       .reset_reason = thps8::state::HistoryResetReason::PauseTransition,
       .reset_reduce_accepted = true,
       .reset_reduce_changed = true,
       .phase_reduce_accepted = true,
       .phase_reduce_changed = true,
       .generation_before = 4,
       .generation_after = 6});
  recorder.EndBoundary(boundary);
  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"record\":\"phase_claim\"") !=
            std::string::npos &&
            serialized.find("\"source\":\"offline_pause_transition\"") !=
                std::string::npos &&
            serialized.find("\"reason\":\"pause_game_asserted\"") !=
                std::string::npos,
        "phase claim records use closed pointer-free source and reason labels");
  Check(serialized.find("\"snapshot_generation_before\":4") !=
            std::string::npos &&
            serialized.find("\"snapshot_generation_after\":6") !=
                std::string::npos &&
            serialized.find("\"reset_reduce_accepted\":true") !=
                std::string::npos &&
            serialized.find("\"phase_reduce_accepted\":true") !=
                std::string::npos,
        "reset-first reduction status and generations are explicit");
  Check(serialized.find("\"phase_claim_records\":1") != std::string::npos &&
            serialized.find("\"phase_claim_accepted\":1") !=
                std::string::npos &&
            serialized.find("\"phase_claim_resets_requested\":1") !=
                std::string::npos &&
            serialized.find("\"phase_claim_reduce_failures\":0") !=
                std::string::npos,
        "terminal claim accounting remains exact");
  Check(serialized.find("\"writer_token\"") == std::string::npos &&
            serialized.find("\"owner_token\"") == std::string::npos &&
            serialized.find("\"address\"") == std::string::npos &&
            serialized.find("0x") == std::string::npos,
        "claim trace never serializes capabilities or addresses");
}

void TestStablePhaseClaimEvaluationsAreBoundedButExactlyCounted() {
  HookTraceRecorder recorder(
      {"build-claim-bounded", "media-claim", "claim-bounded-fixture"});
  constexpr std::size_t kStableBoundaries = 2400;
  for (std::size_t index = 0; index < kStableBoundaries; ++index) {
    const auto boundary = recorder.BeginBoundary(MainThread(), index * 16'000);
    recorder.OriginalReturned(boundary);
    recorder.PhaseClaimObserved(
        boundary,
        {.reason = PauseProjectionReason::StableRunningWithdrawn,
         .asserted = false,
         .resolution = thps8::state::PhaseResolution::NoClaims});
    recorder.EndBoundary(boundary);
  }

  auto changed_reason =
      recorder.BeginBoundary(MainThread(), kStableBoundaries * 16'000);
  recorder.OriginalReturned(changed_reason);
  recorder.PhaseClaimObserved(
      changed_reason,
      {.reason = PauseProjectionReason::ReadUnavailable,
       .asserted = false,
       .resolution = thps8::state::PhaseResolution::NoClaims});
  recorder.EndBoundary(changed_reason);

  auto edge = recorder.BeginBoundary(MainThread(),
                                     (kStableBoundaries + 1) * 16'000);
  recorder.OriginalReturned(edge);
  recorder.PhaseClaimObserved(
      edge,
      {.source_sequence = 1,
       .reason = PauseProjectionReason::PauseGameAsserted,
       .asserted = true,
       .claim_submitted = true,
       .claim_accepted = true,
       .claim_state_changed = true,
       .transaction_committed = true,
       .resolution = thps8::state::PhaseResolution::Agreed,
       .reset_requested = true,
       .reset_reason = thps8::state::HistoryResetReason::PauseTransition,
       .reset_reduce_accepted = true,
       .reset_reduce_changed = true,
       .phase_reduce_accepted = true,
       .phase_reduce_changed = true});
  recorder.EndBoundary(edge);

  const auto serialized = recorder.Serialize();
  Check(Count(serialized, "\"record\":\"phase_claim\"") == 3,
        "stable holds collapse while first, reason, and edge records remain");
  Check(serialized.find("\"phase_claim_evaluated\":2402") !=
            std::string::npos &&
            serialized.find("\"phase_claim_records\":3") !=
                std::string::npos &&
            serialized.find("\"phase_claim_submitted\":1") !=
                std::string::npos,
        "evaluations and retained records have distinct exact counters");
  Check(serialized.find("\"stable_running_withdrawn\":2400") !=
            std::string::npos &&
            serialized.find("\"read_unavailable\":1") != std::string::npos &&
            serialized.find("\"pause_game_asserted\":1") !=
                std::string::npos,
        "reason accounting counts every suppressed evaluation");
  Check(serialized.find("\"dropped_records\":0") != std::string::npos,
        "default record cap retains a full fixture without loss");
}

void TestPhaseClaimSourcesHaveIndependentCoalescingAndExactCounters() {
  HookTraceRecorder recorder(
      {"build-two-source", "media-two-source", "two-source-fixture"});
  std::uint64_t ordinal = 0;
  const auto observe = [&](PhaseClaimObservation observation) {
    const auto boundary = recorder.BeginBoundary(MainThread(), ++ordinal * 100);
    recorder.OriginalReturned(boundary);
    recorder.PhaseClaimObserved(boundary, observation);
    recorder.EndBoundary(boundary);
  };

  // Identical stable holds collapse independently. Interleaving another
  // source must not manufacture a reason edge in either source's stream.
  observe({.source = thps8::state::SourceId::FrontendMap,
           .reason = PhaseProjectionReason::StableFrontendHeld,
           .asserted = true,
           .resolution = thps8::state::PhaseResolution::Agreed});
  observe({.source = thps8::state::SourceId::OfflinePauseTransition,
           .reason = PhaseProjectionReason::StableRunningWithdrawn,
           .asserted = false,
           .resolution = thps8::state::PhaseResolution::NoClaims});
  observe({.source = thps8::state::SourceId::FrontendMap,
           .reason = PhaseProjectionReason::StableFrontendHeld,
           .asserted = true,
           .resolution = thps8::state::PhaseResolution::Agreed});
  observe({.source = thps8::state::SourceId::OfflinePauseTransition,
           .reason = PhaseProjectionReason::StableRunningWithdrawn,
           .asserted = false,
           .resolution = thps8::state::PhaseResolution::NoClaims});

  // A rejected submission, a reset-bearing accepted submission, and a
  // reduction failure are retained even when their source state is stable.
  observe({.source = thps8::state::SourceId::FrontendMap,
           .source_sequence = 3,
           .reason = PhaseProjectionReason::FrontendAsserted,
           .asserted = true,
           .claim_submitted = true,
           .claim_accepted = false,
           .transaction_committed = false,
           .claim_diagnostic = thps8::state::ClaimDiagnostic::InvalidPhase});
  observe({.source = thps8::state::SourceId::OfflinePauseTransition,
           .source_sequence = 4,
           .reason = PhaseProjectionReason::PauseGameAsserted,
           .asserted = true,
           .claim_submitted = true,
           .claim_accepted = true,
           .claim_state_changed = true,
           .transaction_committed = true,
           .resolution = thps8::state::PhaseResolution::Agreed,
           .reset_requested = true,
           .reset_reason = thps8::state::HistoryResetReason::PauseTransition,
           .reset_reduce_accepted = false,
           .phase_reduce_accepted = true});

  const auto serialized = recorder.Serialize();
  Check(Count(serialized, "\"record\":\"phase_claim\"") == 4,
        "two stable source streams coalesce independently while edges and failures remain");
  Check(Count(serialized, "\"source\":\"frontend_map\"") == 2 &&
            Count(serialized,
                  "\"source\":\"offline_pause_transition\"") == 2,
        "retained records dynamically identify both closed sources");
  Check(serialized.find(
            "\"frontend_map\":{\"evaluated\":3,\"records\":2,\"submitted\":1,\"accepted\":0,\"rejected\":1,\"resets_requested\":0,\"reduce_failures\":0") !=
            std::string::npos &&
            serialized.find(
                "\"offline_pause_transition\":{\"evaluated\":3,\"records\":2,\"submitted\":1,\"accepted\":1,\"rejected\":0,\"resets_requested\":1,\"reduce_failures\":1") !=
                std::string::npos,
        "per-source accounting distinguishes evaluation, retention, submission, reset, and reduction outcomes");
  Check(serialized.find("\"phase_claim_evaluated\":6") !=
            std::string::npos &&
            serialized.find("\"phase_claim_records\":4") !=
                std::string::npos &&
            serialized.find("\"phase_claim_submitted\":2") !=
                std::string::npos &&
            serialized.find("\"phase_claim_accepted\":1") !=
                std::string::npos &&
            serialized.find("\"phase_claim_rejected\":1") !=
                std::string::npos,
        "aggregate accounting remains the exact sum of both sources");
  Check(serialized.find("\"stable_frontend_held\":2") !=
            std::string::npos &&
            serialized.find("\"stable_running_withdrawn\":2") !=
                std::string::npos &&
            serialized.find("\"frontend_asserted\":1") !=
                std::string::npos,
        "new and legacy reasons count suppressed evaluations exactly");
  Check(serialized.find("writer_token") == std::string::npos &&
            serialized.find("owner_token") == std::string::npos &&
            serialized.find("guest_identity") == std::string::npos &&
            serialized.find("host_identity") == std::string::npos &&
            serialized.find("0x") == std::string::npos,
        "two-source tracing remains pointer- and capability-free");
}

void TestLoadingPhaseClaimTraceIsExactCoalescedAndPrivate() {
  HookTraceRecorder recorder(
      {"build-loading-claim", "media-loading-claim", "loading-claim-fixture"});
  std::uint64_t ordinal = 0;
  const auto observe = [&](PhaseProjectionReason reason, bool asserted,
                           bool submitted = false) {
    const auto boundary = recorder.BeginBoundary(MainThread(), ++ordinal * 100);
    recorder.OriginalReturned(boundary);
    recorder.PhaseClaimObserved(
        boundary,
        {.source = thps8::state::SourceId::LoadingScreenNormalized,
         .source_sequence = submitted ? ordinal : 0,
         .reason = reason,
         .asserted = asserted,
         .claim_submitted = submitted,
         .claim_accepted = submitted,
         .claim_state_changed = submitted,
         .transaction_committed = submitted,
         .resolution = asserted ? thps8::state::PhaseResolution::Agreed
                                : thps8::state::PhaseResolution::NoClaims,
         .phase_reduce_accepted = submitted,
         .phase_reduce_changed = submitted});
    recorder.EndBoundary(boundary);
  };

  observe(PhaseProjectionReason::LoadingAsserted, true, true);
  observe(PhaseProjectionReason::StableLoadingHeld, true);
  observe(PhaseProjectionReason::StableLoadingHeld, true);
  observe(PhaseProjectionReason::LoadingWithdrawn, false, true);
  observe(PhaseProjectionReason::StableNotLoadingHeld, false);
  observe(PhaseProjectionReason::LoadingEvidenceInvalidated, false);
  observe(PhaseProjectionReason::LoadingInactive, false);

  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            Count(trace, "\"source\":\"loading_screen_normalized\"") == 6,
        "schema 60 retains first, edge, and reason changes while coalescing a stable loading hold");
  Check(trace.find(
            "\"loading_screen_normalized\":{\"evaluated\":7,\"records\":6,\"submitted\":2,\"accepted\":2,\"rejected\":0") !=
            std::string::npos &&
            trace.find("\"phase_claim_evaluated\":7") != std::string::npos &&
            trace.find("\"phase_claim_records\":6") != std::string::npos &&
            trace.find("\"phase_claim_equations_valid\":true") !=
                std::string::npos,
        "loading claim source participates in exact checked aggregate equations");
  Check(trace.find("\"loading_asserted\":1") != std::string::npos &&
            trace.find("\"loading_withdrawn\":1") != std::string::npos &&
            trace.find("\"stable_loading_held\":2") != std::string::npos &&
            trace.find("\"stable_not_loading_held\":1") !=
                std::string::npos &&
            trace.find("\"loading_evidence_invalidated\":1") !=
                std::string::npos &&
            trace.find("\"loading_inactive\":1") != std::string::npos,
        "the closed V70 loading reason vocabulary is counted losslessly");
  Check(trace.find("writer_token") == std::string::npos &&
            trace.find("owner_token") == std::string::npos &&
            trace.find("guest_identity") == std::string::npos &&
            trace.find("host_identity") == std::string::npos &&
            trace.find("0x") == std::string::npos,
        "loading claim traces retain no guest identity, address, or capability");
}

void TestPhaseClaimEquationsRejectMalformedSourceReasonsAndRelations() {
  HookTraceRecorder recorder(
      {"build-malformed-claim", "media-malformed-claim",
       "malformed-claim-fixture"});
  std::uint64_t ordinal = 0;
  const auto observe = [&](PhaseClaimObservation observation) {
    const auto boundary = recorder.BeginBoundary(MainThread(), ++ordinal * 100);
    recorder.OriginalReturned(boundary);
    recorder.PhaseClaimObserved(boundary, observation);
    recorder.EndBoundary(boundary);
  };

  observe({.source = thps8::state::SourceId::LoadingScreenNormalized,
           .reason = PhaseProjectionReason::PauseGameAsserted,
           .asserted = true});
  observe({.source = thps8::state::SourceId::OfflinePauseTransition,
           .reason = PhaseProjectionReason::LoadingAsserted,
           .asserted = true});
  observe({.source = thps8::state::SourceId::FrontendMap,
           .reason = PhaseProjectionReason::FrontendAsserted,
           .asserted = true,
           .reset_requested = true});
  observe({.source = thps8::state::SourceId::FrontendMap,
           .reason = PhaseProjectionReason::FrontendAsserted,
           .asserted = true,
           .claim_state_changed = true});

  const auto trace = recorder.Serialize();
  Check(trace.find("\"phase_claim_source_reason_violations\":2") !=
            std::string::npos &&
            trace.find("\"phase_claim_arithmetic_faults\":0") !=
                std::string::npos &&
            trace.find("\"phase_claim_resets_requested\":1") !=
                std::string::npos &&
            trace.find("\"phase_claim_reduce_failures\":1") !=
                std::string::npos &&
            trace.find("\"phase_claim_equations_valid\":false") !=
                std::string::npos,
        "schema 60 fails closed for cross-source reasons, reset without submission, and reduction failure without acceptance");
  Check(trace.find("writer_token") == std::string::npos &&
            trace.find("owner_token") == std::string::npos &&
            trace.find("guest_identity") == std::string::npos &&
            trace.find("host_identity") == std::string::npos,
        "malformed claim diagnostics remain identity- and capability-free");
}

void TestPhaseClaimReductionFailuresRespectOptionalReset() {
  HookTraceRecorder recorder(
      {"build-reduce-matrix", "media-reduce-matrix", "reduce-matrix-fixture"});
  std::uint64_t ordinal = 0;
  const auto observe = [&](PhaseClaimObservation observation) {
    const auto boundary = recorder.BeginBoundary(MainThread(), ++ordinal * 100);
    recorder.OriginalReturned(boundary);
    recorder.PhaseClaimObserved(boundary, observation);
    recorder.EndBoundary(boundary);
  };

  // A state-changing claim always requires phase reduction acceptance, but
  // reset reduction acceptance is relevant only when the transaction asks for
  // a reset.
  observe({.source = thps8::state::SourceId::FrontendMap,
           .source_sequence = 1,
           .reason = PhaseProjectionReason::FrontendAsserted,
           .asserted = true,
           .claim_submitted = true,
           .claim_accepted = true,
           .claim_state_changed = true,
           .transaction_committed = true,
           .resolution = thps8::state::PhaseResolution::Agreed,
           .phase_reduce_accepted = true,
           .phase_reduce_changed = true});
  observe({.source = thps8::state::SourceId::OfflinePauseTransition,
           .source_sequence = 1,
           .reason = PhaseProjectionReason::PauseGameAsserted,
           .asserted = true,
           .claim_submitted = true,
           .claim_accepted = true,
           .claim_state_changed = true,
           .transaction_committed = true,
           .resolution = thps8::state::PhaseResolution::Agreed,
           .reset_requested = true,
           .reset_reason = thps8::state::HistoryResetReason::PauseTransition,
           .reset_reduce_accepted = true,
           .reset_reduce_changed = true,
           .phase_reduce_accepted = true,
           .phase_reduce_changed = true});
  observe({.source = thps8::state::SourceId::FrontendMap,
           .source_sequence = 2,
           .reason = PhaseProjectionReason::FrontendAsserted,
           .asserted = true,
           .claim_submitted = true,
           .claim_accepted = true,
           .claim_state_changed = true,
           .transaction_committed = false,
           .resolution = thps8::state::PhaseResolution::Agreed,
           .phase_reduce_accepted = false});
  observe({.source = thps8::state::SourceId::OfflinePauseTransition,
           .source_sequence = 2,
           .reason = PhaseProjectionReason::PauseGameAsserted,
           .asserted = true,
           .claim_submitted = true,
           .claim_accepted = true,
           .claim_state_changed = true,
           .transaction_committed = false,
           .resolution = thps8::state::PhaseResolution::Agreed,
           .reset_requested = true,
           .reset_reason = thps8::state::HistoryResetReason::PauseTransition,
           .reset_reduce_accepted = false,
           .phase_reduce_accepted = true});
  observe({.source = thps8::state::SourceId::OfflinePauseTransition,
           .source_sequence = 3,
           .reason = PhaseProjectionReason::PauseGameAsserted,
           .asserted = true,
           .claim_submitted = true,
           .claim_accepted = true,
           .claim_state_changed = true,
           .transaction_committed = false,
           .resolution = thps8::state::PhaseResolution::Agreed,
           .reset_requested = true,
           .reset_reason = thps8::state::HistoryResetReason::PauseTransition,
           .reset_reduce_accepted = true,
           .phase_reduce_accepted = false});

  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"phase_claim_evaluated\":5") !=
                std::string::npos &&
            serialized.find("\"phase_claim_records\":5") !=
                std::string::npos &&
            serialized.find("\"phase_claim_submitted\":5") !=
                std::string::npos &&
            serialized.find("\"phase_claim_accepted\":5") !=
                std::string::npos &&
            serialized.find("\"phase_claim_rejected\":0") !=
                std::string::npos &&
            serialized.find("\"phase_claim_resets_requested\":3") !=
                std::string::npos &&
            serialized.find("\"phase_claim_reduce_failures\":3") !=
                std::string::npos,
        "aggregate reduction matrix counts only failed required reductions");
  Check(serialized.find(
            "\"frontend_map\":{\"evaluated\":2,\"records\":2,\"submitted\":2,\"accepted\":2,\"rejected\":0,\"resets_requested\":0,\"reduce_failures\":1") !=
                std::string::npos &&
            serialized.find(
                "\"offline_pause_transition\":{\"evaluated\":3,\"records\":3,\"submitted\":3,\"accepted\":3,\"rejected\":0,\"resets_requested\":3,\"reduce_failures\":2") !=
                std::string::npos,
        "per-source reduction matrix distinguishes optional and required reset acceptance");
}

void TestFrontendPhaseClaimReasonVocabularyIsComplete() {
  HookTraceRecorder recorder(
      {"build-frontend-reasons", "media-reasons", "reason-fixture"});
  constexpr std::array reasons{
      PhaseProjectionReason::FrontendAsserted,
      PhaseProjectionReason::StableNotFrontendWithdrawn,
      PhaseProjectionReason::StableFrontendHeld,
      PhaseProjectionReason::FrontendUnavailableInvalidated,
      PhaseProjectionReason::FrontendUnavailableInactive,
  };
  for (std::size_t index = 0; index < reasons.size(); ++index) {
    const auto boundary = recorder.BeginBoundary(MainThread(), index + 1);
    recorder.OriginalReturned(boundary);
    recorder.PhaseClaimObserved(
        boundary,
        {.source = thps8::state::SourceId::FrontendMap,
         .reason = reasons[index],
         .asserted = reasons[index] == PhaseProjectionReason::FrontendAsserted ||
                     reasons[index] == PhaseProjectionReason::StableFrontendHeld});
    recorder.EndBoundary(boundary);
  }
  const auto serialized = recorder.Serialize();
  constexpr std::array<std::string_view, 5> names{
      "frontend_asserted", "stable_not_frontend_withdrawn",
      "stable_frontend_held", "frontend_unavailable_invalidated",
      "frontend_unavailable_inactive"};
  for (const auto name : names) {
    Check(serialized.find(std::string{"\""} + std::string{name} + "\":1") !=
              std::string::npos,
          "every frontend projection reason is represented in exact accounting");
  }
  bool invalid_source_rejected = false;
  try {
    const auto boundary = recorder.BeginBoundary(MainThread(), 100);
    recorder.OriginalReturned(boundary);
    recorder.PhaseClaimObserved(
        boundary,
        {.source = static_cast<thps8::state::SourceId>(255),
         .reason = PhaseProjectionReason::FrontendAsserted});
  } catch (const std::invalid_argument&) {
    invalid_source_rejected = true;
  }
  Check(invalid_source_rejected, "unknown phase-claim sources fail closed");
}

void TestPauseCandidateIsRawBoundedAndClosed() {
  HookTraceRecorder recorder({"build-3", "media-3", "pause-candidate"},
                             {.cadence_window_boundaries = 100,
                              .max_observation_records = 16});
  auto first = recorder.BeginBoundary(MainThread(), 100);
  recorder.OriginalReturned(first);
  recorder.PauseObserved(first, false);
  const thps8::pause::PauseTransitionEvidence setter{
      .observation = {.caller = thps8::pause::PauseCallerClass::PauseGame,
                      .requested_low_byte = 1,
                      .global_byte = 1,
                      .owner_plus_18_byte = 1,
                      .guest_owner_thread = true},
      .sequence = 7,
      .usable = true};
  recorder.PauseSetterObserved(first, setter);
  recorder.PauseIngressCountersObserved(
      first, {.accepted = 1, .dropped = 0, .mismatches = 0, .drained = 1});
  recorder.EndBoundary(first);
  auto second = recorder.BeginBoundary(MainThread(), 200);
  recorder.OriginalReturned(second);
  recorder.PauseObserved(second, true);
  recorder.EndBoundary(second);
  auto unavailable = recorder.BeginBoundary(MainThread(), 300);
  recorder.OriginalReturned(unavailable);
  recorder.PauseUnavailableObserved(
      unavailable, PauseUnavailableReason::TornSnapshot);
  recorder.PauseUnavailableObserved(
      unavailable, PauseUnavailableReason::TornSnapshot);
  recorder.EndBoundary(unavailable);

  const auto serialized = recorder.Serialize();
  Check(Count(serialized, "\"record\":\"candidate_edge\"") == 2 &&
            serialized.find("\"candidate_id\":\"pause_byte\"") !=
                std::string::npos,
        "pause values remain a named raw candidate with edge-only records");
  Check(serialized.find("\"record\":\"pause_setter\"") !=
            std::string::npos &&
            serialized.find("\"caller\":\"pause_game\"") !=
                std::string::npos &&
            serialized.find("\"pause_ingress_accepted\":1") !=
                std::string::npos &&
            serialized.find("\"pause_ingress_drained\":1") !=
                std::string::npos &&
            serialized.find("\"pause_ingress_pending\":0") !=
                std::string::npos,
        "setter evidence uses closed caller labels and exact ingress totals");
  Check(Count(serialized,
              "\"record\":\"candidate_unavailable_edge\"") == 1 &&
            serialized.find("\"pause_unavailable_total\":2") !=
                std::string::npos &&
            serialized.find("\"torn_snapshot\":2") != std::string::npos,
        "pause unavailability is edge-bounded with exact reason totals");

  bool none_rejected = false;
  try {
    recorder.PauseUnavailableObserved(unavailable,
                                      PauseUnavailableReason::None);
  } catch (const std::invalid_argument&) {
    none_rejected = true;
  }
  Check(none_rejected, "non-unavailable pause reason fails closed");
}

void TestPauseIngressWrongOwnerAndPendingAreTerminallyVisible() {
  HookTraceRecorder recorder({"build-4", "media-4", "pause-owner"});
  auto boundary = recorder.BeginBoundary(MainThread(), 100);
  recorder.OriginalReturned(boundary);
  recorder.PauseIngressWrongOwnerObserved(
      boundary, {.accepted = 3,
                 .dropped = 2,
                 .mismatches = 1,
                 .drained = 1,
                 .wrong_owner_drains = 1});
  recorder.EndBoundary(boundary);
  recorder.BeginShutdown(0);
  recorder.PauseIngressLifecycleSnapshot({.accepted = 3,
                                          .dropped = 2,
                                          .mismatches = 1,
                                          .drained = 1,
                                          .wrong_owner_drains = 1,
                                          .rejected_closed = 4});
  recorder.GuestThreadExited(MainThread(), 0);

  const auto serialized = recorder.Serialize();
  Check(serialized.find(
            "\"reason\":\"wrong_guest_boundary_owner\"") !=
            std::string::npos &&
            serialized.find("\"pause_ingress_wrong_owner_drains\":1") !=
                std::string::npos,
        "wrong guest owner has a closed reason and exact counter");
  Check(serialized.find("\"pause_ingress_accepted\":3") !=
            std::string::npos &&
            serialized.find("\"pause_ingress_drained\":1") !=
                std::string::npos &&
            serialized.find("\"pause_ingress_dropped\":2") !=
                std::string::npos &&
            serialized.find("\"pause_ingress_mismatches\":1") !=
                std::string::npos &&
            serialized.find("\"pause_ingress_rejected_closed\":4") !=
                std::string::npos &&
            serialized.find("\"pause_ingress_pending\":2") !=
                std::string::npos &&
            serialized.find("\"shutdown_clean\":false") !=
                std::string::npos,
        "terminal accounting cannot conceal accepted but undrained ingress");

  // Saturation is defensive: even a corrupted counter ordering must never
  // wrap pending to an enormous unsigned value.
  HookTraceRecorder saturated({"build-5", "media-5", "pause-saturated"});
  saturated.PauseIngressLifecycleSnapshot(
      {.accepted = 1, .drained = 2});
  Check(saturated.Serialize().find("\"pause_ingress_pending\":0") !=
            std::string::npos,
        "pending subtraction saturates safely at zero");
}

thps8::movie::MovieTransitionEvidence UsableMovieEvidence(
    std::uint64_t sequence) {
  return {
      .observation =
          {.caller = thps8::movie::MovieCallerClass::MediaMovieUpdater,
           .global_gate_byte = 1,
           .global_gate_valid = true,
           .enabled_byte = 1,
           .enabled_valid = true,
           .playing_latch_byte = 0,
           .playing_latch_valid = true,
           .primary_present = true,
           .primary_present_valid = true,
           .primary_plus_64_word = 0xDEADBEEF,
           .primary_plus_64_word_valid = true,
           .secondary_present = false,
           .secondary_present_valid = true,
           .caller_state_byte = 0xAB},
      .sequence = sequence,
      .usable = true,
      .producer_owner_match = true};
}

void TestAbsentMovieEvidenceDoesNotContaminateLifecycleShutdown() {
  HookTraceRecorder recorder({"build-no-movie", "media-no-movie",
                              "movie-absent"});
  CloseEmptyGuestQueue(recorder);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"shutdown_clean\":true") != std::string::npos &&
            serialized.find("\"movie_evidence_complete\":false") !=
                std::string::npos &&
            serialized.find("\"movie_evidence_clean\":false") !=
                std::string::npos,
        "absent movie evidence remains explicit without falsifying lifecycle shutdown");
}

void TestMovieObservationsCollapseAndRemainPrivate() {
  HookTraceRecorder recorder({"build-movie", "media-movie", "movie-stable"});
  constexpr std::uint64_t kObservations = 2400;
  for (std::uint64_t index = 0; index < kObservations; ++index) {
    const auto boundary = recorder.BeginBoundary(MainThread(), index * 16'000);
    recorder.OriginalReturned(boundary);
    recorder.MovieUpdaterObserved(boundary, UsableMovieEvidence(index + 1));
    recorder.EndBoundary(boundary);
  }
  recorder.MovieIngressLifecycleSnapshot(
      {.accepted = kObservations, .drained = kObservations});
  CloseEmptyGuestQueue(recorder);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);

  const auto serialized = recorder.Serialize();
  Check(Count(serialized, "\"record\":\"movie_updater_observation\"") == 1,
        "2400 unchanged movie observation keys collapse to one record");
  Check(serialized.find("\"movie_observations\":2400") !=
            std::string::npos &&
            serialized.find("\"movie_observation_records\":1") !=
                std::string::npos &&
            serialized.find("\"structurally_usable\":2400") !=
                std::string::npos &&
            serialized.find("\"movie_sequence_first\":1") !=
                std::string::npos &&
            serialized.find("\"movie_sequence_last\":2400") !=
                std::string::npos &&
            serialized.find("\"movie_sequence_gaps\":0") !=
                std::string::npos,
        "suppression retains exact observation, reason, and sequence totals");
  Check(serialized.find("\"primary_plus_64_class\":\"nonzero\"") !=
            std::string::npos &&
            serialized.find("3735928559") == std::string::npos &&
            serialized.find("queued_word") == std::string::npos &&
            serialized.find("link_register") == std::string::npos &&
            serialized.find("movie_playing") == std::string::npos &&
            serialized.find("title_phase") == std::string::npos,
        "movie records expose neutral classes without raw words or semantics");
  Check(serialized.find("\"shutdown_clean\":true") != std::string::npos,
        "lossless movie lifecycle accounting permits clean shutdown");
  Check(serialized.find("\"movie_evidence_complete\":true") !=
            std::string::npos &&
            serialized.find("\"movie_evidence_clean\":true") !=
                std::string::npos,
        "present, fully drained valid movie evidence is complete and clean");
}

void TestMovieReasonsNullabilitySequenceAndLossAreExact() {
  HookTraceRecorder recorder({"build-movie-2", "media-movie", "movie-loss"});

  auto first = recorder.BeginBoundary(MainThread(), 100);
  recorder.OriginalReturned(first);
  auto unknown = UsableMovieEvidence(0);
  unknown.observation.caller = thps8::movie::MovieCallerClass::Unknown;
  unknown.observation.global_gate_valid = false;
  unknown.observation.primary_present_valid = false;
  unknown.usable = false;
  recorder.MovieUpdaterObserved(first, unknown);
  recorder.EndBoundary(first);

  auto second = recorder.BeginBoundary(MainThread(), 200);
  recorder.OriginalReturned(second);
  auto missing = UsableMovieEvidence(3);
  missing.observation.primary_present = true;
  missing.observation.primary_plus_64_word_valid = false;
  missing.usable = false;
  recorder.MovieUpdaterObserved(second, missing);
  recorder.MovieIngressWrongOwnerObserved(
      second, {.accepted = 3,
               .dropped = 1,
               .rejected_closed = 2,
               .wrong_owner_drains = 1,
               .drained = 1});
  recorder.EndBoundary(second);
  recorder.BeginShutdown(0);
  recorder.MovieIngressLifecycleSnapshot(
      {.accepted = 3,
       .dropped = 1,
       .rejected_closed = 2,
       .wrong_owner_drains = 1,
       .drained = 1});
  recorder.GuestThreadExited(MainThread(), 0);

  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"reason\":\"unknown_caller\"") !=
            std::string::npos &&
            serialized.find("\"global_gate_class\":null") !=
                std::string::npos &&
            serialized.find("\"primary_present\":null") !=
                std::string::npos &&
            serialized.find("\"reason\":\"primary_plus_64_unavailable\"") !=
                std::string::npos &&
            serialized.find("\"primary_plus_64_class\":null") !=
                std::string::npos,
        "canonical reasons and nullable fields distinguish unavailable reads");
  Check(serialized.find("\"movie_observations\":2") != std::string::npos &&
            serialized.find("\"movie_invalid_observations\":2") !=
                std::string::npos &&
            serialized.find("\"unknown_caller\":1") != std::string::npos &&
            serialized.find("\"primary_plus_64_unavailable\":1") !=
                std::string::npos &&
            serialized.find("\"movie_sequence_zero\":1") !=
                std::string::npos &&
            serialized.find("\"movie_sequence_first\":3") !=
                std::string::npos &&
            serialized.find("\"movie_sequence_last\":3") !=
                std::string::npos &&
            serialized.find("\"movie_sequence_gaps\":2") !=
                std::string::npos,
        "invalid, reason, and sequence accounting is exact");
  Check(serialized.find("\"record\":\"movie_ingress_unavailable\"") !=
            std::string::npos &&
            serialized.find("\"reason\":\"wrong_guest_boundary_owner\"") !=
                std::string::npos &&
            serialized.find("\"movie_ingress_pending\":2") !=
                std::string::npos &&
            serialized.find("\"movie_ingress_dropped\":1") !=
                std::string::npos &&
            serialized.find("\"movie_ingress_rejected_closed\":2") !=
                std::string::npos &&
            serialized.find("\"movie_ingress_wrong_owner_drains\":1") !=
                std::string::npos &&
            serialized.find("\"movie_evidence_clean\":false") !=
                std::string::npos &&
            serialized.find("\"shutdown_clean\":false") !=
                std::string::npos,
        "movie ingress loss and wrong ownership prevent a clean claim");
}

void TestPrivateIdentityTokensAreRejected() {
  bool path_rejected = false;
  try {
    HookTraceRecorder recorder({"/home/user/build", "media-1", "fixture-1"});
  } catch (const std::invalid_argument&) {
    path_rejected = true;
  }
  bool pointer_rejected = false;
  try {
    HookTraceRecorder recorder({"build-1", "0x12345678", "fixture-1"});
  } catch (const std::invalid_argument&) {
    pointer_rejected = true;
  }
  Check(path_rejected && pointer_rejected,
        "host paths and pointer-shaped identity tokens fail closed");
}

thps8::skater::RegistryEvidence UsableSkaterEvidence(std::uint64_t sequence) {
  return {{.caller = thps8::skater::RegistryCallerClass::FinalAttach,
           .manager_global_valid = true,
           .manager_matches_global = true,
           .object_present = true,
           .post_key_valid = true,
           .requested_key_matches_post = true,
           .post_links_valid = true,
           .link_shape = thps8::skater::LinkShape::Attached},
          sequence,
          thps8::skater::CandidateKind::CandidateBegin,
          true,
          true,
          false};
}

void TestSkaterTraceIsBoundedExactAndPrivate() {
  HookTraceRecorder recorder({"build-skater", "media-skater", "restart-pair"});
  for (std::uint64_t index = 1; index <= 3; ++index) {
    auto boundary = recorder.BeginBoundary(MainThread(), index * 100);
    recorder.OriginalReturned(boundary);
    recorder.SkaterRegistryObserved(boundary, UsableSkaterEvidence(index));
    recorder.EndBoundary(boundary);
  }
  recorder.SkaterIngressLifecycleSnapshot(
      {.accepted = 4, .drained = 3, .completed_rekeys = 1});
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto first = recorder.Serialize();
  Check(first == recorder.Serialize(), "skater serialization is deterministic");
  Check(Count(first, "\"record\":\"skater_registry_edge\"") == 1 &&
            first.find("\"skater_observations\":3") != std::string::npos &&
            first.find("\"skater_observation_records\":1") != std::string::npos,
        "stable skater observations collapse while exact totals remain");
  Check(first.find("\"skater_ingress_logical_records\":3") != std::string::npos &&
            first.find("\"skater_ingress_pending\":0") != std::string::npos &&
            first.find("\"skater_evidence_complete\":true") != std::string::npos &&
            first.find("\"skater_evidence_clean\":true") != std::string::npos,
        "completed rekeys count as one logical drained record");
  Check(first.find("object_token") == std::string::npos &&
            first.find("producer_token") == std::string::npos &&
            first.find("key_token") == std::string::npos &&
            first.find("link_register") == std::string::npos &&
            first.find("\"node\":") == std::string::npos &&
            first.find("\"address\":") == std::string::npos &&
            first.find("0x") == std::string::npos,
        "skater trace contains no private identity or address fields");
}

void TestSkaterReasonPrecedenceAndLifecycleFaults() {
  HookTraceRecorder absent({"build-skater-absent", "media", "fixture"});
  CloseEmptyGuestQueue(absent);
  absent.BeginShutdown(0);
  absent.GuestThreadExited(MainThread(), 0);
  Check(absent.Serialize().find("\"shutdown_clean\":true") != std::string::npos &&
            absent.Serialize().find("\"skater_evidence_complete\":false") != std::string::npos,
        "absence is incomplete evidence but does not contaminate lifecycle");

  HookTraceRecorder recorder({"build-skater-bad", "media", "fixture"});
  auto boundary = recorder.BeginBoundary(MainThread(), 100);
  recorder.OriginalReturned(boundary);
  auto adversarial = UsableSkaterEvidence(0);
  adversarial.producer_owner_match = false;
  adversarial.observation.caller = thps8::skater::RegistryCallerClass::Unknown;
  adversarial.observation.manager_global_valid = false;
  adversarial.usable = false;
  recorder.SkaterRegistryObserved(boundary, adversarial);
  recorder.SkaterIngressWrongOwnerObserved(
      boundary, {.accepted = 3,
                 .dropped = 1,
                 .rejected_closed = 1,
                 .manager_mismatches = 1,
                 .key_mismatches = 1,
                 .rekey_orphans = 1,
                 .incomplete_rekeys = 1,
                 .producer_owner_mismatches = 1,
                 .wrong_owner_drains = 1,
                 .drained = 1,
                 .completed_rekeys = 1,
                 .structural_failures = 1,
                 .unknown_callers = 1});
  recorder.EndBoundary(boundary);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"reason\":\"producer_owner_mismatch\"") != std::string::npos &&
            serialized.find("\"producer_owner_mismatch\":1") != std::string::npos &&
            serialized.find("\"unknown\":1") != std::string::npos &&
            serialized.find("\"unavailable\":0") != std::string::npos,
        "authority reason wins deterministically while caller and shape totals remain exact");
  Check(serialized.find("\"skater_sequence_zero\":1") != std::string::npos &&
            serialized.find("\"skater_ingress_pending\":1") != std::string::npos &&
            serialized.find("\"skater_evidence_clean\":false") != std::string::npos &&
            serialized.find("\"shutdown_clean\":false") != std::string::npos,
        "sequence, loss, ownership, structural, and pending faults are visible");
}

void TestSkaterRawIncompletePartialAndUnboundAreNeverUsable() {
  HookTraceRecorder recorder({"build-skater-shapes", "media", "fixture"});
  auto raw = UsableSkaterEvidence(1);
  raw.kind = thps8::skater::CandidateKind::Raw;
  raw.usable = false;
  auto incomplete = UsableSkaterEvidence(2);
  incomplete.kind = thps8::skater::CandidateKind::IncompleteRekey;
  incomplete.usable = false;
  auto partial = UsableSkaterEvidence(3);
  partial.observation.link_shape = thps8::skater::LinkShape::Partial;
  partial.usable = false;
  const thps8::skater::RegistryEvidence evidence[] = {raw, incomplete,
                                                      partial};
  for (std::size_t index = 0; index < 3; ++index) {
    const auto boundary = recorder.BeginBoundary(MainThread(), index + 1);
    recorder.OriginalReturned(boundary);
    recorder.SkaterRegistryObserved(boundary, evidence[index]);
    recorder.EndBoundary(boundary);
  }
  recorder.SkaterIngressLifecycleSnapshot(
      {.accepted = 3, .drained = 3, .unbound_owner_rejections = 1});
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"raw_observation\":1") != std::string::npos &&
            serialized.find("\"incomplete_rekey\":1") != std::string::npos &&
            serialized.find("\"link_shape_mismatch\":1") != std::string::npos &&
            serialized.find("\"structurally_usable\":0") != std::string::npos &&
            serialized.find("\"skater_contract_mismatches\":0") != std::string::npos,
        "raw, incomplete, and partial evidence use closed unusable reasons");
  Check(serialized.find("\"skater_ingress_unbound_owner_rejections\":1") !=
            std::string::npos &&
            serialized.find("\"skater_evidence_complete\":false") !=
                std::string::npos &&
            serialized.find("\"skater_evidence_clean\":false") !=
                std::string::npos &&
            serialized.find("\"shutdown_clean\":false") != std::string::npos,
        "unbound owner rejection is exact and contaminates every clean claim");
}

thps8::loading_screen::Evidence UsableLoadingEvidence(std::uint64_t sequence) {
  return {{.operation = thps8::loading_screen::Operation::Show,
           .caller = thps8::loading_screen::CallerClass::ScriptShow,
           .active_byte = 1,
           .active_valid = true},
          sequence,
          true,
          true,
          true,
          true};
}

void TestLoadingScreenTraceIsExactCoalescedAndPrivate() {
  HookTraceRecorder recorder({"build-loading", "media", "loading-fixture"});
  for (std::uint64_t sequence = 1; sequence <= 3; ++sequence) {
    const auto boundary = recorder.BeginBoundary(MainThread(), sequence * 10);
    recorder.OriginalReturned(boundary);
    const auto evidence = UsableLoadingEvidence(sequence);
    recorder.LoadingScreenObserved(boundary, evidence);
    recorder.LoadingScreenNormalizationObserved(
        boundary,
        {.status = thps8::loading_screen::NormalizationStatus::Normalized,
         .input_count = 1,
         .output_count = 1,
         .usable_count = 1,
         .show_count = 1,
         .establishment_count = sequence == 1 ? 1U : 0U,
         .had_prior_state = sequence != 1,
         .initial_active = true,
         .first_observed_active = true,
         .final_active = true,
         .idempotent_repeats = sequence == 1 ? 0U : 1U,
         .input_output_error_equation_valid = true,
         .transition_equation_valid = true,
         .observation_equation_valid = true,
         .operation_equation_valid = true});
    recorder.EndBoundary(boundary);
  }
  recorder.LoadingScreenIngressLifecycleSnapshot(
      {.accepted = 3, .drained = 3}, {});
  recorder.LoadingScreenNormalizerTerminalSnapshot(
      {.batches = 3,
       .normalized_batches = 3,
       .observations = 3,
       .outputs = 3,
       .usable = 3,
       .show = 3,
       .establishments = 1,
       .idempotent_repeats = 2},
      true, true, 4, true);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto serialized = recorder.Serialize();
  Check(Count(serialized, "\"record\":\"loading_screen_edge\"") == 1 &&
            serialized.find("\"loading_screen_observations\":3") !=
                std::string::npos &&
            serialized.find("\"loading_screen_observation_records\":1") !=
                std::string::npos,
        "identical loading public states coalesce while observations stay exact");
  Check(serialized.find("\"operation\":\"show\"") != std::string::npos &&
            serialized.find("\"caller_class\":\"script_show\"") !=
                std::string::npos &&
            serialized.find("\"active\":true") != std::string::npos &&
            serialized.find("\"loading_screen_evidence_complete\":true") !=
                std::string::npos &&
            serialized.find("\"loading_screen_evidence_clean\":true") !=
                std::string::npos &&
            serialized.find("\"loading_screen_prebind_observed\":0") !=
                std::string::npos &&
            serialized.find("\"loading_screen_prebind_complete\":true") !=
                std::string::npos &&
            serialized.find("\"loading_screen_normalizer_gate_valid\":true") !=
                std::string::npos &&
            serialized.find("\"loading_screen_normalizer_observations\":3") !=
                std::string::npos,
        "closed loading state and complete clean evidence are explicit");
  Check(serialized.find("link_register") == std::string::npos &&
            serialized.find("owner_token") == std::string::npos &&
            serialized.find("producer_token") == std::string::npos &&
            serialized.find("\"address\":") == std::string::npos &&
            serialized.find("0x") == std::string::npos,
        "loading trace cannot serialize raw LRs, addresses, or tokens");
}

void TestLoadingScreenNormalizerV41AbsenceAndDirtyGateAreExact() {
  HookTraceRecorder absent(
      {"build-loading-normalizer-absent", "media", "fixture"});
  absent.LoadingScreenNormalizerTerminalSnapshot({}, false, false, 1, true);
  absent.LoadingScreenNormalizerTerminalSnapshot(
      {.batches = 1, .observations = 1, .errors = 1, .invalid_batches = 1},
      true, true, 99, false);
  CloseEmptyGuestQueue(absent);
  absent.BeginShutdown(0);
  absent.GuestThreadExited(MainThread(), 0);
  const auto absent_trace = absent.Serialize();
  Check(absent_trace.find("\"version\":60") != std::string::npos &&
            absent_trace.find("\"loading_screen_normalizer_engaged\":false") !=
                std::string::npos &&
            absent_trace.find(
                "\"loading_screen_normalizer_evidence_complete\":true") !=
                std::string::npos &&
            absent_trace.find(
                "\"loading_screen_normalizer_expected_sequence\":1") !=
                std::string::npos &&
            absent_trace.find(
                "\"loading_screen_normalizer_invalid_batches\":0") !=
                std::string::npos &&
            absent_trace.find("\"shutdown_clean\":true") !=
                std::string::npos,
        "closed zero-observation normalization is nonpoisoning and its terminal snapshot is immutable");

  HookTraceRecorder dirty(
      {"build-loading-normalizer-dirty", "media", "fixture"});
  auto evidence = UsableLoadingEvidence(1);
  evidence.usable = false;
  const auto boundary = dirty.BeginBoundary(MainThread(), 1);
  dirty.OriginalReturned(boundary);
  dirty.LoadingScreenObserved(boundary, evidence);
  dirty.LoadingScreenNormalizationObserved(
      boundary,
      {.status =
           thps8::loading_screen::NormalizationStatus::UnusableEvidence,
       .input_count = 1,
       .error_count = 1,
       .unusable_count = 1,
       .input_output_error_equation_valid = true,
       .transition_equation_valid = true,
       .observation_equation_valid = true,
       .operation_equation_valid = true});
  dirty.EndBoundary(boundary);
  dirty.LoadingScreenIngressLifecycleSnapshot(
      {.accepted = 1, .drained = 1}, {});
  dirty.LoadingScreenNormalizerTerminalSnapshot(
      {.batches = 1,
       .observations = 1,
       .errors = 1,
       .unusable = 1,
       .invalid_batches = 1},
      false, false, 2, true);
  dirty.BeginShutdown(0);
  dirty.GuestThreadExited(MainThread(), 0);
  const auto dirty_trace = dirty.Serialize();
  Check(dirty_trace.find(
            "\"record\":\"loading_screen_normalization\"") !=
                std::string::npos &&
            dirty_trace.find("\"status\":\"unusable_evidence\"") !=
                std::string::npos &&
            dirty_trace.find("\"unusable_count\":1") !=
                std::string::npos &&
            dirty_trace.find(
                "\"loading_screen_normalizer_invalid_batches\":1") !=
                std::string::npos &&
            dirty_trace.find(
                "\"loading_screen_normalizer_equations_valid\":true") !=
                std::string::npos &&
            dirty_trace.find(
                "\"loading_screen_normalizer_raw_alignment_valid\":true") !=
                std::string::npos &&
            dirty_trace.find(
                "\"loading_screen_normalizer_ingress_alignment_valid\":true") !=
                std::string::npos &&
            dirty_trace.find("\"loading_screen_normalizer_gate_valid\":false") !=
                std::string::npos &&
            dirty_trace.find("\"shutdown_clean\":false") !=
                std::string::npos,
        "dirty but internally balanced normalization fails promotion and shutdown");
  Check(dirty_trace.find("link_register") == std::string::npos &&
            dirty_trace.find("owner_token") == std::string::npos &&
            dirty_trace.find("producer_token") == std::string::npos &&
            dirty_trace.find("0x") == std::string::npos,
        "normalization records and terminal snapshots remain pointer-free");
}

std::string LoadingScreenNormalizerUpstreamFaultFixture(int fault) {
  HookTraceRecorder recorder(
      {"build-loading-normalizer-upstream", "media", "fixture"});
  auto evidence = UsableLoadingEvidence(1);
  if (fault == 3) evidence.usable = false;
  const auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  recorder.LoadingScreenObserved(boundary, evidence);
  recorder.LoadingScreenNormalizationObserved(
      boundary,
      {.status = thps8::loading_screen::NormalizationStatus::Normalized,
       .input_count = 1,
       .output_count = 1,
       .usable_count = 1,
       .show_count = 1,
       .establishment_count = 1,
       .initial_active = true,
       .first_observed_active = true,
       .final_active = true,
       .input_output_error_equation_valid = true,
       .transition_equation_valid = true,
       .observation_equation_valid = true,
       .operation_equation_valid = true});
  thps8::loading_screen::Counters ingress{.accepted = 1, .drained = 1};
  thps8::loading_screen::PrebindCounters prebind{};
  if (fault == 0) ingress.accepted = 2;
  if (fault == 1) ingress.dropped = 1;
  if (fault == 2) {
    prebind = {.observed = 1,
               .retained = 1,
               .lost = 1,
               .shutdown_discards = 1,
               .integrity = false};
  }
  recorder.LoadingScreenIngressCountersObserved(boundary, ingress, prebind);
  recorder.EndBoundary(boundary);
  recorder.LoadingScreenNormalizerTerminalSnapshot(
      {.batches = 1,
       .normalized_batches = 1,
       .observations = 1,
       .outputs = 1,
       .usable = 1,
       .show = 1,
       .establishments = 1},
      true, true, 2, true);
  return recorder.Serialize();
}

void TestLoadingScreenNormalizerV41ComposesUpstreamEvidenceGate() {
  constexpr const char* reasons[] = {
      "pending ingress", "dropped ingress", "prebind loss",
      "raw evidence invalidity"};
  for (int fault = 0; fault < 4; ++fault) {
    const auto trace = LoadingScreenNormalizerUpstreamFaultFixture(fault);
    Check(trace.find("\"loading_screen_normalizer_equations_valid\":true") !=
                  std::string::npos &&
              trace.find(
                  "\"loading_screen_normalizer_raw_alignment_valid\":true") !=
                  std::string::npos &&
              trace.find(
                  "\"loading_screen_normalizer_ingress_alignment_valid\":true") !=
                  std::string::npos &&
              trace.find("\"loading_screen_normalizer_gate_valid\":false") !=
                  std::string::npos &&
              trace.find(
                  "\"loading_screen_normalizer_evidence_complete\":false") !=
                  std::string::npos &&
              trace.find(
                  "\"loading_screen_normalizer_evidence_clean\":false") !=
                  std::string::npos,
          reasons[fault]);
  }
}

void TestLoadingScreenClosedReasonPrecedence() {
  HookTraceRecorder recorder({"build-loading-reasons", "media", "fixture"});
  auto unknown_caller = UsableLoadingEvidence(1);
  unknown_caller.observation.caller =
      thps8::loading_screen::CallerClass::Unknown;
  unknown_caller.caller_operation_match = false;
  unknown_caller.usable = false;
  auto unknown_operation = UsableLoadingEvidence(2);
  unknown_operation.observation.operation =
      thps8::loading_screen::Operation::Unknown;
  unknown_operation.caller_operation_match = false;
  unknown_operation.usable = false;
  auto caller_mismatch = UsableLoadingEvidence(3);
  caller_mismatch.observation.operation =
      thps8::loading_screen::Operation::Hide;
  caller_mismatch.caller_operation_match = false;
  caller_mismatch.usable = false;
  auto read_unavailable = UsableLoadingEvidence(4);
  read_unavailable.observation.active_valid = false;
  read_unavailable.postcondition_match = false;
  read_unavailable.usable = false;
  auto postcondition = UsableLoadingEvidence(5);
  postcondition.observation.active_byte = 0;
  postcondition.postcondition_match = false;
  postcondition.usable = false;
  const thps8::loading_screen::Evidence evidence[] = {
      unknown_caller, unknown_operation, caller_mismatch, read_unavailable,
      postcondition};
  for (std::size_t index = 0; index < 5; ++index) {
    const auto boundary = recorder.BeginBoundary(MainThread(), index + 1);
    recorder.OriginalReturned(boundary);
    recorder.LoadingScreenObserved(boundary, evidence[index]);
    recorder.EndBoundary(boundary);
  }
  const auto serialized = recorder.Serialize();
  constexpr std::string_view reasons[] = {
      "\"unknown_caller\":1", "\"unknown_operation\":1",
      "\"caller_operation_mismatch\":1", "\"active_read_unavailable\":1",
      "\"postcondition_mismatch\":1"};
  for (const auto reason : reasons) {
    Check(serialized.find(reason) != std::string::npos,
          "loading reason vocabulary and precedence are exact");
  }
  Check(serialized.find("\"loading_screen_contract_mismatches\":0") !=
            std::string::npos,
        "shared expected-usability predicate agrees with all unusable reasons");
}

void TestLoadingScreenFaultsAndAbsenceAreSeparated() {
  HookTraceRecorder absent({"build-loading-absent", "media", "fixture"});
  CloseEmptyGuestQueue(absent);
  absent.BeginShutdown(0);
  absent.GuestThreadExited(MainThread(), 0);
  const auto absent_serialized = absent.Serialize();
  Check(absent_serialized.find("\"loading_screen_evidence_complete\":true") !=
            std::string::npos &&
            absent_serialized.find("\"loading_screen_evidence_clean\":true") !=
                std::string::npos &&
            absent_serialized.find("\"shutdown_clean\":true") !=
                std::string::npos,
        "zero prebind observations are a complete clean route and do not dirty shutdown");

  HookTraceRecorder recorder({"build-loading-bad", "media", "fixture"});
  auto evidence = UsableLoadingEvidence(0);
  evidence.producer_owner_match = false;
  evidence.observation.caller = thps8::loading_screen::CallerClass::Unknown;
  evidence.observation.operation = thps8::loading_screen::Operation::Unknown;
  evidence.observation.active_valid = false;
  evidence.caller_operation_match = false;
  evidence.postcondition_match = false;
  evidence.usable = true;
  const auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  recorder.LoadingScreenObserved(boundary, evidence);
  recorder.LoadingScreenIngressWrongOwnerObserved(
      boundary,
      {.accepted = 3,
       .dropped = 1,
       .rejected_closed = 2,
       .wrong_owner_drains = 1,
       .producer_owner_mismatches = 1,
       .unknown_callers = 1,
       .caller_operation_mismatches = 1,
       .invalid_active_reads = 1,
       .postcondition_mismatches = 1,
       .drained = 1},
      {.observed = 4,
       .retained = 3,
       .replayed = 1,
       .lost = 2,
       .pending = 1,
       .overflow = 1,
       .replay_failures = 1,
       .integrity = false});
  recorder.EndBoundary(boundary);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto serialized = recorder.Serialize();
  constexpr std::string_view expected[] = {
      "\"reason\":\"producer_owner_mismatch\"",
      "\"loading_screen_contract_mismatches\":1",
      "\"loading_screen_sequence_zero\":1",
      "\"loading_screen_ingress_accepted\":3",
      "\"loading_screen_ingress_dropped\":1",
      "\"loading_screen_ingress_rejected_closed\":2",
      "\"loading_screen_ingress_wrong_owner_drains\":1",
      "\"loading_screen_ingress_producer_owner_mismatches\":1",
      "\"loading_screen_ingress_unknown_callers\":1",
      "\"loading_screen_ingress_caller_operation_mismatches\":1",
      "\"loading_screen_ingress_invalid_active_reads\":1",
      "\"loading_screen_ingress_postcondition_mismatches\":1",
      "\"loading_screen_ingress_drained\":1",
      "\"loading_screen_ingress_pending\":2",
      "\"loading_screen_prebind_observed\":4",
      "\"loading_screen_prebind_retained\":3",
      "\"loading_screen_prebind_replayed\":1",
      "\"loading_screen_prebind_lost\":2",
      "\"loading_screen_prebind_pending\":1",
      "\"loading_screen_prebind_overflow\":1",
      "\"loading_screen_prebind_replay_failures\":1",
      "\"loading_screen_prebind_shutdown_discards\":0",
      "\"loading_screen_prebind_integrity\":false",
      "\"loading_screen_prebind_integrity_report_valid\":true",
      "\"loading_screen_prebind_observation_equation_valid\":true",
      "\"loading_screen_prebind_retention_equation_valid\":true",
      "\"loading_screen_prebind_loss_equation_valid\":true",
      "\"loading_screen_prebind_complete\":false",
      "\"loading_screen_evidence_complete\":false",
      "\"loading_screen_evidence_clean\":false",
      "\"shutdown_clean\":false"};
  for (const auto value : expected) {
    Check(serialized.find(value) != std::string::npos,
          "every loading integrity counter and fault is terminally exact");
  }
}

void TestLoadingScreenPrebindShutdownDiscardIsExactAndPrivate() {
  HookTraceRecorder recorder({"build-loading-shutdown", "media", "fixture"});
  recorder.LoadingScreenIngressLifecycleSnapshot(
      {}, {.observed = 2,
           .retained = 2,
           .lost = 2,
           .shutdown_discards = 2,
           .integrity = false});
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"loading_screen_prebind_observed\":2") !=
                std::string::npos &&
            serialized.find("\"loading_screen_prebind_retained\":2") !=
                std::string::npos &&
            serialized.find("\"loading_screen_prebind_lost\":2") !=
                std::string::npos &&
            serialized.find("\"loading_screen_prebind_pending\":0") !=
                std::string::npos &&
            serialized.find("\"loading_screen_prebind_shutdown_discards\":2") !=
                std::string::npos &&
            serialized.find("\"loading_screen_prebind_integrity_report_valid\":true") !=
                std::string::npos &&
            serialized.find("\"loading_screen_prebind_complete\":false") !=
                std::string::npos &&
            serialized.find("\"loading_screen_evidence_complete\":false") !=
                std::string::npos &&
            serialized.find("\"shutdown_clean\":false") !=
                std::string::npos,
        "shutdown-before-bind discards are exact and contaminate every completion gate");
  Check(serialized.find("owner_token") == std::string::npos &&
            serialized.find("producer_token") == std::string::npos &&
            serialized.find("link_register") == std::string::npos &&
            serialized.find("0x") == std::string::npos,
        "prebind terminal evidence exposes counters but no private identities");
}

thps8::camera_assignment::Evidence UsableCameraEvidence(
    std::uint64_t sequence) {
  return {{.caller = thps8::camera_assignment::CallerClass::PathA,
           .kind = thps8::camera_assignment::CandidateKind::CandidateAttach,
           .owner_present = true,
           .requested_present = true,
           .pre_read_valid = true,
           .post_read_valid = true,
           .retail_postcondition_match = true},
          sequence,
          true,
          true};
}

void TestCameraAssignmentTraceIsCoalescedExactAndPrivate() {
  HookTraceRecorder recorder({"build-camera", "media", "camera-fixture"});
  for (std::uint64_t sequence = 1; sequence <= 3; ++sequence) {
    const auto boundary = recorder.BeginBoundary(MainThread(), sequence);
    recorder.OriginalReturned(boundary);
    recorder.CameraAssignmentObserved(boundary,
                                      UsableCameraEvidence(sequence));
    recorder.EndBoundary(boundary);
  }
  recorder.CameraAssignmentIngressLifecycleSnapshot(
      {.accepted = 3, .drained = 3}, 0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto serialized = recorder.Serialize();
  Check(Count(serialized, "\"record\":\"camera_assignment_edge\"") == 1 &&
            serialized.find("\"camera_assignment_observations\":3") !=
                std::string::npos &&
            serialized.find("\"camera_assignment_observation_records\":1") !=
                std::string::npos,
        "identical camera public states coalesce with exact observation totals");
  Check(serialized.find("\"caller_class\":\"path_a\"") != std::string::npos &&
            serialized.find("\"candidate_kind\":\"candidate_attach\"") !=
                std::string::npos &&
            serialized.find("\"camera_assignment_evidence_complete\":true") !=
                std::string::npos &&
            serialized.find("\"camera_assignment_evidence_clean\":true") !=
                std::string::npos,
        "neutral path/candidate evidence closes complete and clean");
  Check(serialized.find("link_register") == std::string::npos &&
            serialized.find("owner_token") == std::string::npos &&
            serialized.find("camera_token") == std::string::npos &&
            serialized.find("\"address\":") == std::string::npos &&
            serialized.find("\"hash\":") == std::string::npos &&
            serialized.find("0x") == std::string::npos,
        "camera trace excludes raw identity, address, LR, and hash material");
}

void TestCameraAssignmentReasonsCountersAndAbsence() {
  HookTraceRecorder absent({"build-camera-absent", "media", "fixture"});
  CloseEmptyGuestQueue(absent);
  absent.BeginShutdown(0);
  absent.GuestThreadExited(MainThread(), 0);
  const auto absent_serialized = absent.Serialize();
  Check(absent_serialized.find("\"camera_assignment_evidence_complete\":false") !=
            std::string::npos &&
            absent_serialized.find("\"shutdown_clean\":true") !=
                std::string::npos,
        "absent camera evidence leaves generic shutdown clean");

  HookTraceRecorder recorder({"build-camera-bad", "media", "fixture"});
  auto owner = UsableCameraEvidence(0);
  owner.producer_owner_match = false;
  owner.usable = true;
  auto unknown = UsableCameraEvidence(2);
  unknown.observation.caller = thps8::camera_assignment::CallerClass::Unknown;
  unknown.usable = false;
  auto unavailable = UsableCameraEvidence(3);
  unavailable.observation.kind =
      thps8::camera_assignment::CandidateKind::Unavailable;
  unavailable.usable = false;
  auto pre = UsableCameraEvidence(4);
  pre.observation.kind =
      thps8::camera_assignment::CandidateKind::Unavailable;
  pre.observation.pre_read_valid = false;
  pre.observation.post_read_valid = false;
  pre.observation.retail_postcondition_match = false;
  pre.usable = false;
  auto post = UsableCameraEvidence(5);
  post.observation.kind =
      thps8::camera_assignment::CandidateKind::Unavailable;
  post.observation.post_read_valid = false;
  post.observation.retail_postcondition_match = false;
  post.usable = false;
  auto mismatch = UsableCameraEvidence(6);
  mismatch.observation.kind =
      thps8::camera_assignment::CandidateKind::Unavailable;
  mismatch.observation.retail_postcondition_match = false;
  mismatch.usable = false;
  const thps8::camera_assignment::Evidence evidence[] = {
      owner, unknown, unavailable, pre, post, mismatch};
  for (std::size_t index = 0; index < 6; ++index) {
    const auto boundary = recorder.BeginBoundary(MainThread(), index + 1);
    recorder.OriginalReturned(boundary);
    recorder.CameraAssignmentObserved(boundary, evidence[index]);
    if (index == 0) {
      recorder.CameraAssignmentIngressWrongOwnerObserved(
          boundary,
          {.accepted = 8,
           .dropped = 1,
           .rejected_closed = 1,
           .wrong_owner_drains = 1,
           .producer_owner_mismatches = 1,
           .unknown_callers = 1,
           .unavailable_intervals = 4,
           .invalid_pre_reads = 1,
           .invalid_post_reads = 2,
           .retail_postcondition_mismatches = 1,
           .drained = 6},
          1, 0);
    }
    recorder.EndBoundary(boundary);
  }
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto serialized = recorder.Serialize();
  constexpr std::string_view expected[] = {
      "\"producer_owner_mismatch\":1", "\"unknown_caller\":1",
      "\"interval_unavailable\":1", "\"pre_read_unavailable\":1",
      "\"post_read_unavailable\":1", "\"retail_postcondition_mismatch\":1",
      "\"camera_assignment_contract_mismatches\":1",
      "\"camera_assignment_sequence_zero\":1",
      "\"camera_assignment_ingress_accepted\":8",
      "\"camera_assignment_ingress_dropped\":1",
      "\"camera_assignment_ingress_rejected_closed\":1",
      "\"camera_assignment_ingress_wrong_owner_drains\":1",
      "\"camera_assignment_ingress_producer_owner_mismatches\":1",
      "\"camera_assignment_ingress_unknown_callers\":1",
      "\"camera_assignment_ingress_unavailable_intervals\":4",
      "\"camera_assignment_ingress_invalid_pre_reads\":1",
      "\"camera_assignment_ingress_invalid_post_reads\":2",
      "\"camera_assignment_ingress_retail_postcondition_mismatches\":1",
      "\"camera_assignment_ingress_drained\":6",
      "\"camera_assignment_ingress_pending\":2",
      "\"camera_assignment_unbound_owner_rejections\":1",
      "\"camera_assignment_evidence_complete\":false",
      "\"camera_assignment_evidence_clean\":false",
      "\"shutdown_clean\":false"};
  for (const auto value : expected) {
    Check(serialized.find(value) != std::string::npos,
          "camera reasons, counters, and integrity faults are exact");
  }
}

thps8::camera_continuity::Evidence CameraLifecycleEvidence(
    std::uint64_t sequence, std::uint64_t generation,
    thps8::camera_lifecycle::OuterKind kind =
        thps8::camera_lifecycle::OuterKind::Create) {
  using namespace thps8::camera_lifecycle;
  return {.observation = {.kind = kind,
                          .caller = CallerRole::RoleA,
                          .clear_role = kind == OuterKind::Create
                                            ? ClearRole::Unknown
                                            : ClearRole::RoleD,
                          .status = CompositionStatus::Complete,
                          .owner_present = true,
                          .nested_clear_seen = kind != OuterKind::Create,
                          .pre_read_valid = kind != OuterKind::Create,
                          .post_read_valid = true,
                          .post_zero = kind != OuterKind::Assignment,
                          .postcondition_match = true},
          .sequence = sequence,
          .provisional_generation = generation,
          .continuity_valid = true,
          .reason = thps8::camera_continuity::EvidenceReason::ContinuityAvailable,
          .assignment_disposition =
              kind == OuterKind::Assignment
                  ? thps8::camera_continuity::AssignmentDisposition::Available
                  : thps8::camera_continuity::AssignmentDisposition::NotAssignment};
}

void TestCameraLifecycleV21AssignmentDispositionMatrixIsExactAndPrivate() {
  using namespace thps8::camera_lifecycle;
  using thps8::camera_continuity::AssignmentDisposition;
  using thps8::camera_continuity::EvidenceReason;
  HookTraceRecorder recorder({"build-camera-v21-disposition", "media",
                              "fixture"});
  std::uint64_t sequence = 1;
  auto emit = [&](CallerRole caller, AssignmentDisposition disposition,
                  EvidenceReason reason) {
    auto evidence =
        CameraLifecycleEvidence(sequence++, 0, OuterKind::Assignment);
    evidence.observation.caller = caller;
    evidence.assignment_disposition = disposition;
    evidence.reason = reason;
    evidence.continuity_valid =
        disposition == AssignmentDisposition::Available;
    evidence.provisional_generation = evidence.continuity_valid ? 1 : 0;
    const auto boundary = recorder.BeginBoundary(MainThread(), sequence);
    recorder.OriginalReturned(boundary);
    recorder.CameraLifecycleObserved(boundary, evidence);
    recorder.EndBoundary(boundary);
  };
  for (const auto caller : {CallerRole::RoleA, CallerRole::RoleB,
                            CallerRole::RoleC, CallerRole::Unknown})
    emit(caller, AssignmentDisposition::Available,
         EvidenceReason::ContinuityAvailable);
  emit(CallerRole::RoleA, AssignmentDisposition::ProducerOwnerMismatch,
       EvidenceReason::ProducerOwnerMismatch);
  emit(CallerRole::RoleA, AssignmentDisposition::StructuralInvalid,
       EvidenceReason::StructuralInvalid);
  emit(CallerRole::RoleA, AssignmentDisposition::MissingEntry,
       EvidenceReason::ContinuityUnavailable);
  emit(CallerRole::RoleA, AssignmentDisposition::LogicalRetirePending,
       EvidenceReason::ContinuityUnavailable);
  emit(CallerRole::RoleA, AssignmentDisposition::InvalidLogicalRetire,
       EvidenceReason::ContinuityUnavailable);
  emit(CallerRole::RoleA, AssignmentDisposition::InvalidEntry,
       EvidenceReason::ContinuityUnavailable);
  emit(CallerRole::RoleA, AssignmentDisposition::PriorDisagreement,
       EvidenceReason::PriorDisagreement);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"camera_lifecycle_assignment_disposition_count\":11") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_assignment_disposition_contract_mismatches\":0") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_assignment_disposition_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"role_a\":{\"not_assignment\":0,\"available\":1,\"producer_owner_mismatch\":1,\"structural_invalid\":1,\"missing_entry\":1,\"logical_retire_pending\":1,\"invalid_logical_retire\":1,\"invalid_entry\":1,\"prior_disagreement\":1}") !=
                std::string::npos &&
            trace.find("deadbeef") == std::string::npos &&
            trace.find("0x") == std::string::npos,
        "v21 assignment disposition matrix is exact, closed, and pointer-free");

  HookTraceRecorder malformed(
      {"build-camera-v21-disposition-bad", "media", "fixture"});
  auto inconsistent = CameraLifecycleEvidence(1, 1, OuterKind::Assignment);
  inconsistent.assignment_disposition = AssignmentDisposition::MissingEntry;
  const auto boundary = malformed.BeginBoundary(MainThread(), 1);
  malformed.OriginalReturned(boundary);
  malformed.CameraLifecycleObserved(boundary, inconsistent);
  malformed.EndBoundary(boundary);
  const auto malformed_trace = malformed.Serialize();
  Check(malformed_trace.find(
            "\"camera_lifecycle_assignment_disposition_contract_mismatches\":1") !=
            std::string::npos &&
            malformed_trace.find(
                "\"camera_lifecycle_assignment_disposition_equation_valid\":true") !=
                std::string::npos,
        "v21 disposition contract rejects reason/state disagreement without losing census accounting");
}

void TestCameraLifecycleV22PrivateOwnerCohortIsExactAndPrivate() {
  using namespace thps8::camera_lifecycle;
  using thps8::camera_continuity::Counters;
  using thps8::camera_continuity::MissingOwnerTemporal;
  HookTraceRecorder recorder(
      {"build-camera-v22-cohort", "media", "fixture"});
  Counters counters{};
  auto& cohort = counters.private_owner_cohorts;
  const auto first = static_cast<std::size_t>(MissingOwnerTemporal::FirstUnseen);
  const auto repeat =
      static_cast<std::size_t>(MissingOwnerTemporal::RepeatUnseen);
  const auto prior = static_cast<std::size_t>(MissingOwnerTemporal::PriorRoleH);
  const auto unavailable =
      static_cast<std::size_t>(MissingOwnerTemporal::InvalidatedUnavailable);
  cohort.missing_assignments_by_caller_and_temporal[0][first] = 2;
  cohort.missing_assignments_by_caller_and_temporal[0][repeat] = 3;
  cohort.missing_assignments_by_caller_and_temporal[0][prior] = 5;
  cohort.missing_assignments_by_caller_and_temporal[1][first] = 7;
  cohort.missing_assignments_by_caller_and_temporal[1][prior] = 11;
  cohort.missing_assignments_by_caller_and_temporal[2][repeat] = 13;
  cohort.missing_assignments_by_caller_and_temporal[3][unavailable] = 17;
  cohort.missing_assignment_observations = 58;
  cohort.distinct_missing_owners = 9;
  cohort.distinct_missing_owners_by_caller = {4, 3, 2, 0};
  cohort.distinct_role_h_owners = 6;
  cohort.terminal_intersection = 4;
  cohort.terminal_intersection_by_caller = {2, 1, 1, 0};
  cohort.temporal_classification_unavailable = 17;
  cohort.complete = false;
  cohort.invalidations = 1;
  std::uint64_t sequence = 1;
  const auto emit_missing = [&](CallerRole caller, std::uint64_t count) {
    for (std::uint64_t index = 0; index < count; ++index) {
      auto evidence =
          CameraLifecycleEvidence(sequence, 0, OuterKind::Assignment);
      evidence.observation.caller = caller;
      evidence.continuity_valid = false;
      evidence.reason =
          thps8::camera_continuity::EvidenceReason::ContinuityUnavailable;
      evidence.assignment_disposition =
          thps8::camera_continuity::AssignmentDisposition::MissingEntry;
      const auto boundary = recorder.BeginBoundary(MainThread(), sequence++);
      recorder.OriginalReturned(boundary);
      recorder.CameraLifecycleObserved(boundary, evidence);
      recorder.EndBoundary(boundary);
    }
  };
  emit_missing(CallerRole::RoleA, 10);
  emit_missing(CallerRole::RoleB, 18);
  emit_missing(CallerRole::RoleC, 13);
  emit_missing(CallerRole::Unknown, 17);
  recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);

  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"role_a\":{\"first_unseen\":2,\"repeat_unseen\":3,\"prior_role_h\":5,\"invalidated_unavailable\":0}") !=
                std::string::npos &&
            trace.find("\"role_b\":{\"first_unseen\":7,\"repeat_unseen\":0,\"prior_role_h\":11,\"invalidated_unavailable\":0}") !=
                std::string::npos &&
            trace.find("\"role_c\":{\"first_unseen\":0,\"repeat_unseen\":13,\"prior_role_h\":0,\"invalidated_unavailable\":0}") !=
                std::string::npos &&
            trace.find("\"unknown\":{\"first_unseen\":0,\"repeat_unseen\":0,\"prior_role_h\":0,\"invalidated_unavailable\":17}") !=
                std::string::npos &&
            trace.find("\"camera_private_owner_missing_assignment_observations\":58") !=
                std::string::npos &&
            trace.find("\"camera_private_owner_temporal_classified_count\":58") !=
                std::string::npos &&
            trace.find("\"camera_private_owner_missing_entry_disposition_count\":58") !=
                std::string::npos &&
            trace.find("\"camera_private_owner_temporal_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_private_owner_distinct_missing_owners_by_caller\":{\"role_a\":4,\"role_b\":3,\"role_c\":2,\"unknown\":0}") !=
                std::string::npos &&
            trace.find("\"camera_private_owner_terminal_intersection_by_caller\":{\"role_a\":2,\"role_b\":1,\"role_c\":1,\"unknown\":0}") !=
                std::string::npos &&
            trace.find("\"camera_private_owner_bounds_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_private_owner_cohort_evidence_complete\":false") !=
                std::string::npos &&
            trace.find("\"owner\":") == std::string::npos &&
            trace.find("\"address\":") == std::string::npos &&
            trace.find("0x") == std::string::npos,
        "v22 owner cohort is exact, closed, invalidation-aware, and private");
}

void TestCameraLifecycleV22PrivateOwnerCohortRejectsBrokenEquationsAndBounds() {
  {
    thps8::camera_continuity::Counters counters{};
    auto& cohort = counters.private_owner_cohorts;
    cohort.missing_assignments_by_caller_and_temporal[0][0] = 2;
    cohort.missing_assignment_observations = 3;
    HookTraceRecorder recorder(
        {"build-camera-v22-cohort-equation-invalid", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    const auto trace = recorder.Serialize();
    Check(trace.find("\"camera_private_owner_temporal_equation_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_private_owner_bounds_valid\":true") !=
                  std::string::npos &&
              trace.find("\"camera_private_owner_cohort_evidence_complete\":false") !=
                  std::string::npos,
          "v22 cohort independently fails closed on temporal accounting loss");
  }
  {
    thps8::camera_continuity::Counters counters{};
    auto& cohort = counters.private_owner_cohorts;
    cohort.distinct_missing_owners = 1;
    cohort.distinct_missing_owners_by_caller[0] = 2;
    cohort.distinct_role_h_owners = 1;
    cohort.terminal_intersection = 2;
    cohort.terminal_intersection_by_caller[0] = 2;
    HookTraceRecorder recorder(
        {"build-camera-v22-cohort-bounds-invalid", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    const auto trace = recorder.Serialize();
    Check(trace.find("\"camera_private_owner_temporal_equation_valid\":true") !=
                  std::string::npos &&
              trace.find("\"camera_private_owner_bounds_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_private_owner_cohort_evidence_complete\":false") !=
                  std::string::npos,
          "v22 cohort independently fails closed on impossible set bounds");
  }
}

void TestCameraLifecycleV22PrivateOwnerCohortSurvivesRecordCaps() {
  using namespace thps8::camera_lifecycle;
  using thps8::camera_continuity::AssignmentDisposition;
  using thps8::camera_continuity::Counters;
  using thps8::camera_continuity::EvidenceReason;
  HookTraceRecorder recorder(
      {"build-camera-v22-cohort-cap", "media", "fixture"},
      {.cadence_window_boundaries = 120,
       .max_observation_records = 1,
       .max_camera_lifecycle_spans = 1,
       .max_camera_lifecycle_critical_records = 1});
  const auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  for (std::uint64_t sequence = 1; sequence <= 2000; ++sequence) {
    auto evidence = CameraLifecycleEvidence(sequence, 0, OuterKind::Assignment);
    evidence.continuity_valid = false;
    evidence.reason = EvidenceReason::ContinuityUnavailable;
    evidence.assignment_disposition = AssignmentDisposition::MissingEntry;
    recorder.CameraLifecycleObserved(boundary, evidence);
  }
  recorder.EndBoundary(boundary);
  Counters counters{};
  counters.accepted = counters.drained = 2000;
  auto& cohort = counters.private_owner_cohorts;
  cohort.missing_assignments_by_caller_and_temporal[0][0] = 1;
  cohort.missing_assignments_by_caller_and_temporal[0][1] = 1999;
  cohort.missing_assignment_observations = 2000;
  cohort.distinct_missing_owners = 1;
  cohort.distinct_missing_owners_by_caller[0] = 1;
  recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"camera_lifecycle_assignment_disposition_count\":2000") !=
                std::string::npos &&
            trace.find("\"camera_private_owner_missing_assignment_observations\":2000") !=
                std::string::npos &&
            trace.find("\"role_a\":{\"first_unseen\":1,\"repeat_unseen\":1999,\"prior_role_h\":0,\"invalidated_unavailable\":0}") !=
                std::string::npos &&
            trace.find("\"camera_private_owner_temporal_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_private_owner_bounds_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_critical_record_cap_losses\":0") !=
                std::string::npos,
        "v22 cohort census remains exact after lifecycle record caps saturate");
}

void TestCameraLifecycleV23RegistryProducerCensusIsExactAndPrivate() {
  using thps8::camera_continuity::Counters;
  using thps8::camera_continuity::RegistryProducerCorrelationCounters;
  HookTraceRecorder recorder(
      {"build-camera-v23-registry-producer", "media", "fixture"});
  Counters counters{};
  counters.prebind_buffer = {.observed = 7, .retained = 7, .drained = 7};
  auto& census = counters.registry_producer_correlation;
  for (std::size_t caller = 0;
       caller < census.registry_observations_by_caller_and_disposition.size();
       ++caller) {
    census.registry_observations_by_caller_and_disposition[caller][0] =
        10 + caller;
    census.registry_observations += 10 + caller;
  }
  census.distinct_registry_owners_by_caller = {10, 11, 12, 13, 14};
  census.distinct_missing_owners_by_assignment_caller = {6, 7, 8, 9};
  census.terminal_intersection_by_registry_and_assignment_caller = {{
      {{1, 2, 3, 4}},
      {{5, 6, 7, 1}},
      {{2, 3, 4, 5}},
      {{6, 7, 1, 2}},
      {{3, 4, 5, 6}},
  }};
  std::uint64_t sequence = 1;
  for (std::size_t caller = 0; caller < 4; ++caller) {
    for (std::uint64_t index = 0;
         index < census.distinct_missing_owners_by_assignment_caller[caller];
         ++index) {
      auto evidence = CameraLifecycleEvidence(
          sequence, 0, thps8::camera_lifecycle::OuterKind::Assignment);
      evidence.observation.caller =
          static_cast<thps8::camera_lifecycle::CallerRole>(caller);
      evidence.continuity_valid = false;
      evidence.reason =
          thps8::camera_continuity::EvidenceReason::ContinuityUnavailable;
      evidence.assignment_disposition =
          thps8::camera_continuity::AssignmentDisposition::MissingEntry;
      const auto boundary = recorder.BeginBoundary(MainThread(), sequence++);
      recorder.OriginalReturned(boundary);
      recorder.CameraLifecycleObserved(boundary, evidence);
      recorder.EndBoundary(boundary);
    }
  }
  recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);

  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"canonical_create\":{\"available\":10,\"producer_mismatch\":0,\"unknown_caller\":0,\"descriptor_missing\":0,\"owner_unreadable\":0,\"owner_null\":0,\"census_unavailable\":0}") !=
                std::string::npos &&
            trace.find("\"setup_primary\":{\"available\":11,\"producer_mismatch\":0,\"unknown_caller\":0,\"descriptor_missing\":0,\"owner_unreadable\":0,\"owner_null\":0,\"census_unavailable\":0}") !=
                std::string::npos &&
            trace.find("\"setup_secondary\":{\"available\":12,\"producer_mismatch\":0,\"unknown_caller\":0,\"descriptor_missing\":0,\"owner_unreadable\":0,\"owner_null\":0,\"census_unavailable\":0}") !=
                std::string::npos &&
            trace.find("\"config\":{\"available\":13,\"producer_mismatch\":0,\"unknown_caller\":0,\"descriptor_missing\":0,\"owner_unreadable\":0,\"owner_null\":0,\"census_unavailable\":0}") !=
                std::string::npos &&
            trace.find("\"unknown\":{\"available\":14,\"producer_mismatch\":0,\"unknown_caller\":0,\"descriptor_missing\":0,\"owner_unreadable\":0,\"owner_null\":0,\"census_unavailable\":0}") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_observations\":60") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_classified_count\":60") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_observation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_nonavailable_count\":0") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_all_observations_available\":true") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_distinct_registry_owners_by_caller\":{\"canonical_create\":10,\"setup_primary\":11,\"setup_secondary\":12,\"config\":13,\"unknown\":14}") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_distinct_missing_owners_by_assignment_caller\":{\"role_a\":6,\"role_b\":7,\"role_c\":8,\"unknown\":9}") !=
                std::string::npos &&
            trace.find("\"canonical_create\":{\"role_a\":1,\"role_b\":2,\"role_c\":3,\"unknown\":4}") !=
                std::string::npos &&
            trace.find("\"setup_primary\":{\"role_a\":5,\"role_b\":6,\"role_c\":7,\"unknown\":1}") !=
                std::string::npos &&
            trace.find("\"setup_secondary\":{\"role_a\":2,\"role_b\":3,\"role_c\":4,\"unknown\":5}") !=
                std::string::npos &&
            trace.find("\"config\":{\"role_a\":6,\"role_b\":7,\"role_c\":1,\"unknown\":2}") !=
                std::string::npos &&
            trace.find("\"unknown\":{\"role_a\":3,\"role_b\":4,\"role_c\":5,\"unknown\":6}") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_bounds_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"owner\":") == std::string::npos &&
            trace.find("\"address\":") == std::string::npos &&
            trace.find("0x") == std::string::npos,
        "v23 registry-producer census is exact, closed, complete, and pointer-free");
  static_assert(RegistryProducerCorrelationCounters::kRegistryCallerCount == 5);
  static_assert(RegistryProducerCorrelationCounters::kDispositionCount == 7);
  static_assert(RegistryProducerCorrelationCounters::kAssignmentCallerCount == 4);
}

void TestCameraLifecycleV23RegistryProducerRejectsBrokenIntegrity() {
  using thps8::camera_continuity::Counters;
  {
    Counters counters{};
    auto& census = counters.registry_producer_correlation;
    census.registry_observations_by_caller_and_disposition[0][0] = 1;
    census.registry_observations = 2;
    HookTraceRecorder recorder(
        {"build-camera-v23-registry-equation", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    const auto trace = recorder.Serialize();
    Check(trace.find("\"camera_registry_producer_observation_equation_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_bounds_valid\":true") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_evidence_complete\":false") !=
                  std::string::npos,
          "v23 registry census independently rejects a broken observation equation");
  }
  {
    Counters counters{};
    auto& census = counters.registry_producer_correlation;
    census.registry_observations_by_caller_and_disposition[0][0] = 1;
    census.registry_observations = 1;
    census.distinct_registry_owners_by_caller[0] = 1;
    census.distinct_missing_owners_by_assignment_caller[0] = 1;
    census.terminal_intersection_by_registry_and_assignment_caller[0][0] = 2;
    HookTraceRecorder recorder(
        {"build-camera-v23-registry-bounds", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    const auto trace = recorder.Serialize();
    Check(trace.find("\"camera_registry_producer_observation_equation_valid\":true") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_bounds_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_evidence_complete\":false") !=
                  std::string::npos,
          "v23 registry census independently rejects impossible intersection bounds");
  }
  {
    Counters counters{};
    auto& census = counters.registry_producer_correlation;
    census.registry_observations_by_caller_and_disposition[0][0] = 1;
    census.registry_observations = 1;
    census.distinct_registry_owners_by_caller[0] = 2;
    HookTraceRecorder recorder(
        {"build-camera-v23-registry-owner-marginal", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    const auto trace = recorder.Serialize();
    Check(trace.find("\"camera_registry_producer_observation_equation_valid\":true") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_bounds_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_evidence_complete\":false") !=
                  std::string::npos,
          "v23 registry census rejects more distinct registry owners than available observations");
  }
  {
    Counters counters{};
    auto& census = counters.registry_producer_correlation;
    census.registry_observations_by_caller_and_disposition[0][0] = 1;
    census.registry_observations = 1;
    census.distinct_missing_owners_by_assignment_caller[0] = 2;
    HookTraceRecorder recorder(
        {"build-camera-v23-missing-owner-marginal", "media", "fixture"});
    auto evidence = CameraLifecycleEvidence(
        1, 0, thps8::camera_lifecycle::OuterKind::Assignment);
    evidence.continuity_valid = false;
    evidence.reason =
        thps8::camera_continuity::EvidenceReason::ContinuityUnavailable;
    evidence.assignment_disposition =
        thps8::camera_continuity::AssignmentDisposition::MissingEntry;
    const auto boundary = recorder.BeginBoundary(MainThread(), 1);
    recorder.OriginalReturned(boundary);
    recorder.CameraLifecycleObserved(boundary, evidence);
    recorder.EndBoundary(boundary);
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    const auto trace = recorder.Serialize();
    Check(trace.find("\"camera_lifecycle_assignment_disposition_count\":1") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_observation_equation_valid\":true") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_bounds_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_evidence_complete\":false") !=
                  std::string::npos,
          "v23 registry census rejects more distinct missing owners than missing-entry observations");
  }
  {
    Counters counters{};
    auto& census = counters.registry_producer_correlation;
    census.registry_observations_by_caller_and_disposition[0][0] = 65;
    census.registry_observations = 65;
    census.distinct_registry_owners_by_caller[0] = 65;
    HookTraceRecorder recorder(
        {"build-camera-v23-registry-owner-capacity", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    const auto trace = recorder.Serialize();
    Check(trace.find("\"camera_registry_producer_observation_equation_valid\":true") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_all_observations_available\":true") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_bounds_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_evidence_complete\":false") !=
                  std::string::npos,
          "v23 registry census rejects 65 distinct registry owners despite a sufficient available marginal");
  }
  {
    Counters counters{};
    auto& census = counters.registry_producer_correlation;
    census.registry_observations_by_caller_and_disposition[0][0] = 1;
    census.registry_observations = 1;
    census.distinct_missing_owners_by_assignment_caller[0] = 65;
    HookTraceRecorder recorder(
        {"build-camera-v23-missing-owner-capacity", "media", "fixture"});
    for (std::uint64_t sequence = 1; sequence <= 65; ++sequence) {
      auto evidence = CameraLifecycleEvidence(
          sequence, 0, thps8::camera_lifecycle::OuterKind::Assignment);
      evidence.continuity_valid = false;
      evidence.reason =
          thps8::camera_continuity::EvidenceReason::ContinuityUnavailable;
      evidence.assignment_disposition =
          thps8::camera_continuity::AssignmentDisposition::MissingEntry;
      const auto boundary = recorder.BeginBoundary(MainThread(), sequence);
      recorder.OriginalReturned(boundary);
      recorder.CameraLifecycleObserved(boundary, evidence);
      recorder.EndBoundary(boundary);
    }
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    const auto trace = recorder.Serialize();
    Check(trace.find("\"camera_lifecycle_assignment_disposition_count\":65") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_observation_equation_valid\":true") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_all_observations_available\":true") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_bounds_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_evidence_complete\":false") !=
                  std::string::npos,
          "v23 registry census rejects 65 distinct missing owners despite a sufficient missing-entry marginal");
  }
}

void TestCameraLifecycleV23RegistryProducerCannotFalseComplete() {
  using thps8::camera_continuity::Counters;
  const auto check_fault = [](std::uint64_t overflows,
                              std::uint64_t invalidations,
                              std::uint64_t unavailable, bool complete,
                              const char* message) {
    Counters counters{};
    auto& census = counters.registry_producer_correlation;
    census.registry_observations_by_caller_and_disposition[0][0] = 1;
    census.registry_observations = 1;
    census.owner_set_overflows = overflows;
    census.invalidations = invalidations;
    census.unavailable = unavailable;
    census.complete = complete;
    HookTraceRecorder recorder(
        {"build-camera-v23-registry-fault", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    Check(recorder.Serialize().find(
              "\"camera_registry_producer_evidence_complete\":false") !=
              std::string::npos,
          message);
  };
  check_fault(1, 0, 0, true,
              "v23 registry census overflow prevents false completeness");
  check_fault(0, 1, 0, true,
              "v23 registry census invalidation prevents false completeness");
  check_fault(0, 0, 1, true,
              "v23 registry census unavailability prevents false completeness");
  check_fault(0, 0, 0, false,
              "v23 registry incomplete flag prevents false completeness");
  {
    Counters counters{};
    auto& census = counters.registry_producer_correlation;
    census.registry_observations_by_caller_and_disposition[0][1] = 1;
    census.registry_observations = 1;
    HookTraceRecorder recorder(
        {"build-camera-v23-registry-nonavailable", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    const auto trace = recorder.Serialize();
    Check(trace.find("\"camera_registry_producer_nonavailable_count\":1") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_all_observations_available\":false") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_observation_equation_valid\":true") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_bounds_valid\":true") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_census_complete\":true") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_invalidations\":0") !=
                  std::string::npos &&
              trace.find("\"camera_registry_producer_evidence_complete\":false") !=
                  std::string::npos,
          "v23 nonavailable observations prevent false completeness even when the census is otherwise clean");
  }
}

void TestCameraLifecycleV23RegistryProducerSurvivesRecordCaps() {
  using thps8::camera_continuity::Counters;
  HookTraceRecorder recorder(
      {"build-camera-v23-registry-cap", "media", "fixture"},
      {.cadence_window_boundaries = 1,
       .max_observation_records = 1,
       .max_camera_lifecycle_spans = 1,
       .max_camera_lifecycle_critical_records = 1});
  for (std::uint64_t sequence = 1; sequence <= 2000; ++sequence) {
    const auto boundary = recorder.BeginBoundary(MainThread(), sequence);
    recorder.OriginalReturned(boundary);
    recorder.CameraLifecycleObserved(
        boundary,
        CameraLifecycleEvidence(
            sequence, 1,
            thps8::camera_lifecycle::OuterKind::Assignment));
    recorder.EndBoundary(boundary);
  }
  Counters counters{};
  counters.prebind_buffer = {.observed = 7, .retained = 7, .drained = 7};
  auto& census = counters.registry_producer_correlation;
  census.registry_observations_by_caller_and_disposition[0][0] = 2000;
  census.registry_observations = 2000;
  census.distinct_registry_owners_by_caller[0] = 1;
  recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"camera_registry_producer_observations\":2000") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_classified_count\":2000") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_observation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_bounds_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_registry_producer_evidence_complete\":true") !=
                std::string::npos,
        "v23 registry-producer counters remain exact after record caps saturate");
}

void TestCameraLifecycleV24RegistryPrebindBufferIsExactAndComplete() {
  using thps8::camera_continuity::Counters;
  HookTraceRecorder recorder(
      {"build-camera-v24-registry-prebind", "media", "fixture"});
  Counters counters{};
  auto& prebind = counters.prebind_buffer;
  prebind.observed = 7;
  prebind.retained = 7;
  prebind.drained = 7;
  recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);

  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"camera_registry_prebind_observed\":7") !=
                std::string::npos &&
            trace.find("\"camera_registry_prebind_retained\":7") !=
                std::string::npos &&
            trace.find("\"camera_registry_prebind_drained\":7") !=
                std::string::npos &&
            trace.find("\"camera_registry_prebind_lost\":0") !=
                std::string::npos &&
            trace.find("\"camera_registry_prebind_pending\":0") !=
                std::string::npos &&
            trace.find("\"camera_registry_prebind_overflows\":0") !=
                std::string::npos &&
            trace.find("\"camera_registry_prebind_integrity\":true") !=
                std::string::npos &&
            trace.find("\"camera_registry_prebind_observation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_registry_prebind_retention_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_registry_prebind_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"owner\":") == std::string::npos &&
            trace.find("\"address\":") == std::string::npos &&
            trace.find("0x") == std::string::npos,
        "v24 fully drained prebind accounting is exact, complete, and private");
}

void TestCameraLifecycleV24RegistryPrebindCannotFalseComplete() {
  using thps8::camera_continuity::Counters;
  const auto check_incomplete = [](const Counters& counters,
                                   const char* expected,
                                   const char* message) {
    HookTraceRecorder recorder(
        {"build-camera-v24-registry-prebind-fault", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    const auto trace = recorder.Serialize();
    Check(trace.find(expected) != std::string::npos &&
              trace.find("\"camera_registry_prebind_evidence_complete\":false") !=
                  std::string::npos,
          message);
  };
  {
    Counters counters{};
    counters.prebind_buffer =
        {.observed = 1, .retained = 1, .pending = 1};
    check_incomplete(
        counters, "\"camera_registry_prebind_pending\":1",
        "v24 pending prebind evidence prevents false completeness");
  }
  {
    Counters counters{};
    counters.prebind_buffer = {.observed = 1, .lost = 1};
    check_incomplete(counters, "\"camera_registry_prebind_lost\":1",
                     "v24 lost prebind evidence prevents false completeness");
  }
  {
    Counters counters{};
    counters.prebind_buffer =
        {.observed = 1, .lost = 1, .overflow = 1};
    check_incomplete(
        counters, "\"camera_registry_prebind_overflows\":1",
        "v24 prebind overflow prevents false completeness");
  }
  {
    Counters counters{};
    counters.prebind_buffer =
        {.observed = 1, .retained = 1, .drained = 1, .integrity = false};
    check_incomplete(
        counters, "\"camera_registry_prebind_integrity\":false",
        "v24 prebind integrity failure prevents false completeness");
  }
  {
    Counters counters{};
    counters.prebind_buffer = {.observed = 2, .retained = 1, .drained = 1};
    check_incomplete(
        counters,
        "\"camera_registry_prebind_observation_equation_valid\":false",
        "v24 prebind observation equation prevents false completeness");
  }
  {
    Counters counters{};
    counters.prebind_buffer = {.observed = 1, .retained = 2, .drained = 1};
    check_incomplete(
        counters,
        "\"camera_registry_prebind_retention_equation_valid\":false",
        "v24 prebind retention equation prevents false completeness");
  }
}

void TestCameraLifecycleV25ConfigBootstrapIsExactCompleteAndPrivate() {
  using thps8::camera_continuity::Counters;
  HookTraceRecorder recorder(
      {"build-camera-v25-config-bootstrap", "media", "fixture"});
  Counters counters{};
  counters.config_bootstrap = {
      .candidates_observed = 4,
      .candidates_eligible = 3,
      .candidates_rejected = 1,
      .candidates_retained = 2,
      .candidates_consumed = 1,
      .candidate_duplicates = 1,
      .bootstrap_admissions = 1,
      .bootstrap_assignment_available = 1,
      .candidates_unmatched = 1,
      .config_generations = 1,
      .logical_retire_closures = 1,
      .physical_removal_closures = 1};
  recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);

  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"camera_config_bootstrap_candidates_observed\":4") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_candidates_eligible\":3") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_candidates_rejected\":1") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_candidates_retained\":2") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_candidates_consumed\":1") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_candidate_duplicates\":1") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_admissions\":1") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_assignment_available\":1") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_config_generations\":1") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_logical_retire_closures\":1") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_physical_removal_closures\":1") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_terminal_config_losses\":0") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_active_removal_losses\":0") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_outstanding_generations\":0") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_terminal_unmatched\":1") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_closed_rejections\":0") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_observation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_retention_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_ordered_contract_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_closure_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_closure_order_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"owner\":") == std::string::npos &&
            trace.find("\"address\":") == std::string::npos &&
            trace.find("0x") == std::string::npos,
        "v25 bootstrap accounting is exact, unmatched terminal valid, and private");
}

void TestCameraLifecycleV25ConfigBootstrapRejectsBrokenEquations() {
  using thps8::camera_continuity::Counters;
  const auto serialize = [](const Counters& counters) {
    HookTraceRecorder recorder(
        {"build-camera-v25-config-bootstrap-equation", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    return recorder.Serialize();
  };
  {
    Counters counters{};
    counters.config_bootstrap = {.candidates_observed = 2,
                                 .candidates_eligible = 2,
                                 .candidates_rejected = 1};
    const auto trace = serialize(counters);
    Check(trace.find("\"camera_config_bootstrap_observation_equation_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_config_bootstrap_evidence_complete\":false") !=
                  std::string::npos,
          "v25 bootstrap rejects a broken observed disposition equation");
  }
  {
    Counters counters{};
    counters.config_bootstrap = {.candidates_observed = 2,
                                 .candidates_eligible = 2,
                                 .candidates_retained = 1,
                                 .candidate_duplicates = 0};
    const auto trace = serialize(counters);
    Check(trace.find("\"camera_config_bootstrap_retention_equation_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_config_bootstrap_evidence_complete\":false") !=
                  std::string::npos,
          "v25 bootstrap rejects a broken eligible/retained/duplicate equation");
  }
  {
    Counters counters{};
    counters.config_bootstrap = {.candidates_observed = 1,
                                 .candidates_eligible = 1,
                                 .candidates_retained = 1,
                                 .candidates_consumed = 2};
    const auto trace = serialize(counters);
    Check(trace.find("\"camera_config_bootstrap_retention_equation_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_config_bootstrap_evidence_complete\":false") !=
                  std::string::npos,
          "v25 bootstrap rejects consumed candidates beyond retention");
  }
}

void TestCameraLifecycleV25ConfigBootstrapFaultsCannotFalseComplete() {
  using thps8::camera_continuity::Counters;
  const auto base = [] {
    Counters counters{};
    counters.config_bootstrap = {
        .candidates_observed = 1, .candidates_eligible = 1,
        .candidates_retained = 1, .candidates_consumed = 1,
        .bootstrap_admissions = 1, .bootstrap_assignment_available = 1,
        .config_generations = 1, .physical_removal_closures = 1};
    return counters;
  };
  const auto check_fault = [](const Counters& counters, const char* expected,
                              const char* message) {
    HookTraceRecorder recorder(
        {"build-camera-v25-config-bootstrap-fault", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    const auto trace = recorder.Serialize();
    Check(trace.find(expected) != std::string::npos &&
              trace.find("\"camera_config_bootstrap_evidence_complete\":false") !=
                  std::string::npos,
          message);
  };
  {
    auto counters = base();
    counters.config_bootstrap.candidate_losses = 1;
    check_fault(counters, "\"camera_config_bootstrap_candidate_losses\":1",
                "v25 bootstrap loss prevents false completeness");
  }
  {
    auto counters = base();
    counters.config_bootstrap.candidate_overflows = 1;
    check_fault(counters, "\"camera_config_bootstrap_candidate_overflows\":1",
                "v25 bootstrap overflow prevents false completeness");
  }
  {
    auto counters = base();
    counters.config_bootstrap.candidate_invalidations = 1;
    check_fault(counters,
                "\"camera_config_bootstrap_candidate_invalidations\":1",
                "v25 bootstrap invalidation prevents false completeness");
  }
  {
    auto counters = base();
    counters.config_bootstrap.canonical_bootstrap_collisions = 1;
    check_fault(counters, "\"camera_config_bootstrap_canonical_collisions\":1",
                "v25 bootstrap collision prevents false completeness");
  }
  {
    auto counters = base();
    counters.config_bootstrap.bootstrap_assignment_available = 0;
    check_fault(counters,
                "\"camera_config_bootstrap_ordered_contract_valid\":false",
                "v25 bootstrap ordered mismatch prevents false completeness");
  }
  {
    auto counters = base();
    counters.config_bootstrap.physical_removal_closures = 0;
    counters.config_bootstrap.terminal_config_losses = 1;
    check_fault(counters,
                "\"camera_config_bootstrap_terminal_config_losses\":1",
                "v25 terminal config loss prevents false completeness");
  }
  {
    auto counters = base();
    counters.config_bootstrap.physical_removal_closures = 0;
    counters.config_bootstrap.terminal_config_losses = 1;
    counters.config_bootstrap.active_removal_losses = 1;
    check_fault(counters,
                "\"camera_config_bootstrap_active_removal_losses\":1",
                "v25 active-removal loss prevents false completeness");
  }
  {
    auto counters = base();
    counters.config_bootstrap.closed_rejections = 1;
    check_fault(counters, "\"camera_config_bootstrap_closed_rejections\":1",
                "v25 closed ingress rejection prevents false completeness");
  }
}

void TestCameraLifecycleV25ConfigBootstrapPendingAndClosureAreExplicit() {
  using thps8::camera_continuity::Counters;
  const auto serialize = [](const Counters& counters) {
    HookTraceRecorder recorder(
        {"build-camera-v25-config-bootstrap-terminal", "media", "fixture"});
    recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
    return recorder.Serialize();
  };
  {
    Counters counters{};
    counters.config_bootstrap = {
        .candidates_observed = 2, .candidates_eligible = 2,
        .candidates_retained = 2, .candidates_pending = 1,
        .candidates_consumed = 1, .bootstrap_admissions = 1,
        .bootstrap_assignment_available = 1, .config_generations = 1,
        .physical_removal_closures = 1};
    const auto trace = serialize(counters);
    Check(trace.find("\"camera_config_bootstrap_candidates_pending\":1") !=
                  std::string::npos &&
              trace.find("\"camera_config_bootstrap_retention_equation_valid\":true") !=
                  std::string::npos &&
              trace.find("\"camera_config_bootstrap_evidence_complete\":false") !=
                  std::string::npos,
          "v25 pending bootstrap evidence is validly accounted but incomplete");
  }
  {
    Counters counters{};
    counters.config_bootstrap = {
        .candidates_observed = 1, .candidates_eligible = 1,
        .candidates_retained = 1, .candidates_consumed = 1,
        .bootstrap_admissions = 1, .bootstrap_assignment_available = 1,
        .config_generations = 1};
    const auto trace = serialize(counters);
    Check(trace.find("\"camera_config_bootstrap_outstanding_generations\":1") !=
                  std::string::npos &&
              trace.find("\"camera_config_bootstrap_evidence_complete\":false") !=
                  std::string::npos,
          "v25 an admitted but unclosed generation remains explicitly outstanding");
  }
  {
    Counters counters{};
    counters.config_bootstrap = {
        .candidates_observed = 1, .candidates_eligible = 1,
        .candidates_retained = 1, .candidates_consumed = 1,
        .bootstrap_admissions = 1, .bootstrap_assignment_available = 1,
        .config_generations = 1, .logical_retire_closures = 2,
        .physical_removal_closures = 2};
    const auto trace = serialize(counters);
    Check(trace.find("\"camera_config_bootstrap_closure_equation_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_config_bootstrap_closure_order_valid\":false") !=
                  std::string::npos &&
              trace.find("\"camera_config_bootstrap_evidence_complete\":false") !=
                  std::string::npos,
          "v25 bootstrap rejects closure counts beyond admitted generations");
  }
}

std::string SerializeCameraConfigLossCensus(
    const thps8::camera_continuity::Counters& counters,
    bool terminal = true) {
  HookTraceRecorder recorder(
      {"build-camera-v27-config-loss", "media", "fixture"});
  recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
  if (terminal) recorder.BeginShutdown(0);
  return recorder.Serialize();
}

thps8::camera_continuity::Counters CompleteCameraConfigLossCensus() {
  using thps8::camera_continuity::ConfigCandidateLossCause;
  using thps8::camera_continuity::ConfigCandidateLossWitness;
  using thps8::camera_lifecycle::CallerRole;
  thps8::camera_continuity::Counters counters{};
  auto& census = counters.config_bootstrap;
  const auto role_h = static_cast<std::size_t>(
      ConfigCandidateLossCause::StandaloneRoleH);
  const auto role_j = static_cast<std::size_t>(
      ConfigCandidateLossCause::StandaloneRoleJ);
  const auto invalid = static_cast<std::size_t>(
      ConfigCandidateLossWitness::StructuralInvalid);
  const auto role_a = static_cast<std::size_t>(CallerRole::RoleA);
  const auto role_b = static_cast<std::size_t>(CallerRole::RoleB);
  census.candidate_losses = 3;
  census.loss_by_cause[role_h] = 2;
  census.loss_by_cause[role_j] = 1;
  census.loss_by_cause_and_witness[role_h][invalid] = 2;
  census.loss_by_cause_and_witness[role_j][invalid] = 1;
  census.lost_candidate_correlations = 3;
  census.lost_candidate_correlations_by_cause_and_assignment_caller
      [role_h][role_a] = 1;
  census.lost_candidate_correlations_by_cause_and_assignment_caller
      [role_h][role_b] = 1;
  census.lost_candidate_correlations_by_cause_and_assignment_caller
      [role_j][role_a] = 1;
  census.loss_to_assignment_distance_min = 5;
  census.loss_to_assignment_distance_max = 12;
  census.loss_to_assignment_distance_sum = 25;
  census.ingress_closed = true;
  return counters;
}

void TestCameraLifecycleV27ConfigLossCensusReproducesThreeCandidateLoss() {
  const auto trace =
      SerializeCameraConfigLossCensus(CompleteCameraConfigLossCensus());
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"camera_config_loss_census_by_cause\":{\"standalone_role_h\":2,\"standalone_role_j\":1") !=
                std::string::npos &&
            trace.find("\"standalone_role_h\":{\"exact_role_specific_shape\":0,\"structural_invalid\":2") !=
                std::string::npos &&
            trace.find("\"standalone_role_j\":{\"exact_role_specific_shape\":0,\"structural_invalid\":1") !=
                std::string::npos &&
            trace.find("\"standalone_role_h\":{\"role_a\":1,\"role_b\":1,\"role_c\":0,\"unknown\":0}") !=
                std::string::npos &&
            trace.find("\"standalone_role_j\":{\"role_a\":1,\"role_b\":0,\"role_c\":0,\"unknown\":0}") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_classified_losses\":3") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_witness_classified_losses\":3") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_later_assignment_correlations\":3") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_distance_min\":5") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_distance_max\":12") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_distance_sum\":25") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_loss_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_witness_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_correlation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_bounds_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_observed_strict_order_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_terminal_accounting_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_terminal_cohort_complete\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_evidence_complete\":true") !=
                std::string::npos,
        "v26 exactly reproduces three RoleH/RoleJ losses, their witnesses, and strictly-later assignments");
  Check(trace.find("\"owner_token\":") == std::string::npos &&
            trace.find("\"private_owner\":") == std::string::npos &&
            trace.find("\"owner\":") == std::string::npos &&
            trace.find("\"address\":") == std::string::npos &&
            trace.find("0x") == std::string::npos,
        "v26 config-loss census remains pointer-free and private");
}

void TestCameraLifecycleV27ConfigLossCensusCannotFalseComplete() {
  using thps8::camera_continuity::ConfigCandidateLossCause;
  using thps8::camera_continuity::ConfigCandidateLossWitness;
  using thps8::camera_lifecycle::CallerRole;
  const auto role_h = static_cast<std::size_t>(
      ConfigCandidateLossCause::StandaloneRoleH);
  const auto invalid = static_cast<std::size_t>(
      ConfigCandidateLossWitness::StructuralInvalid);
  const auto role_a = static_cast<std::size_t>(CallerRole::RoleA);
  const auto base = [&] {
    thps8::camera_continuity::Counters counters{};
    auto& census = counters.config_bootstrap;
    census.candidate_losses = 1;
    census.loss_by_cause[role_h] = 1;
    census.loss_by_cause_and_witness[role_h][invalid] = 1;
    census.lost_candidate_correlations = 1;
    census.lost_candidate_correlations_by_cause_and_assignment_caller
        [role_h][role_a] = 1;
    census.loss_to_assignment_distance_min = 4;
    census.loss_to_assignment_distance_max = 4;
    census.loss_to_assignment_distance_sum = 4;
    census.ingress_closed = true;
    return counters;
  };
  const auto check_fault = [](const auto& counters, const char* expected,
                              const char* message) {
    const auto trace = SerializeCameraConfigLossCensus(counters);
    Check(trace.find(expected) != std::string::npos &&
              trace.find("\"camera_config_loss_census_evidence_complete\":false") !=
                  std::string::npos,
          message);
  };
  {
    auto counters = base();
    counters.config_bootstrap.candidate_losses = 2;
    counters.config_bootstrap.lost_candidate_unresolved_terminal = 1;
    check_fault(counters,
                "\"camera_config_loss_census_loss_equation_valid\":false",
                "v26 rejects a broken loss classification equation");
  }
  {
    auto counters = base();
    counters.config_bootstrap.loss_by_cause_and_witness[role_h][invalid] = 0;
    check_fault(counters,
                "\"camera_config_loss_census_witness_equation_valid\":false",
                "v26 rejects a broken cause/witness matrix equation");
  }
  {
    auto counters = base();
    counters.config_bootstrap.lost_candidate_correlations = 0;
    counters.config_bootstrap.lost_candidate_unresolved_terminal = 1;
    counters.config_bootstrap.loss_to_assignment_distance_min = 0;
    counters.config_bootstrap.loss_to_assignment_distance_max = 0;
    counters.config_bootstrap.loss_to_assignment_distance_sum = 0;
    check_fault(
        counters,
        "\"camera_config_loss_census_correlation_equation_valid\":false",
        "v26 rejects a broken cause/caller correlation equation");
  }
  {
    auto counters = base();
    counters.config_bootstrap.lost_candidate_correlations = 2;
    counters.config_bootstrap
        .lost_candidate_correlations_by_cause_and_assignment_caller
            [role_h][role_a] = 2;
    counters.config_bootstrap.loss_to_assignment_distance_min = 1;
    counters.config_bootstrap.loss_to_assignment_distance_max = 1;
    counters.config_bootstrap.loss_to_assignment_distance_sum = 2;
    check_fault(counters, "\"camera_config_loss_census_bounds_valid\":false",
                "v26 rejects correlations beyond their loss row and total");
  }
  {
    auto counters = base();
    counters.config_bootstrap.loss_to_assignment_distance_min = 0;
    check_fault(counters, "\"camera_config_loss_census_bounds_valid\":false",
                "v26 requires every correlated assignment distance to be strictly positive");
  }
  {
    auto counters = base();
    counters.config_bootstrap.lost_candidate_correlations = 0;
    counters.config_bootstrap
        .lost_candidate_correlations_by_cause_and_assignment_caller
            [role_h][role_a] = 0;
    counters.config_bootstrap.loss_to_assignment_distance_min = 0;
    counters.config_bootstrap.loss_to_assignment_distance_max = 0;
    counters.config_bootstrap.loss_to_assignment_distance_sum = 0;
    check_fault(counters,
                "\"camera_config_loss_census_terminal_accounting_valid\":false",
                "v26 rejects losses neither correlated nor terminally unresolved");
  }
  {
    auto counters = base();
    counters.config_bootstrap.lost_candidate_unsequenced = 1;
    check_fault(counters, "\"camera_config_loss_census_unsequenced\":1",
                "v26 unsequenced loss prevents false completeness");
  }
  {
    auto counters = base();
    counters.config_bootstrap.lost_candidate_owner_reuse_ambiguities = 1;
    check_fault(
        counters, "\"camera_config_loss_census_owner_reuse_ambiguities\":1",
        "v26 owner-reuse ambiguity prevents false completeness");
  }
  {
    auto counters = base();
    counters.config_bootstrap.lost_candidate_cohort_overflows = 1;
    check_fault(counters, "\"camera_config_loss_census_cohort_overflows\":1",
                "v26 bounded-cohort overflow prevents false completeness");
  }
  {
    auto counters = base();
    counters.config_bootstrap.lost_candidate_invalidations = 1;
    check_fault(counters, "\"camera_config_loss_census_invalidations\":1",
                "v26 correlation invalidation prevents false completeness");
  }
  {
    auto counters = base();
    counters.config_bootstrap.lost_candidate_correlation_complete = false;
    check_fault(counters,
                "\"camera_config_loss_census_counter_complete\":false",
                "v26 poisoned private census prevents false completeness");
  }
}

void TestCameraLifecycleV27ConfigLossCensusTerminalUnresolvedIsValid() {
  using thps8::camera_continuity::ConfigCandidateLossCause;
  using thps8::camera_continuity::ConfigCandidateLossWitness;
  thps8::camera_continuity::Counters counters{};
  auto& census = counters.config_bootstrap;
  const auto role_j = static_cast<std::size_t>(
      ConfigCandidateLossCause::StandaloneRoleJ);
  const auto invalid = static_cast<std::size_t>(
      ConfigCandidateLossWitness::StructuralInvalid);
  census.candidate_losses = 1;
  census.loss_by_cause[role_j] = 1;
  census.loss_by_cause_and_witness[role_j][invalid] = 1;
  census.lost_candidate_unresolved_terminal = 1;
  census.ingress_closed = true;
  const auto trace = SerializeCameraConfigLossCensus(counters);
  Check(trace.find("\"camera_config_loss_census_later_assignment_correlations\":0") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_unresolved_terminal\":1") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_distance_min\":0") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_distance_max\":0") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_distance_sum\":0") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_observed_strict_order_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_terminal_accounting_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_terminal_cohort_complete\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_evidence_complete\":true") !=
                std::string::npos,
        "v26 treats a closed, exactly classified loss with no later assignment as valid terminal evidence");
}

void TestCameraLifecycleV27LiveConfigLossCensusSeparatesOrderingFromTerminality() {
  using thps8::camera_continuity::ConfigCandidateLossCause;
  using thps8::camera_lifecycle::CallerRole;
  auto counters = CompleteCameraConfigLossCensus();
  auto& census = counters.config_bootstrap;
  const auto role_h = static_cast<std::size_t>(
      ConfigCandidateLossCause::StandaloneRoleH);
  const auto role_j = static_cast<std::size_t>(
      ConfigCandidateLossCause::StandaloneRoleJ);
  const auto role_a = static_cast<std::size_t>(CallerRole::RoleA);
  census.lost_candidate_correlations = 1;
  census.lost_candidate_correlations_by_cause_and_assignment_caller
      [role_h][role_a] = 1;
  census.lost_candidate_correlations_by_cause_and_assignment_caller
      [role_h][static_cast<std::size_t>(CallerRole::RoleB)] = 0;
  census.lost_candidate_correlations_by_cause_and_assignment_caller
      [role_j][role_a] = 0;
  census.loss_to_assignment_distance_min = 5;
  census.loss_to_assignment_distance_max = 5;
  census.loss_to_assignment_distance_sum = 5;

  census.ingress_closed = false;
  census.candidate_role_j_preservations = 2;
  // BeginShutdown deliberately starts while the ingress snapshot remains
  // live. Shutdown state must not substitute for ingress Close().
  const auto trace = SerializeCameraConfigLossCensus(counters, true);
  Check(trace.find("\"shutdown_started\":true") != std::string::npos &&
            trace.find("\"camera_config_loss_census_later_assignment_correlations\":1") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_ingress_closed\":false") !=
                std::string::npos &&
            trace.find("\"camera_config_bootstrap_candidate_role_j_preservations\":2") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_unresolved_terminal\":0") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_observed_strict_order_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_terminal_accounting_valid\":false") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_terminal_cohort_complete\":false") !=
                std::string::npos &&
            trace.find("\"camera_config_loss_census_evidence_complete\":false") !=
                std::string::npos,
        "v27 reports the V29 three-loss/one-correlation live cohort as strictly ordered so far but not terminally complete");
  Check(trace.find("\"camera_config_loss_census_order_valid\":") ==
            std::string::npos,
        "v27 removes the ambiguous ordering field");

  census.ingress_closed = true;
  census.lost_candidate_unresolved_terminal = 2;
  const auto closed_trace = SerializeCameraConfigLossCensus(counters, false);
  Check(closed_trace.find("\"camera_config_bootstrap_ingress_closed\":true") !=
                std::string::npos &&
            closed_trace.find("\"camera_config_loss_census_later_assignment_correlations\":1") !=
                std::string::npos &&
            closed_trace.find("\"camera_config_loss_census_unresolved_terminal\":2") !=
                std::string::npos &&
            closed_trace.find("\"camera_config_loss_census_terminal_accounting_valid\":true") !=
                std::string::npos &&
            closed_trace.find("\"camera_config_loss_census_terminal_cohort_complete\":true") !=
                std::string::npos &&
            closed_trace.find("\"camera_config_loss_census_evidence_complete\":true") !=
                std::string::npos,
        "v27 accepts the explicitly closed three-loss/one-correlation/two-unresolved terminal cohort without relying on trace shutdown");
}

void TestCameraLifecycleV13IsExactAndPointerFree() {
  using namespace thps8::camera_lifecycle;
  HookTraceRecorder recorder({"build-camera-v13", "media", "fixture"});
  auto create = CameraLifecycleEvidence(1, 37);
  auto assignment = CameraLifecycleEvidence(2, 37, OuterKind::Assignment);
  auto retire = CameraLifecycleEvidence(3, 37, OuterKind::LogicalRetire);
  retire.observation.clear_role = ClearRole::RoleE;
  auto clear = CameraLifecycleEvidence(4, 0, OuterKind::StandaloneClear);
  clear.observation = CaptureStandaloneClear(true);
  clear.continuity_valid = false;
  clear.reason = thps8::camera_continuity::EvidenceReason::StructuralInvalid;
  const thps8::camera_continuity::Evidence values[] = {create, assignment,
                                                       retire, clear};
  for (std::size_t index = 0; index < 4; ++index) {
    const auto boundary = recorder.BeginBoundary(MainThread(), index + 1);
    recorder.OriginalReturned(boundary);
    recorder.CameraLifecycleObserved(boundary, values[index]);
    recorder.EndBoundary(boundary);
  }
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 4,
       .drained = 4,
       .generation_begins = 1,
       .retirements = 1,
       .continuity_losses = 1,
       .structural_invalid = 1},
      0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            Count(trace, "\"record\":\"camera_lifecycle\"") == 2 &&
            Count(trace, "\"record\":\"camera_lifecycle_span\"") == 2 &&
            trace.find("\"create\":1") != std::string::npos &&
            trace.find("\"assignment\":1") != std::string::npos &&
            trace.find("\"logical_retire\":1") != std::string::npos &&
            trace.find("\"standalone_clear\":1") != std::string::npos &&
            trace.find("\"orphan_clear\":1") != std::string::npos &&
            trace.find("\"camera_lifecycle_generation_begins\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_retirements\":1") !=
                std::string::npos,
        "v13 records all neutral lifecycle kinds, status, and generation facts");
  Check(trace.find("286335522") == std::string::npos &&
            trace.find("2004322440") == std::string::npos &&
            trace.find("owner_token") == std::string::npos &&
            trace.find("slot_value") == std::string::npos &&
            trace.find("link_register") == std::string::npos &&
            trace.find("\"address\":") == std::string::npos &&
            trace.find("\"hash\":") == std::string::npos &&
            trace.find("0x") == std::string::npos,
        "v13 lifecycle records contain no raw identity or derived token");
  Check(trace.find("\"camera_assignment_observations\":0") !=
            std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_clean\":false") !=
                std::string::npos &&
            trace.find("\"shutdown_clean\":false") != std::string::npos,
        "legacy assignment fields remain and lifecycle loss is terminally dirty");
}

void TestCameraLifecycleSequencePendingCorrelationAndReasons() {
  using namespace thps8::camera_lifecycle;
  HookTraceRecorder recorder({"build-camera-v13-bad", "media", "fixture"});
  constexpr CompositionStatus statuses[] = {
      CompositionStatus::MissingNestedClear,
      CompositionStatus::DuplicateNestedClear,
      CompositionStatus::WrongNestedOwner,
      CompositionStatus::WrongNestedLr,
      CompositionStatus::ScopeOverflow,
      CompositionStatus::ScopeUnderflow};
  constexpr thps8::camera_continuity::EvidenceReason reasons[] = {
      thps8::camera_continuity::EvidenceReason::ProducerOwnerMismatch,
      thps8::camera_continuity::EvidenceReason::StructuralInvalid,
      thps8::camera_continuity::EvidenceReason::ContinuityUnavailable,
      thps8::camera_continuity::EvidenceReason::PriorDisagreement,
      thps8::camera_continuity::EvidenceReason::TableCapacityExhausted,
      thps8::camera_continuity::EvidenceReason::ContinuityAvailable};
  for (std::size_t index = 0; index < 6; ++index) {
    auto evidence = CameraLifecycleEvidence(index == 0 ? 0 : index + 2, 0,
                                            OuterKind::Assignment);
    evidence.observation.status = statuses[index];
    evidence.continuity_valid = false;
    evidence.reason = reasons[index];
    evidence.continuity_valid =
        reasons[index] ==
        thps8::camera_continuity::EvidenceReason::ContinuityAvailable;
    const auto boundary = recorder.BeginBoundary(MainThread(), index + 1);
    recorder.OriginalReturned(boundary);
    recorder.CameraLifecycleObserved(boundary, evidence);
    recorder.EndBoundary(boundary);
  }
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 7,
       .dropped = 1,
       .closed = 1,
       .wrong_owner = 1,
       .drained = 6,
       .producer_owner_mismatches = 1,
       .prior_disagreements = 1,
       .continuity_losses = 4,
       .structural_invalid = 5,
       .table_full = 1,
       .epoch_resets = 1,
       .unbound_owner_rejections = 1},
      1, 2);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  constexpr std::string_view expected[] = {
      "\"missing_nested_clear\":1", "\"duplicate_nested_clear\":1",
      "\"wrong_nested_owner\":1", "\"wrong_nested_lr\":1",
      "\"scope_overflow\":1", "\"scope_underflow\":1",
      "\"producer_owner_mismatch\":1",
      "\"structural_invalid\":1", "\"continuity_unavailable\":1",
      "\"prior_disagreement\":1", "\"table_capacity_exhausted\":1",
      "\"continuity_available\":1",
      "\"camera_lifecycle_sequence_zero\":1",
      "\"camera_lifecycle_sequence_gaps\":2",
      "\"camera_lifecycle_ingress_accepted\":7",
      "\"camera_lifecycle_ingress_drained\":6",
      "\"camera_lifecycle_ingress_pending\":1",
      "\"camera_lifecycle_ingress_dropped\":1",
      "\"camera_lifecycle_ingress_rejected_closed\":1",
      "\"camera_lifecycle_ingress_wrong_owner_drains\":1",
      "\"camera_lifecycle_ingress_epoch_resets\":1",
      "\"camera_lifecycle_prior_disagreements\":1",
      "\"camera_lifecycle_table_full\":1",
      "\"camera_lifecycle_correlation_losses\":2",
      "\"camera_lifecycle_evidence_complete\":false",
      "\"camera_lifecycle_evidence_clean\":false",
      "\"shutdown_clean\":false"};
  for (const auto value : expected)
    Check(trace.find(value) != std::string::npos,
          "v13 sequence, pending, correlation, and loss counters are exact");
}

void TestCameraLifecycleSharedRecordCapCannotFalseComplete() {
  HookTraceRecorder recorder(
      {"build-camera-v13-cap", "media", "fixture"},
      {.cadence_window_boundaries = 120, .max_observation_records = 1});
  const auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  recorder.CameraLifecycleObserved(boundary, CameraLifecycleEvidence(1, 1));
  recorder.EndBoundary(boundary);
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 1, .drained = 1, .generation_begins = 1}, 0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"camera_lifecycle_observations\":1") !=
            std::string::npos &&
            trace.find("\"camera_lifecycle_observation_records\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_ingress_drained\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_clean\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_shared_record_cap_losses\":0") !=
                std::string::npos,
        "shared record-cap exhaustion cannot starve critical lifecycle evidence");
}

void TestCameraLifecycleRejectsImpossiblePublicContracts() {
  using namespace thps8::camera_lifecycle;
  HookTraceRecorder recorder(
      {"build-camera-v13-contract", "media", "fixture"});
  auto create = CameraLifecycleEvidence(1, 1);
  create.observation.nested_clear_seen = true;
  create.observation.clear_role = ClearRole::RoleD;
  auto assignment = CameraLifecycleEvidence(2, 1, OuterKind::Assignment);
  assignment.observation.clear_role = ClearRole::RoleE;
  auto retire = CameraLifecycleEvidence(3, 1, OuterKind::LogicalRetire);
  retire.observation.clear_role = ClearRole::RoleE;
  retire.observation.post_zero = false;
  auto standalone = CameraLifecycleEvidence(4, 1, OuterKind::StandaloneClear);
  standalone.observation.caller = CallerRole::Unknown;
  standalone.observation.clear_role = ClearRole::RoleI;
  standalone.observation.status = CompositionStatus::OrphanClear;
  auto incomplete = CameraLifecycleEvidence(5, 1, OuterKind::Assignment);
  incomplete.observation.status = CompositionStatus::MissingNestedClear;
  const thps8::camera_continuity::Evidence impossible[] = {
      create, assignment, retire, standalone, incomplete};
  for (std::size_t index = 0; index < 5; ++index) {
    const auto boundary = recorder.BeginBoundary(MainThread(), index + 1);
    recorder.OriginalReturned(boundary);
    recorder.CameraLifecycleObserved(boundary, impossible[index]);
    recorder.EndBoundary(boundary);
  }
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 5, .drained = 5}, 0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"camera_lifecycle_contract_mismatches\":5") !=
            std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":false") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_clean\":false") !=
                std::string::npos &&
            trace.find("\"shutdown_clean\":false") != std::string::npos,
        "impossible public lifecycle combinations are represented but incomplete and unclean");
}

void TestActualStandaloneClearContractAndReasonClosure() {
  using thps8::camera_continuity::EvidenceReason;
  HookTraceRecorder recorder(
      {"build-camera-v13-clear", "media", "fixture"});
  auto successful = CameraLifecycleEvidence(
      1, 0, thps8::camera_lifecycle::OuterKind::StandaloneClear);
  successful.observation = CaptureStandaloneClear(true);
  successful.continuity_valid = false;
  successful.reason = EvidenceReason::StructuralInvalid;
  auto unavailable = successful;
  unavailable.sequence = 2;
  unavailable.observation = CaptureStandaloneClear(false);
  auto missing = successful;
  missing.sequence = 3;
  missing.reason = EvidenceReason::ContinuityUnavailable;
  auto disagreement = successful;
  disagreement.sequence = 4;
  disagreement.reason = EvidenceReason::PriorDisagreement;
  auto capacity = successful;
  capacity.sequence = 5;
  capacity.reason = EvidenceReason::TableCapacityExhausted;
  auto owner_missing = successful;
  owner_missing.sequence = 6;
  owner_missing.observation.owner_present = false;
  const thps8::camera_continuity::Evidence values[] = {
      successful, unavailable, missing, disagreement, capacity, owner_missing};
  for (std::size_t index = 0; index < 6; ++index) {
    const auto boundary = recorder.BeginBoundary(MainThread(), index + 1);
    recorder.OriginalReturned(boundary);
    recorder.CameraLifecycleObserved(boundary, values[index]);
    recorder.EndBoundary(boundary);
  }
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 6,
       .drained = 6,
       .continuity_losses = 6,
       .structural_invalid = 6},
      0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(successful.observation.pre_read_valid &&
            successful.observation.post_read_valid &&
            successful.observation.post_zero &&
            successful.observation.postcondition_match &&
            !unavailable.observation.pre_read_valid &&
            !unavailable.observation.post_read_valid &&
            !unavailable.observation.post_zero &&
            !unavailable.observation.postcondition_match,
        "actual clear-helper captures successful and unavailable checked reads");
  Check(trace.find("\"camera_lifecycle_contract_mismatches\":4") !=
            std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":false") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_clean\":false") !=
                std::string::npos,
        "actual standalone shapes pass while incompatible continuity reasons fail");
}

void TestCameraLifecycleV14OwnerMissingEnvelopeAndAggregation() {
  using namespace thps8::camera_lifecycle;
  using thps8::camera_continuity::EvidenceReason;
  HookTraceRecorder recorder({"build-camera-v14-owner", "media", "fixture"});
  for (std::uint64_t boundary_number = 1; boundary_number <= 2;
       ++boundary_number) {
    const auto boundary = recorder.BeginBoundary(MainThread(), boundary_number);
    recorder.OriginalReturned(boundary);
    for (std::uint64_t item = 0; item < 2; ++item) {
      auto evidence = CameraLifecycleEvidence(
          (boundary_number - 1) * 3 + item + 1, 0,
          OuterKind::StandaloneClear);
      evidence.observation = CaptureStandaloneClear(true);
      evidence.continuity_valid = false;
      evidence.reason = EvidenceReason::StructuralInvalid;
      recorder.CameraLifecycleObserved(boundary, evidence);
    }
    auto owner_missing = CameraLifecycleEvidence(
        boundary_number * 3, 0, OuterKind::StandaloneClear);
    owner_missing.observation = CaptureStandaloneClear(false);
    owner_missing.observation.clear_role = ClearRole::RoleJ;
    owner_missing.observation.owner_present = false;
    owner_missing.continuity_valid = false;
    owner_missing.reason = EvidenceReason::StructuralInvalid;
    recorder.CameraLifecycleObserved(boundary, owner_missing);
    recorder.EndBoundary(boundary);
  }
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 6, .drained = 6, .continuity_losses = 6,
       .structural_invalid = 6},
      0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"boundary_count\":2") != std::string::npos &&
            trace.find("\"observations_per_boundary\":3") !=
                std::string::npos &&
            trace.find("\"count_per_boundary\":2") != std::string::npos &&
            trace.find("\"clear_role\":\"role_j\"") != std::string::npos &&
            trace.find("\"owner_present\":false") != std::string::npos &&
            trace.find("\"camera_lifecycle_owner_missing_envelopes\":2") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_contract_mismatches\":0") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_aggregated_observations\":6") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_covered_observations\":6") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_clean\":false") !=
                std::string::npos,
        "v14 exactly aggregates stable per-boundary histograms while owner-missing unreadable RoleJ remains structurally dirty");
}

void TestCameraLifecycleV14ClausesSurviveSharedCap() {
  using namespace thps8::camera_lifecycle;
  HookTraceRecorder recorder(
      {"build-camera-v14-clauses", "media", "fixture"},
      {.cadence_window_boundaries = 120, .max_observation_records = 1});
  auto retire = CameraLifecycleEvidence(1, 7, OuterKind::LogicalRetire);
  retire.observation.clear_role = ClearRole::RoleE;
  retire.observation.pre_read_valid = false;
  retire.observation.post_read_valid = false;
  retire.observation.post_zero = false;
  retire.observation.postcondition_match = false;
  const auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  recorder.CameraLifecycleObserved(boundary, retire);
  recorder.EndBoundary(boundary);
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 1, .drained = 1}, 0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"camera_lifecycle_shared_record_cap_losses\":0") !=
            std::string::npos &&
            trace.find("\"camera_lifecycle_critical_record_cap_losses\":0") !=
                std::string::npos &&
            trace.find("\"pre_read\":1") != std::string::npos &&
            trace.find("\"post_read\":1") != std::string::npos &&
            trace.find("\"post_zero\":1") != std::string::npos &&
            trace.find("\"postcondition\":1") != std::string::npos &&
            Count(trace, "\"record\":\"camera_lifecycle_contract_exemplar\"") ==
                4 &&
            trace.find("\"kind\":\"logical_retire\"") != std::string::npos &&
            trace.find("owner_token") == std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":false") !=
                std::string::npos,
        "v14 clause counters and bounded pointer-free exemplars survive shared-cap exhaustion");
}

void TestCameraLifecycleV14AggregationCapLossIsExplicit() {
  using namespace thps8::camera_lifecycle;
  using thps8::camera_continuity::EvidenceReason;
  HookTraceRecorder recorder(
      {"build-camera-v14-span-cap", "media", "fixture"},
      {.cadence_window_boundaries = 120,
       .max_observation_records = 32,
       .max_camera_lifecycle_spans = 1});
  for (std::uint64_t index = 0; index < 3; ++index) {
    const auto boundary = recorder.BeginBoundary(MainThread(), index + 1);
    recorder.OriginalReturned(boundary);
    if (index != 1) {
      auto clear = CameraLifecycleEvidence(index == 0 ? 1 : 2, 0,
                                           OuterKind::StandaloneClear);
      clear.observation = CaptureStandaloneClear(true);
      if (index == 2) clear.observation.clear_role = ClearRole::RoleJ;
      clear.continuity_valid = false;
      clear.reason = EvidenceReason::StructuralInvalid;
      recorder.CameraLifecycleObserved(boundary, clear);
    }
    recorder.EndBoundary(boundary);
  }
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 2, .drained = 2, .continuity_losses = 2,
       .structural_invalid = 2},
      0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"camera_lifecycle_span_overflows\":1") !=
            std::string::npos &&
            trace.find("\"camera_lifecycle_span_observations_lost\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_aggregated_observations\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_sequence_gaps\":0") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_represented_or_lost_observations\":2") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_representation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":false") !=
                std::string::npos,
        "v14 bounded aggregation reports exact loss and cannot false-complete");
}

void TestCameraLifecycleV14OverlappingBoundariesFinalizeCanonically() {
  using namespace thps8::camera_lifecycle;
  using thps8::camera_continuity::EvidenceReason;
  HookTraceRecorder recorder(
      {"build-camera-v14-overlap", "media", "fixture"});
  const auto first = recorder.BeginBoundary(MainThread(), 1);
  const auto second = recorder.BeginBoundary(MainThread(), 2);
  recorder.OriginalReturned(first);
  recorder.OriginalReturned(second);
  auto second_clear = CameraLifecycleEvidence(1, 0,
                                              OuterKind::StandaloneClear);
  second_clear.observation = CaptureStandaloneClear(true);
  second_clear.continuity_valid = false;
  second_clear.reason = EvidenceReason::StructuralInvalid;
  recorder.CameraLifecycleObserved(second, second_clear);
  auto first_clear = second_clear;
  first_clear.sequence = 2;
  recorder.CameraLifecycleObserved(first, first_clear);
  recorder.EndBoundary(second);
  recorder.EndBoundary(first);
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 2, .drained = 2, .continuity_losses = 2,
       .structural_invalid = 2},
      0, 0);
  const auto before_shutdown = recorder.Serialize();
  Check(before_shutdown == recorder.Serialize() &&
            before_shutdown.find("\"boundary_count\":2") !=
                std::string::npos &&
            before_shutdown.find("\"camera_lifecycle_aggregation_order_faults\":0") !=
                std::string::npos &&
            before_shutdown.find("\"camera_lifecycle_representation_equation_valid\":true") !=
                std::string::npos,
        "v14 buffers overlapping boundary completion and serializes pending spans without mutation");
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto terminal = recorder.Serialize();
  Check(terminal.find("\"camera_lifecycle_evidence_complete\":true") !=
            std::string::npos &&
            terminal.find("\"camera_lifecycle_evidence_clean\":false") !=
                std::string::npos,
        "shutdown deterministically commits the final pending span");
}

void TestCameraLifecycleV14OrdinaryTrafficCannotStarveCriticalRecords() {
  using namespace thps8::camera_lifecycle;
  using thps8::camera_continuity::EvidenceReason;
  HookTraceRecorder recorder(
      {"build-camera-v14-saturation", "media", "fixture"},
      {.cadence_window_boundaries = 120,
       .max_observation_records = 1,
       .max_camera_lifecycle_spans = 4,
       .max_camera_lifecycle_critical_records = 4});
  const auto ordinary_boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(ordinary_boundary);
  for (std::uint64_t sequence = 1; sequence <= 2000; ++sequence) {
    recorder.CameraLifecycleObserved(
        ordinary_boundary,
        CameraLifecycleEvidence(sequence, 9, OuterKind::Assignment));
  }
  recorder.EndBoundary(ordinary_boundary);

  auto retire = CameraLifecycleEvidence(2001, 9, OuterKind::LogicalRetire);
  retire.observation.clear_role = ClearRole::RoleE;
  const auto retire_boundary = recorder.BeginBoundary(MainThread(), 2);
  recorder.OriginalReturned(retire_boundary);
  recorder.CameraLifecycleObserved(retire_boundary, retire);
  recorder.EndBoundary(retire_boundary);

  auto anomaly = CameraLifecycleEvidence(2002, 0, OuterKind::Assignment);
  anomaly.observation.status = CompositionStatus::MissingNestedClear;
  anomaly.continuity_valid = false;
  anomaly.reason = EvidenceReason::StructuralInvalid;
  anomaly.assignment_disposition =
      thps8::camera_continuity::AssignmentDisposition::StructuralInvalid;
  const auto anomaly_boundary = recorder.BeginBoundary(MainThread(), 3);
  recorder.OriginalReturned(anomaly_boundary);
  recorder.CameraLifecycleObserved(anomaly_boundary, anomaly);
  recorder.EndBoundary(anomaly_boundary);
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 2002, .drained = 2002, .continuity_losses = 1,
       .structural_invalid = 1},
      0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"count_per_boundary\":2000") != std::string::npos &&
            Count(trace, "\"record\":\"camera_lifecycle\"") == 2 &&
            trace.find("\"kind\":\"logical_retire\"") != std::string::npos &&
            trace.find("\"composition_status\":\"missing_nested_clear\"") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_critical_record_cap_losses\":0") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_assignment_disposition_count\":2001") !=
                std::string::npos &&
            trace.find("\"role_a\":{\"not_assignment\":0,\"available\":2000,\"producer_owner_mismatch\":0,\"structural_invalid\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_assignment_disposition_contract_mismatches\":0") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_assignment_disposition_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_covered_observations\":2002") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_representation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":false") !=
                std::string::npos,
        "thousands of ordinary assignments cannot starve later retire or anomaly records");
}

void TestCameraLifecycleV14CriticalCapLossBalancesEquation() {
  using namespace thps8::camera_lifecycle;
  HookTraceRecorder recorder(
      {"build-camera-v14-critical-cap", "media", "fixture"},
      {.cadence_window_boundaries = 120,
       .max_observation_records = 1,
       .max_camera_lifecycle_spans = 1,
       .max_camera_lifecycle_critical_records = 1});
  auto create = CameraLifecycleEvidence(1, 1, OuterKind::Create);
  auto retire = CameraLifecycleEvidence(2, 1, OuterKind::LogicalRetire);
  retire.observation.clear_role = ClearRole::RoleE;
  const thps8::camera_continuity::Evidence evidence[] = {create, retire};
  for (std::uint64_t index = 0; index < 2; ++index) {
    const auto boundary = recorder.BeginBoundary(MainThread(), index + 1);
    recorder.OriginalReturned(boundary);
    recorder.CameraLifecycleObserved(boundary, evidence[index]);
    recorder.EndBoundary(boundary);
  }
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 2, .drained = 2, .generation_begins = 1,
       .retirements = 1},
      0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"camera_lifecycle_critical_record_cap_losses\":1") !=
            std::string::npos &&
            trace.find("\"camera_lifecycle_covered_observations\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_represented_or_lost_observations\":2") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_representation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":false") !=
                std::string::npos,
        "critical-tier cap loss is exact, balanced, and terminally incomplete");
}

void TestCameraLifecycleV14TerminalSealRejectsLateEvidence() {
  using namespace thps8::camera_lifecycle;
  HookTraceRecorder recorder(
      {"build-camera-v14-terminal", "media", "fixture"});
  const auto active = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(active);
  recorder.CameraLifecycleObserved(
      active, CameraLifecycleEvidence(1, 3, OuterKind::Assignment));
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 1, .drained = 1}, 0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  recorder.EndBoundary(active);

  const auto late = recorder.BeginBoundary(MainThread(), 2);
  recorder.OriginalReturned(late);
  recorder.CameraLifecycleObserved(
      late, CameraLifecycleEvidence(2, 3, OuterKind::Assignment));
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 2, .drained = 2}, 0, 0);
  recorder.EndBoundary(late);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"camera_lifecycle_observations\":1") !=
            std::string::npos &&
            trace.find("\"camera_lifecycle_terminal_late_observations\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_terminal_late_snapshots\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_terminal_late_boundary_ends\":2") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_terminal_unfinalized_boundaries\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_terminal_observations_lost\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_represented_or_lost_observations\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_representation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":false") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_clean\":false") !=
                std::string::npos &&
            trace.find("\"shutdown_clean\":false") != std::string::npos,
        "terminal seal discards unfinalized lifecycle spans and rejects every later lifecycle observation and snapshot");
}

void TestCameraLifecycleV14TerminalSealFaultsCriticalAndEmptyBoundaries() {
  using namespace thps8::camera_lifecycle;
  HookTraceRecorder recorder(
      {"build-camera-v14-terminal-boundaries", "media", "fixture"});
  const auto critical = recorder.BeginBoundary(MainThread(), 1);
  const auto empty = recorder.BeginBoundary(MainThread(), 2);
  recorder.OriginalReturned(critical);
  recorder.OriginalReturned(empty);
  recorder.CameraLifecycleObserved(
      critical, CameraLifecycleEvidence(1, 1, OuterKind::Create));
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 1, .drained = 1, .generation_begins = 1}, 0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  recorder.EndBoundary(empty);
  recorder.EndBoundary(critical);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"camera_lifecycle_terminal_unfinalized_boundaries\":2") !=
            std::string::npos &&
            trace.find("\"camera_lifecycle_terminal_late_boundary_ends\":2") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_terminal_observations_lost\":0") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_representation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":false") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_clean\":false") !=
                std::string::npos &&
            trace.find("\"shutdown_clean\":false") != std::string::npos,
        "terminal seal faults every active critical-only or empty boundary without inventing observation loss");
}

void TestCameraLifecycleV15UnavailableOrdinaryClearsCannotStarveCriticalTier() {
  using namespace thps8::camera_lifecycle;
  using thps8::camera_continuity::EvidenceReason;
  HookTraceRecorder recorder(
      {"build-camera-v15-invalid-clear", "media", "fixture"});
  const auto emit = [&](std::uint64_t boundary_number,
                        const thps8::camera_continuity::Evidence& evidence) {
    const auto boundary =
        recorder.BeginBoundary(MainThread(), boundary_number);
    recorder.OriginalReturned(boundary);
    recorder.CameraLifecycleObserved(boundary, evidence);
    recorder.EndBoundary(boundary);
  };

  emit(1, CameraLifecycleEvidence(1, 1, OuterKind::Create));
  const auto clear_boundary = recorder.BeginBoundary(MainThread(), 2);
  recorder.OriginalReturned(clear_boundary);
  for (std::uint64_t sequence = 2; sequence <= 130; ++sequence) {
    auto clear = CameraLifecycleEvidence(sequence, 0,
                                         OuterKind::StandaloneClear);
    clear.observation = CaptureStandaloneClear(true);
    clear.continuity_valid = false;
    clear.reason = EvidenceReason::StructuralInvalid;
    recorder.CameraLifecycleObserved(clear_boundary, clear);
  }
  recorder.EndBoundary(clear_boundary);

  auto first_retire =
      CameraLifecycleEvidence(131, 1, OuterKind::LogicalRetire);
  first_retire.observation.clear_role = ClearRole::RoleE;
  emit(3, first_retire);
  emit(4, CameraLifecycleEvidence(132, 2, OuterKind::Create));
  auto second_retire =
      CameraLifecycleEvidence(133, 2, OuterKind::LogicalRetire);
  second_retire.observation.clear_role = ClearRole::RoleE;
  emit(5, second_retire);

  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 133,
       .drained = 133,
       .generation_begins = 2,
       .retirements = 2,
       .continuity_losses = 129,
       .structural_invalid = 129},
      0, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"count_per_boundary\":129") != std::string::npos &&
            trace.find("\"camera_lifecycle_aggregated_observations\":129") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_individual_records\":4") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_observation_records\":5") !=
                std::string::npos &&
            Count(trace, "\"record\":\"camera_lifecycle\"") == 4 &&
            Count(trace, "\"kind\":\"create\"") >= 2 &&
            Count(trace, "\"kind\":\"logical_retire\"") >= 2 &&
            trace.find("\"camera_lifecycle_critical_record_cap_losses\":0") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_contract_mismatches\":0") !=
                std::string::npos &&
            trace.find("\"provisional_generation\":99") == std::string::npos &&
            trace.find("\"camera_lifecycle_covered_observations\":133") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_represented_or_lost_observations\":133") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_representation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_evidence_clean\":false") !=
                std::string::npos,
        "v15 aggregates unavailable-generation-neutral ordinary clears without starving later create/retire critical records");
}

thps8::camera_continuity::Evidence CollectorSweepEvidence(
    std::uint64_t sequence, bool complete, std::uint32_t pre_count = 1,
    std::uint32_t envelope_count = 0,
    thps8::camera_collector::CallerRole caller =
        thps8::camera_collector::CallerRole::Periodic) {
  thps8::camera_collector::SweepObservation sweep{
      .caller = caller,
      .complete = complete,
      .original_returned = true,
      .caller_known = true,
      .pre_scan_valid = complete,
      .post_scan_valid = complete,
      .pool_read_valid = complete,
      .count_delta_matches = complete,
      .no_additions = complete,
      .no_unexpected_removals = complete,
      .no_reuse = complete,
      .survivor_order_preserved = complete,
      .all_removal_candidates_complete = complete,
      .pre_count = pre_count,
      .post_count = pre_count,
      .envelope_count = envelope_count};
  return {.kind = thps8::camera_continuity::EvidenceKind::CollectorSweep,
          .collector_sweep = sweep,
          .sequence = sequence,
          .continuity_valid = complete,
          .reason = complete
                        ? thps8::camera_continuity::EvidenceReason::ContinuityAvailable
                        : thps8::camera_continuity::EvidenceReason::StructuralInvalid};
}

void TestCameraCollectorV16MixedSequenceCapsReasonsAndPrivacy() {
  thps8::hooks::trace::RecorderConfig config{};
  config.max_camera_collector_clean_shapes = 1;
  config.max_camera_collector_critical_records = 2;
  thps8::hooks::trace::HookTraceRecorder recorder(
      {"build-camera-v16-collector", "media", "fixture"}, config);
  const auto observe = [&](std::uint64_t boundary,
                           const thps8::camera_continuity::Evidence& evidence,
                           bool lifecycle) {
    const auto ticket = recorder.BeginBoundary(MainThread(), boundary);
    recorder.OriginalReturned(ticket);
    if (lifecycle)
      recorder.CameraLifecycleObserved(ticket, evidence);
    else
      recorder.CameraCollectorObserved(ticket, evidence);
    recorder.EndBoundary(ticket);
  };
  observe(1, CameraLifecycleEvidence(1, 7), true);
  observe(2, CollectorSweepEvidence(2, true, 1, 1), false);
  auto removal = thps8::camera_continuity::Evidence{
      .kind = thps8::camera_continuity::EvidenceKind::PhysicalRemoval,
      .physical_removal = {.status = thps8::camera_collector::RemovalStatus::Complete,
                           .clear_returned = true,
                           .teardown_clear_returned = true,
                           .teardown_returned = true,
                           .allocator_returned = true,
                           .postcondition_known = true,
                           .node_absent_post = true},
      .sequence = 3,
      .reason = thps8::camera_continuity::EvidenceReason::UncorrelatedPhysicalRemoval};
  observe(3, removal, false);
  auto malformed = CollectorSweepEvidence(4, false);
  malformed.collector_sweep.pool_read_valid = false;
  malformed.collector_sweep.count_delta_matches = false;
  malformed.collector_sweep.no_reuse = false;
  malformed.collector_sweep.all_removal_candidates_complete = false;
  malformed.collector_sweep.count_faults = 3;
  malformed.collector_sweep.order_faults = 7;
  malformed.collector_sweep.overflow_faults = 2;
  observe(4, malformed, false);
  observe(5, CollectorSweepEvidence(5, true, 2), false);
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.accepted = 1,
       .drained = 5,
       .batch_accepted = 3,
       .records_accepted = 4,
       .complete_sweeps = 2,
       .incomplete_sweeps = 1,
       .uncorrelated_removals = 1},
      0, 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"camera_lifecycle_sequence_gaps\":0") !=
                std::string::npos &&
            trace.find("\"camera_collector_observations\":4") !=
                std::string::npos &&
            trace.find("\"camera_collector_represented_observations\":3") !=
                std::string::npos &&
            trace.find("\"camera_collector_represented_or_lost_observations\":4") !=
                std::string::npos &&
            trace.find("\"camera_collector_representation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_collector_clean_shape_losses\":1") !=
                std::string::npos &&
            trace.find("\"reason\":\"uncorrelated_physical_removal\"") !=
                std::string::npos &&
            trace.find("\"teardown_clear_returned\":true") !=
                std::string::npos &&
            trace.find("\"reason\":\"structural_invalid\"") !=
                std::string::npos &&
            trace.find("\"pool_read_valid\":false") != std::string::npos &&
            trace.find("\"count_delta_matches\":false") != std::string::npos &&
            trace.find("\"no_reuse\":false") != std::string::npos &&
            trace.find("\"all_removal_candidates_complete\":false") !=
                std::string::npos &&
            trace.find("\"count_faults\":3") != std::string::npos &&
            trace.find("\"order_faults\":7") != std::string::npos &&
            trace.find("\"overflow_faults\":2") != std::string::npos &&
            trace.find("\"camera_collector_batch_order_valid\":true") !=
                std::string::npos &&
            trace.find("\"camera_collector_evidence_complete\":false") !=
                std::string::npos &&
            trace.find("\"camera_collector_evidence_clean\":false") !=
                std::string::npos &&
            trace.find("phase_claim\"") == std::string::npos &&
            trace.find("deadbeef") == std::string::npos,
        "v16 collector evidence is mixed-sequence exact, bounded, private, and non-projecting");
}

void TestCameraCollectorV18DestructorBracketFaultSerialization() {
  thps8::hooks::trace::HookTraceRecorder recorder(
      {"build-camera-v17-rolec", "media", "fixture"});
  auto sweep = CollectorSweepEvidence(1, false, 1, 1);
  sweep.collector_sweep.removal_candidates = 1;
  sweep.collector_sweep.all_removal_candidates_complete = false;
  const auto removal = thps8::camera_continuity::Evidence{
      .kind = thps8::camera_continuity::EvidenceKind::PhysicalRemoval,
      .physical_removal = {
          .status =
              thps8::camera_collector::RemovalStatus::MissingTeardownClear,
          .clear_returned = true,
          .teardown_clear_returned = false,
          .teardown_returned = true,
          .allocator_returned = true,
          .postcondition_known = true,
          .node_absent_post = true},
      .sequence = 2,
      .continuity_valid = false,
      .reason = thps8::camera_continuity::EvidenceReason::StructuralInvalid};
  for (const auto &evidence : {sweep, removal}) {
    const auto ticket = recorder.BeginBoundary(MainThread(), evidence.sequence);
    recorder.OriginalReturned(ticket);
    recorder.CameraCollectorObserved(ticket, evidence);
    recorder.EndBoundary(ticket);
  }
  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"status\":\"missing_teardown_clear\"") !=
                std::string::npos &&
            trace.find("\"clear_returned\":true") != std::string::npos &&
            trace.find("\"teardown_clear_returned\":false") !=
                std::string::npos &&
            trace.find("phase_claim\"") == std::string::npos,
        "v18 serializes a destructor-bracket RoleC fault without semantic projection");
}

void TestCameraCollectorV16HistogramStressAndIngressDispositions() {
  thps8::hooks::trace::HookTraceRecorder recorder(
      {"build-camera-v16-stress", "media", "fixture"});
  const auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  for (std::uint64_t sequence = 1; sequence <= 200; ++sequence) {
    const auto caller = sequence % 2 == 0
        ? thps8::camera_collector::CallerRole::Periodic
        : thps8::camera_collector::CallerRole::Maintenance;
    recorder.CameraCollectorObserved(
        boundary, CollectorSweepEvidence(sequence, true, 9, 0, caller));
  }
  recorder.EndBoundary(boundary);
  recorder.CameraLifecycleIngressLifecycleSnapshot(
      {.drained = 200,
       .batch_accepted = 200,
       .records_accepted = 200,
       .complete_sweeps = 200},
      0, 0);
  const auto trace = recorder.Serialize();
  Check(Count(trace, "\"record\":\"camera_collector_clean_sweep_shape\"") == 2 &&
            Count(trace, "\"count\":100") == 2 &&
            trace.find("\"camera_collector_clean_shape_losses\":0") !=
                std::string::npos &&
            trace.find("\"camera_collector_represented_observations\":200") !=
                std::string::npos &&
            trace.find("\"camera_collector_batch_order_valid\":true") !=
                std::string::npos,
        "v16 collector histogram handles repeated same-boundary alternating shapes");

  thps8::hooks::trace::RecorderConfig zero_config{};
  zero_config.max_camera_collector_clean_shapes = 0;
  zero_config.max_camera_collector_critical_records = 0;
  thps8::hooks::trace::HookTraceRecorder zero(
      {"build-camera-v16-zero", "media", "fixture"}, zero_config);
  auto first = zero.BeginBoundary(MainThread(), 1);
  zero.OriginalReturned(first);
  zero.CameraCollectorObserved(first, CollectorSweepEvidence(1, true));
  zero.EndBoundary(first);
  auto second = zero.BeginBoundary(MainThread(), 2);
  zero.OriginalReturned(second);
  zero.CameraCollectorObserved(second, CollectorSweepEvidence(2, false));
  zero.EndBoundary(second);
  zero.CameraLifecycleIngressLifecycleSnapshot(
      {.drained = 2,
       .batch_accepted = 2,
       .records_accepted = 2,
       .complete_sweeps = 1,
       .incomplete_sweeps = 1},
      0, 0);
  const auto zero_trace = zero.Serialize();
  Check(zero_trace.find("\"camera_collector_represented_observations\":0") !=
                std::string::npos &&
            zero_trace.find("\"camera_collector_represented_or_lost_observations\":2") !=
                std::string::npos &&
            zero_trace.find("\"camera_collector_representation_equation_valid\":true") !=
                std::string::npos,
        "v16 zero collector caps preserve the representation equation");

  thps8::hooks::trace::HookTraceRecorder partial(
      {"build-camera-v16-partial", "media", "fixture"});
  auto ticket = partial.BeginBoundary(MainThread(), 1);
  partial.OriginalReturned(ticket);
  partial.CameraCollectorObserved(ticket, CollectorSweepEvidence(1, true));
  partial.EndBoundary(ticket);
  partial.CameraLifecycleIngressLifecycleSnapshot(
      {.drained = 1,
       .batch_accepted = 1,
       .batch_dropped = 1,
       .batch_closed = 1,
       .records_accepted = 2,
       .records_lost = 3,
       .complete_sweeps = 1},
      1, 0);
  const auto partial_trace = partial.Serialize();
  Check(partial_trace.find("\"camera_collector_ingress_pending\":1") !=
                std::string::npos &&
            partial_trace.find("\"camera_collector_ingress_records_offered\":5") !=
                std::string::npos &&
            partial_trace.find("\"camera_collector_ingress_equation_valid\":true") !=
                std::string::npos &&
            partial_trace.find("\"camera_continuity_ingress_terminal_equation_valid\":true") !=
                std::string::npos &&
            partial_trace.find("\"camera_collector_evidence_complete\":false") !=
                std::string::npos,
        "v16 collector ingress exposes partial drain and dropped/closed dispositions");
}

void TestCameraCollectorV16LifecycleCannotSplitBatch() {
  thps8::hooks::trace::HookTraceRecorder recorder(
      {"build-camera-v16-interrupted", "media", "fixture"});
  const auto observe_collector = [&](std::uint64_t boundary,
                                     const auto& evidence) {
    const auto ticket = recorder.BeginBoundary(MainThread(), boundary);
    recorder.OriginalReturned(ticket);
    recorder.CameraCollectorObserved(ticket, evidence);
    recorder.EndBoundary(ticket);
  };
  observe_collector(1, CollectorSweepEvidence(1, true, 1, 1));
  auto lifecycle = CameraLifecycleEvidence(2, 1);
  auto ticket = recorder.BeginBoundary(MainThread(), 2);
  recorder.OriginalReturned(ticket);
  recorder.CameraLifecycleObserved(ticket, lifecycle);
  recorder.EndBoundary(ticket);
  auto removal = thps8::camera_continuity::Evidence{
      .kind = thps8::camera_continuity::EvidenceKind::PhysicalRemoval,
      .physical_removal = {
          .status = thps8::camera_collector::RemovalStatus::Complete,
          .clear_returned = true,
          .teardown_clear_returned = true,
          .teardown_returned = true,
          .allocator_returned = true,
          .postcondition_known = true,
          .node_absent_post = true},
      .sequence = 3,
      .continuity_valid = true,
      .reason = thps8::camera_continuity::EvidenceReason::ContinuityAvailable};
  observe_collector(3, removal);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"camera_lifecycle_sequence_gaps\":0") !=
                std::string::npos &&
            trace.find("\"camera_collector_batch_order_faults\":2") !=
                std::string::npos &&
            trace.find("\"camera_collector_batch_order_valid\":false") !=
                std::string::npos,
        "v16 lifecycle evidence cannot split a collector batch");
}

void TestCameraLifecycleV28DistinctTerminalSummaryIsClosedIdempotentAndPrivate() {
  using thps8::camera_continuity::Counters;
  thps8::hooks::trace::HookTraceRecorder recorder(
      {"build-camera-v28-terminal", "media", "fixture"});
  Counters counters{};
  auto& config = counters.config_bootstrap;
  config.candidates_observed = 4;
  config.candidates_eligible = 4;
  config.candidates_retained = 4;
  config.candidates_consumed = 2;
  config.candidate_losses = 1;
  config.candidates_unmatched = 1;
  config.bootstrap_admissions = 2;
  config.bootstrap_assignment_available = 2;
  config.config_generations = 2;
  // The terminally censored partition includes both Active and
  // LogicalRetirePending config generations at Close().
  config.terminal_censored_at_close = 2;
  config.complete = true;

  recorder.CameraLifecycleIngressLifecycleSnapshot(counters, 7, 8);
  recorder.CameraLifecycleIngressTerminalSnapshot(counters, 7, 8);
  Check(recorder.Serialize().find(
            "\"record\":\"camera_continuity_ingress_terminal_summary\"") ==
            std::string::npos,
        "v28 live lifecycle and unclosed terminal snapshots emit no terminal record");

  counters.config_bootstrap.ingress_closed = true;
  recorder.CameraLifecycleIngressTerminalSnapshot(counters, 0, 0);
  auto later = counters;
  later.config_bootstrap.candidates_unmatched = 99;
  recorder.CameraLifecycleIngressTerminalSnapshot(later, 99, 99);
  const auto trace = recorder.Serialize();
  const auto terminal_begin = trace.find(
      "{\"record\":\"camera_continuity_ingress_terminal_summary\"");
  Check(terminal_begin != std::string::npos &&
            Count(trace,
                  "\"record\":\"camera_continuity_ingress_terminal_summary\"") ==
                1 &&
            trace.find("\"config_candidates_unmatched\":1", terminal_begin) !=
                std::string::npos &&
            trace.find("\"config_generation_terminal_censored\":2",
                       terminal_begin) != std::string::npos &&
            trace.find("\"config_terminal_candidate_partition_valid\":true",
                       terminal_begin) != std::string::npos &&
            trace.find("\"config_generation_terminal_partition_valid\":true",
                       terminal_begin) != std::string::npos &&
            trace.find("\"config_observed_gate_valid\":true", terminal_begin) !=
                std::string::npos &&
            trace.find("\"config_terminal_gate_valid\":true", terminal_begin) !=
                std::string::npos,
        "v28 first closed snapshot yields one exact terminal aggregate record");
  const auto terminal = trace.substr(terminal_begin);
  Check(terminal.find("private_owner") == std::string::npos &&
            terminal.find("owner_token") == std::string::npos &&
            terminal.find("guest_identity") == std::string::npos &&
            terminal.find("address") == std::string::npos,
        "v28 terminal record remains pointer- and identity-private");

  thps8::hooks::trace::HookTraceRecorder correlation_loss(
      {"build-camera-v28-terminal-loss", "media", "fixture"});
  correlation_loss.CameraLifecycleIngressTerminalSnapshot(counters, 0, 1);
  const auto loss_trace = correlation_loss.Serialize();
  Check(loss_trace.find("\"correlation_losses\":1") != std::string::npos &&
            loss_trace.find("\"config_terminal_gate_valid\":false") !=
                std::string::npos,
        "v28 terminal correlation loss cannot pass the terminal gate");
}

void TestCameraLifecycleV34TerminalBatchMatchesBoundaryAccountingAndProvenance() {
  using thps8::camera_continuity::Evidence;
  using thps8::camera_continuity::EvidenceKind;
  using thps8::camera_continuity::EvidenceReason;
  using thps8::camera_collector::RemovalStatus;

  auto lifecycle = CameraLifecycleEvidence(
      1, 0, thps8::camera_lifecycle::OuterKind::Assignment);
  auto sweep = CollectorSweepEvidence(2, true, 1, 1);
  sweep.collector_sweep.removal_candidates = 1;
  sweep.collector_sweep.completed_removals = 1;
  sweep.collector_sweep.post_count = 0;
  const Evidence removal{
      .kind = EvidenceKind::PhysicalRemoval,
      .physical_removal = {.status = RemovalStatus::Complete,
                           .clear_returned = true,
                           .teardown_clear_returned = true,
                           .teardown_returned = true,
                           .allocator_returned = true,
                           .postcondition_known = true,
                           .node_absent_post = true},
      .sequence = 3,
      .continuity_valid = true,
      .reason = EvidenceReason::ContinuityAvailable};
  const std::array evidence{lifecycle, sweep, removal};

  HookTraceRecorder terminal(
      {"build-camera-v34-terminal-batch", "media", "fixture"});
  terminal.CameraContinuityTerminalBatchObserved(evidence);
  thps8::camera_continuity::Counters counters{};
  counters.accepted = 1;
  counters.drained = 3;
  counters.batch_accepted = 1;
  counters.records_accepted = 2;
  counters.complete_sweeps = 1;
  counters.completed_removals = 1;
  terminal.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
  const auto terminal_trace = terminal.Serialize();

  HookTraceRecorder boundary(
      {"build-camera-v34-boundary-batch", "media", "fixture"});
  const auto ticket = boundary.BeginBoundary(MainThread(), 1);
  boundary.OriginalReturned(ticket);
  boundary.CameraLifecycleObserved(ticket, lifecycle);
  boundary.CameraCollectorObserved(ticket, sweep);
  boundary.CameraCollectorObserved(ticket, removal);
  boundary.EndBoundary(ticket);
  boundary.CameraLifecycleIngressLifecycleSnapshot(counters, 0, 0);
  const auto boundary_trace = boundary.Serialize();

  constexpr std::array accounting{
      "\"camera_lifecycle_observations\":1",
      "\"camera_collector_observations\":2",
      "\"camera_collector_sweeps\":1",
      "\"camera_collector_physical_removals\":1",
      "\"camera_lifecycle_sequence_first\":1",
      "\"camera_lifecycle_sequence_last\":3",
      "\"camera_lifecycle_sequence_zero\":0",
      "\"camera_lifecycle_sequence_nonmonotonic\":0",
      "\"camera_lifecycle_sequence_gaps\":0",
      "\"camera_lifecycle_representation_equation_valid\":true",
      "\"camera_collector_representation_equation_valid\":true",
      "\"camera_collector_batch_order_valid\":true",
      "\"camera_collector_ingress_equation_valid\":true"};
  for (const auto expected : accounting) {
    Check(terminal_trace.find(expected) != std::string::npos &&
              boundary_trace.find(expected) != std::string::npos,
          "v34 terminal and boundary batches have equivalent exact accounting");
  }
  constexpr std::string_view contract_mismatches =
      "\"camera_lifecycle_contract_mismatches\":";
  const auto terminal_contract_mismatches =
      JsonUnsignedValue(terminal_trace, contract_mismatches);
  const auto boundary_contract_mismatches =
      JsonUnsignedValue(boundary_trace, contract_mismatches);
  Check(!terminal_contract_mismatches.empty() &&
            terminal_contract_mismatches == boundary_contract_mismatches,
        "v34 terminal and boundary batches preserve identical contract accounting");
  Check(terminal_trace.find("\"camera_lifecycle_terminal_batches\":1") !=
                std::string::npos &&
            terminal_trace.find(
                "\"camera_lifecycle_terminal_batch_records\":3") !=
                std::string::npos &&
            terminal_trace.find(
                "\"camera_lifecycle_terminal_batches_rejected\":0") !=
                std::string::npos &&
            (terminal_trace.find(
                 "\"record\":\"camera_lifecycle\",\"provenance\":"
                 "\"terminal_ingress_drain\",\"terminal_batch\":1") !=
                 std::string::npos ||
             terminal_trace.find(
                 "\"record\":\"camera_lifecycle_span\",\"provenance\":"
                 "\"terminal_ingress_drain\",\"terminal_batch\":1") !=
                 std::string::npos) &&
            terminal_trace.find(
                "\"record\":\"camera_collector_clean_sweep_shape\","
                "\"provenance\":\"terminal_ingress_drain\","
                "\"terminal_batch\":1") != std::string::npos &&
            terminal_trace.find(
                "\"record\":\"camera_collector_physical_removal\","
                "\"provenance\":\"terminal_ingress_drain\","
                "\"terminal_batch\":1") != std::string::npos &&
            terminal_trace.find("\"boundary\":0") == std::string::npos &&
            terminal_trace.find("\"first_boundary\":0") ==
                std::string::npos &&
            terminal_trace.find("\"order_violations\":0") !=
                std::string::npos,
        "v34 terminal batch has explicit provenance without a fake boundary");
  Check(terminal_trace.find(
            "\"record\":\"camera_collector_clean_sweep_shape\"") !=
                std::string::npos &&
            terminal_trace.find(
                "\"record\":\"camera_collector_physical_removal\"") !=
                std::string::npos &&
            terminal_trace.find("\"camera_collector_unfinished_removals\":0") !=
                std::string::npos &&
            terminal_trace.find("\"camera_collector_batch_order_faults\":0") !=
                std::string::npos,
        "v34 terminal collector sweep and adjacent removal close one valid batch");
  Check(terminal_trace.find("\"private_owner\":") == std::string::npos &&
            terminal_trace.find("\"owner_token\":") == std::string::npos &&
            terminal_trace.find("\"guest_identity\":") == std::string::npos &&
            terminal_trace.find("0x11112222") == std::string::npos,
        "v34 terminal batch remains pointer- and identity-private");
}

void TestCameraLifecycleV34TerminalBatchIsAcceptedBeforeAndRejectedAfterSeal() {
  HookTraceRecorder recorder(
      {"build-camera-v34-terminal-seal", "media", "fixture"});
  const std::array before{CameraLifecycleEvidence(
      1, 0, thps8::camera_lifecycle::OuterKind::Assignment)};
  recorder.CameraContinuityTerminalBatchObserved(before);
  recorder.BeginShutdown(0);
  const std::array after{CameraLifecycleEvidence(
      2, 0, thps8::camera_lifecycle::OuterKind::Assignment)};
  recorder.CameraContinuityTerminalBatchObserved(after);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"camera_lifecycle_observations\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_terminal_batches\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_terminal_batch_records\":1") !=
                std::string::npos &&
            trace.find(
                "\"camera_lifecycle_terminal_batches_rejected\":1") !=
                std::string::npos &&
            trace.find(
                "\"camera_lifecycle_terminal_late_observations\":1") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_sequence_last\":1") !=
                std::string::npos &&
            (trace.find(
                 "\"record\":\"camera_lifecycle\",\"provenance\":"
                 "\"terminal_ingress_drain\",\"terminal_batch\":1") !=
                 std::string::npos ||
             trace.find(
                 "\"record\":\"camera_lifecycle_span\",\"provenance\":"
                 "\"terminal_ingress_drain\",\"terminal_batch\":1") !=
                 std::string::npos) &&
            trace.find("\"sequence\":2") == std::string::npos,
        "v34 terminal batches are admitted before shutdown and fail closed after seal");
}

void TestCameraLifecycleV34MalformedTerminalTailIsRejectedAtomically() {
  HookTraceRecorder recorder(
      {"build-camera-v34-terminal-malformed", "media", "fixture"});
  auto malformed = CollectorSweepEvidence(2, true);
  malformed.collector_sweep.caller =
      static_cast<thps8::camera_collector::CallerRole>(0xff);
  const std::array evidence{
      CameraLifecycleEvidence(
          1, 0, thps8::camera_lifecycle::OuterKind::Assignment),
      malformed};
  bool rejected = false;
  try {
    recorder.CameraContinuityTerminalBatchObserved(evidence);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  const auto trace = recorder.Serialize();
  Check(rejected &&
            trace.find("\"camera_lifecycle_observations\":0") !=
                std::string::npos &&
            trace.find("\"camera_collector_observations\":0") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_terminal_batches\":0") !=
                std::string::npos &&
            trace.find("\"camera_lifecycle_terminal_batch_records\":0") !=
                std::string::npos &&
            trace.find(
                "\"provenance\":\"terminal_ingress_drain\"") ==
                std::string::npos,
        "v34 malformed collector-enum tail rejects the whole batch without partial accounting");
}

void ObserveShutdown(
    HookTraceRecorder& recorder, ShutdownLifecycleStage stage,
    ShutdownLifecycleActor actor,
    ShutdownOwnerRelation owner = ShutdownOwnerRelation::NotApplicable) {
  recorder.ShutdownLifecycleObserved({stage, actor, owner});
}

void ObservePublishedShutdownTail(HookTraceRecorder& recorder) {
  ObserveShutdown(recorder, ShutdownLifecycleStage::ShutdownClaimWon,
                  ShutdownLifecycleActor::HooksShutdown);
  ObserveShutdown(recorder, ShutdownLifecycleStage::ProducerGateSealed,
                  ShutdownLifecycleActor::HooksShutdown);
  ObserveShutdown(recorder, ShutdownLifecycleStage::TerminalIngressDrained,
                  ShutdownLifecycleActor::HooksShutdown);
  ObserveShutdown(recorder, ShutdownLifecycleStage::IngressesClosed,
                  ShutdownLifecycleActor::HooksShutdown);
  ObserveShutdown(recorder, ShutdownLifecycleStage::GuestQueueDrained,
                  ShutdownLifecycleActor::HooksShutdown);
  ObserveShutdown(recorder, ShutdownLifecycleStage::ShutdownStateClosed,
                  ShutdownLifecycleActor::HooksShutdown);
  ObserveShutdown(recorder, ShutdownLifecycleStage::PublicationClaimWon,
                  ShutdownLifecycleActor::TerminalPublisher);
  ObserveShutdown(recorder, ShutdownLifecycleStage::TerminalSnapshotReady,
                  ShutdownLifecycleActor::TerminalPublisher);
}

void TestShutdownLifecycleV35PublishedSnapshotIsExactOrderedAndPrivate() {
  HookTraceRecorder recorder(
      {"build-shutdown-v35-published", "media", "fixture"});
  ObserveShutdown(recorder, ShutdownLifecycleStage::RequestObserved,
                  ShutdownLifecycleActor::RuntimeWatcher);
  ObserveShutdown(recorder, ShutdownLifecycleStage::UiQueueAttempted,
                  ShutdownLifecycleActor::RuntimeWatcher);
  ObserveShutdown(recorder, ShutdownLifecycleStage::UiQueueAccepted,
                  ShutdownLifecycleActor::RuntimeWatcher);
  ObserveShutdown(recorder, ShutdownLifecycleStage::UiCallbackClaimed,
                  ShutdownLifecycleActor::UiThread);
  ObserveShutdown(recorder, ShutdownLifecycleStage::PublicationRequested,
                  ShutdownLifecycleActor::UiThread);
  ObservePublishedShutdownTail(recorder);

  const auto trace = recorder.Serialize();
  Check(trace == recorder.Serialize() &&
            trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"record\":\"shutdown_lifetime_terminal_summary\"") !=
                std::string::npos &&
            trace.find("\"evidence_scope\":\"through_terminal_snapshot_ready\"") !=
                std::string::npos &&
            trace.find("\"branch\":\"cooperative_accepted\"") !=
                std::string::npos &&
            trace.find("\"observations\":13") != std::string::npos &&
            trace.find("\"unique_stages\":13") != std::string::npos &&
            trace.find("\"duplicates\":0") != std::string::npos &&
            trace.find("\"invalid_enums\":0") != std::string::npos &&
            trace.find("\"invalid_transitions\":0") != std::string::npos &&
            trace.find("\"expected_stages\":12") != std::string::npos &&
            trace.find("\"expected_stages_observed\":12") !=
                std::string::npos &&
            trace.find("\"unexpected_unique_stages\":0") !=
                std::string::npos &&
            trace.find("\"first_missing_stage\":null") != std::string::npos &&
            trace.find("\"observation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"uniqueness_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"branch_partition_valid\":true") !=
                std::string::npos &&
            trace.find("\"branch_complete\":true") != std::string::npos &&
            trace.find("\"terminal_snapshot_ready\":true") !=
                std::string::npos &&
            trace.find("\"terminal_gate_valid\":true") != std::string::npos,
        "v35 normal publication has exact complete shutdown equations");
  for (std::uint64_t ordinal = 1; ordinal <= 13; ++ordinal) {
    Check(trace.find("\"ordinal\":" + std::to_string(ordinal)) !=
              std::string::npos,
          "v35 accepted shutdown sequence ordinals are contiguous");
  }
  const auto shutdown = trace.substr(trace.find(
      "{\"record\":\"shutdown_lifetime_terminal_summary\""));
  Check(Count(shutdown, "\":1") >= 13 &&
            Count(shutdown, "\"stage\":") == 13 &&
            shutdown.find("0x") == std::string::npos &&
            shutdown.find("private_owner") == std::string::npos &&
            shutdown.find("guest_identity") == std::string::npos &&
            shutdown.find("host_identity") == std::string::npos &&
            shutdown.find("address") == std::string::npos,
        "v35 stage claims are at-most-once and contain no identity material");
}

void TestShutdownLifecycleV35BranchesAndMissingStageClassification() {
  HookTraceRecorder rejected({"build-shutdown-v35-rejected", "media", "fixture"});
  ObserveShutdown(rejected, ShutdownLifecycleStage::RequestObserved,
                  ShutdownLifecycleActor::RuntimeWatcher);
  ObserveShutdown(rejected, ShutdownLifecycleStage::UiQueueAttempted,
                  ShutdownLifecycleActor::RuntimeWatcher);
  ObserveShutdown(rejected, ShutdownLifecycleStage::UiQueueRejected,
                  ShutdownLifecycleActor::RuntimeWatcher);
  const auto rejected_trace = rejected.Serialize();
  Check(rejected_trace.find("\"branch\":\"cooperative_rejected\"") !=
                std::string::npos &&
            rejected_trace.find("\"expected_stages\":3") !=
                std::string::npos &&
            rejected_trace.find("\"branch_complete\":true") !=
                std::string::npos &&
            rejected_trace.find("\"terminal_snapshot_ready\":false") !=
                std::string::npos &&
            rejected_trace.find("\"terminal_gate_valid\":false") !=
                std::string::npos,
        "v35 cooperative queue rejection is complete but never terminal proof");

  HookTraceRecorder owner({"build-shutdown-v35-owner", "media", "fixture"});
  ObserveShutdown(owner, ShutdownLifecycleStage::GuestOwnerExitObserved,
                  ShutdownLifecycleActor::GuestExitCallback,
                  ShutdownOwnerRelation::AuxiliaryGuest);
  ObserveShutdown(owner, ShutdownLifecycleStage::GuestOwnerExitObserved,
                  ShutdownLifecycleActor::GuestExitCallback,
                  ShutdownOwnerRelation::ZeroIdentity);
  ObserveShutdown(owner, ShutdownLifecycleStage::GuestOwnerExitObserved,
                  ShutdownLifecycleActor::GuestExitCallback,
                  ShutdownOwnerRelation::BoundaryOwner);
  ObserveShutdown(owner, ShutdownLifecycleStage::PublicationRequested,
                  ShutdownLifecycleActor::GuestExitCallback,
                  ShutdownOwnerRelation::BoundaryOwner);
  ObservePublishedShutdownTail(owner);
  const auto owner_trace = owner.Serialize();
  Check(owner_trace.find("\"branch\":\"guest_owner_exit\"") !=
                std::string::npos &&
            owner_trace.find("\"observations\":10") != std::string::npos &&
            owner_trace.find("\"expected_stages_observed\":10") !=
                std::string::npos &&
            owner_trace.find("\"owner_relation\":\"boundary_owner\"") !=
                std::string::npos &&
            owner_trace.find(
                "\"guest_exit_observations_by_owner_relation\":{"
                "\"not_applicable\":0,\"boundary_owner\":1,"
                "\"auxiliary_guest\":1,\"zero_identity\":1}") !=
                std::string::npos &&
            owner_trace.find("\"terminal_gate_valid\":true") !=
                std::string::npos,
        "v35 boundary-owner exit is a distinct complete publication branch");

  HookTraceRecorder explicit_publication(
      {"build-shutdown-v35-explicit", "media", "fixture"});
  ObserveShutdown(explicit_publication,
                  ShutdownLifecycleStage::PublicationRequested,
                  ShutdownLifecycleActor::TerminalPublisher);
  ObservePublishedShutdownTail(explicit_publication);
  const auto explicit_trace = explicit_publication.Serialize();
  Check(explicit_trace.find("\"branch\":\"explicit_publication\"") !=
                std::string::npos &&
            explicit_trace.find("\"observations\":9") != std::string::npos &&
            explicit_trace.find("\"expected_stages_observed\":9") !=
                std::string::npos &&
            explicit_trace.find("\"invalid_transitions\":0") !=
                std::string::npos &&
            explicit_trace.find("\"terminal_gate_valid\":true") !=
                std::string::npos,
        "v35 explicit terminal publication is a complete independent branch");

  HookTraceRecorder partial({"build-shutdown-v35-partial", "media", "fixture"});
  ObserveShutdown(partial, ShutdownLifecycleStage::RequestObserved,
                  ShutdownLifecycleActor::RuntimeWatcher);
  const auto partial_trace = partial.Serialize();
  Check(partial_trace.find("\"branch\":\"cooperative_accepted\"") !=
                std::string::npos &&
            partial_trace.find("\"first_missing_stage\":\"ui_queue_attempted\"") !=
                std::string::npos &&
            partial_trace.find("\"branch_complete\":false") !=
                std::string::npos &&
            partial_trace.find("\"terminal_gate_valid\":false") !=
                std::string::npos,
        "v35 partial branch names its first absent shutdown stage");
}

void TestShutdownLifecycleV35RejectsMalformedAndRegressiveObservations() {
  HookTraceRecorder recorder({"build-shutdown-v35-faults", "media", "fixture"});
  recorder.ShutdownLifecycleObserved(
      {static_cast<ShutdownLifecycleStage>(0xff),
       ShutdownLifecycleActor::RuntimeWatcher,
       ShutdownOwnerRelation::NotApplicable});
  recorder.ShutdownLifecycleObserved(
      {ShutdownLifecycleStage::RequestObserved,
       static_cast<ShutdownLifecycleActor>(0xff),
       ShutdownOwnerRelation::NotApplicable});
  recorder.ShutdownLifecycleObserved(
      {ShutdownLifecycleStage::RequestObserved,
       ShutdownLifecycleActor::RuntimeWatcher,
       static_cast<ShutdownOwnerRelation>(0xff)});
  auto trace = recorder.Serialize();
  Check(trace.find("\"observations\":0") != std::string::npos &&
            trace.find("\"unique_stages\":0") != std::string::npos &&
            trace.find("\"invalid_enums\":3") != std::string::npos &&
            trace.find("\"unique_stage_sequence\":[]") != std::string::npos,
        "v35 malformed stage, actor, and owner reject the whole observation without sequence mutation");

  ObserveShutdown(recorder, ShutdownLifecycleStage::UiQueueAttempted,
                  ShutdownLifecycleActor::UiThread,
                  ShutdownOwnerRelation::AuxiliaryGuest);
  ObserveShutdown(recorder, ShutdownLifecycleStage::RequestObserved,
                  ShutdownLifecycleActor::RuntimeWatcher);
  ObserveShutdown(recorder, ShutdownLifecycleStage::RequestObserved,
                  ShutdownLifecycleActor::RuntimeWatcher);
  ObserveShutdown(recorder, ShutdownLifecycleStage::UiQueueAccepted,
                  ShutdownLifecycleActor::RuntimeWatcher);
  ObserveShutdown(recorder, ShutdownLifecycleStage::UiQueueRejected,
                  ShutdownLifecycleActor::RuntimeWatcher);
  trace = recorder.Serialize();
  Check(trace.find("\"observations\":5") != std::string::npos &&
            trace.find("\"unique_stages\":4") != std::string::npos &&
            trace.find("\"duplicates\":1") != std::string::npos &&
            trace.find("\"invalid_transitions\":2") != std::string::npos &&
            trace.find("\"observation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"uniqueness_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"branch_partition_valid\":false") !=
                std::string::npos &&
            trace.find("\"terminal_gate_valid\":false") != std::string::npos,
        "v35 duplicate, invalid actor-owner, and mutually exclusive regression faults remain exactly accounted");
}

void TestShutdownLifecycleV35TerminalSealRejectsLateMutation() {
  HookTraceRecorder recorder({"build-shutdown-v35-seal", "media", "fixture"});
  ObserveShutdown(recorder, ShutdownLifecycleStage::GuestOwnerExitObserved,
                  ShutdownLifecycleActor::GuestExitCallback,
                  ShutdownOwnerRelation::BoundaryOwner);
  ObserveShutdown(recorder, ShutdownLifecycleStage::PublicationRequested,
                  ShutdownLifecycleActor::GuestExitCallback,
                  ShutdownOwnerRelation::BoundaryOwner);
  ObservePublishedShutdownTail(recorder);
  const auto before = recorder.Serialize();
  ObserveShutdown(recorder, ShutdownLifecycleStage::RequestObserved,
                  ShutdownLifecycleActor::RuntimeWatcher);
  recorder.ShutdownLifecycleObserved(
      {static_cast<ShutdownLifecycleStage>(0xff),
       static_cast<ShutdownLifecycleActor>(0xff),
       static_cast<ShutdownOwnerRelation>(0xff)});
  const auto after = recorder.Serialize();
  Check(before == after && before.find("\"observations\":10") !=
                               std::string::npos &&
            before.find("\"unique_stages\":10") != std::string::npos &&
            before.find("\"request_observed\":0") != std::string::npos &&
            before.find("\"invalid_enums\":0") != std::string::npos &&
            before.find("\"terminal_gate_valid\":true") !=
                std::string::npos &&
            Count(before, "\"stage\":") == 10,
        "v35 terminal seal makes valid and malformed late observations byte-identical no-ops");
}

thps8::main_handoff::Evidence MainHandoffEvidence(std::uint64_t sequence) {
  return {.sequence = sequence,
          .ack_entries = 1,
          .ack_returns = 1,
          .ack_expected = 1,
          .ack_unknown = 0,
          .df50_entries = 1,
          .df50_returns = 1,
          .producer_publications = 3,
          .producer_path_a = 1,
          .producer_path_b = 2,
          .producer_unknown = 0,
          .producer_same_thread = 0,
          .producer_other_thread = 3,
          .producer_same_owner = 3,
          .producer_other_owner = 0,
          .coordinator_thread_stable = true,
          .coordinator_exclusive = true,
          .df50_thread_match = true,
          .df50_owner_stable = true,
          .df50_balanced = true,
          .producer_epoch_stable = true,
          .ack_balanced = true,
          .ack_caller_stable = true,
          .ack_thread_match = true,
          .ack_before_coordinator = true,
          .ack_reentered = false,
          .ack_attached = true,
          .nested_scope = false,
          .usable = true};
}

thps8::main_handoff::Counters MainHandoffClosedCounters(
    std::uint64_t count) {
  return {.coordinator_entries = count,
          .coordinator_returns = count,
          .accepted = count,
          .drained = count,
          .pending = 0,
          .owner_bound = true,
          .closed = true};
}

thps8::main_handoff::CaptureCounters MainHandoffCaptureCounters(
    std::uint64_t count) {
  return {.ack_entries = count,
          .ack_returns = count,
          .ack_expected = count,
          .ack_attached = count,
          .coordinator_entries = count,
          .coordinator_returns = count,
          .report_accepted = count};
}

void TestMainHandoffV36BoundaryAndTerminalAccountingIsExactPrivateAndCensored() {
  HookTraceRecorder recorder(
      {"build-main-handoff-v36", "media", "fixture"});
  const auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  recorder.MainHandoffObserved(boundary, MainHandoffEvidence(1));
  auto live = MainHandoffClosedCounters(2);
  live.closed = false;
  live.drained = 1;
  live.pending = 1;
  recorder.MainHandoffIngressCountersObserved(boundary, live);
  recorder.EndBoundary(boundary);
  const std::array terminal{MainHandoffEvidence(2)};
  recorder.MainHandoffTerminalBatchObserved(terminal);
  recorder.MainHandoffIngressTerminalSnapshot(MainHandoffClosedCounters(2),
                                               MainHandoffCaptureCounters(2));

  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find(
                "\"record\":\"main_handoff_span_run\",\"provenance\":"
                "\"owner_boundary_drain\",\"first_boundary\":1") !=
                std::string::npos &&
            trace.find(
                "\"record\":\"main_handoff_span_run\",\"provenance\":"
                "\"terminal_ingress_drain\",\"first_sequence\":2") !=
                std::string::npos &&
            trace.find("\"before_next_boundary\":true") !=
                std::string::npos &&
            trace.find("\"before_next_boundary\":false,"
                       "\"terminal_censored\":true") !=
                std::string::npos &&
            trace.find("\"boundary_drained\":1") != std::string::npos &&
            trace.find("\"terminal_drained\":1") != std::string::npos &&
            trace.find("\"terminal_censored\":1") != std::string::npos &&
            trace.find("\"main_handoff_submission_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_acceptance_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_caller_partition_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_owner_partition_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_df50_balance_valid\":true") !=
                std::string::npos &&
            trace.find(
                "\"main_handoff_capture_counter_balance_valid\":true") !=
                std::string::npos &&
            trace.find("\"capture_epoch_sealed\":true") !=
                std::string::npos &&
            trace.find(
                "\"main_handoff_capture_active_scopes_clear\":true") !=
                std::string::npos &&
            trace.find(
                "\"main_handoff_capture_counter_delta_valid\":true") !=
                std::string::npos &&
            trace.find(
                "\"main_handoff_capture_counter_anomaly_free\":true") !=
                std::string::npos &&
            trace.find(
                "\"main_handoff_capture_report_equation_valid\":true") !=
                std::string::npos &&
            trace.find(
                "\"main_handoff_capture_report_ingress_equation_valid\":true") !=
                std::string::npos &&
            trace.find(
                "\"main_handoff_capture_report_terminally_complete\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_producer_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_ordered_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_terminal_gate_valid\":true") !=
                std::string::npos,
        "v36 boundary and terminal drains compose exactly without granting terminal order proof");
  Check(trace.find("guest_identity") == std::string::npos &&
            trace.find("host_identity") == std::string::npos &&
            trace.find("thread_id") == std::string::npos &&
            trace.find("ring_owner") == std::string::npos &&
            trace.find("link_register") == std::string::npos &&
            trace.find("8234e110") == std::string::npos &&
            trace.find("8234e430") == std::string::npos &&
            trace.find("0x8234") == std::string::npos,
        "v36 handoff trace retains no raw epoch, pointer, owner, LR, or thread identity");
}

void TestMainHandoffV36OpenMalformedAndOrphanEvidenceCannotPass() {
  HookTraceRecorder recorder(
      {"build-main-handoff-v36-faults", "media", "fixture"});
  auto malformed = MainHandoffEvidence(0);
  malformed.df50_entries = 1;
  malformed.df50_returns = 2;
  malformed.producer_publications = 7;
  malformed.producer_path_a = 1;
  malformed.producer_path_b = 1;
  malformed.producer_same_thread = 1;
  malformed.producer_other_thread = 1;
  malformed.producer_same_owner = 1;
  malformed.producer_other_owner = 1;
  malformed.df50_balanced = false;
  malformed.coordinator_exclusive = false;
  malformed.producer_epoch_stable = false;
  malformed.nested_scope = true;
  malformed.usable = false;
  const std::array batch{malformed};
  recorder.MainHandoffTerminalBatchObserved(batch);
  auto counters = MainHandoffClosedCounters(1);
  counters.coordinator_entries = 2;
  counters.nested_entries = 1;
  counters.orphan_coordinator_returns = 1;
  counters.orphan_df50_entries = 2;
  counters.orphan_df50_returns = 3;
  counters.invalid = 1;
  counters.accepted = 1;
  counters.drained = 1;
  counters.wrong_owner_drains = 1;
  // Two submitted results: one accepted and one invalid.
  counters.coordinator_returns = 2;
  recorder.MainHandoffIngressTerminalSnapshot(
      counters, {.coordinator_entries = 2,
                 .coordinator_returns = 2,
                 .nested_entries = 1,
                 .orphan_coordinator_returns = 1,
                 .orphan_df50_entries = 2,
                 .orphan_df50_returns = 3,
                 .report_accepted = 2});
  const auto trace = recorder.Serialize();
  Check(trace.find("\"sequence_zero\":1") != std::string::npos &&
            trace.find("\"nested_entries\":1") != std::string::npos &&
            trace.find("\"orphan_coordinator_returns\":1") !=
                std::string::npos &&
            trace.find("\"orphan_df50_entries\":2") != std::string::npos &&
            trace.find("\"orphan_df50_returns\":3") != std::string::npos &&
            trace.find("\"capture_delta_nested_entries\":1") !=
                std::string::npos &&
            trace.find(
                "\"main_handoff_capture_counter_anomaly_free\":false") !=
                std::string::npos &&
            trace.find("\"rejected_invalid\":1") != std::string::npos &&
            trace.find("\"invalid_spans\":1") != std::string::npos &&
            trace.find("\"coordinator_exclusive\":false") !=
                std::string::npos &&
            trace.find("\"producer_unstable_snapshots\":1") !=
                std::string::npos &&
            trace.find("\"df50_balance_valid\":false") !=
                std::string::npos &&
            trace.find("\"producer_equation_valid\":false") !=
                std::string::npos &&
            trace.find("\"main_handoff_ordered_evidence_complete\":false") !=
                std::string::npos &&
            trace.find("\"main_handoff_terminal_gate_valid\":false") !=
                std::string::npos,
        "v36 open, malformed, nested, orphan, and invalid evidence remains explicit and cannot false-pass");
}

void TestMainHandoffV36ProducerModuloWrapIsExplicitAndExact() {
  HookTraceRecorder recorder(
      {"build-main-handoff-v36-wrap", "media", "fixture"});
  auto wrapped = MainHandoffEvidence(1);
  wrapped.producer_publications = 1;
  wrapped.producer_path_a = std::numeric_limits<std::uint32_t>::max();
  wrapped.producer_path_b = 2;
  wrapped.producer_unknown = 0;
  wrapped.producer_same_thread = 0;
  wrapped.producer_other_thread = 1;
  wrapped.producer_same_owner = 1;
  wrapped.producer_other_owner = 0;
  const std::array batch{wrapped};
  recorder.MainHandoffTerminalBatchObserved(batch);
  recorder.MainHandoffIngressTerminalSnapshot(MainHandoffClosedCounters(1),
                                               MainHandoffCaptureCounters(1));
  const auto trace = recorder.Serialize();
  Check(trace.find("\"producer_caller_sum_mod32\":1") !=
                std::string::npos &&
            trace.find("\"producer_caller_sum_wrapped\":true") !=
                std::string::npos &&
            trace.find("\"producer_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"composed_valid\":false") != std::string::npos &&
            trace.find("\"producer_caller_sum_wraps\":1") !=
                std::string::npos &&
            trace.find("\"main_handoff_producer_equation_valid\":false") !=
                std::string::npos &&
            trace.find("\"main_handoff_terminal_gate_valid\":false") !=
                std::string::npos,
        "v36 modular producer wrap remains explicit but cannot qualify as exact composition");
}

void TestMainHandoffV36ProcessCaptureAnomalyCannotHideBehindCleanIngress() {
  HookTraceRecorder recorder(
      {"build-main-handoff-v36-capture-anomaly", "media", "fixture"});
  const std::array batch{MainHandoffEvidence(1)};
  recorder.MainHandoffTerminalBatchObserved(batch);
  recorder.MainHandoffIngressTerminalSnapshot(
      MainHandoffClosedCounters(1),
      {.coordinator_entries = 2,
       .coordinator_returns = 1,
       .nested_entries = 1,
       .orphan_coordinator_returns = 1,
       .orphan_df50_entries = 1,
       .orphan_df50_returns = 1,
       .report_accepted = 1,
       .delta_valid = false});
  const auto trace = recorder.Serialize();
  Check(trace.find("\"main_handoff_submission_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_acceptance_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"capture_delta_nested_entries\":1") !=
                std::string::npos &&
            trace.find("\"capture_delta_orphan_coordinator_returns\":1") !=
                std::string::npos &&
            trace.find("\"capture_delta_orphan_df50_entries\":1") !=
                std::string::npos &&
            trace.find("\"capture_delta_orphan_df50_returns\":1") !=
                std::string::npos &&
            trace.find(
                "\"main_handoff_capture_counter_balance_valid\":false") !=
                std::string::npos &&
            trace.find(
                "\"main_handoff_capture_counter_delta_valid\":false") !=
                std::string::npos &&
            trace.find(
                "\"main_handoff_capture_counter_anomaly_free\":false") !=
                std::string::npos &&
            trace.find("\"main_handoff_terminal_gate_valid\":false") !=
                std::string::npos,
        "v36 process-static nesting and orphan deltas fail terminal proof even when ingress balances");
}

void TestMainHandoffV36SealedGateReportIsCompleteButNotExactEvidence() {
  HookTraceRecorder recorder(
      {"build-main-handoff-v36-sealed-report", "media", "fixture"});
  auto ingress = MainHandoffClosedCounters(0);
  recorder.MainHandoffIngressTerminalSnapshot(
      ingress, {.coordinator_entries = 1,
                .coordinator_returns = 1,
                .report_rejected = 1});
  const auto terminal = recorder.Serialize();
  Check(terminal.find("\"capture_delta_report_inflight\":0") !=
                std::string::npos &&
            terminal.find("\"capture_delta_report_accepted\":0") !=
                std::string::npos &&
            terminal.find("\"capture_delta_report_rejected\":1") !=
                std::string::npos &&
            terminal.find(
                "\"main_handoff_capture_report_equation_valid\":true") !=
                std::string::npos &&
            terminal.find(
                "\"main_handoff_capture_report_ingress_equation_valid\":true") !=
                std::string::npos &&
            terminal.find(
                "\"main_handoff_capture_report_terminally_complete\":false") !=
                std::string::npos &&
            terminal.find("\"main_handoff_terminal_gate_valid\":false") !=
                std::string::npos,
        "v36 completed post-seal producer report balances capture but cannot qualify as exact next-boundary evidence");
  recorder.MainHandoffIngressTerminalSnapshot({}, {});
  const std::array late{MainHandoffEvidence(1)};
  recorder.MainHandoffTerminalBatchObserved(late);
  Check(recorder.Serialize() == terminal,
        "v36 sealed-gate terminal report remains byte-identically immutable");
}

void TestMainHandoffV36OpenCaptureEpochAndActiveScopesFailClosed() {
  HookTraceRecorder recorder(
      {"build-main-handoff-v36-active-capture", "media", "fixture"});
  const std::array batch{MainHandoffEvidence(1)};
  recorder.MainHandoffTerminalBatchObserved(batch);
  auto capture = MainHandoffCaptureCounters(1);
  capture.active_coordinators = 1;
  capture.active_writers = 1;
  capture.epoch_open = true;
  recorder.MainHandoffIngressTerminalSnapshot(MainHandoffClosedCounters(1),
                                               capture);
  const auto terminal = recorder.Serialize();
  Check(terminal.find("\"capture_epoch_sealed\":false") !=
                std::string::npos &&
            terminal.find("\"capture_active_coordinators\":1") !=
                std::string::npos &&
            terminal.find("\"capture_active_writers\":1") !=
                std::string::npos &&
            terminal.find(
                "\"main_handoff_capture_epoch_sealed\":false") !=
                std::string::npos &&
            terminal.find(
                "\"main_handoff_capture_active_scopes_clear\":false") !=
                std::string::npos &&
            terminal.find("\"main_handoff_terminal_gate_valid\":false") !=
                std::string::npos,
        "v36 an open capture epoch or active coordinator/writer at terminal snapshot fails closed");
}

void TestMainHandoffV36OutsideCoordinatorProducerIsLegitimateWhenPartitioned() {
  HookTraceRecorder recorder(
      {"build-main-handoff-v36-outside-producer", "media", "fixture"});
  const std::array batch{MainHandoffEvidence(1)};
  recorder.MainHandoffTerminalBatchObserved(batch);
  auto capture = MainHandoffCaptureCounters(1);
  capture.producer_publications = 4;
  capture.producer_path_a = 1;
  capture.producer_path_b = 2;
  capture.producer_unknown = 1;
  capture.producer_inside_active_coordinator = 0;
  capture.producer_outside_coordinator = 4;
  recorder.MainHandoffIngressTerminalSnapshot(MainHandoffClosedCounters(1),
                                               capture);
  const auto terminal = recorder.Serialize();
  Check(terminal.find(
            "\"capture_delta_producer_inside_active_coordinator\":0") !=
                std::string::npos &&
            terminal.find(
                "\"capture_delta_producer_outside_coordinator\":4") !=
                std::string::npos &&
            terminal.find(
                "\"main_handoff_capture_producer_partition_valid\":true") !=
                std::string::npos &&
            terminal.find(
                "\"main_handoff_capture_producer_scope_partition_valid\":true") !=
                std::string::npos &&
            terminal.find("\"main_handoff_terminal_gate_valid\":true") !=
                std::string::npos,
        "v36 E068 publications outside coordinator scope remain legitimate when both exact partitions close");
}

void TestMainHandoffV36BudgetLossAndTerminalSealAreFailClosedImmutable() {
  HookTraceRecorder capped(
      {"build-main-handoff-v36-cap", "media", "fixture"},
      {.max_main_handoff_runs = 0});
  const std::array batch{MainHandoffEvidence(1)};
  capped.MainHandoffTerminalBatchObserved(batch);
  capped.MainHandoffIngressTerminalSnapshot(MainHandoffClosedCounters(1),
                                             MainHandoffCaptureCounters(1));
  const auto capped_trace = capped.Serialize();
  Check(capped_trace.find("\"main_handoff_run_cap_losses\":1") != std::string::npos &&
            capped_trace.find("\"main_handoff_boundary_run_cap_losses\":0") !=
                std::string::npos &&
            capped_trace.find("\"main_handoff_terminal_run_cap_losses\":1") !=
                std::string::npos &&
            capped_trace.find(
                "\"main_handoff_representation_equation_valid\":true") !=
                std::string::npos &&
            capped_trace.find(
                "\"main_handoff_ordered_evidence_complete\":false") !=
                std::string::npos &&
            capped_trace.find("\"main_handoff_terminal_gate_valid\":false") !=
                std::string::npos,
        "v36 dedicated record budget accounts loss exactly and fails the evidence gate");

  HookTraceRecorder sealed(
      {"build-main-handoff-v36-seal", "media", "fixture"});
  const auto boundary = sealed.BeginBoundary(MainThread(), 2);
  sealed.OriginalReturned(boundary);
  sealed.MainHandoffTerminalBatchObserved(batch);
  sealed.MainHandoffIngressTerminalSnapshot(MainHandoffClosedCounters(1),
                                             MainHandoffCaptureCounters(1));
  const auto before = sealed.Serialize();
  sealed.MainHandoffTerminalBatchObserved(batch);
  sealed.MainHandoffIngressLifecycleSnapshot({});
  sealed.MainHandoffIngressTerminalSnapshot({}, {});
  sealed.MainHandoffObserved(boundary, MainHandoffEvidence(2));
  sealed.MainHandoffIngressCountersObserved(boundary, {});
  const auto after = sealed.Serialize();
  Check(before == after,
        "v36 terminal snapshot makes every later handoff mutation byte-identically inert");
}

void TestMainHandoffV37Aggregates5500ContiguousSpansLosslessly() {
  HookTraceRecorder recorder(
      {"build-main-handoff-v37-run", "media", "fixture"});
  constexpr std::uint64_t kCount = 5500;
  for (std::uint64_t sequence = 1; sequence <= kCount; ++sequence) {
    const auto boundary = recorder.BeginBoundary(MainThread(), sequence);
    recorder.OriginalReturned(boundary);
    recorder.MainHandoffObserved(boundary, MainHandoffEvidence(sequence));
    recorder.EndBoundary(boundary);
  }
  recorder.MainHandoffIngressTerminalSnapshot(
      MainHandoffClosedCounters(kCount), MainHandoffCaptureCounters(kCount));
  const auto trace = recorder.Serialize();
  Check(Count(trace, "\"record\":\"main_handoff_span_run\"") == 1 &&
            trace.find("\"first_boundary\":1,\"last_boundary\":5500,"
                       "\"boundary_count\":5500") != std::string::npos &&
            trace.find("\"first_sequence\":1,\"last_sequence\":5500,"
                       "\"count\":5500") != std::string::npos &&
            trace.find("\"main_handoff_run_observations\":5500") !=
                std::string::npos &&
            trace.find("\"main_handoff_run_cap_losses\":0") !=
                std::string::npos &&
            trace.find("\"main_handoff_run_representation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_run_endpoint_equations_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_run_provenance_totals_valid\":true") !=
                std::string::npos &&
            trace.find("\"ack_entries\":1,\"ack_returns\":1,\"ack_open\":0,") !=
                std::string::npos &&
            trace.find("\"ack_caller_partition_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_terminal_gate_valid\":true") !=
                std::string::npos,
        "v37 5500 consecutive equal-shape handoffs retain one exact FIFO run");
}

void TestMainHandoffV40AckFaultsAreCriticalPrivateAndImmutable() {
  HookTraceRecorder recorder({"build-main-handoff-v40-fault", "media", "fixture"});
  const auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  auto faulty = MainHandoffEvidence(1);
  faulty.ack_returns = 0;
  faulty.ack_expected = 0;
  faulty.ack_unknown = 1;
  faulty.ack_balanced = false;
  faulty.ack_caller_stable = false;
  faulty.ack_thread_match = false;
  faulty.ack_before_coordinator = false;
  faulty.ack_reentered = true;
  faulty.ack_attached = false;
  faulty.usable = false;
  recorder.MainHandoffObserved(boundary, faulty);
  recorder.EndBoundary(boundary);
  auto capture = MainHandoffCaptureCounters(1);
  capture.ack_attached = 0;
  capture.coordinator_without_ack = 1;
  recorder.MainHandoffIngressTerminalSnapshot(MainHandoffClosedCounters(1), capture);
  const auto sealed = recorder.Serialize();
  recorder.MainHandoffTerminalBatchObserved(std::array{MainHandoffEvidence(2)});
  Check(sealed == recorder.Serialize() &&
            sealed.find("\"record\":\"main_handoff_span_critical\"") != std::string::npos &&
            sealed.find("\"ack_open\":1") != std::string::npos &&
            sealed.find("\"ack_reentered\":true") != std::string::npos &&
            sealed.find("\"main_handoff_terminal_gate_valid\":false") != std::string::npos &&
            sealed.find("8235c8c4") == std::string::npos &&
            sealed.find("thread_id") == std::string::npos,
        "v40 malformed acknowledgement shape is critical, private, and terminally immutable");
}

void TestMainHandoffV40AckCutoffClassificationAndEquationsAreExact() {
  auto serialize = [](thps8::main_handoff::CaptureCounters capture) {
    HookTraceRecorder recorder({"build-main-handoff-v40-cutoff", "media", "fixture"});
    recorder.MainHandoffIngressTerminalSnapshot(MainHandoffClosedCounters(0), capture);
    return recorder.Serialize();
  };
  const auto none = serialize({});
  thps8::main_handoff::CaptureCounters active{};
  active.ack_entries = active.ack_expected = active.active_acknowledgements = 1;
  const auto ack_active = serialize(active);
  thps8::main_handoff::CaptureCounters pending{};
  pending.ack_entries = pending.ack_returns = pending.ack_expected =
      pending.pending_acknowledgements = 1;
  const auto ack_pending = serialize(pending);
  thps8::main_handoff::CaptureCounters attached{};
  attached.ack_entries = attached.ack_returns = attached.ack_expected =
      attached.ack_attached = attached.coordinator_entries =
          attached.active_coordinators = 1;
  const auto coordinator_attached = serialize(attached);
  thps8::main_handoff::CaptureCounters missing{};
  missing.coordinator_entries = missing.active_coordinators =
      missing.coordinator_without_ack = 1;
  const auto coordinator_missing = serialize(missing);
  Check(none.find("\"capture_ack_cutoff_state\":\"no_ack_activity\"") != std::string::npos &&
            ack_active.find("\"capture_ack_cutoff_state\":\"ack_active\"") != std::string::npos &&
            ack_pending.find("\"capture_ack_cutoff_state\":\"ack_returned_pending\"") != std::string::npos &&
            coordinator_attached.find("\"capture_ack_cutoff_state\":\"coordinator_active_with_ack\"") != std::string::npos &&
            coordinator_attached.find("\"main_handoff_capture_ack_coordinator_equation_valid\":true") != std::string::npos &&
            coordinator_missing.find("\"capture_ack_cutoff_state\":\"coordinator_active_without_ack\"") != std::string::npos &&
            coordinator_missing.find("\"main_handoff_capture_counter_anomaly_free\":false") != std::string::npos &&
            coordinator_missing.find("\"main_handoff_terminal_gate_valid\":false") != std::string::npos,
        "v40 terminal summary classifies every exclusive acknowledgement cutoff and fails missing attachment closed");
}

void TestMainHandoffV37SplitsRunsAndRetainsTerminalShape() {
  HookTraceRecorder recorder(
      {"build-main-handoff-v37-splits", "media", "fixture"});
  auto observe = [&](std::uint64_t sequence,
                     thps8::main_handoff::Evidence evidence) {
    const auto boundary = recorder.BeginBoundary(MainThread(), sequence);
    recorder.OriginalReturned(boundary);
    recorder.MainHandoffObserved(boundary, evidence);
    recorder.EndBoundary(boundary);
  };
  observe(1, MainHandoffEvidence(1));
  auto changed = MainHandoffEvidence(2);
  changed.producer_path_a = 2;
  changed.producer_path_b = 1;
  observe(2, changed);
  // Consume a boundary without a handoff, forcing a boundary gap.
  const auto unused = recorder.BeginBoundary(MainThread(), 3);
  recorder.OriginalReturned(unused);
  recorder.EndBoundary(unused);
  observe(4, MainHandoffEvidence(4));
  const auto repeated = recorder.BeginBoundary(MainThread(), 5);
  recorder.OriginalReturned(repeated);
  recorder.MainHandoffObserved(repeated, MainHandoffEvidence(4));
  recorder.EndBoundary(repeated);
  const std::array terminal{MainHandoffEvidence(5), MainHandoffEvidence(6)};
  recorder.MainHandoffTerminalBatchObserved(terminal);
  recorder.MainHandoffIngressTerminalSnapshot(MainHandoffClosedCounters(6),
                                               MainHandoffCaptureCounters(6));
  const auto trace = recorder.Serialize();
  Check(Count(trace, "\"record\":\"main_handoff_span_run\"") == 5 &&
            trace.find("\"provenance\":\"terminal_ingress_drain\","
                       "\"first_sequence\":5,\"last_sequence\":6,"
                       "\"count\":2") != std::string::npos &&
            trace.find("terminal_ingress_drain\",\"first_boundary\"") ==
                std::string::npos &&
            trace.find("\"main_handoff_terminal_censored_observations\":2") !=
                std::string::npos &&
            trace.find("\"main_handoff_representation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_run_endpoint_equations_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_run_provenance_totals_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_handoff_sequence_valid\":false") !=
                std::string::npos,
        "v37 shape, boundary gaps, and repeated sequences split FIFO runs while terminal shape is conserved without boundary claims");
}

void TestMainHandoffV37CutoffCensoringIsBoundedAndExact() {
  auto run = [](std::uint32_t active) {
    HookTraceRecorder recorder(
        {"build-main-handoff-v37-cutoff", "media", "fixture"});
    auto capture = MainHandoffCaptureCounters(0);
    capture.coordinator_entries = active;
    capture.active_coordinators = active;
    capture.ack_entries = active;
    capture.ack_returns = active;
    capture.ack_expected = active;
    capture.ack_attached = active;
    recorder.MainHandoffIngressTerminalSnapshot(MainHandoffClosedCounters(0),
                                                 capture);
    return recorder.Serialize();
  };
  const auto zero = run(0);
  const auto one = run(1);
  const auto two = run(2);
  Check(zero.find("\"capture_cutoff_censored\":0") != std::string::npos &&
            zero.find("\"main_handoff_capture_cutoff_valid\":true") !=
                std::string::npos &&
            one.find("\"capture_cutoff_censored\":1") != std::string::npos &&
            one.find("\"main_handoff_capture_cutoff_cardinality_valid\":true") !=
                std::string::npos &&
            one.find("\"main_handoff_capture_cutoff_partition_valid\":true") !=
                std::string::npos &&
            one.find("\"main_handoff_terminal_gate_valid\":true") !=
                std::string::npos &&
            two.find("\"main_handoff_capture_cutoff_cardinality_valid\":false") !=
                std::string::npos &&
            two.find("\"main_handoff_terminal_gate_valid\":false") !=
                std::string::npos,
        "v37 cutoff permits zero or one semantic-free active coordinator and rejects overlap ambiguity");
}

void TestMainHandoffV37CriticalAndRunLossesAreSeparateAndImmutable() {
  RecorderConfig config{};
  config.max_main_handoff_runs = 0;
  config.max_main_handoff_critical_records = 0;
  HookTraceRecorder recorder(
      {"build-main-handoff-v37-loss", "media", "fixture"}, config);
  const auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  recorder.MainHandoffObserved(boundary, MainHandoffEvidence(1));
  recorder.EndBoundary(boundary);
  auto malformed = MainHandoffEvidence(2);
  malformed.usable = false;
  const std::array terminal{malformed};
  recorder.MainHandoffTerminalBatchObserved(terminal);
  recorder.MainHandoffIngressTerminalSnapshot(MainHandoffClosedCounters(2),
                                               MainHandoffCaptureCounters(2));
  const auto sealed = recorder.Serialize();
  recorder.MainHandoffTerminalBatchObserved(terminal);
  Check(sealed == recorder.Serialize() &&
            sealed.find("\"main_handoff_run_cap_losses\":1") !=
                std::string::npos &&
            sealed.find("\"main_handoff_boundary_run_cap_losses\":1") !=
                std::string::npos &&
            sealed.find("\"main_handoff_terminal_run_cap_losses\":0") !=
                std::string::npos &&
            sealed.find("\"main_handoff_critical_cap_losses\":1") !=
                std::string::npos &&
            sealed.find("\"main_handoff_run_representation_equation_valid\":true") !=
                std::string::npos &&
            sealed.find("\"main_handoff_critical_representation_equation_valid\":true") !=
                std::string::npos &&
            sealed.find("\"main_handoff_run_endpoint_equations_valid\":true") !=
                std::string::npos &&
            sealed.find("\"main_handoff_run_provenance_totals_valid\":true") !=
                std::string::npos &&
            sealed.find("\"main_handoff_terminal_gate_valid\":false") !=
                std::string::npos,
        "v37 run and anomaly losses conserve independently and sealing is byte immutable");
}

thps8::main_tail_task_visit::Evidence MainTailTaskVisitEvidence(
    std::uint64_t sequence, std::uint64_t interval) {
  return {.sequence = sequence,
          .interval_ordinal = interval,
          .task_entries = 1,
          .task_returns = 1,
          .expected_caller_entries = 1,
          .unknown_caller_entries = 0,
          .opaque_entries = 1,
          .opaque_returns = 1,
          .expected_opaque_caller_entries = 1,
          .unknown_opaque_caller_entries = 0,
          .interval_thread_stable = true,
          .task_thread_match = true,
          .task_caller_stable = true,
          .task_balanced = true,
          .reentered = false,
          .opaque_thread_match = true,
          .opaque_caller_stable = true,
          .opaque_balanced = true,
          .opaque_reentered = false,
          .task_before_opaque = true,
          .boundary_thread_match = true,
          .usable = true};
}

thps8::main_tail_task_visit::IngressCounters MainTailTaskIngress(
    std::uint64_t count) {
  return {.submitted = count, .accepted = count, .drained = count,
          .closed = true};
}

thps8::main_tail_task_visit::Counters MainTailTaskCapture(
    std::uint64_t count) {
  return {.intervals_opened = count,
          .intervals_closed = count,
          .report_accepted = count,
          .cutoff_no_interval = 1};
}

void TestMainTailTaskVisitV38FourAxisRunIsExactPrivateAndSealed() {
  HookTraceRecorder recorder({"build-task-v38", "media", "fixture"});
  constexpr std::uint64_t kCount = 5500;
  for (std::uint64_t i = 1; i <= kCount; ++i) {
    const auto boundary = recorder.BeginBoundary(MainThread(), i);
    recorder.OriginalReturned(boundary);
    recorder.MainHandoffObserved(boundary, MainHandoffEvidence(i));
    recorder.MainTailTaskVisitObserved(boundary,
                                       MainTailTaskVisitEvidence(i, 1000 + i));
    recorder.EndBoundary(boundary);
  }
  recorder.MainTailTaskVisitIngressTerminalSnapshot(
      MainTailTaskIngress(kCount), MainTailTaskCapture(kCount));
  const auto trace = recorder.Serialize();
  recorder.MainTailTaskVisitTerminalBatchObserved(
      std::array{MainTailTaskVisitEvidence(5501, 6501)});
  Check(trace == recorder.Serialize() &&
            Count(trace, "\"record\":\"main_tail_task_visit_run\"") == 1 &&
            trace.find("\"first_boundary\":1,\"last_boundary\":5500,"
                       "\"first_handoff_sequence\":1,"
                       "\"last_handoff_sequence\":5500,"
                       "\"first_sequence\":1,\"last_sequence\":5500,"
                       "\"first_interval_ordinal\":1001,"
                       "\"last_interval_ordinal\":6500,\"count\":5500") !=
                std::string::npos &&
            trace.find("\"main_tail_task_visit_run_endpoint_equations_valid\":true") !=
                std::string::npos &&
            trace.find("\"opaque_entries\":1,\"opaque_returns\":1,"
                       "\"opaque_open\":0,"
                       "\"expected_opaque_caller_entries\":1,"
                       "\"unknown_opaque_caller_entries\":0") !=
                std::string::npos &&
            trace.find("\"task_before_opaque\":true") != std::string::npos &&
            trace.find("\"task_opaque_order_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_tail_task_visit_representation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_tail_task_visit_terminal_gate_valid\":true") !=
                std::string::npos &&
            trace.find("thread_id") == std::string::npos &&
            trace.find("0x82") == std::string::npos,
        "v38 task visits aggregate losslessly across boundary, handoff, ingress, and interval axes and seal privately");
}

void TestMainTailTaskVisitV39OpaqueFaultsAreCritical() {
  HookTraceRecorder recorder({"build-task-v39-fault", "media", "fixture"});
  const auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  recorder.MainHandoffObserved(boundary, MainHandoffEvidence(1));
  auto faulty = MainTailTaskVisitEvidence(1, 1);
  faulty.opaque_returns = 0;
  faulty.opaque_balanced = false;
  faulty.opaque_thread_match = false;
  faulty.opaque_caller_stable = false;
  faulty.opaque_reentered = true;
  faulty.task_before_opaque = false;
  faulty.usable = false;
  recorder.MainTailTaskVisitObserved(boundary, faulty);
  recorder.EndBoundary(boundary);
  recorder.MainTailTaskVisitIngressTerminalSnapshot(
      MainTailTaskIngress(1), MainTailTaskCapture(1));
  const auto trace = recorder.Serialize();
  Check(trace.find("\"record\":\"main_tail_task_visit_critical\"") !=
                std::string::npos &&
            trace.find("\"opaque_open\":1") != std::string::npos &&
            trace.find("\"opaque_thread_match\":false") !=
                std::string::npos &&
            trace.find("\"opaque_reentered\":true") != std::string::npos &&
            trace.find("\"task_opaque_order_valid\":false") !=
                std::string::npos &&
            trace.find("\"main_tail_task_visit_terminal_gate_valid\":false") !=
                std::string::npos,
        "v39 opaque balance, caller/thread, reentry, and order faults remain critical and fail closed");
}

void TestMainTailTaskVisitV39AllCutoffStatesAreExact() {
  for (int state = 0; state != 6; ++state) {
    HookTraceRecorder recorder({"build-task-v39-cutoff", "media", "fixture"});
    auto capture = MainTailTaskCapture(0);
    capture.cutoff_no_interval = 0;
    if (state == 0) capture.cutoff_no_interval = 1;
    if (state == 1) capture.cutoff_pre_task = 1;
    if (state == 2) capture.cutoff_task_active = 1;
    if (state == 3) capture.cutoff_between_task_opaque = 1;
    if (state == 4) capture.cutoff_opaque_active = 1;
    if (state == 5) capture.cutoff_post_opaque = 1;
    if (state != 0) capture.intervals_opened = 1;
    recorder.MainTailTaskVisitIngressTerminalSnapshot(MainTailTaskIngress(0),
                                                       capture);
    const auto trace = recorder.Serialize();
    Check(trace.find("\"main_tail_task_visit_cutoff_valid\":true") !=
                  std::string::npos &&
              trace.find("\"main_tail_task_visit_terminal_gate_valid\":true") !=
                  std::string::npos,
          "v39 each exclusive six-state cutoff is exact and terminally censored");
  }
  HookTraceRecorder overlap({"build-task-v39-overlap", "media", "fixture"});
  auto capture = MainTailTaskCapture(0);
  capture.cutoff_no_interval = 0;
  capture.cutoff_task_active = 1;
  capture.cutoff_opaque_active = 1;
  capture.intervals_opened = 1;
  overlap.MainTailTaskVisitIngressTerminalSnapshot(MainTailTaskIngress(0),
                                                    capture);
  const auto trace = overlap.Serialize();
  Check(trace.find("\"main_tail_task_visit_cutoff_valid\":false") !=
                std::string::npos &&
            trace.find("\"main_tail_task_visit_terminal_gate_valid\":false") !=
                std::string::npos,
        "v39 overlapping cutoff states fail closed without semantic overclaim");
}

void TestMainTailTaskVisitV38TerminalProvenancePairFaultAndCutoff() {
  HookTraceRecorder terminal({"build-task-v38-terminal", "media", "fixture"});
  const std::array batch{MainTailTaskVisitEvidence(1, 40),
                         MainTailTaskVisitEvidence(2, 41)};
  terminal.MainTailTaskVisitTerminalBatchObserved(batch);
  terminal.MainTailTaskVisitIngressTerminalSnapshot(
      MainTailTaskIngress(2), MainTailTaskCapture(2));
  const auto terminal_trace = terminal.Serialize();
  Check(terminal_trace.find(
            "\"record\":\"main_tail_task_visit_run\",\"provenance\":"
            "\"terminal_ingress_drain\",\"first_sequence\":1") !=
                std::string::npos &&
            terminal_trace.find("terminal_ingress_drain\",\"first_boundary\"") ==
                std::string::npos,
        "v38 terminal task visits preserve shape without synthetic boundary or handoff pairing");

  HookTraceRecorder unpaired({"build-task-v38-unpaired", "media", "fixture"});
  const auto boundary = unpaired.BeginBoundary(MainThread(), 1);
  unpaired.OriginalReturned(boundary);
  unpaired.MainTailTaskVisitObserved(boundary, MainTailTaskVisitEvidence(1, 1));
  unpaired.EndBoundary(boundary);
  unpaired.MainTailTaskVisitIngressTerminalSnapshot(
      MainTailTaskIngress(1), MainTailTaskCapture(1));
  Check(unpaired.Serialize().find("\"pairing_faults\":1") !=
            std::string::npos &&
        unpaired.Serialize().find("\"main_tail_task_visit_terminal_gate_valid\":false") !=
            std::string::npos,
        "v38 task evidence without a same-boundary handoff is critical and fails closed");

  HookTraceRecorder cutoff({"build-task-v38-cutoff", "media", "fixture"});
  auto capture = MainTailTaskCapture(0);
  capture.cutoff_no_interval = 0;
  capture.cutoff_visit_active = 1;
  capture.cutoff_task_active = 1;
  capture.intervals_opened = 1;
  cutoff.MainTailTaskVisitIngressTerminalSnapshot(MainTailTaskIngress(0), capture);
  const auto cutoff_trace = cutoff.Serialize();
  Check(cutoff_trace.find("\"cutoff_censored\":1") != std::string::npos &&
            cutoff_trace.find("\"main_tail_task_visit_cutoff_valid\":true") !=
                std::string::npos &&
            cutoff_trace.find("\"main_tail_task_visit_terminal_gate_valid\":true") !=
                std::string::npos,
        "v38 one cutoff-active visit is censored rather than fabricated as completed evidence");
}

void TestMainTailTaskVisitV38BudgetsConserveAndFailClosed() {
  RecorderConfig config{};
  config.max_main_tail_task_visit_runs = 0;
  config.max_main_tail_task_visit_critical_records = 0;
  HookTraceRecorder recorder({"build-task-v38-loss", "media", "fixture"},
                             config);
  auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  recorder.MainHandoffObserved(boundary, MainHandoffEvidence(1));
  recorder.MainTailTaskVisitObserved(boundary, MainTailTaskVisitEvidence(1, 1));
  recorder.EndBoundary(boundary);
  boundary = recorder.BeginBoundary(MainThread(), 2);
  recorder.OriginalReturned(boundary);
  recorder.MainTailTaskVisitObserved(boundary, MainTailTaskVisitEvidence(2, 2));
  recorder.EndBoundary(boundary);
  recorder.MainTailTaskVisitIngressTerminalSnapshot(
      MainTailTaskIngress(2), MainTailTaskCapture(2));
  const auto trace = recorder.Serialize();
  Check(trace.find("\"run_losses\":1") != std::string::npos &&
            trace.find("\"boundary_run_losses\":1") != std::string::npos &&
            trace.find("\"terminal_run_losses\":0") != std::string::npos &&
            trace.find("\"critical_losses\":1") != std::string::npos &&
            trace.find("\"main_tail_task_visit_representation_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"main_tail_task_visit_terminal_gate_valid\":false") !=
                std::string::npos,
        "v38 run and critical budgets conserve exact provenance counts and fail closed");
}

void TestGuestQueueV46CleanPathIsExactPrivateAndTerminal() {
  HookTraceRecorder recorder({"build-queue-v46", "media", "fixture"});
  auto snapshot = guest::QueueSnapshot{};
  auto boundary = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(boundary);
  snapshot.owner_bound = true;
  snapshot.counters.bind_attempts = 1;
  snapshot.counters.bind_successes = 1;
  recorder.GuestQueueOwnerBindObserved(boundary,
                                       guest::OwnerBindStatus::Bound,
                                       snapshot);
  snapshot.outstanding = 1;
  snapshot.counters.admission_attempts = 1;
  snapshot.counters.admitted = 1;
  recorder.GuestQueueAdmissionObserved(boundary,
                                       guest::AdmissionStatus::Accepted,
                                       snapshot);
  constexpr std::uint64_t kPrivateCommand = 0xdeadbeef12345678ULL;
  recorder.CommandAdmitted(boundary, kPrivateCommand, 1, 1);
  snapshot.outstanding = 0;
  snapshot.completions_pending = 1;
  snapshot.counters.drain_attempts = 1;
  snapshot.counters.drain_successes = 1;
  snapshot.counters.executor_attempts = 1;
  snapshot.counters.executor_returns = 1;
  snapshot.counters.completed = 1;
  snapshot.counters.completed_success = 1;
  snapshot.counters.completed_mode_guest_call_frame = 1;
  const CompletionObservation completion{
      kPrivateCommand, CompletionStatus::Success, true,
      guest::ExecutionMode::GuestCallFrame};
  recorder.QueueObserved(boundary,
                         {guest::DrainStatus::Drained, 1}, snapshot,
                         {&completion, 1});
  recorder.EndBoundary(boundary);
  snapshot.completions_pending = 0;
  snapshot.sealed = true;
  recorder.GuestQueueTerminalSnapshot(snapshot, 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"record\":\"guest_queue_owner_bind\"") !=
                std::string::npos &&
            trace.find("\"status\":\"bound\"") != std::string::npos &&
            trace.find("\"record\":\"guest_queue_drain\"") !=
                std::string::npos &&
            trace.find("\"status\":\"drained\",\"completed\":1") !=
                std::string::npos &&
            trace.find("\"execution_mode\":\"guest_call_frame\"") !=
                std::string::npos &&
            trace.find("\"admission_partition_valid\":true") !=
                std::string::npos &&
            trace.find("\"bind_partition_valid\":true") !=
                std::string::npos &&
            trace.find("\"drain_partition_valid\":true") !=
                std::string::npos &&
            trace.find("\"executor_attempts_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"admitted_balance_valid\":true") !=
                std::string::npos &&
            trace.find("\"completion_status_partition_valid\":true") !=
                std::string::npos &&
            trace.find("\"execution_mode_partition_valid\":true") !=
                std::string::npos &&
            trace.find("\"terminal_gate_valid\":true") !=
                std::string::npos &&
            trace.find("16045690981402826360") == std::string::npos &&
            trace.find("0x") == std::string::npos,
        "v46 queue trace closes every equation and retains only a command ordinal");
}

void TestGuestQueueV46FaultStatusesAndShutdownCancellationAreVisible() {
  HookTraceRecorder faults({"build-queue-v46-fault", "media", "fixture"});
  auto snapshot = guest::QueueSnapshot{};
  auto boundary = faults.BeginBoundary(MainThread(), 1);
  faults.OriginalReturned(boundary);
  snapshot.counters.bind_attempts = 2;
  snapshot.counters.bind_zero = 1;
  snapshot.counters.bind_conflicts = 1;
  faults.GuestQueueOwnerBindObserved(boundary,
      guest::OwnerBindStatus::ZeroOwner, snapshot);
  faults.GuestQueueOwnerBindObserved(boundary,
      guest::OwnerBindStatus::ConflictingOwner, snapshot);
  snapshot.counters.drain_attempts = 2;
  snapshot.counters.drain_unbound = 1;
  snapshot.counters.drain_wrong_owner = 1;
  faults.QueueObserved(boundary,
                       {guest::DrainStatus::UnboundOwner, 0}, snapshot);
  faults.QueueObserved(boundary,
                       {guest::DrainStatus::WrongOwner, 0}, snapshot);
  faults.EndBoundary(boundary);
  snapshot.sealed = true;
  faults.GuestQueueTerminalSnapshot(snapshot, 0);
  const auto fault_trace = faults.Serialize();
  Check(fault_trace.find("\"status\":\"zero_owner\"") !=
                std::string::npos &&
            fault_trace.find("\"status\":\"conflicting_owner\"") !=
                std::string::npos &&
            fault_trace.find("\"status\":\"unbound_owner\"") !=
                std::string::npos &&
            fault_trace.find("\"status\":\"wrong_owner\"") !=
                std::string::npos &&
            fault_trace.find("\"bind_partition_valid\":true") !=
                std::string::npos &&
            fault_trace.find("\"drain_partition_valid\":true") !=
                std::string::npos &&
            fault_trace.find("\"terminal_gate_valid\":false") !=
                std::string::npos,
        "v46 bind and drain failure vocabularies remain closed and exact");

  HookTraceRecorder cancelled({"build-queue-v46-cancel", "media", "fixture"});
  guest::QueueSnapshot terminal{};
  terminal.owner_bound = true;
  terminal.sealed = true;
  terminal.outstanding = 0;
  terminal.completions_pending = 0;
  terminal.counters.admission_attempts = 2;
  terminal.counters.admitted = 2;
  terminal.counters.completed = 2;
  terminal.counters.completed_cancelled = 2;
  terminal.counters.completed_mode_none = 2;
  cancelled.GuestQueueTerminalSnapshot(terminal, 2);
  const auto cancel_trace = cancelled.Serialize();
  Check(cancel_trace.find("\"completed_cancelled\":2") !=
                std::string::npos &&
            cancel_trace.find("\"shutdown_cancellations\":2") !=
                std::string::npos &&
            cancel_trace.find("\"outstanding\":0") != std::string::npos &&
            cancel_trace.find("\"completions_pending\":0") !=
                std::string::npos &&
            cancel_trace.find("\"observation_equation_valid\":true") !=
                std::string::npos &&
            cancel_trace.find("\"terminal_gate_valid\":true") !=
                std::string::npos,
        "v46 terminal snapshot accounts delivered shutdown cancellations");
}

void TestGuestQueueV46TerminalGateFailsEveryIncompleteProof() {
  const auto gate = [](HookTraceRecorder& recorder) {
    return recorder.Serialize().find("\"terminal_gate_valid\":true") !=
           std::string::npos;
  };

  guest::QueueSnapshot base{};
  base.owner_bound = true;
  base.sealed = true;

  HookTraceRecorder absent({"queue-no-telemetry", "media", "fixture"});
  const auto absent_trace = absent.Serialize();
  Check(absent_trace.find(
            "\"record\":\"guest_queue_terminal\",\"snapshot_seen\":false") !=
                std::string::npos &&
            absent_trace.find("\"terminal_gate_valid\":false") !=
                std::string::npos &&
            absent_trace.find("\"evidence_complete\":false") !=
                std::string::npos,
        "v46 complete absence of queue telemetry fails closed explicitly");

  HookTraceRecorder missing({"queue-missing-terminal", "media", "fixture"});
  missing.GuestQueueLifecycleSnapshot(base);
  Check(!gate(missing), "v46 observed queue requires a terminal snapshot");

  HookTraceRecorder unbound({"queue-unbound-terminal", "media", "fixture"});
  auto snapshot = base;
  snapshot.owner_bound = false;
  unbound.GuestQueueTerminalSnapshot(snapshot, 0);
  Check(!gate(unbound), "v46 terminal queue must prove a bound guest owner");

  HookTraceRecorder outstanding({"queue-outstanding-terminal", "media", "fixture"});
  snapshot = base;
  snapshot.outstanding = 1;
  snapshot.counters.admission_attempts = 1;
  snapshot.counters.admitted = 1;
  outstanding.GuestQueueTerminalSnapshot(snapshot, 0);
  Check(!gate(outstanding), "v46 terminal queue cannot retain outstanding work");

  HookTraceRecorder pending({"queue-pending-terminal", "media", "fixture"});
  snapshot = base;
  snapshot.completions_pending = 1;
  snapshot.counters.admission_attempts = 1;
  snapshot.counters.admitted = 1;
  snapshot.counters.completed = 1;
  snapshot.counters.completed_cancelled = 1;
  snapshot.counters.completed_mode_none = 1;
  pending.GuestQueueTerminalSnapshot(snapshot, 1);
  Check(!gate(pending), "v46 terminal queue must deliver every completion");

  HookTraceRecorder mismatch({"queue-cancel-mismatch", "media", "fixture"});
  snapshot = base;
  snapshot.counters.admission_attempts = 1;
  snapshot.counters.admitted = 1;
  snapshot.counters.completed = 1;
  snapshot.counters.completed_rejected = 1;
  snapshot.counters.completed_mode_none = 1;
  mismatch.GuestQueueTerminalSnapshot(snapshot, 1);
  Check(!gate(mismatch),
        "v46 shutdown cancellations cannot exceed cancelled completions");

  HookTraceRecorder omitted({"queue-observation-omitted", "media", "fixture"});
  snapshot = base;
  snapshot.counters.admission_attempts = 1;
  snapshot.counters.admitted = 1;
  snapshot.counters.completed = 1;
  snapshot.counters.completed_success = 1;
  snapshot.counters.completed_mode_guest_call_frame = 1;
  omitted.GuestQueueTerminalSnapshot(snapshot, 0);
  Check(!gate(omitted),
        "v46 omitted boundary completion observation fails closed");

  HookTraceRecorder duplicate({"queue-observation-duplicate", "media", "fixture"});
  auto boundary = duplicate.BeginBoundary(MainThread(), 1);
  duplicate.OriginalReturned(boundary);
  const CompletionObservation completion{
      0xfeedfaceULL, CompletionStatus::Success, true,
      guest::ExecutionMode::GuestCallFrame};
  snapshot.counters.drain_attempts = 1;
  snapshot.counters.drain_successes = 1;
  snapshot.counters.executor_attempts = 1;
  snapshot.counters.executor_returns = 1;
  duplicate.QueueObserved(boundary, {guest::DrainStatus::Drained, 1},
                          snapshot, {&completion, 1});
  duplicate.QueueObserved(boundary, {guest::DrainStatus::Drained, 1},
                          snapshot, {&completion, 1});
  duplicate.EndBoundary(boundary);
  duplicate.GuestQueueTerminalSnapshot(snapshot, 0);
  Check(!gate(duplicate),
        "v46 duplicate boundary completion observation fails closed");
}

void TestGuestQueueV46HostMigrationIsNotGuestOwnerMismatch() {
  HookTraceRecorder recorder({"build-queue-v46-migrate", "media", "fixture"});
  auto first = recorder.BeginBoundary(MainThread(), 1);
  recorder.OriginalReturned(first);
  recorder.EndBoundary(first);
  auto migrated = MainThread();
  migrated.host_identity += 1;
  auto second = recorder.BeginBoundary(migrated, 2);
  recorder.OriginalReturned(second);
  recorder.EndBoundary(second);
  guest::QueueSnapshot terminal{};
  terminal.owner_bound = true;
  terminal.sealed = true;
  recorder.GuestQueueTerminalSnapshot(terminal, 0);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(migrated, 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"guest_owner_mismatches\":0") != std::string::npos &&
            trace.find("\"host_worker_migrations\":1") !=
                std::string::npos &&
            trace.find("\"thread_mismatches\":0") != std::string::npos &&
            trace.find("\"shutdown_clean\":true") != std::string::npos,
        "v46 host-worker migration is countable while logical guest ownership remains stable");
}

thps8::level_launch::Evidence CleanLevelLaunchEvidence(std::uint64_t sequence,
                                                std::uint32_t level_id) {
  return {.observation = {.caller = thps8::level_launch::CallerClass::LaunchLevel,
                          .level_id = level_id,
                          .manager_class = thps8::level_launch::ManagerClass::Usable,
                          .manager_global_state = thps8::level_launch::ReadState::Stable,
                          .manager_matches_global = true,
                          .pre_level_id_state = thps8::level_launch::ReadState::Stable,
                          .pre_level_id_matches = true,
                          .post_level_id_state = thps8::level_launch::ReadState::Stable,
                          .post_level_id_matches = true,
                          .post_launch_flag_state = thps8::level_launch::ReadState::Stable,
                          .post_launch_flag_matches = true},
          .sequence = sequence,
          .usable = true,
          .producer_owner_match = true,
          .caller_match = true,
          .structural_match = true};
}

void TestLevelLaunchV42RawTerminalProofIsExactPrivateAndFirstWins() {
  HookTraceRecorder recorder(
      {"build-launch-v42", "media", "fixture"},
      {.cadence_window_boundaries = 120,
       .max_observation_records = 0,
       .max_level_launch_records = 2});
  const std::array evidence{CleanLevelLaunchEvidence(1, 0x12345678u),
                            CleanLevelLaunchEvidence(2, 0x87654321u)};
  thps8::level_launch::Counters first{};
  first.accepted = 1;
  first.drained = 1;
  recorder.LevelLaunchBatchObserved(
      LevelLaunchRecordProvenance::BoundaryOwnerDrain,
      std::span<const thps8::level_launch::Evidence>(evidence.data(), 1), first, {});
  thps8::level_launch::Counters terminal_ingress{};
  terminal_ingress.accepted = 2;
  terminal_ingress.drained = 2;
  recorder.LevelLaunchBatchObserved(
      LevelLaunchRecordProvenance::TerminalOwnerDrain,
      std::span<const thps8::level_launch::Evidence>(evidence.data() + 1, 1),
      terminal_ingress, {});
  const thps8::level_launch::CaptureCounterSnapshot capture{
      .entries = 2, .original_calls = 2, .returns = 2};
  recorder.LevelLaunchTerminalSnapshot(true, true, 0, capture,
                                       terminal_ingress, {});
  // A later snapshot cannot repair or corrupt the terminal proof.
  auto corrupt = terminal_ingress;
  corrupt.dropped = 99;
  recorder.LevelLaunchTerminalSnapshot(false, false, 99, {}, corrupt, {});
  recorder.LevelLaunchBatchObserved(
      LevelLaunchRecordProvenance::TerminalOwnerDrain,
      std::span<const thps8::level_launch::Evidence>(evidence.data(), 1),
      corrupt, {});
  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"version\":60") != std::string::npos &&
            serialized.find("\"record\":\"level_launch_evidence\"") !=
                std::string::npos &&
            serialized.find("\"provenance\":\"boundary_owner_drain\"") !=
                std::string::npos &&
            serialized.find("\"provenance\":\"terminal_owner_drain\"") !=
                std::string::npos &&
            serialized.find("\"level_id\":305419896") != std::string::npos &&
            serialized.find("\"level_launch_records\":2") !=
                std::string::npos &&
            serialized.find("\"level_launch_boundary_records\":1") !=
                std::string::npos &&
            serialized.find("\"level_launch_terminal_drain_records\":1") !=
                std::string::npos &&
            serialized.find("\"level_launch_capture_ingress_equation_valid\":true") !=
                std::string::npos &&
            serialized.find("\"level_launch_evidence_complete\":true") !=
                std::string::npos &&
            serialized.find("\"level_launch_evidence_clean\":true") !=
                std::string::npos &&
            serialized.find("\"level_launch_ingress_dropped\":0") !=
                std::string::npos,
        "v42 level-launch proof is exact, provenance-aware, and first-wins");
  Check(serialized.find("manager_address") == std::string::npos &&
            serialized.find("producer_identity") == std::string::npos &&
            serialized.find("guest_pointer") == std::string::npos &&
            serialized.find("title_phase") == std::string::npos &&
            serialized.find("residency") == std::string::npos,
        "v42 launch evidence stays pointer-free and makes no semantic claim");
}

void TestLevelLaunchV42AbsenceNonpoisoningAndDirtyEngagementPoisons() {
  HookTraceRecorder absent({"launch-absent", "media", "fixture"});
  CloseEmptyGuestQueue(absent);
  absent.BeginShutdown(0);
  absent.GuestThreadExited(MainThread(), 0);
  const auto absent_serialized = absent.Serialize();
  Check(absent_serialized.find("\"level_launch_engaged\":false") !=
                std::string::npos &&
            absent_serialized.find("\"level_launch_evidence_complete\":false") !=
                std::string::npos &&
            absent_serialized.find("\"shutdown_clean\":true") !=
                std::string::npos,
        "v42 absent launch evidence is incomplete but nonpoisoning");

  HookTraceRecorder dirty({"launch-dirty", "media", "fixture"});
  auto evidence = CleanLevelLaunchEvidence(1, 7);
  evidence.observation.caller = thps8::level_launch::CallerClass::Unknown;
  evidence.observation.manager_class = thps8::level_launch::ManagerClass::Null;
  evidence.observation.manager_global_state =
      thps8::level_launch::ReadState::Unavailable;
  // Deliberately forge every derived bit. The recorder must recompute the
  // contract from raw closed-vocabulary fields rather than trusting these.
  evidence.caller_match = true;
  evidence.structural_match = true;
  evidence.usable = true;
  thps8::level_launch::Counters ingress{};
  ingress.accepted = 1;
  ingress.drained = 1;
  dirty.LevelLaunchBatchObserved(
      LevelLaunchRecordProvenance::BoundaryOwnerDrain,
      std::span<const thps8::level_launch::Evidence>(&evidence, 1), ingress, {});
  dirty.LevelLaunchTerminalSnapshot(
      true, true, 0,
      {.entries = 1, .original_calls = 1, .returns = 1}, ingress, {});
  CloseEmptyGuestQueue(dirty);
  dirty.BeginShutdown(0);
  dirty.GuestThreadExited(MainThread(), 0);
  const auto dirty_serialized = dirty.Serialize();
  Check(dirty_serialized.find("\"level_launch_evidence_complete\":false") !=
                std::string::npos &&
            dirty_serialized.find("\"level_launch_contract_mismatches\":1") !=
                std::string::npos &&
            dirty_serialized.find("\"level_launch_evidence_clean\":false") !=
                std::string::npos &&
            dirty_serialized.find(
                "\"level_launch_record_ingress_alignment_valid\":false") !=
                std::string::npos &&
            dirty_serialized.find("\"shutdown_clean\":false") !=
                std::string::npos,
        "v42 forged derived launch bits cannot create a clean proof");

  HookTraceRecorder capped(
      {"launch-cap", "media", "fixture"},
      {.cadence_window_boundaries = 120,
       .max_observation_records = 256,
       .max_level_launch_records = 0});
  const auto clean = CleanLevelLaunchEvidence(1, 9);
  thps8::level_launch::Counters capped_ingress{};
  capped_ingress.accepted = 1;
  capped_ingress.drained = 1;
  capped.LevelLaunchBatchObserved(
      LevelLaunchRecordProvenance::BoundaryOwnerDrain,
      std::span<const thps8::level_launch::Evidence>(&clean, 1),
      capped_ingress, {});
  capped.LevelLaunchTerminalSnapshot(
      true, true, 0,
      {.entries = 1, .original_calls = 1, .returns = 1}, capped_ingress, {});
  CloseEmptyGuestQueue(capped);
  capped.BeginShutdown(0);
  capped.GuestThreadExited(MainThread(), 0);
  const auto capped_serialized = capped.Serialize();
  Check(capped_serialized.find("\"level_launch_records\":0") !=
                std::string::npos &&
            capped_serialized.find("\"level_launch_record_cap_losses\":1") !=
                std::string::npos &&
            capped_serialized.find("\"level_launch_record_equation_valid\":true") !=
                std::string::npos &&
            capped_serialized.find("\"level_launch_evidence_complete\":true") !=
                std::string::npos &&
            capped_serialized.find("\"level_launch_evidence_clean\":false") !=
                std::string::npos &&
            capped_serialized.find("\"shutdown_clean\":false") !=
                std::string::npos,
        "v42 dedicated launch-cap loss is conserved explicitly and cannot false-clean");
}

thps8::level_launch_followup::Evidence CleanLaunchGameEvidence(
    std::uint64_t sequence, std::uint32_t token) {
  using namespace thps8::level_launch_followup;
  const Snapshot pre{.coherent_state = ReadState::Stable,
                     .manager_global_state = ReadState::Stable,
                     .request_token_state = ReadState::Stable,
                     .stored_request_state = ReadState::Stable,
                     .launch_flag_state = ReadState::Stable,
                     .manager_class = ManagerClass::Usable,
                     .request_token = token,
                     .stored_request = token,
                     .launch_flag_byte = 0};
  auto post = pre;
  post.launch_flag_byte = 1;
  return {.observation = {.operation = Operation::LaunchGame,
                          .pre = pre,
                          .post = post,
                          .manager_relation = ManagerRelation::Same},
          .sequence = sequence,
          .usable = true,
          .producer_owner_match = true,
          .operation_match = true,
          .structural_match = true};
}

void TestLevelLaunchFollowupV43RawCensusIsExactPrivateAndFirstWins() {
  using namespace thps8::level_launch_followup;
  HookTraceRecorder recorder(
      {"launch-game-v43", "media", "fixture"},
      {.cadence_window_boundaries = 120,
       .max_observation_records = 0,
       .max_level_launch_records = 0,
       .max_level_launch_followup_records = 64});
  const std::array evidence{CleanLaunchGameEvidence(1, 0x12345678u),
                            CleanLaunchGameEvidence(2, 0x87654321u)};
  IngressCounters first{.submitted = 1,
                        .accepted = 1,
                        .drained = 1,
                        .integrity = true};
  const PrebindCounters prebind{.observed = 1,
                                .retained = 1,
                                .replayed = 1,
                                .integrity = true};
  recorder.LevelLaunchFollowupBatchObserved(
      LevelLaunchRecordProvenance::BoundaryOwnerDrain,
      std::span<const Evidence>(evidence.data(), 1), first, prebind);
  IngressCounters terminal{.submitted = 2,
                           .accepted = 2,
                           .drained = 2,
                           .integrity = true};
  recorder.LevelLaunchFollowupBatchObserved(
      LevelLaunchRecordProvenance::TerminalOwnerDrain,
      std::span<const Evidence>(evidence.data() + 1, 1), terminal, prebind);
  recorder.LevelLaunchFollowupTerminalObserved(
      true, true, 0,
      {.entries = 2, .original_calls = 2, .returns = 2}, terminal, prebind);
  auto corrupt = terminal;
  corrupt.dropped = 9;
  recorder.LevelLaunchFollowupTerminalObserved(false, false, 9, {}, corrupt,
                                                {});
  recorder.LevelLaunchFollowupBatchObserved(
      LevelLaunchRecordProvenance::TerminalOwnerDrain,
      std::span<const Evidence>(evidence.data(), 1), corrupt, {});
  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"version\":60") != std::string::npos &&
            Count(serialized,
                  "\"record\":\"level_launch_followup_evidence\"") == 2 &&
            serialized.find("\"operation\":\"launch_game\"") !=
                std::string::npos &&
            serialized.find("\"provenance\":\"boundary_owner_drain\"") !=
                std::string::npos &&
            serialized.find("\"provenance\":\"terminal_owner_drain\"") !=
                std::string::npos &&
            serialized.find("\"level_launch_followup_records\":2") !=
                std::string::npos &&
            serialized.find("\"level_launch_followup_boundary_records\":1") !=
                std::string::npos &&
            serialized.find(
                "\"level_launch_followup_terminal_drain_records\":1") !=
                std::string::npos &&
            serialized.find(
                "\"level_launch_followup_evidence_complete\":true") !=
                std::string::npos &&
            serialized.find("\"level_launch_followup_evidence_clean\":true") !=
                std::string::npos &&
            serialized.find("\"phase_claim_evaluated\":0") !=
                std::string::npos &&
            serialized.find("\"phase_claim_records\":0") !=
                std::string::npos &&
            serialized.find("\"dropped_records\":0") != std::string::npos,
        "v43 LaunchGame census is exact, first-wins, and leaves phase projection untouched");
  const auto record_at =
      serialized.find("\"record\":\"level_launch_followup_evidence\"");
  const auto record_end = serialized.find('\n', record_at);
  const auto record = serialized.substr(record_at, record_end - record_at);
  Check(record.find("address") == std::string::npos &&
            record.find("pointer") == std::string::npos &&
            record.find("completion") == std::string::npos &&
            record.find("residency") == std::string::npos &&
            record.find("phase") == std::string::npos &&
            record.find("lifetime") == std::string::npos,
        "v43 follow-up record is pointer-free and makes no semantic claim");
}

void TestLevelLaunchFollowupV43AbsenceForgeryAndCapsFailClosed() {
  using namespace thps8::level_launch_followup;
  HookTraceRecorder absent({"launch-game-absent", "media", "fixture"});
  CloseEmptyGuestQueue(absent);
  absent.BeginShutdown(0);
  absent.GuestThreadExited(MainThread(), 0);
  const auto absent_trace = absent.Serialize();
  Check(absent_trace.find("\"level_launch_followup_engaged\":false") !=
                std::string::npos &&
            absent_trace.find(
                "\"level_launch_followup_evidence_complete\":false") !=
                std::string::npos &&
            absent_trace.find("\"shutdown_clean\":true") != std::string::npos,
        "v43 absent LaunchGame evidence is incomplete but nonpoisoning");

  HookTraceRecorder forged({"launch-game-forged", "media", "fixture"});
  auto bad = CleanLaunchGameEvidence(1, 7);
  bad.observation.operation = static_cast<Operation>(0xff);
  bad.observation.manager_relation = ManagerRelation::Changed;
  bad.observation.pre.coherent_state = ReadState::Unavailable;
  bad.observation.pre.stored_request = 8;
  bad.observation.post.launch_flag_byte = 2;
  // Keep all producer-supplied derived bits forged true.
  IngressCounters lying{.submitted = 1,
                        .accepted = 1,
                        .drained = 1,
                        .integrity = true};
  forged.LevelLaunchFollowupBatchObserved(
      LevelLaunchRecordProvenance::BoundaryOwnerDrain,
      std::span<const Evidence>(&bad, 1), lying, {});
  forged.LevelLaunchFollowupTerminalObserved(
      true, true, 0,
      {.entries = 1, .original_calls = 1, .returns = 1}, lying, {});
  CloseEmptyGuestQueue(forged);
  forged.BeginShutdown(0);
  forged.GuestThreadExited(MainThread(), 0);
  const auto forged_trace = forged.Serialize();
  Check(forged_trace.find(
            "\"level_launch_followup_contract_mismatches\":1") !=
                std::string::npos &&
            forged_trace.find(
                "\"level_launch_followup_classification_alignment_valid\":false") !=
                std::string::npos &&
            forged_trace.find("\"level_launch_followup_evidence_clean\":false") !=
                std::string::npos &&
            forged_trace.find("\"shutdown_clean\":false") != std::string::npos,
        "v43 raw fields defeat forged follow-up classifications");

  HookTraceRecorder capped(
      {"launch-game-cap", "media", "fixture"},
      {.cadence_window_boundaries = 120,
       .max_observation_records = 0,
       .max_level_launch_records = 0,
       .max_level_launch_followup_records = 0});
  const auto clean = CleanLaunchGameEvidence(1, 9);
  IngressCounters ingress{.submitted = 1,
                          .accepted = 1,
                          .drained = 1,
                          .integrity = true};
  capped.LevelLaunchFollowupBatchObserved(
      LevelLaunchRecordProvenance::BoundaryOwnerDrain,
      std::span<const Evidence>(&clean, 1), ingress, {});
  capped.LevelLaunchFollowupTerminalObserved(
      true, true, 0,
      {.entries = 1, .original_calls = 1, .returns = 1}, ingress, {});
  CloseEmptyGuestQueue(capped);
  capped.BeginShutdown(0);
  capped.GuestThreadExited(MainThread(), 0);
  const auto capped_trace = capped.Serialize();
  Check(capped_trace.find("\"level_launch_followup_records\":0") !=
                std::string::npos &&
            capped_trace.find(
                "\"level_launch_followup_record_cap_losses\":1") !=
                std::string::npos &&
            capped_trace.find(
                "\"level_launch_followup_record_equation_valid\":true") !=
                std::string::npos &&
            capped_trace.find(
                "\"level_launch_followup_evidence_complete\":true") !=
                std::string::npos &&
            capped_trace.find("\"level_launch_followup_evidence_clean\":false") !=
                std::string::npos &&
            capped_trace.find("\"shutdown_clean\":false") != std::string::npos,
        "v43 dedicated follow-up cap loss is exact and cannot false-clean");
}

void TestLevelLaunchCoreV44CensusIsPrivateExactAndFirstWins() {
  using namespace thps8::level_launch_core;
  HookTraceRecorder recorder(
      {"launch-core-v44", "media", "fixture"},
      {.cadence_window_boundaries = 120,
       .max_observation_records = 256,
       .max_level_launch_records = 0,
       .max_level_launch_followup_records = 0,
       .max_level_launch_core_records = 64});
  const std::array evidence{
      Evidence{.observation = {.caller = CallerClass::Unnamed},
               .sequence = 1, .usable = true,
               .producer_owner_match = true, .caller_known = true},
      Evidence{.observation = {.caller = CallerClass::Retry},
               .sequence = 2, .usable = true,
               .producer_owner_match = true, .caller_known = true},
      Evidence{.observation = {.caller = CallerClass::LaunchGame},
               .sequence = 3, .usable = true,
               .producer_owner_match = true, .caller_known = true},
      Evidence{.observation = {.caller = CallerClass::DoneJoinLevelCleanup},
               .sequence = 4, .usable = true,
               .producer_owner_match = true, .caller_known = true}};
  IngressCounters ingress{.submitted = 4, .accepted = 4, .drained = 4,
                          .integrity = true};
  recorder.LevelLaunchCoreBatchObserved(
      LevelLaunchRecordProvenance::BoundaryOwnerDrain,
      std::span<const Evidence>(evidence.data(), 2), ingress, {});
  recorder.LevelLaunchCoreBatchObserved(
      LevelLaunchRecordProvenance::TerminalOwnerDrain,
      std::span<const Evidence>(evidence.data() + 2, 2), ingress, {});
  recorder.LevelLaunchCoreTerminalObserved(
      true, true, 0,
      {.entries = 4, .original_calls = 4, .returns = 4}, ingress, {});
  recorder.LevelLaunchCoreTerminalObserved(false, false, 9, {}, {}, {});
  const auto before_late = recorder.Serialize();
  recorder.LevelLaunchCoreBatchObserved(
      LevelLaunchRecordProvenance::TerminalOwnerDrain,
      std::span<const Evidence>(evidence.data(), 1), {}, {});
  CloseEmptyGuestQueue(recorder);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto serialized = recorder.Serialize();
  Check(serialized.find("\"version\":60") != std::string::npos &&
            Count(serialized, "\"record\":\"level_launch_core_evidence\"") == 4 &&
            serialized.find("\"level_launch_core_boundary_records\":2") != std::string::npos &&
            serialized.find("\"level_launch_core_terminal_drain_records\":2") != std::string::npos &&
            serialized.find("\"level_launch_core_caller_unnamed\":1") != std::string::npos &&
            serialized.find("\"level_launch_core_caller_retry\":1") != std::string::npos &&
            serialized.find("\"level_launch_core_caller_launch_game\":1") != std::string::npos &&
            serialized.find("\"level_launch_core_caller_done_join_level_cleanup\":1") != std::string::npos &&
            serialized.find("\"level_launch_core_evidence_complete\":true") != std::string::npos &&
            serialized.find("\"level_launch_core_evidence_clean\":true") != std::string::npos &&
            serialized.find("\"phase_claim_evaluated\":0") != std::string::npos &&
            serialized.find("level_launch_combined") == std::string::npos &&
            serialized.find("\"shutdown_clean\":true") != std::string::npos,
        "v44 core census is separate, exact, and first-wins");
  const auto at = serialized.find("\"record\":\"level_launch_core_evidence\"");
  const auto end = serialized.find('\n', at);
  const auto record = serialized.substr(at, end - at);
  Check(record.find("8213") == std::string::npos &&
            record.find("8217") == std::string::npos &&
            record.find("8218") == std::string::npos &&
            record.find("address") == std::string::npos &&
            record.find("pointer") == std::string::npos &&
            record.find("residency") == std::string::npos &&
            record.find("lifetime") == std::string::npos &&
            before_late.find("\"level_launch_core_observations\":4") != std::string::npos,
        "v44 records contain only the private-safe class and no semantic claim");
}

void TestLevelLaunchCoreV44AbsenceForgeryUnknownAndCapFailClosed() {
  using namespace thps8::level_launch_core;
  HookTraceRecorder absent({"launch-core-absent", "media", "fixture"});
  CloseEmptyGuestQueue(absent);
  absent.BeginShutdown(0);
  absent.GuestThreadExited(MainThread(), 0);
  const auto absent_trace = absent.Serialize();
  Check(absent_trace.find("\"level_launch_core_engaged\":false") != std::string::npos &&
            absent_trace.find("\"level_launch_core_evidence_complete\":false") != std::string::npos &&
            absent_trace.find("\"shutdown_clean\":true") != std::string::npos,
        "v44 absence is incomplete and nonpoisoning");

  HookTraceRecorder dirty(
      {"launch-core-dirty", "media", "fixture"},
      {.cadence_window_boundaries = 120,
       .max_observation_records = 0,
       .max_level_launch_records = 0,
       .max_level_launch_followup_records = 0,
       .max_level_launch_core_records = 0});
  const Evidence forged{.observation = {.caller = CallerClass::Unknown},
                        .sequence = 1, .usable = true,
                        .producer_owner_match = true, .caller_known = true};
  IngressCounters ingress{.submitted = 1, .accepted = 1, .drained = 1,
                          .unknown_callers = 1, .integrity = false};
  dirty.LevelLaunchCoreBatchObserved(
      LevelLaunchRecordProvenance::BoundaryOwnerDrain,
      std::span<const Evidence>(&forged, 1), ingress, {});
  dirty.LevelLaunchCoreTerminalObserved(
      true, true, 0,
      {.entries = 1, .original_calls = 1, .returns = 1}, ingress, {});
  CloseEmptyGuestQueue(dirty);
  dirty.BeginShutdown(0);
  dirty.GuestThreadExited(MainThread(), 0);
  const auto trace = dirty.Serialize();
  Check(trace.find("\"level_launch_core_caller_unknown\":1") != std::string::npos &&
            trace.find("\"level_launch_core_contract_mismatches\":1") != std::string::npos &&
            trace.find("\"level_launch_core_record_cap_losses\":1") != std::string::npos &&
            trace.find("\"level_launch_core_record_equation_valid\":true") != std::string::npos &&
            trace.find("\"level_launch_core_evidence_complete\":true") != std::string::npos &&
            trace.find("\"level_launch_core_evidence_clean\":false") != std::string::npos &&
            trace.find("\"shutdown_clean\":false") != std::string::npos,
        "v44 recomputation defeats forged classes and conserves cap loss");
}

void TestLevelLaunchPredicateShapeV45ExactPrivateAndDedicated() {
  namespace branch = thps8::level_launch_v55_branch;
  HookTraceRecorder recorder({"build-v55", "media-v55", "evidence-v55"},
                             {.max_observation_records = 0,
                              .max_level_launch_predicate_shape_records = 2});
  const std::array<branch::Evidence, 2> evidence = {{
      {.observation = {.path = branch::Path::EarlyOnly,
                       .early = {.reach = branch::Reach::Returned,
                                 .shape = branch::ReturnShape::ExactZero64},
                       .post = {.reach = branch::Reach::NotReached,
                                .shape = branch::ReturnShape::OtherNoncanonical}},
       .sequence = 1,
       .producer_match = true,
       .usable = true},
      {.observation =
           {.path = branch::Path::EarlyThenPost,
            .early = {.reach = branch::Reach::Returned,
                      .shape = branch::ReturnShape::Low32OneUpperNonzero},
            .post = {.reach = branch::Reach::Returned,
                     .shape = branch::ReturnShape::ExactOne64}},
       .sequence = 2,
       .producer_match = true,
       .usable = true},
  }};
  const branch::IngressCounters ingress = {
      .submitted = 2, .accepted = 2, .drained = 2, .integrity = true};
  const branch::PrebindCounters prebind = {.integrity = true};
  recorder.LevelLaunchPredicateShapeBatchObserved(evidence, ingress, prebind);
  recorder.LevelLaunchPredicateShapeTerminalObserved(
      true, true, 0,
      {.scopes_admitted = 2,
       .scopes_closed_normal = 2,
       .calls_observed = 3,
       .unrelated_lr_calls_ignored = 74579,
       .records_published = 2},
      ingress, prebind);
  const auto trace = recorder.Serialize();
  Check(trace == recorder.Serialize(), "V55 serialization is deterministic");
  Check(trace.find("\"version\":60") != std::string::npos &&
            Count(trace, "\"record\":\"level_launch_predicate_shape\"") == 2 &&
            trace.find("\"path\":\"early_only\"") != std::string::npos &&
            trace.find("\"post_reach\":\"not_reached\"") != std::string::npos &&
            trace.find("\"path\":\"early_then_post\"") != std::string::npos &&
            trace.find("\"early_shape\":\"low32_one_upper_nonzero\"") !=
                std::string::npos &&
            trace.find("\"level_launch_predicate_shape_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"level_launch_predicate_shape_evidence_clean\":true") !=
                std::string::npos &&
            trace.find(
                "\"level_launch_predicate_shape_capture_unrelated_lr_calls_ignored\":74579") !=
                std::string::npos,
        "V55 retains two exact atomic path shapes and proves its terminal");
  Check(trace.find("8217CFD0") == std::string::npos &&
            trace.find("8217D0E8") == std::string::npos &&
            trace.find("0x5155") == std::string::npos,
        "V55 output has no LR or private token");
}

void TestLevelLaunchPredicateShapeV45AbsenceDirtyAndCapFailClosed() {
  namespace branch = thps8::level_launch_v55_branch;
  HookTraceRecorder absent({"build-v55-absent", "media-v55-absent",
                            "evidence-v55-absent"});
  const auto absent_trace = absent.Serialize();
  Check(absent_trace.find("\"level_launch_predicate_shape_engaged\":false") !=
                std::string::npos &&
            absent_trace.find(
                "\"level_launch_predicate_shape_evidence_complete\":false") !=
                std::string::npos,
        "V55 total absence is explicit and does not forge completeness");

  const branch::Evidence dirty = {
      .observation = {.path = branch::Path::EarlyThenPost,
                      .early = {.reach = branch::Reach::Returned,
                                .shape = branch::ReturnShape::OtherNoncanonical},
                      .post = {.reach = branch::Reach::Returned,
                               .shape = branch::ReturnShape::ExactOne64},
                      .poisoned = true},
      .sequence = 1,
      .producer_match = false,
      .usable = false};
  const branch::IngressCounters ingress = {
      .submitted = 1,
      .accepted = 1,
      .drained = 1,
      .producer_mismatches = 1,
      .poisoned = 1,
      .integrity = true};
  const branch::PrebindCounters prebind = {.integrity = true};
  HookTraceRecorder recorder(
      {"build-v55-dirty", "media-v55-dirty", "evidence-v55-dirty"},
      {.max_level_launch_predicate_shape_records = 0});
  recorder.LevelLaunchPredicateShapeBatchObserved(
      std::span<const branch::Evidence>(&dirty, 1), ingress, prebind);
  recorder.LevelLaunchPredicateShapeTerminalObserved(
      true, true, 0,
      {.scopes_admitted = 1,
       .scopes_closed_normal = 1,
       .calls_observed = 2,
       .duplicate_faults = 1,
       .records_published = 1},
      ingress, prebind);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"level_launch_predicate_shape_engaged\":true") !=
                std::string::npos &&
            trace.find("\"level_launch_predicate_shape_record_cap_losses\":1") !=
                std::string::npos &&
            trace.find("\"level_launch_predicate_shape_record_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"level_launch_predicate_shape_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"level_launch_predicate_shape_evidence_clean\":false") !=
                std::string::npos,
        "engaged poison and dedicated cap loss are exact and fail clean");
}

void TestLevelLaunchPredicateShapeV45CaptureConservationAndTransparency() {
  namespace branch = thps8::level_launch_v55_branch;
  const branch::IngressCounters empty_ingress = {.integrity = true};
  const branch::PrebindCounters empty_prebind = {.integrity = true};

  HookTraceRecorder transparent(
      {"build-v55-transparent", "media-v55-transparent",
       "evidence-v55-transparent"});
  transparent.LevelLaunchPredicateShapeTerminalObserved(
      true, true, 0,
      {.calls_ignored_outside_scope = 29,
       .foreign_calls_ignored = 17,
       .unrelated_lr_calls_ignored = 74579},
      empty_ingress, empty_prebind);
  const auto transparent_trace = transparent.Serialize();
  Check(transparent_trace.find(
            "\"level_launch_predicate_shape_capture_calls_ignored_outside_scope\":29") !=
            std::string::npos &&
            transparent_trace.find(
                "\"level_launch_predicate_shape_capture_foreign_calls_ignored\":17") !=
                std::string::npos &&
            transparent_trace.find(
                "\"level_launch_predicate_shape_capture_unrelated_lr_calls_ignored\":74579") !=
                std::string::npos &&
            transparent_trace.find(
                "\"level_launch_predicate_shape_engaged\":false") !=
                std::string::npos,
        "global outside-scope and context/base-foreign calls stay diagnostic and non-engaging");

  HookTraceRecorder discarded(
      {"build-v55-discard", "media-v55-discard", "evidence-v55-discard"});
  discarded.LevelLaunchPredicateShapeTerminalObserved(
      true, true, 0,
      {.scopes_admitted = 1, .scopes_discarded_fault = 1}, empty_ingress,
      empty_prebind);
  const auto discarded_trace = discarded.Serialize();
  Check(discarded_trace.find(
            "\"level_launch_predicate_shape_evidence_complete\":true") !=
            std::string::npos &&
            discarded_trace.find(
                "\"level_launch_predicate_shape_evidence_clean\":false") !=
                std::string::npos,
        "an admitted scope discarded on retail fault cannot pass clean");

  const branch::Evidence early_only = {
      .observation = {.path = branch::Path::EarlyOnly,
                      .early = {.reach = branch::Reach::Returned,
                                .shape = branch::ReturnShape::ExactOne64},
                      .post = {.reach = branch::Reach::NotReached,
                               .shape = branch::ReturnShape::OtherNoncanonical}},
      .sequence = 1,
      .producer_match = true,
      .usable = true};
  const branch::IngressCounters one_ingress = {
      .submitted = 1, .accepted = 1, .drained = 1, .integrity = true};
  HookTraceRecorder forged(
      {"build-v55-forged", "media-v55-forged", "evidence-v55-forged"});
  forged.LevelLaunchPredicateShapeBatchObserved(
      std::span<const branch::Evidence>(&early_only, 1), one_ingress,
      empty_prebind);
  forged.LevelLaunchPredicateShapeTerminalObserved(
      true, true, 0,
      {.scopes_admitted = 1,
       .scopes_closed_normal = 1,
       .calls_observed = 2,
       .records_published = 1},
      one_ingress, empty_prebind);
  const auto forged_trace = forged.Serialize();
  Check(forged_trace.find(
            "\"level_launch_predicate_shape_calls_observed_equation_valid\":false") !=
            std::string::npos &&
            forged_trace.find(
                "\"level_launch_predicate_shape_evidence_complete\":true") !=
                std::string::npos &&
            forged_trace.find(
                "\"level_launch_predicate_shape_evidence_clean\":false") !=
                std::string::npos,
        "forged matching-call cardinality fails the clean conservation gate");
}

void TestManagerSlotTransferV56ExactPrivateAndTerminal() {
  namespace transfer = thps8::manager_slot_transfer_v56;
  HookTraceRecorder recorder(
      {"build-v56", "media-v56", "evidence-v56"},
      {.max_manager_slot_transfer_records = 3});
  const std::array<transfer::Evidence, 3> evidence = {{
      {.observation = {.caller = transfer::CallerClass::CallerA,
                       .manager = transfer::ManagerClass::Usable,
                       .post_current_to_proposed = transfer::Relation::Equal,
                       .pre_state = transfer::ReadState::Stable,
                       .post_state = transfer::ReadState::Stable},
       .sequence = 1, .producer_match = true, .usable = true},
      {.observation = {.caller = transfer::CallerClass::CallerB,
                       .manager = transfer::ManagerClass::Usable,
                       .post_current_to_proposed = transfer::Relation::Equal,
                       .pre_state = transfer::ReadState::Unavailable,
                       .post_state = transfer::ReadState::Stable},
       .sequence = 2, .producer_match = true, .usable = true},
      {.observation = {.caller = transfer::CallerClass::CallerC,
                       .manager = transfer::ManagerClass::Usable,
                       .post_current_to_proposed = transfer::Relation::Equal,
                       .pre_state = transfer::ReadState::Torn,
                       .post_state = transfer::ReadState::Stable},
       .sequence = 3, .producer_match = true, .usable = true},
  }};
  const transfer::IngressCounters ingress = {
      .submitted = 3, .accepted = 3, .drained = 3, .closed = true,
      .admission_integrity = true, .retention_integrity = true};
  const transfer::PrebindCounters prebind = {
      .observed = 1, .retained = 1, .replayed = 1, .bound = true,
      .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  recorder.ManagerSlotTransferBatchObserved(evidence, ingress, prebind);
  recorder.ManagerSlotTransferTerminalObserved(
      true,
      {.calls = 3, .original_attempts = 3, .original_returns = 3,
       .known_callers = 3, .pre_coherent = 1, .pre_unavailable = 1,
       .pre_torn = 1, .post_coherent = 3, .records_published = 3},
      ingress, prebind);
  CloseEmptyGuestQueue(recorder);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace == recorder.Serialize() &&
            Count(trace, "\"record\":\"manager_slot_transfer\"") == 3 &&
            trace.find("\"manager_slot_transfer_caller_caller_a\":1") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_caller_caller_b\":1") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_caller_caller_c\":1") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_usable\":3") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_capture_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_lifecycle_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_evidence_clean\":true") !=
                std::string::npos &&
            trace.find("\"shutdown_clean\":true") != std::string::npos,
        "V56 exact caller/manager/read/relation census closes cleanly");
  Check(trace.find("821418A8") == std::string::npos &&
            trace.find("82185CF4") == std::string::npos &&
            trace.find("82181FDC") == std::string::npos &&
            trace.find("manager_address") == std::string::npos &&
            trace.find("\"proposed\":") == std::string::npos &&
            trace.find("current_value") == std::string::npos &&
            trace.find("producer_token") == std::string::npos,
        "V56 records expose no LR, address, value, or producer identity");
}

void TestManagerSlotTransferV56AbsenceAndDirtyAreFailClosed() {
  namespace transfer = thps8::manager_slot_transfer_v56;
  HookTraceRecorder absent({"build-v56-absent", "media", "fixture"});
  CloseEmptyGuestQueue(absent);
  absent.BeginShutdown(0);
  absent.GuestThreadExited(MainThread(), 0);
  const auto absent_trace = absent.Serialize();
  Check(absent_trace.find("\"manager_slot_transfer_engaged\":false") !=
                std::string::npos &&
            absent_trace.find("\"manager_slot_transfer_evidence_complete\":false") !=
                std::string::npos &&
            absent_trace.find("\"shutdown_clean\":true") != std::string::npos,
        "V56 absence is incomplete and nonpoisoning");

  const transfer::Evidence dirty = {
      .observation = {.caller = transfer::CallerClass::Unknown,
                      .manager = transfer::ManagerClass::Usable,
                      .post_current_to_proposed = transfer::Relation::Equal,
                      .pre_state = transfer::ReadState::Stable,
                      .post_state = transfer::ReadState::Stable,
                      .poisoned = true},
      .sequence = 1, .producer_match = false, .usable = false};
  const transfer::IngressCounters ingress = {
      .submitted = 1, .accepted = 1, .drained = 1,
      .producer_mismatches = 1, .poisoned = 1, .unusable = 1,
      .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  const transfer::PrebindCounters prebind = {
      .bound = true, .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  HookTraceRecorder recorder(
      {"build-v56-dirty", "media", "fixture"},
      {.max_manager_slot_transfer_records = 0});
  recorder.ManagerSlotTransferBatchObserved(
      std::span<const transfer::Evidence>(&dirty, 1), ingress, prebind);
  recorder.ManagerSlotTransferTerminalObserved(
      true,
      {.calls = 1, .original_attempts = 1, .original_returns = 1,
       .unknown_callers = 1, .pre_coherent = 1, .post_coherent = 1,
       .records_published = 1},
      ingress, prebind);
  CloseEmptyGuestQueue(recorder);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"manager_slot_transfer_record_cap_losses\":1") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_record_equation_valid\":true") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_transport_alignment_valid\":true") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_evidence_clean\":false") !=
                std::string::npos &&
            trace.find("\"shutdown_clean\":false") != std::string::npos,
        "V56 dirty engaged evidence is exact but poisons clean shutdown");
}

void TestManagerSlotTransferV56RejectsBrokenEquations() {
  namespace transfer = thps8::manager_slot_transfer_v56;
  HookTraceRecorder recorder({"build-v56-broken", "media", "fixture"});
  const transfer::Evidence evidence = {
      .observation = {.caller = transfer::CallerClass::CallerA,
                      .manager = transfer::ManagerClass::Usable,
                      .post_current_to_proposed = transfer::Relation::Equal,
                      .pre_state = transfer::ReadState::Stable,
                      .post_state = transfer::ReadState::Stable},
      .sequence = 2, .producer_match = true, .usable = true};
  const transfer::IngressCounters ingress = {
      .submitted = 1, .accepted = 1, .drained = 1, .closed = true,
      .admission_integrity = true, .retention_integrity = true};
  const transfer::PrebindCounters prebind = {
      .bound = true, .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  recorder.ManagerSlotTransferBatchObserved(
      std::span<const transfer::Evidence>(&evidence, 1), ingress, prebind);
  recorder.ManagerSlotTransferTerminalObserved(
      true,
      {.calls = 1, .original_attempts = 1, .original_returns = 1,
       .known_callers = 1, .pre_coherent = 1, .post_coherent = 1,
       .records_published = 1},
      ingress, prebind);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"manager_slot_transfer_sequence_equation_valid\":false") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_evidence_complete\":false") !=
                std::string::npos &&
            trace.find("\"manager_slot_transfer_evidence_clean\":false") !=
                std::string::npos,
        "V56 noncontiguous sequence cannot forge a complete terminal");
}

void TestRestartLevelV57ExactPrivateAndTerminal() {
  namespace restart = thps8::restart_level_v57;
  HookTraceRecorder recorder({"build-v57", "media-v57", "evidence-v57"},
                             {.max_restart_level_v57_records = 2});
  const std::array<restart::Evidence, 2> evidence = {{
      {{restart::ConsumerShape::NotObserved, false}, 1, true, true},
      {{restart::ConsumerShape::Observed, false}, 2, true, true},
  }};
  const restart::IngressCounters ingress = {
      .submitted = 2, .accepted = 2, .drained = 2, .closed = true,
      .admission_integrity = true, .retention_integrity = true};
  const restart::PrebindCounters prebind = {
      .observed = 1, .retained = 1, .replayed = 1, .bound = true,
      .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  recorder.RestartLevelV57BatchObserved(evidence, ingress, prebind);
  recorder.RestartLevelV57TerminalObserved(
      true, 0,
      {.outer_calls = 2, .outer_qualified = 2,
       .scopes_requested = 2, .scopes_admitted = 2,
       .scopes_closed_normal = 2,
       .consumer_calls = 1, .consumer_observed = 1,
       .outer_original_attempts = 2, .outer_original_returns = 2,
       .consumer_original_attempts = 1, .consumer_original_returns = 1,
       .records_published = 2}, ingress, prebind);
  CloseEmptyGuestQueue(recorder);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace == recorder.Serialize() &&
            trace.find("\"version\":60") != std::string::npos &&
            Count(trace, "\"record\":\"restart_level_v57\"") == 2 &&
            trace.find("\"consumer\":\"not_observed\"") != std::string::npos &&
            trace.find("\"consumer\":\"observed\"") != std::string::npos &&
            trace.find("\"restart_level_v57_scope_equation_valid\":true") != std::string::npos &&
            trace.find("\"restart_level_v57_barrier_equation_valid\":true") != std::string::npos &&
            trace.find("\"restart_level_v57_consumer_equation_valid\":true") != std::string::npos &&
            trace.find("\"restart_level_v57_record_equation_valid\":true") != std::string::npos &&
            trace.find("\"restart_level_v57_path_equation_valid\":true") != std::string::npos &&
            trace.find("\"restart_level_v57_transport_alignment_valid\":true") != std::string::npos &&
            trace.find("\"restart_level_v57_sequence_equation_valid\":true") != std::string::npos &&
            trace.find("\"restart_level_v57_lifecycle_equation_valid\":true") != std::string::npos &&
            trace.find("\"restart_level_v57_evidence_complete\":true") != std::string::npos &&
            trace.find("\"restart_level_v57_evidence_clean\":true") != std::string::npos &&
            trace.find("\"shutdown_clean\":true") != std::string::npos,
        "V57 exact outer/consumer path census closes cleanly");
  Check(trace.find("821C99D8") == std::string::npos &&
            trace.find("8217F76C") == std::string::npos &&
            trace.find("guest_context") == std::string::npos &&
            trace.find("producer_token") == std::string::npos &&
            trace.find("raw_value") == std::string::npos,
        "V57 output retains no LR, pointer, producer, or raw value");
}

void TestRestartLevelV57AbsenceDirtyAndFirstWins() {
  namespace restart = thps8::restart_level_v57;
  HookTraceRecorder absent({"build-v57-absent", "media", "fixture"});
  CloseEmptyGuestQueue(absent);
  absent.BeginShutdown(0);
  absent.GuestThreadExited(MainThread(), 0);
  const auto absent_trace = absent.Serialize();
  Check(absent_trace.find("\"restart_level_v57_engaged\":false") != std::string::npos &&
            absent_trace.find("\"restart_level_v57_evidence_complete\":false") != std::string::npos &&
            absent_trace.find("\"shutdown_clean\":true") != std::string::npos,
        "V57 absence is incomplete and nonpoisoning");

  HookTraceRecorder dirty({"build-v57-dirty", "media", "fixture"});
  const restart::Evidence evidence = {
      {restart::ConsumerShape::Observed, true}, 1, true, false};
  const restart::IngressCounters ingress = {
      .submitted = 1, .accepted = 1, .drained = 1, .poisoned = 1,
      .unusable = 1, .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  const restart::PrebindCounters prebind = {
      .bound = true, .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  dirty.RestartLevelV57BatchObserved(std::span(&evidence, 1), ingress, prebind);
  dirty.RestartLevelV57TerminalObserved(
      true, 0,
      {.outer_calls = 1, .outer_qualified = 1,
       .scopes_requested = 1, .scopes_admitted = 1,
       .scopes_closed_normal = 1,
       .consumer_calls = 2, .consumer_observed = 2, .duplicate_faults = 1,
       .outer_original_attempts = 1, .outer_original_returns = 1,
       .consumer_original_attempts = 2, .consumer_original_returns = 2,
       .records_published = 1}, ingress, prebind);
  // A later clean-looking snapshot cannot repair the first terminal.
  dirty.RestartLevelV57TerminalObserved(true, 0, {}, {}, {});
  CloseEmptyGuestQueue(dirty);
  dirty.BeginShutdown(0);
  dirty.GuestThreadExited(MainThread(), 0);
  const auto dirty_trace = dirty.Serialize();
  Check(dirty_trace.find("\"restart_level_v57_capture_duplicate_faults\":1") != std::string::npos &&
            dirty_trace.find("\"restart_level_v57_evidence_complete\":true") != std::string::npos &&
            dirty_trace.find("\"restart_level_v57_evidence_clean\":false") != std::string::npos &&
            dirty_trace.find("\"shutdown_clean\":false") != std::string::npos,
        "V57 engaged dirty evidence is complete, first-wins, and poisons shutdown");
}

void TestRestartLevelV57BrokenEquationsCannotComplete() {
  namespace restart = thps8::restart_level_v57;
  HookTraceRecorder recorder({"build-v57-broken", "media", "fixture"});
  const restart::Evidence evidence = {
      {restart::ConsumerShape::Observed, false}, 2, true, true};
  const restart::IngressCounters ingress = {
      .submitted = 1, .accepted = 1, .drained = 1, .closed = true,
      .admission_integrity = true, .retention_integrity = true};
  const restart::PrebindCounters prebind = {
      .bound = true, .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  recorder.RestartLevelV57BatchObserved(std::span(&evidence, 1), ingress, prebind);
  recorder.RestartLevelV57TerminalObserved(
      true, 0,
      {.outer_calls = 1, .outer_qualified = 1,
       .scopes_requested = 1, .scopes_admitted = 1,
       .scopes_closed_normal = 1, .consumer_calls = 1,
       .consumer_observed = 1, .outer_original_attempts = 1,
       .outer_original_returns = 1, .consumer_original_attempts = 1,
       .consumer_original_returns = 1, .records_published = 1},
      ingress, prebind);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"restart_level_v57_sequence_equation_valid\":false") != std::string::npos &&
            trace.find("\"restart_level_v57_evidence_complete\":false") != std::string::npos,
        "V57 sequence gaps cannot forge a complete terminal");
}

void TestRestartLevelV57CaptureRejectionsRequireTransportDisposition() {
  namespace restart = thps8::restart_level_v57;
  const restart::PrebindCounters closed_prebind = {
      .bound = true, .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  const restart::CaptureCounters rejected_capture = {
      .outer_calls = 1, .outer_qualified = 1,
      .scopes_requested = 1, .scopes_admitted = 1,
      .scopes_closed_normal = 1,
      .outer_original_attempts = 1, .outer_original_returns = 1,
      .records_rejected = 1};

  HookTraceRecorder unexplained(
      {"build-v57-unexplained-rejection", "media", "fixture"});
  const restart::IngressCounters empty_ingress = {
      .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  unexplained.RestartLevelV57TerminalObserved(
      true, 0, rejected_capture, empty_ingress, closed_prebind);
  const auto unexplained_trace = unexplained.Serialize();
  Check(unexplained_trace.find(
            "\"restart_level_v57_lifecycle_equation_valid\":false") !=
                std::string::npos &&
            unexplained_trace.find(
            "\"restart_level_v57_evidence_complete\":false") !=
                std::string::npos,
        "V57 unexplained capture rejection cannot forge completeness");

  HookTraceRecorder accounted(
      {"build-v57-accounted-rejection", "media", "fixture"});
  const restart::IngressCounters full_ingress = {
      .submitted = 1, .full = 1, .closed = true,
      .admission_integrity = true, .retention_integrity = true};
  accounted.RestartLevelV57TerminalObserved(
      true, 0, rejected_capture, full_ingress, closed_prebind);
  CloseEmptyGuestQueue(accounted);
  accounted.BeginShutdown(0);
  accounted.GuestThreadExited(MainThread(), 0);
  const auto accounted_trace = accounted.Serialize();
  Check(accounted_trace.find(
            "\"restart_level_v57_lifecycle_equation_valid\":true") !=
                std::string::npos &&
            accounted_trace.find(
            "\"restart_level_v57_evidence_complete\":true") !=
                std::string::npos &&
            accounted_trace.find(
            "\"restart_level_v57_evidence_clean\":false") !=
                std::string::npos &&
            accounted_trace.find("\"shutdown_clean\":false") !=
                std::string::npos,
        "V57 fully accounted capacity rejection is complete but dirty");
}

void TestNotifyBailDoneV58CleanExactAndOtherClasses() {
  namespace bail = thps8::notify_bail_done_v58;
  HookTraceRecorder recorder({"build-v58", "media", "fixture"},
                             {.max_notify_bail_done_v58_records = 2});
  const std::array<bail::Evidence, 2> evidence = {{
      {{bail::CallerClass::ExpectedDirect, bail::InputR3Class::Zero,
        bail::ScriptClass::Zero, bail::ReturnClass::ExactOne}, 1, true, true},
      {{bail::CallerClass::Other, bail::InputR3Class::Nonzero,
        bail::ScriptClass::Nonzero, bail::ReturnClass::ExactOne}, 2, true, true},
  }};
  const bail::IngressCounters ingress = {
      .submitted = 2, .accepted = 2, .drained = 2, .closed = true,
      .admission_integrity = true, .retention_integrity = true};
  const bail::PrebindCounters prebind = {
      .bound = true, .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  recorder.NotifyBailDoneV58BatchObserved(evidence, ingress, prebind);
  recorder.NotifyBailDoneV58TerminalObserved(
      true,
      {.calls = 2, .expected_direct = 1, .other_callers = 1,
       .input_r3_zero = 1, .input_r3_nonzero = 1,
       .script_zero = 1, .script_nonzero = 1,
       .original_attempts = 2, .original_returns = 2,
       .return_exact_one = 2, .records_published = 2}, ingress, prebind);
  CloseEmptyGuestQueue(recorder);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace == recorder.Serialize() &&
            trace.find("\"version\":60") != std::string::npos &&
            Count(trace, "\"record\":\"notify_bail_done_v58\"") == 2 &&
            trace.find("\"caller\":\"expected_direct\"") != std::string::npos &&
            trace.find("\"caller\":\"other\"") != std::string::npos &&
            trace.find("\"input_r3\":\"nonzero\"") != std::string::npos &&
            trace.find("\"script\":\"nonzero\"") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_capture_equation_valid\":true") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_bucket_equations_valid\":true") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_lifecycle_equation_valid\":true") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_evidence_complete\":true") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_evidence_clean\":true") != std::string::npos &&
            trace.find("\"shutdown_clean\":true") != std::string::npos,
        "V58 exact-direct and Other/nonzero classes close cleanly");
  Check(trace.find("8219C03C") == std::string::npos &&
            trace.find("producer_token") == std::string::npos &&
            trace.find("guest_context") == std::string::npos &&
            trace.find("script_r4") == std::string::npos &&
            trace.find("input_r3_raw") == std::string::npos,
        "V58 output retains no LR, pointer, register, or token");
}

void TestNotifyBailDoneV58AbsenceDirtyCapAndFirstWins() {
  namespace bail = thps8::notify_bail_done_v58;
  HookTraceRecorder absent({"build-v58-absent", "media", "fixture"});
  CloseEmptyGuestQueue(absent);
  absent.BeginShutdown(0);
  absent.GuestThreadExited(MainThread(), 0);
  const auto absent_trace = absent.Serialize();
  Check(absent_trace.find("\"notify_bail_done_v58_engaged\":false") != std::string::npos &&
            absent_trace.find("\"notify_bail_done_v58_evidence_complete\":false") != std::string::npos &&
            absent_trace.find("\"shutdown_clean\":true") != std::string::npos,
        "V58 absence is incomplete and nonpoisoning");

  HookTraceRecorder dirty({"build-v58-dirty", "media", "fixture"},
                          {.max_notify_bail_done_v58_records = 0});
  const bail::Evidence evidence = {
      {bail::CallerClass::Other, bail::InputR3Class::Nonzero,
       bail::ScriptClass::Nonzero, bail::ReturnClass::Other}, 1, false, false};
  const bail::IngressCounters ingress = {
      .submitted = 1, .accepted = 1, .drained = 1,
      .producer_mismatches = 1, .unusable = 1, .closed = true,
      .admission_integrity = true, .retention_integrity = true};
  const bail::PrebindCounters prebind = {
      .bound = true, .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  dirty.NotifyBailDoneV58BatchObserved(std::span(&evidence, 1), ingress, prebind);
  dirty.NotifyBailDoneV58TerminalObserved(
      true,
      {.calls = 1, .other_callers = 1, .input_r3_nonzero = 1,
       .script_nonzero = 1, .original_attempts = 1, .original_returns = 1,
       .return_other = 1, .records_published = 1}, ingress, prebind);
  dirty.NotifyBailDoneV58TerminalObserved(true, {}, {}, {});
  CloseEmptyGuestQueue(dirty);
  dirty.BeginShutdown(0);
  dirty.GuestThreadExited(MainThread(), 0);
  const auto trace = dirty.Serialize();
  Check(trace.find("\"notify_bail_done_v58_record_cap_losses\":1") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_ingress_producer_mismatches\":1") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_evidence_complete\":true") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_evidence_clean\":false") != std::string::npos &&
            trace.find("\"shutdown_clean\":false") != std::string::npos,
        "V58 dirty/capped evidence is complete, first-wins, and poisons clean");
}

void TestNotifyBailDoneV58BrokenSequenceAndRejectionReconciliation() {
  namespace bail = thps8::notify_bail_done_v58;
  const bail::PrebindCounters prebind = {
      .bound = true, .closed = true, .admission_integrity = true,
      .retention_integrity = true};
  HookTraceRecorder sequence({"build-v58-sequence", "media", "fixture"});
  const bail::Evidence evidence = {
      {bail::CallerClass::ExpectedDirect, bail::InputR3Class::Zero,
       bail::ScriptClass::Zero, bail::ReturnClass::ExactOne}, 2, true, true};
  const bail::IngressCounters ingress = {
      .submitted = 1, .accepted = 1, .drained = 1, .closed = true,
      .admission_integrity = true, .retention_integrity = true};
  sequence.NotifyBailDoneV58BatchObserved(std::span(&evidence, 1), ingress, prebind);
  sequence.NotifyBailDoneV58TerminalObserved(
      true,
      {.calls = 1, .expected_direct = 1, .input_r3_zero = 1,
       .script_zero = 1, .original_attempts = 1, .original_returns = 1,
       .return_exact_one = 1, .records_published = 1}, ingress, prebind);
  auto trace = sequence.Serialize();
  Check(trace.find("\"notify_bail_done_v58_sequence_equation_valid\":false") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_evidence_complete\":false") != std::string::npos,
        "V58 broken sequence cannot forge completeness");

  HookTraceRecorder rejected({"build-v58-rejected", "media", "fixture"});
  const bail::CaptureCounters capture = {
      .calls = 1, .expected_direct = 1, .input_r3_zero = 1,
      .script_zero = 1, .original_attempts = 1, .original_returns = 1,
      .return_exact_one = 1, .records_rejected = 1};
  const bail::IngressCounters empty = {
      .closed = true, .admission_integrity = true, .retention_integrity = true};
  rejected.NotifyBailDoneV58TerminalObserved(true, capture, empty, prebind);
  trace = rejected.Serialize();
  Check(trace.find("\"notify_bail_done_v58_lifecycle_equation_valid\":false") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_evidence_complete\":false") != std::string::npos,
        "V58 unexplained capture rejection cannot forge completeness");

  HookTraceRecorder accounted({"build-v58-accounted", "media", "fixture"});
  const bail::IngressCounters full = {
      .submitted = 1, .full = 1, .closed = true,
      .admission_integrity = true, .retention_integrity = true};
  accounted.NotifyBailDoneV58TerminalObserved(true, capture, full, prebind);
  CloseEmptyGuestQueue(accounted);
  accounted.BeginShutdown(0);
  accounted.GuestThreadExited(MainThread(), 0);
  trace = accounted.Serialize();
  Check(trace.find("\"notify_bail_done_v58_lifecycle_equation_valid\":true") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_evidence_complete\":true") != std::string::npos &&
            trace.find("\"notify_bail_done_v58_evidence_clean\":false") != std::string::npos &&
            trace.find("\"shutdown_clean\":false") != std::string::npos,
        "V58 accounted rejection is complete but dirty");
}

void TestViewportRegistryV59CleanRemovalAndExactCensor() {
  namespace v59 = thps8::viewport_registry_membership_v59;
  HookTraceRecorder recorder({"build-v59", "media", "fixture"});
  const v59::Observation observation = {
      .caller = v59::CallerClass::Canonical, .request = v59::RequestClass::Insert,
      .pre_fault = v59::ScanFault::None, .post_fault = v59::ScanFault::None,
      .original_returned = true, .pre_valid = true, .post_valid = true,
      .descriptor_read_valid = true, .descriptor_owner_matches = true,
      .count_plus_one = true, .exactly_one_new_pair = true,
      .survivors_unchanged_ordered = true, .no_reuse = true, .usable = true,
      .pre_count = 1, .post_count = 2};
  recorder.ViewportRegistryMembershipV59ObservationObserved(observation);
  recorder.ViewportRegistryMembershipV59ObservationObserved(observation);
  const std::array<v59::PublicEvent, 4> events = {{
      {v59::EventKind::Began, 1, 1, true},
      {v59::EventKind::Began, 2, 2, true},
      {v59::EventKind::Removed, 3, 1, true},
      {v59::EventKind::TerminalCensored, 4, 2, true},
  }};
  const v59::Counters ingress = {
      .insertion_batches = 1, .removal_batches = 1,
      .submitted_insertions = 2, .submitted_removals = 1, .admitted = 2,
      .first_use_admitted = 2,
      .removed = 1, .terminal_censored = 1, .events_published = 4,
      .events_drained = 4, .closed = true, .equations = true, .clean = true};
  const v59::PrebindCounters prebind = {
      .bound = true, .closed = true, .equations = true, .clean = true};
  recorder.ViewportRegistryMembershipV59EventsObserved(events, ingress, prebind);
  recorder.ViewportRegistryMembershipV59TerminalObserved(
      true, {.observations = 2, .usable_insertions = 2,
             .direct_ingress_attempts = 2, .transport_accepts = 2,
             .collector_batches = 1, .collector_candidates = 1},
      ingress, prebind);
  CloseEmptyGuestQueue(recorder);
  recorder.BeginShutdown(0);
  recorder.GuestThreadExited(MainThread(), 0);
  const auto trace = recorder.Serialize();
  Check(trace == recorder.Serialize() && trace.find("\"version\":60") != std::string::npos &&
            Count(trace, "\"record\":\"viewport_registry_membership_v59_observation\"") == 2 &&
            Count(trace, "\"record\":\"viewport_registry_membership_v59_event\"") == 4 &&
            trace.find("\"kind\":\"terminal_censored\"") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_removed\":1") != std::string::npos &&
            trace.find("\"viewport_registry_v59_evidence_complete\":true") != std::string::npos &&
            trace.find("\"viewport_registry_v59_evidence_clean\":true") != std::string::npos,
        "V59 exact removal plus terminal censor is complete and clean");
  Check(trace.find("\"node\"") == std::string::npos &&
            trace.find("\"owner\"") == std::string::npos &&
            trace.find("\"descriptor\"") == std::string::npos &&
            trace.find("\"producer_token\"") == std::string::npos,
        "V59 JSON is pointer- and identity-free");
}

void TestViewportRegistryV59RequiresRemovalAndTerminalIsFirstWins() {
  namespace v59 = thps8::viewport_registry_membership_v59;
  HookTraceRecorder recorder({"build-v59-censor-only", "media", "fixture"});
  const v59::Observation observation = {
      .caller = v59::CallerClass::Canonical, .request = v59::RequestClass::Insert,
      .original_returned = true, .pre_valid = true, .post_valid = true,
      .descriptor_read_valid = true, .descriptor_owner_matches = true,
      .count_plus_one = true, .exactly_one_new_pair = true,
      .survivors_unchanged_ordered = true, .no_reuse = true, .usable = true};
  recorder.ViewportRegistryMembershipV59ObservationObserved(observation);
  const std::array<v59::PublicEvent, 2> events = {{
      {v59::EventKind::Began, 1, 1, true},
      {v59::EventKind::TerminalCensored, 2, 1, true},
  }};
  const v59::Counters ingress = {
      .submitted_insertions = 1, .admitted = 1, .first_use_admitted = 1,
      .terminal_censored = 1,
      .events_published = 2, .events_drained = 2, .closed = true,
      .equations = true, .clean = true};
  const v59::PrebindCounters prebind = {
      .bound = true, .closed = true, .equations = true, .clean = true};
  recorder.ViewportRegistryMembershipV59EventsObserved(events, ingress, prebind);
  recorder.ViewportRegistryMembershipV59TerminalObserved(
      true, {.observations = 1, .usable_insertions = 1,
             .direct_ingress_attempts = 1, .transport_accepts = 1}, ingress, prebind);
  recorder.ViewportRegistryMembershipV59TerminalObserved(false, {}, {}, {});
  const auto sealed = recorder.Serialize();
  recorder.ViewportRegistryMembershipV59ObservationObserved({});
  recorder.ViewportRegistryMembershipV59EventsObserved(events, {}, {});
  Check(sealed == recorder.Serialize() &&
            sealed.find("\"viewport_registry_v59_terminal_seen\":true") != std::string::npos &&
            sealed.find("\"viewport_registry_v59_evidence_complete\":false") != std::string::npos,
        "V59 censor-only evidence cannot complete and first terminal wins");
}

void TestViewportRegistryV59ExactPairRestartPolicyIsPublicAndFailClosed() {
  namespace v59 = thps8::viewport_registry_membership_v59;
  const v59::Observation observation = {
      .caller = v59::CallerClass::Canonical,
      .request = v59::RequestClass::Insert,
      .original_returned = true,
      .pre_valid = true,
      .post_valid = true,
      .descriptor_read_valid = true,
      .descriptor_owner_matches = true,
      .count_plus_one = true,
      .exactly_one_new_pair = true,
      .survivors_unchanged_ordered = true,
      .no_reuse = true,
      .usable = true};
  const std::array<v59::PublicEvent, 4> events = {{
      {v59::EventKind::Began, 1, 1, true},
      {v59::EventKind::Removed, 2, 1, true},
      {v59::EventKind::Began, 3, 2, true},
      {v59::EventKind::Removed, 4, 2, true},
  }};
  const v59::Counters ingress = {
      .insertion_batches = 2,
      .removal_batches = 2,
      .submitted_insertions = 2,
      .submitted_removals = 2,
      .admitted = 2,
      .first_use_admitted = 1,
      .exact_pair_reuse_admitted = 1,
      .removed = 2,
      .events_published = 4,
      .events_drained = 4,
      .closed = true,
      .equations = true,
      .clean = true};
  const v59::PrebindCounters prebind = {
      .bound = true, .closed = true, .equations = true, .clean = true};
  HookTraceRecorder recorder({"build-v61-restart", "media", "fixture"});
  recorder.ViewportRegistryMembershipV59ObservationObserved(observation);
  recorder.ViewportRegistryMembershipV59ObservationObserved(observation);
  recorder.ViewportRegistryMembershipV59EventsObserved(events, ingress, prebind);
  recorder.ViewportRegistryMembershipV59TerminalObserved(
      true,
      {.observations = 2,
       .usable_insertions = 2,
       .direct_ingress_attempts = 2,
       .transport_accepts = 2,
       .collector_batches = 2,
       .collector_candidates = 2},
      ingress, prebind);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_first_use_admitted\":1") !=
                std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_exact_pair_reuse_admitted\":1") !=
                std::string::npos &&
            trace.find("\"viewport_registry_v66_allocator_owner_restart_admitted\":0") !=
                std::string::npos &&
            trace.find("\"viewport_registry_v59_exact_pair_restart_policy_valid\":true") !=
                std::string::npos &&
            trace.find("\"viewport_registry_v66_allocator_owner_restart_policy_valid\":true") !=
                std::string::npos &&
            trace.find("\"viewport_registry_v59_evidence_complete\":true") !=
                std::string::npos &&
            trace.find("\"viewport_registry_v59_evidence_clean\":true") !=
                std::string::npos,
        "schema 60 reports a clean exact-pair restart without identities");
  Check(trace.find("\"node\"") == std::string::npos &&
            trace.find("\"owner\"") == std::string::npos &&
            trace.find("\"descriptor\"") == std::string::npos,
        "restart policy serialization remains pointer-free");

  auto tampered = ingress;
  ++tampered.exact_pair_reuse_admitted;
  HookTraceRecorder forged({"build-v61-restart-forged", "media", "fixture"});
  forged.ViewportRegistryMembershipV59ObservationObserved(observation);
  forged.ViewportRegistryMembershipV59ObservationObserved(observation);
  forged.ViewportRegistryMembershipV59EventsObserved(events, tampered, prebind);
  forged.ViewportRegistryMembershipV59TerminalObserved(
      true,
      {.observations = 2,
       .usable_insertions = 2,
       .direct_ingress_attempts = 2,
       .transport_accepts = 2,
       .collector_batches = 2,
       .collector_candidates = 2},
      tampered, prebind);
  const auto forged_trace = forged.Serialize();
  Check(forged_trace.find(
            "\"viewport_registry_v59_exact_pair_restart_policy_valid\":false") !=
                std::string::npos &&
            forged_trace.find("\"viewport_registry_v59_ingress_report_valid\":false") !=
                std::string::npos &&
            forged_trace.find("\"viewport_registry_v59_evidence_complete\":false") !=
                std::string::npos &&
            forged_trace.find("\"viewport_registry_v59_evidence_clean\":false") !=
                std::string::npos,
        "restart counter tampering fails report and evidence closed");

  auto ungrounded = ingress;
  --ungrounded.exact_pair_reuse_admitted;
  ++ungrounded.allocator_owner_restart_admitted;
  HookTraceRecorder authority_forged(
      {"build-v66-authority-forged", "media", "fixture"});
  authority_forged.ViewportRegistryMembershipV59ObservationObserved(observation);
  authority_forged.ViewportRegistryMembershipV59ObservationObserved(observation);
  authority_forged.ViewportRegistryMembershipV59EventsObserved(
      events, ungrounded, prebind);
  authority_forged.ViewportRegistryMembershipV59TerminalObserved(
      true,
      {.observations = 2,
       .usable_insertions = 2,
       .direct_ingress_attempts = 2,
       .transport_accepts = 2,
       .collector_batches = 2,
       .collector_candidates = 2},
      ungrounded, prebind);
  const auto authority_forged_trace = authority_forged.Serialize();
  Check(authority_forged_trace.find(
            "\"viewport_registry_v66_allocator_owner_restart_policy_valid\":true") !=
                std::string::npos &&
            authority_forged_trace.find(
                "\"viewport_registry_v66_allocator_authority_bound_valid\":false") !=
                std::string::npos &&
            authority_forged_trace.find(
                "\"viewport_registry_v59_evidence_complete\":false") !=
                std::string::npos,
        "schema 60 rejects owner-restart authority without known allocator lineage");
}

void TestViewportRegistryV59RejectsForgedContractsAndIndependentCaps() {
  namespace v59 = thps8::viewport_registry_membership_v59;
  HookTraceRecorder recorder({"build-v59-dirty", "media", "fixture"},
      {.max_viewport_registry_v59_observation_records = 0,
       .max_viewport_registry_v59_event_records = 0});
  v59::Observation forged{};
  forged.usable = true;
  recorder.ViewportRegistryMembershipV59ObservationObserved(forged);
  const v59::PublicEvent event{v59::EventKind::Removed, 2, 0, false};
  recorder.ViewportRegistryMembershipV59EventsObserved(std::span(&event, 1), {}, {});
  recorder.ViewportRegistryMembershipV59TerminalObserved(true,
      {.observations = 1, .unusable_observations = 1}, {}, {});
  const auto trace = recorder.Serialize();
  Check(trace.find("\"viewport_registry_v59_observation_cap_losses\":1") != std::string::npos &&
            trace.find("\"viewport_registry_v59_event_cap_losses\":1") != std::string::npos &&
            trace.find("\"viewport_registry_v59_observation_contract_mismatches\":1") != std::string::npos &&
            trace.find("\"viewport_registry_v59_event_contract_mismatches\":1") != std::string::npos &&
            trace.find("\"viewport_registry_v59_sequence_equation_valid\":false") != std::string::npos &&
            trace.find("\"viewport_registry_v59_evidence_complete\":false") != std::string::npos,
        "V59 recomputes contracts and reports both dedicated caps");
}

void TestViewportRegistryV59AdversarialEngagementLifecycleAndReports() {
  namespace v59 = thps8::viewport_registry_membership_v59;
  const v59::PrebindCounters closed_prebind = {
      .bound = true, .closed = true, .equations = true, .clean = true};

  HookTraceRecorder absent({"build-v59-absent", "media", "fixture"});
  const auto absent_trace = absent.Serialize();
  Check(absent_trace.find("\"viewport_registry_v59_engaged\":false") != std::string::npos,
        "V59 true absence remains nonpoisoning");

  HookTraceRecorder clean_empty({"build-v59-clean-empty", "media", "fixture"});
  v59::Counters empty_ingress{};
  empty_ingress.closed = true;
  empty_ingress.equations = true;
  empty_ingress.clean = true;
  clean_empty.ViewportRegistryMembershipV59TerminalObserved(
      true, {}, empty_ingress, closed_prebind);
  CloseEmptyGuestQueue(clean_empty);
  clean_empty.BeginShutdown(0);
  clean_empty.GuestThreadExited(MainThread(), 0);
  const auto clean_empty_trace = clean_empty.Serialize();
  Check(clean_empty_trace.find("\"viewport_registry_v59_terminal_seen\":true") != std::string::npos &&
            clean_empty_trace.find("\"viewport_registry_v59_engaged\":false") != std::string::npos &&
            clean_empty_trace.find("\"viewport_registry_v59_evidence_complete\":false") != std::string::npos &&
            clean_empty_trace.find("\"shutdown_clean\":true") != std::string::npos,
        "V59 clean empty bound/closed terminal is absent, incomplete, and nonpoisoning");

  HookTraceRecorder removal_only({"build-v59-removal-only", "media", "fixture"});
  const v59::Counters removal_dirty = {
      .removal_batches = 1, .submitted_removals = 1, .rejected_removals = 1,
      .removal_rejected_unmatched = 1,
      .unmatched_removals = 1, .closed = true, .equations = true, .clean = false};
  removal_only.ViewportRegistryMembershipV59TerminalObserved(
      true, {.collector_batches = 1, .collector_candidates = 1},
      removal_dirty, closed_prebind);
  auto trace = removal_only.Serialize();
  Check(trace.find("\"viewport_registry_v59_engaged\":true") != std::string::npos &&
            trace.find("\"viewport_registry_v59_evidence_complete\":false") != std::string::npos,
        "V59 removal-only dirty activity cannot bypass engagement");

  HookTraceRecorder lifecycle({"build-v59-lifecycle", "media", "fixture"});
  const std::array<v59::PublicEvent, 4> malformed = {{
      {v59::EventKind::Removed, 1, 7, true},
      {v59::EventKind::Began, 2, 8, true},
      {v59::EventKind::Began, 3, 8, true},
      {v59::EventKind::TerminalCensored, 4, 9, true},
  }};
  lifecycle.ViewportRegistryMembershipV59EventsObserved(malformed, {}, {});
  lifecycle.ViewportRegistryMembershipV59TerminalObserved(true, {}, {}, {});
  trace = lifecycle.Serialize();
  Check(trace.find("\"viewport_registry_v59_lifecycle_faults\":3") != std::string::npos &&
            trace.find("\"viewport_registry_v59_lifecycle_active\":1") != std::string::npos &&
            trace.find("\"viewport_registry_v59_lifecycle_equation_valid\":false") != std::string::npos,
        "V59 rejects termination-before-begin, duplicate begin, unknown censor, and leftovers");

  HookTraceRecorder batch({"build-v59-batch", "media", "fixture"});
  const v59::Counters one_batch = {
      .removal_batches = 1, .closed = true, .equations = true, .clean = true};
  batch.ViewportRegistryMembershipV59TerminalObserved(
      true, {.collector_batches = 2}, one_batch, closed_prebind);
  trace = batch.Serialize();
  Check(trace.find("\"viewport_registry_v59_bridge_equation_valid\":false") != std::string::npos,
        "V59 collector batch accounting is exact");

  HookTraceRecorder reports({"build-v59-reports", "media", "fixture"});
  auto forged_ingress = v59::Counters{};
  forged_ingress.closed = true;
  forged_ingress.equations = true;
  forged_ingress.clean = false;
  auto forged_prebind = closed_prebind;
  forged_prebind.clean = false;
  reports.ViewportRegistryMembershipV59TerminalObserved(
      true, {}, forged_ingress, forged_prebind);
  trace = reports.Serialize();
  Check(trace.find("\"viewport_registry_v59_ingress_report_valid\":false") != std::string::npos &&
            trace.find("\"viewport_registry_v59_prebind_report_valid\":false") != std::string::npos,
        "V59 independently rejects forged clean reports");

  HookTraceRecorder invalid({"build-v59-invalid-enums", "media", "fixture"});
  v59::Observation bad_observation{};
  bad_observation.caller = static_cast<v59::CallerClass>(255);
  invalid.ViewportRegistryMembershipV59ObservationObserved(bad_observation);
  const v59::PublicEvent bad_event{
      static_cast<v59::EventKind>(255), 1, 1, true};
  invalid.ViewportRegistryMembershipV59EventsObserved(
      std::span(&bad_event, 1), {}, {});
  invalid.ViewportRegistryMembershipV59TerminalObserved(true, {}, {}, {});
  trace = invalid.Serialize();
  Check(trace.find("\"viewport_registry_v59_observation_contract_mismatches\":1") != std::string::npos &&
            trace.find("\"viewport_registry_v59_event_contract_mismatches\":1") != std::string::npos &&
            trace.find("\"caller\":null") != std::string::npos &&
            trace.find("\"kind\":null") != std::string::npos,
        "V59 invalid enums are serialized safely and fail closed");
}

void TestViewportRegistryV59RejectionCausesAreExactPrivateAndFailClosed() {
  namespace v59 = thps8::viewport_registry_membership_v59;
  const v59::PrebindCounters prebind = {
      .bound = true, .closed = true, .equations = true, .clean = true};
  const v59::Counters causes = {
      .insertion_batches = 8, .removal_batches = 7,
      .submitted_insertions = 28, .submitted_removals = 36,
      .rejected_insertions = 28, .rejected_removals = 36,
      .insertion_rejected_closed = 1,
      .insertion_rejected_incomplete = 2,
      .insertion_rejected_producer = 3,
      .insertion_rejected_collision = 4,
      .insertion_rejected_reuse = 5,
      .insertion_rejected_active_capacity = 6,
      .insertion_rejected_event_capacity = 7,
      .removal_rejected_closed = 1,
      .removal_rejected_incomplete = 2,
      .removal_rejected_producer = 3,
      .removal_rejected_unmatched = 4,
      .removal_rejected_collision = 5,
      .removal_rejected_batch_capacity = 6,
      .removal_rejected_tombstone_capacity = 7,
      .removal_rejected_event_capacity = 8,
      .reuse = 1, .collisions = 2, .incomplete = 3,
      .unmatched_removals = 4, .active_capacity_loss = 5,
      .tombstone_capacity_loss = 6, .event_capacity_loss = 7,
      .rejected_closed = 8, .insertion_producer_mismatches = 9,
      .removal_producer_mismatches = 10, .wrong_owner_drains = 11,
      .closed = true, .equations = true, .clean = false};
  HookTraceRecorder recorder({"build-v59-causes", "media", "fixture"});
  recorder.ViewportRegistryMembershipV59TerminalObserved(
      true, {.transport_rejections = 28, .collector_batches = 7,
             .collector_candidates = 36}, causes, prebind);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_insertion_batches\":8") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_removal_batches\":7") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_submitted_insertions\":28") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_submitted_removals\":36") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_rejected_insertions\":28") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_rejected_removals\":36") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_insertion_rejected_closed\":1") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_insertion_rejected_incomplete\":2") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_insertion_rejected_producer\":3") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_insertion_rejected_collision\":4") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_insertion_rejected_reuse\":5") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_insertion_rejected_active_capacity\":6") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_insertion_rejected_event_capacity\":7") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_removal_rejected_closed\":1") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_removal_rejected_incomplete\":2") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_removal_rejected_producer\":3") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_removal_rejected_unmatched\":4") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_removal_rejected_collision\":5") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_removal_rejected_batch_capacity\":6") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_removal_rejected_tombstone_capacity\":7") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_removal_rejected_event_capacity\":8") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_events_published\":0") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_events_drained\":0") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_events_pending\":0") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_reuse\":1") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_collisions\":2") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_incomplete\":3") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_unmatched_removals\":4") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_active_capacity_loss\":5") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_tombstone_capacity_loss\":6") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_event_capacity_loss\":7") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_rejected_closed\":8") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_insertion_producer_mismatches\":9") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_removal_producer_mismatches\":10") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_wrong_owner_drains\":11") != std::string::npos &&
            trace.find("\"viewport_registry_v59_insertion_rejection_partition_valid\":true") != std::string::npos &&
            trace.find("\"viewport_registry_v59_removal_rejection_partition_valid\":true") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_equation_valid\":true") != std::string::npos &&
            trace.find("\"viewport_registry_v59_ingress_report_valid\":true") != std::string::npos &&
            trace.find("\"viewport_registry_v59_evidence_clean\":false") != std::string::npos,
        "schema 55 preserves exact identity-free V59 rejection causes");
  Check(trace.find("\"node\"") == std::string::npos &&
            trace.find("\"owner\"") == std::string::npos &&
            trace.find("\"descriptor\"") == std::string::npos,
        "V59 rejection visibility remains pointer-free");

  auto tampered = causes;
  ++tampered.insertion_rejected_closed;
  HookTraceRecorder forged({"build-v59-causes-forged", "media", "fixture"});
  forged.ViewportRegistryMembershipV59TerminalObserved(
      true, {.transport_rejections = 28, .collector_batches = 7,
             .collector_candidates = 36}, tampered, prebind);
  const auto forged_trace = forged.Serialize();
  Check(forged_trace.find("\"viewport_registry_v59_insertion_rejection_partition_valid\":false") != std::string::npos &&
            forged_trace.find("\"viewport_registry_v59_removal_rejection_partition_valid\":true") != std::string::npos &&
            forged_trace.find("\"viewport_registry_v59_ingress_equation_valid\":false") != std::string::npos &&
            forged_trace.find("\"viewport_registry_v59_ingress_report_valid\":false") != std::string::npos &&
            forged_trace.find("\"viewport_registry_v59_evidence_complete\":false") != std::string::npos &&
            forged_trace.find("\"viewport_registry_v59_evidence_clean\":false") != std::string::npos,
        "V59 rejected-count tampering fails equations, report, and evidence closed");

  tampered = causes;
  ++tampered.removal_rejected_unmatched;
  HookTraceRecorder forged_removal(
      {"build-v59-removal-causes-forged", "media", "fixture"});
  forged_removal.ViewportRegistryMembershipV59TerminalObserved(
      true, {.transport_rejections = 28, .collector_batches = 7,
             .collector_candidates = 36}, tampered, prebind);
  const auto forged_removal_trace = forged_removal.Serialize();
  Check(forged_removal_trace.find(
            "\"viewport_registry_v59_insertion_rejection_partition_valid\":true") !=
            std::string::npos &&
            forged_removal_trace.find(
                "\"viewport_registry_v59_removal_rejection_partition_valid\":false") !=
                std::string::npos &&
            forged_removal_trace.find(
                "\"viewport_registry_v59_ingress_report_valid\":false") !=
                std::string::npos &&
            forged_removal_trace.find(
                "\"viewport_registry_v59_evidence_complete\":false") !=
                std::string::npos,
        "V59 removal cause tampering independently fails closed");
}

void TestViewportRegistryV62RecomputesCensusIntegrityAndPrivacy() {
  using Bridge = ViewportRegistryMembershipV59BridgeCounters;
  using Census = thps8::viewport_registry_membership_v59::RelationCensusCounters;
  using Ingress = thps8::viewport_registry_membership_v59::Counters;
  using Prebind = thps8::viewport_registry_membership_v59::PrebindCounters;
  Bridge bridge{.usable_insertions = 1, .collector_candidates = 1,
                .producer_relation_usable = 1,
                .collector_relation_complete = 1};
  Ingress ingress{.closed = true, .equations = true, .clean = false};
  Census census{};
  census.orientations[2] = 1;
  census.singleton_partial_rejections = 1;
  census.rejected_entries_retained = 1;
  census.unresolved_rejected_entries = 1;
  census.closed = true;
  census.equations = true;
  census.clean = true;
  auto serialize = [&](Bridge b, Census c) {
    HookTraceRecorder recorder({"build-v62", "media", "fixture"});
    recorder.ViewportRegistryMembershipV59TerminalObserved(
        true, b, ingress, Prebind{}, c);
    return recorder.Serialize();
  };
  const auto valid = serialize(bridge, census);
  Check(valid.find("\"version\":60") != std::string::npos &&
            valid.find("\"viewport_registry_v62_census_equation_valid\":true") !=
                std::string::npos &&
            valid.find("\"viewport_registry_v62_terminal_valid\":true") !=
                std::string::npos &&
            valid.find("\"viewport_registry_v62_census_clean\":false") !=
                std::string::npos,
        "V62 arithmetic can be valid but cannot appear clean over dirty V59");
  Check(valid.find("relation_token") == std::string::npos &&
            valid.find("orientation_node") == std::string::npos &&
            valid.find("orientation_owner") == std::string::npos,
        "V62 public aggregates retain no raw identity vocabulary");

  auto tampered = census;
  tampered.orientations[2] = 2;
  Check(serialize(bridge, tampered).find(
            "\"viewport_registry_v62_orientation_equation_valid\":false") !=
            std::string::npos,
        "V62 independently rejects orientation arithmetic tampering");
  tampered = census;
  tampered.rejected_entry_capacity_loss = 1;
  Check(serialize(bridge, tampered).find(
            "\"viewport_registry_v62_retention_equation_valid\":false") !=
            std::string::npos,
        "V62 independently rejects retention arithmetic tampering");
  tampered = census;
  tampered.unique_exact_triple_correlations = 1;
  Check(serialize(bridge, tampered).find(
            "\"viewport_registry_v62_resolution_equation_valid\":false") !=
            std::string::npos,
        "V62 independently rejects resolution arithmetic tampering");
  auto bad_bridge = bridge;
  bad_bridge.producer_relation_usable = 0;
  Check(serialize(bad_bridge, census).find(
            "\"viewport_registry_v62_bridge_equation_valid\":false") !=
            std::string::npos,
        "V62 independently rejects producer bridge tampering");
  bad_bridge = bridge;
  bad_bridge.collector_relation_complete = 0;
  Check(serialize(bad_bridge, census).find(
            "\"viewport_registry_v62_bridge_equation_valid\":false") !=
            std::string::npos,
        "V62 independently rejects collector bridge tampering");
  tampered = census;
  tampered.closed = false;
  Check(serialize(bridge, tampered).find(
            "\"viewport_registry_v62_terminal_valid\":false") !=
            std::string::npos,
        "V62 independently rejects an unclosed terminal census");
  tampered = census;
  tampered.clean = false;
  const auto clean_tamper = serialize(bridge, tampered);
  Check(clean_tamper.find("\"viewport_registry_v62_report_valid\":false") !=
            std::string::npos &&
            clean_tamper.find("\"viewport_registry_v62_census_clean\":false") !=
                std::string::npos,
        "V62 rejects a forged stored clean boolean independently of raw counters");

  HookTraceRecorder first_wins({"build-v62-first", "media", "fixture"});
  first_wins.ViewportRegistryMembershipV59TerminalObserved(
      true, bridge, ingress, Prebind{}, census);
  const auto first = first_wins.Serialize();
  tampered = census;
  tampered.orientations[2] = 99;
  first_wins.ViewportRegistryMembershipV59TerminalObserved(
      false, {}, {}, {}, tampered);
  Check(first == first_wins.Serialize(), "V62 terminal census is first-wins");
}

void TestViewportRegistryV67GenerationTupleTraceRecomputesAndComposes() {
  namespace v59 = thps8::viewport_registry_membership_v59;
  using Census = v59::GenerationTupleCensusCounters;

  v59::Counters aggregate_ingress{
      .admitted = 36, .allocator_owner_restart_admitted = 36, .removed = 36};
  Census aggregate{};
  for (std::size_t i = 0; i < Census::kMaskCount; ++i) {
    aggregate.insertion_zero_masks[i] = i + 1;
    aggregate.removal_equality_masks[i] = i + 1;
    aggregate.removal_zero_masks[i] = i + 1;
    aggregate.allocator_owner_restart_equality_masks[i] = i + 1;
  }
  aggregate.insertion_complete = 36;
  aggregate.removal_complete = 36;
  aggregate.closed = true;
  aggregate.equations = true;
  aggregate.clean = false;
  auto serialize = [&](v59::Counters ingress, Census census) {
    HookTraceRecorder recorder({"build-v67", "media", "fixture"});
    recorder.ViewportRegistryMembershipV59TerminalObserved(
        true, {}, ingress, {}, {}, census);
    return recorder.Serialize();
  };
  const auto all_buckets = serialize(aggregate_ingress, aggregate);
  for (std::size_t i = 0; i < Census::kMaskCount; ++i) {
    const auto suffix = std::to_string(i) + "\":" + std::to_string(i + 1);
    Check(all_buckets.find("\"viewport_registry_v67_insertion_zero_mask_" +
                               suffix) != std::string::npos &&
              all_buckets.find(
                  "\"viewport_registry_v67_removal_equality_mask_" + suffix) !=
                  std::string::npos &&
              all_buckets.find("\"viewport_registry_v67_removal_zero_mask_" +
                               suffix) != std::string::npos &&
              all_buckets.find(
                  "\"viewport_registry_v67_allocator_owner_restart_equality_mask_" +
                  suffix) != std::string::npos,
          "V67 serializes every pointer-free tuple mask bucket");
  }
  Check(all_buckets.find(
            "\"viewport_registry_v67_generation_tuple_equations_valid\":true") !=
            std::string::npos &&
            all_buckets.find(
                "\"viewport_registry_v67_generation_tuple_report_valid\":true") !=
                std::string::npos &&
            all_buckets.find(
                "\"viewport_registry_v67_generation_tuple_diagnostic_clean\":false") !=
                std::string::npos,
        "V67 recomputes valid equations while treating non-seven removal masks as dirty");
  Check(all_buckets.find("word_0c") == std::string::npos &&
            all_buckets.find("word_10") == std::string::npos &&
            all_buckets.find("word_14") == std::string::npos &&
            all_buckets.find("generation_tuple_node") == std::string::npos &&
            all_buckets.find("generation_tuple_owner") == std::string::npos,
        "V67 serializes masks and counts, never raw tuple words or identities");

  auto expect_equation_tamper = [&](v59::Counters ingress, Census census,
                                    const char* label) {
    const auto trace = serialize(ingress, census);
    Check(trace.find(
              "\"viewport_registry_v67_generation_tuple_equations_valid\":false") !=
              std::string::npos &&
              trace.find(
                  "\"viewport_registry_v67_generation_tuple_report_valid\":false") !=
                  std::string::npos &&
              trace.find(
                  "\"viewport_registry_v67_generation_tuple_diagnostic_clean\":false") !=
                  std::string::npos,
          label);
  };
  auto bad_ingress = aggregate_ingress;
  ++bad_ingress.admitted;
  expect_equation_tamper(bad_ingress, aggregate,
                         "V67 rejects admitted partition tampering");
  auto bad = aggregate;
  ++bad.insertion_zero_masks[0];
  expect_equation_tamper(aggregate_ingress, bad,
                         "V67 rejects insertion-zero sum tampering");
  bad = aggregate;
  ++bad.removal_incomplete;
  expect_equation_tamper(aggregate_ingress, bad,
                         "V67 rejects removed partition tampering");
  bad = aggregate;
  ++bad.removal_complete;
  expect_equation_tamper(aggregate_ingress, bad,
                         "V67 rejects removal-complete tampering");
  bad = aggregate;
  ++bad.removal_zero_masks[0];
  expect_equation_tamper(aggregate_ingress, bad,
                         "V67 rejects removal-zero sum tampering");
  bad = aggregate;
  ++bad.allocator_owner_restart_equality_masks[0];
  expect_equation_tamper(aggregate_ingress, bad,
                         "V67 rejects owner-restart partition tampering");

  Census cross_generation{};
  cross_generation.insertion_zero_masks[5] = 1;
  cross_generation.removal_equality_masks[7] = 1;
  cross_generation.removal_zero_masks[5] = 1;
  cross_generation.allocator_owner_restart_equality_masks[2] = 1;
  cross_generation.insertion_complete = 1;
  cross_generation.removal_complete = 1;
  cross_generation.closed = true;
  cross_generation.equations = true;
  cross_generation.clean = true;
  const v59::Counters cross_ingress{
      .admitted = 1, .allocator_owner_restart_admitted = 1, .removed = 1};
  const auto cross_trace = serialize(cross_ingress, cross_generation);
  Check(cross_trace.find(
            "\"viewport_registry_v67_generation_tuple_diagnostic_clean\":true") !=
            std::string::npos,
        "V67 cross-generation equality masks remain evidence-only");

  HookTraceRecorder first_wins({"build-v67-first", "media", "fixture"});
  first_wins.ViewportRegistryMembershipV59TerminalObserved(
      true, {}, cross_ingress, {}, {}, cross_generation);
  const auto first = first_wins.Serialize();
  cross_generation.insertion_zero_masks[5] = 99;
  first_wins.ViewportRegistryMembershipV59TerminalObserved(
      false, {}, {}, {}, {}, cross_generation);
  Check(first == first_wins.Serialize(), "V67 terminal census is first-wins");

  const v59::Observation observation = {
      .caller = v59::CallerClass::Canonical,
      .request = v59::RequestClass::Insert,
      .original_returned = true,
      .pre_valid = true,
      .post_valid = true,
      .descriptor_read_valid = true,
      .descriptor_owner_matches = true,
      .count_plus_one = true,
      .exactly_one_new_pair = true,
      .survivors_unchanged_ordered = true,
      .no_reuse = true,
      .usable = true};
  const std::array<v59::PublicEvent, 2> events = {{
      {v59::EventKind::Began, 1, 1, true},
      {v59::EventKind::Removed, 2, 1, true},
  }};
  const v59::Counters clean_ingress = {
      .insertion_batches = 1, .removal_batches = 1,
      .submitted_insertions = 1, .submitted_removals = 1, .admitted = 1,
      .first_use_admitted = 1, .removed = 1, .events_published = 2,
      .events_drained = 2, .closed = true, .equations = true, .clean = true};
  const v59::PrebindCounters clean_prebind = {
      .bound = true, .closed = true, .equations = true, .clean = true};
  Census clean_census{};
  clean_census.insertion_zero_masks[0] = 1;
  clean_census.removal_equality_masks[7] = 1;
  clean_census.removal_zero_masks[0] = 1;
  clean_census.insertion_complete = 1;
  clean_census.removal_complete = 1;
  clean_census.closed = true;
  clean_census.equations = true;
  clean_census.clean = true;
  HookTraceRecorder composed({"build-v67-composed", "media", "fixture"});
  composed.ViewportRegistryMembershipV59ObservationObserved(observation);
  composed.ViewportRegistryMembershipV59EventsObserved(events, clean_ingress,
                                                        clean_prebind);
  composed.ViewportRegistryMembershipV59TerminalObserved(
      true,
      {.observations = 1, .usable_insertions = 1,
       .direct_ingress_attempts = 1, .transport_accepts = 1,
       .collector_batches = 1, .collector_candidates = 1},
      clean_ingress, clean_prebind, {}, clean_census);
  composed.AllocatorReuseV63TerminalObserved(
      true, {}, {.closed = true, .equations = true, .clean = true,
                 .lineage_equations = true, .lineage_clean = true});
  const auto composed_trace = composed.Serialize();
  Check(composed_trace.find("\"viewport_registry_v59_evidence_clean\":true") !=
            std::string::npos &&
            composed_trace.find(
                "\"allocator_lineage_v65_diagnostic_clean\":true") !=
                std::string::npos &&
            composed_trace.find(
                "\"viewport_registry_v67_generation_tuple_evidence_clean\":true") !=
                std::string::npos,
        "V67 composed evidence requires clean V59, V65 lineage, and tuple census");
  Check(cross_trace.find(
            "\"viewport_registry_v67_generation_tuple_evidence_clean\":false") !=
            std::string::npos &&
            cross_trace.find(
                "\"viewport_registry_v67_generation_tuple_diagnostic_clean\":true") !=
                std::string::npos,
        "V67 diagnostic cleanliness does not bypass prior evidence gates");
}

void TestViewportRegistryV68TupleStatusTraceIsExactPrivateAndExplanatory() {
  namespace v59 = thps8::viewport_registry_membership_v59;
  using Census = v59::GenerationTupleCensusCounters;

  v59::Counters ingress{.admitted = 21, .removed = 30};
  Census census{};
  census.insertion_producer_statuses = {1, 2, 3, 4, 5, 6};
  census.removal_producer_statuses = {1, 15, 2, 3, 4, 5};
  census.removal_collector_statuses = {1, 2, 3, 4, 5};
  census.insertion_zero_masks[0] = 2;
  census.removal_equality_masks[7] = 2;
  census.removal_zero_masks[0] = 2;
  census.insertion_complete = 2;
  census.insertion_incomplete = 19;
  census.removal_complete = 2;
  census.removal_incomplete = 28;
  census.closed = true;
  census.equations = true;
  census.clean = false;
  census.status_equations = true;
  census.status_valid = true;

  auto serialize = [&](v59::Counters counters, Census snapshot) {
    HookTraceRecorder recorder({"build-v68", "media", "fixture"});
    recorder.ViewportRegistryMembershipV59TerminalObserved(
        true, {}, counters, {}, {}, snapshot);
    return recorder.Serialize();
  };
  const auto valid = serialize(ingress, census);
  constexpr std::array<std::string_view, 6> producer_names = {
      "not_observed", "complete", "descriptor_read_failed",
      "node_read_failed", "unstable", "descriptor_mismatch"};
  constexpr std::array<std::string_view, 5> collector_names = {
      "not_observed", "complete", "pre_read_failed",
      "teardown_read_failed", "changed"};
  for (std::size_t i = 0; i < producer_names.size(); ++i) {
    Check(valid.find("\"viewport_registry_v68_insertion_producer_status_" +
                         std::string(producer_names[i]) + "\":" +
                         std::to_string(i + 1)) != std::string::npos,
          "V68 serializes every named insertion producer status bucket");
    const std::uint64_t expected[] = {1, 15, 2, 3, 4, 5};
    Check(valid.find("\"viewport_registry_v68_removal_producer_status_" +
                         std::string(producer_names[i]) + "\":" +
                         std::to_string(expected[i])) != std::string::npos,
          "V68 serializes every named removal producer status bucket");
  }
  for (std::size_t i = 0; i < collector_names.size(); ++i) {
    Check(valid.find("\"viewport_registry_v68_removal_collector_status_" +
                         std::string(collector_names[i]) + "\":" +
                         std::to_string(i + 1)) != std::string::npos,
          "V68 serializes every named removal collector status bucket");
  }
  Check(valid.find("\"viewport_registry_v68_status_equations_valid\":true") !=
                std::string::npos &&
            valid.find("\"viewport_registry_v68_status_report_valid\":true") !=
                std::string::npos &&
            valid.find(
                "\"viewport_registry_v68_status_valid_recomputed\":true") !=
                std::string::npos,
        "V68 independently validates the complete three-way status partition");
  Check(valid.find("word_0c") == std::string::npos &&
            valid.find("word_10") == std::string::npos &&
            valid.find("word_14") == std::string::npos,
        "V68 status diagnostics remain pointer-free");

  auto expect_equation_failure = [&](v59::Counters counters, Census snapshot,
                                     const char *label) {
    const auto trace = serialize(counters, snapshot);
    Check(trace.find(
              "\"viewport_registry_v68_status_equations_valid\":false") !=
                  std::string::npos &&
              trace.find("\"viewport_registry_v68_status_report_valid\":false") !=
                  std::string::npos &&
              trace.find(
                  "\"viewport_registry_v68_status_valid_recomputed\":false") !=
                  std::string::npos,
          label);
  };
  auto bad_ingress = ingress;
  ++bad_ingress.admitted;
  expect_equation_failure(bad_ingress, census,
                          "V68 rejects insertion partition tampering");
  bad_ingress = ingress;
  ++bad_ingress.removed;
  expect_equation_failure(bad_ingress, census,
                          "V68 rejects removal producer partition tampering");
  auto bad = census;
  ++bad.removal_collector_statuses[0];
  expect_equation_failure(ingress, bad,
                          "V68 rejects conditional collector partition tampering");
  bad = census;
  ++bad.insertion_complete;
  expect_equation_failure(ingress, bad,
                          "V68 binds V67 insertion-complete accounting");
  bad = census;
  ++bad.insertion_incomplete;
  expect_equation_failure(ingress, bad,
                          "V68 binds V67 insertion-incomplete accounting");
  bad = census;
  ++bad.removal_complete;
  expect_equation_failure(ingress, bad,
                          "V68 binds V67 removal-complete accounting");
  bad = census;
  ++bad.removal_incomplete;
  expect_equation_failure(ingress, bad,
                          "V68 binds V67 removal-incomplete accounting");
  bad = census;
  bad.insertion_producer_statuses[0] =
      std::numeric_limits<std::uint64_t>::max();
  bad.insertion_producer_statuses[1] = 1;
  expect_equation_failure(ingress, bad,
                          "V68 rejects insertion status array overflow");
  bad.status_equations = false;
  bad.status_valid = false;
  const auto overflow_stored_false = serialize(ingress, bad);
  Check(overflow_stored_false.find(
            "\"viewport_registry_v68_status_equations_valid\":false") !=
                std::string::npos &&
            overflow_stored_false.find(
                "\"viewport_registry_v68_status_report_valid\":false") !=
                std::string::npos &&
            overflow_stored_false.find(
                "\"viewport_registry_v68_status_valid_recomputed\":false") !=
                std::string::npos,
        "V68 arithmetic overflow cannot be legitimized by forged stored flags");
  bad = census;
  bad.removal_producer_statuses[0] =
      std::numeric_limits<std::uint64_t>::max();
  bad.removal_producer_statuses[1] = 1;
  expect_equation_failure(ingress, bad,
                          "V68 rejects removal producer array overflow");
  bad = census;
  bad.removal_collector_statuses[0] =
      std::numeric_limits<std::uint64_t>::max();
  bad.removal_collector_statuses[1] = 1;
  expect_equation_failure(ingress, bad,
                          "V68 rejects removal collector array overflow");
  bad = census;
  bad.insertion_producer_status_invalid =
      std::numeric_limits<std::uint64_t>::max();
  expect_equation_failure(ingress, bad,
                          "V68 rejects insertion invalid-total overflow");
  bad = census;
  bad.removal_producer_status_invalid =
      std::numeric_limits<std::uint64_t>::max();
  expect_equation_failure(ingress, bad,
                          "V68 rejects removal producer invalid-total overflow");
  bad = census;
  bad.removal_collector_status_invalid =
      std::numeric_limits<std::uint64_t>::max();
  expect_equation_failure(ingress, bad,
                          "V68 rejects removal collector invalid-total overflow");
  bad = census;
  bad.insertion_complete = std::numeric_limits<std::uint64_t>::max();
  bad.insertion_incomplete = 1;
  expect_equation_failure(ingress, bad,
                          "V68 rejects insertion completion overflow");
  bad = census;
  bad.removal_complete = std::numeric_limits<std::uint64_t>::max();
  bad.removal_incomplete = 1;
  expect_equation_failure(ingress, bad,
                          "V68 rejects removal completion overflow");

  auto invalid = census;
  --invalid.insertion_producer_statuses[0];
  invalid.insertion_producer_status_invalid = 1;
  --invalid.removal_producer_statuses[0];
  invalid.removal_producer_status_invalid = 1;
  --invalid.removal_collector_statuses[0];
  invalid.removal_collector_status_invalid = 1;
  invalid.status_valid = false;
  const auto invalid_trace = serialize(ingress, invalid);
  Check(invalid_trace.find(
            "\"viewport_registry_v68_status_equations_valid\":true") !=
                std::string::npos &&
            invalid_trace.find(
                "\"viewport_registry_v68_status_valid_recomputed\":false") !=
                std::string::npos &&
            invalid_trace.find(
                "\"viewport_registry_v68_status_report_valid\":true") !=
                std::string::npos,
        "V68 accounts invalid statuses but never reports them valid");
  Check(invalid_trace.find(
            "\"viewport_registry_v68_insertion_producer_status_invalid\":1") !=
                std::string::npos &&
            invalid_trace.find(
                "\"viewport_registry_v68_removal_producer_status_invalid\":1") !=
                std::string::npos &&
            invalid_trace.find(
                "\"viewport_registry_v68_removal_collector_status_invalid\":1") !=
                std::string::npos,
        "V68 exposes every pointer-free invalid-status counter");
  Check(invalid_trace.find(
            "\"viewport_registry_v67_generation_tuple_diagnostic_clean\":false") !=
            std::string::npos,
        "V68 remains explanatory and does not upgrade incomplete V67 evidence");
  constexpr std::string_view prior_gate_fields[] = {
      "\"viewport_registry_v67_generation_tuple_equations_valid\":true",
      "\"viewport_registry_v67_generation_tuple_report_valid\":true",
      "\"viewport_registry_v67_generation_tuple_diagnostic_clean\":false",
      "\"viewport_registry_v67_generation_tuple_evidence_clean\":false",
      "\"viewport_registry_v59_evidence_clean\":false"};
  for (const auto field : prior_gate_fields) {
    Check(valid.find(field) != std::string::npos &&
              invalid_trace.find(field) != std::string::npos,
          "V68 explanatory status validity leaves every prior gate invariant");
  }

  bad = census;
  bad.status_equations = false;
  auto stored_tamper = serialize(ingress, bad);
  Check(stored_tamper.find(
            "\"viewport_registry_v68_status_report_valid\":false") !=
            std::string::npos,
        "V68 rejects a forged stored status-equations flag");
  bad = census;
  bad.status_valid = false;
  stored_tamper = serialize(ingress, bad);
  Check(stored_tamper.find(
            "\"viewport_registry_v68_status_report_valid\":false") !=
            std::string::npos,
        "V68 rejects a forged stored status-valid flag");

  HookTraceRecorder first_wins({"build-v68-first", "media", "fixture"});
  first_wins.ViewportRegistryMembershipV59TerminalObserved(
      true, {}, ingress, {}, {}, census);
  const auto first = first_wins.Serialize();
  census.insertion_producer_statuses[0] = 99;
  first_wins.ViewportRegistryMembershipV59TerminalObserved(
      false, {}, {}, {}, {}, census);
  Check(first == first_wins.Serialize(), "V68 terminal status census is first-wins");
}
}  // namespace

void TestAllocatorReuseV63IndependentCleanTamperPrivacyAndFirstWins() {
  using Sidecar = thps8::allocator_reuse_sidecar_v63::Counters;
  AllocatorReuseV63BridgeCounters bridge{
      .producer_calls = 2, .producer_complete = 1, .producer_foreign = 1};
  Sidecar clean{.free_observations = 1,
                .allocation_observations = 1,
                .accepted_frees = 1,
                .reuse_correlations = 1,
                .orphan_frees = 1,
                .reuse_from_unknown = 1,
                .active_allocations = 1,
                .active_reused = 1,
                .closed = true,
                .equations = true,
                .clean = true,
                .lineage_equations = true,
                .lineage_clean = false};
  HookTraceRecorder recorder({"build-v63", "media", "fixture"});
  recorder.AllocatorReuseV63TerminalObserved(true, bridge, clean);
  auto forged = clean;
  forged.unmatched_frees = 1;
  recorder.AllocatorReuseV63TerminalObserved(false, {}, forged);
  const auto trace = recorder.Serialize();
  Check(trace.find("\"version\":60") != std::string::npos &&
            trace.find("\"allocator_reuse_v63_terminal_seen\":true") != std::string::npos &&
            trace.find("\"allocator_reuse_v63_bound\":true") != std::string::npos &&
            trace.find("\"allocator_reuse_v63_reuse_correlations\":1") != std::string::npos &&
            trace.find("\"allocator_reuse_v63_outstanding_tombstones\":0") != std::string::npos &&
            trace.find("\"allocator_reuse_v63_capture_partition_valid\":true") != std::string::npos &&
            trace.find("\"allocator_reuse_v63_sidecar_equations_valid\":true") != std::string::npos &&
            trace.find("\"allocator_reuse_v63_report_valid\":true") != std::string::npos &&
            trace.find("\"allocator_reuse_v63_diagnostic_clean\":true") != std::string::npos &&
            trace.find("\"allocator_reuse_v63_evidence_clean\":false") != std::string::npos,
        "V63 diagnostic clean is independent, overall evidence composes dirty V59/V62, and terminal is first-wins");
  Check(trace.find("allocator_reuse_v63_owner") == std::string::npos &&
            trace.find("allocator_reuse_v63_node") == std::string::npos &&
            trace.find("allocator_reuse_v63_pool") == std::string::npos &&
            trace.find("allocator_reuse_v63_address") == std::string::npos &&
            trace.find("allocator_reuse_v63_key") == std::string::npos &&
            trace.find("allocator_reuse_v63_token") == std::string::npos &&
            trace.find("allocator_reuse_v63_ordinal") == std::string::npos,
        "V63 serialization is aggregate and identity-free");

  auto bad_bridge = bridge;
  ++bad_bridge.producer_calls;
  HookTraceRecorder invalid_partition({"bad-partition", "media", "fixture"});
  invalid_partition.AllocatorReuseV63TerminalObserved(true, bad_bridge, clean);
  const auto invalid_partition_trace = invalid_partition.Serialize();
  Check(invalid_partition_trace.find(
            "\"allocator_reuse_v63_capture_partition_valid\":false") !=
            std::string::npos &&
            invalid_partition_trace.find(
                "\"allocator_reuse_v63_diagnostic_clean\":false") !=
                std::string::npos,
        "V64 producer capture partition tamper fails closed");

  Sidecar lineage{.free_observations = 2,
                  .allocation_observations = 2,
                  .accepted_frees = 2,
                  .fresh_allocations = 1,
                  .reuse_correlations = 1,
                  .outstanding_tombstones = 1,
                  .unmatched_frees = 1,
                  .frees_closed_fresh = 1,
                  .frees_closed_reused = 1,
                  .reuse_from_fresh = 1,
                  .tombstones_from_reused = 1,
                  .closed = true,
                  .equations = true,
                  .clean = false,
                  .lineage_equations = true,
                  .lineage_clean = true};
  HookTraceRecorder lineage_recorder({"build-v65", "media", "fixture"});
  lineage_recorder.AllocatorReuseV63TerminalObserved(true, bridge, lineage);
  const auto lineage_trace = lineage_recorder.Serialize();
  Check(lineage_trace.find("\"allocator_reuse_v63_orphan_frees\":0") !=
                std::string::npos &&
            lineage_trace.find("\"allocator_reuse_v63_frees_closed_fresh\":1") !=
                std::string::npos &&
            lineage_trace.find("\"allocator_reuse_v63_frees_closed_reused\":1") !=
                std::string::npos &&
            lineage_trace.find("\"allocator_reuse_v63_reuse_from_fresh\":1") !=
                std::string::npos &&
            lineage_trace.find("\"allocator_reuse_v63_tombstones_from_reused\":1") !=
                std::string::npos &&
            lineage_trace.find("\"allocator_lineage_v65_equations_valid\":true") !=
                std::string::npos &&
            lineage_trace.find("\"allocator_lineage_v65_report_valid\":true") !=
                std::string::npos &&
            lineage_trace.find("\"allocator_lineage_v65_diagnostic_clean\":true") !=
                std::string::npos &&
            lineage_trace.find("\"allocator_lineage_v65_evidence_clean\":false") !=
                std::string::npos,
        "V65 lineage distinguishes a tracked terminal reused-generation free");
  auto bad_lineage = lineage;
  ++bad_lineage.frees_closed_fresh;
  HookTraceRecorder bad_lineage_recorder({"bad-v65", "media", "fixture"});
  bad_lineage_recorder.AllocatorReuseV63TerminalObserved(
      true, bridge, bad_lineage);
  const auto bad_lineage_trace = bad_lineage_recorder.Serialize();
  Check(bad_lineage_trace.find(
            "\"allocator_lineage_v65_equations_valid\":false") !=
                std::string::npos &&
            bad_lineage_trace.find(
                "\"allocator_lineage_v65_report_valid\":false") !=
                std::string::npos &&
            bad_lineage_trace.find(
                "\"allocator_lineage_v65_diagnostic_clean\":false") !=
                std::string::npos,
        "V65 lineage tamper fails independently recomputed equations");

  auto check_tamper = [&](Sidecar bad, const char *label) {
    HookTraceRecorder invalid({"bad", "media", "fixture"});
    invalid.AllocatorReuseV63TerminalObserved(true, bridge, bad);
    const auto json = invalid.Serialize();
    Check(json.find("\"allocator_reuse_v63_sidecar_equations_valid\":false") != std::string::npos &&
              json.find("\"allocator_reuse_v63_report_valid\":false") != std::string::npos &&
              json.find("\"allocator_reuse_v63_diagnostic_clean\":false") != std::string::npos,
          label);
  };
  forged = clean; ++forged.free_observations; check_tamper(forged, "V63 free partition tamper fails closed");
  forged = clean; ++forged.free_rejected_invalid; check_tamper(forged, "V63 cause/aggregate tamper fails closed");
  forged = clean; ++forged.outstanding_tombstones; check_tamper(forged, "V63 tombstone balance tamper fails closed");
  forged = clean; ++forged.late_frees; check_tamper(forged, "V63 late partition tamper fails closed");
  forged = clean; forged.unmatched_frees = 1; check_tamper(forged, "V63 terminal unmatched tamper fails closed");
}

void TestDispatchWindowV73ExactPrivateAndLimited() {
  namespace v73 = thps8::dispatch_window_v73;
  HookTraceRecorder recorder({"build-v73", "media", "fixture"});
  v73::Evidence evidence{
      .observation = {v73::DispatchState::Returned,
                      v73::DispatchState::Returned,
                      v73::RelativeOrder::TargetBeforeLater,
                      v73::WindowState::Normal, v73::PoisonReason::None},
      .sequence = 1, .producer_match = true, .usable = true};
  v73::IngressCounters ingress{.submitted=1,.accepted=1,.drained=1,
      .closed=true,.admission_integrity=true,.retention_integrity=true};
  v73::PrebindCounters prebind{.bound=true,.closed=true,
      .admission_integrity=true,.retention_integrity=true};
  v73::CaptureCounters capture{.scopes_requested=1,.scopes_admitted=1,
      .scopes_closed_normal=1,.dispatch_calls=2,
      .target_key_matches=1,.target_returned=1,
      .later_key_matches=1,.later_returned=1,.outer_original_attempts=1,
      .outer_original_returns=1,.dispatch_original_attempts=2,
      .dispatch_original_returns=2,.records_published=1};
  recorder.DispatchWindowV73BatchObserved(std::span(&evidence,1),ingress,prebind);
  recorder.DispatchWindowV73TerminalObserved(true,0,capture,ingress,prebind);
  const auto trace=recorder.Serialize();
  Check(trace.find("\"version\":60")!=std::string::npos&&
        trace.find("\"record\":\"dispatch_window_v73\"")!=std::string::npos&&
        trace.find("\"dispatch_window_evidence_complete\":true")!=std::string::npos&&
        trace.find("\"semantics_limited_to_dispatch_window\":true")!=std::string::npos,
        "V73 emits complete semantics-limited evidence");
  Check(trace.find("8217E604")==std::string::npos&&
        trace.find("AE754239")==std::string::npos&&
        trace.find("63BBA6AD")==std::string::npos&&
        trace.find("guest_context")==std::string::npos,
        "V73 trace does not expose addresses, keys, or guest pointers");
  const auto forged_trace = [&](v73::CaptureCounters c,
                                v73::IngressCounters i,
                                v73::PrebindCounters p) {
    HookTraceRecorder forged({"build-v73-forged", "media", "fixture"});
    forged.DispatchWindowV73BatchObserved(std::span(&evidence,1),i,p);
    forged.DispatchWindowV73TerminalObserved(true,0,c,i,p);
    return forged.Serialize();
  };
  auto bad_capture=capture; ++bad_capture.scopes_requested;
  Check(forged_trace(bad_capture,ingress,prebind).find(
            "\"dispatch_window_evidence_complete\":false")!=std::string::npos,
        "V73 rejects scope admission tamper");
  bad_capture=capture; ++bad_capture.dispatch_calls;
  Check(forged_trace(bad_capture,ingress,prebind).find(
            "\"dispatch_partition_equation_valid\":false")!=std::string::npos,
        "V73 rejects dispatch partition tamper");
  auto bad_ingress=ingress; bad_ingress.admission_integrity=false;
  Check(forged_trace(capture,bad_ingress,prebind).find(
            "\"ingress_integrity_report_valid\":false")!=std::string::npos,
        "V73 rejects forged ingress integrity report");
  bad_ingress=ingress; bad_ingress.full=1;
  Check(forged_trace(capture,bad_ingress,prebind).find(
            "\"dispatch_window_evidence_complete\":false")!=std::string::npos,
        "V73 rejects transport loss");
  auto bad_prebind=prebind; bad_prebind.shutdown_discards=1;
  Check(forged_trace(capture,ingress,bad_prebind).find(
            "\"dispatch_window_evidence_complete\":false")!=std::string::npos,
        "V73 rejects prebind shutdown loss");
  bad_prebind=prebind; bad_prebind.bound=false;
  Check(forged_trace(capture,ingress,bad_prebind).find(
            "\"lifecycle_equation_valid\":false")!=std::string::npos,
        "V73 requires prebind binding with bound ingress");
  bad_capture=capture; bad_capture.active_scopes=1;
  Check(forged_trace(bad_capture,ingress,prebind).find(
            "\"lifecycle_equation_valid\":false")!=std::string::npos,
        "V73 rejects capture and terminal active-depth disagreement");
  bad_capture=capture; ++bad_capture.records_published;
  Check(forged_trace(bad_capture,ingress,prebind).find(
            "\"cross_layer_equation_valid\":false")!=std::string::npos,
        "V73 rejects capture/ingress/drain/observation disagreement");
  bad_capture=capture; bad_capture.arithmetic_faults=1;
  Check(forged_trace(bad_capture,ingress,prebind).find(
            "\"dispatch_window_evidence_complete\":false")!=std::string::npos,
        "V73 rejects arithmetic faults");
  HookTraceRecorder capped({"build-v73-cap", "media", "fixture"},
                           {.max_dispatch_window_v73_records=0});
  capped.DispatchWindowV73BatchObserved(std::span(&evidence,1),ingress,prebind);
  capped.DispatchWindowV73TerminalObserved(true,0,capture,ingress,prebind);
  Check(capped.Serialize().find(
            "\"dispatch_window_evidence_complete\":false")!=std::string::npos,
        "V73 record capacity loss cannot false-complete");
  auto forged_evidence=evidence; forged_evidence.usable=false;
  HookTraceRecorder contract({"build-v73-contract", "media", "fixture"});
  contract.DispatchWindowV73BatchObserved(std::span(&forged_evidence,1),
                                          ingress,prebind);
  contract.DispatchWindowV73TerminalObserved(true,0,capture,ingress,prebind);
  Check(contract.Serialize().find("\"contract_mismatches\":1")!=
            std::string::npos&&contract.Serialize().find(
            "\"dispatch_window_evidence_complete\":false")!=std::string::npos,
        "V73 usable contract corruption cannot false-complete");
}

int main() {
  TestViewportRegistryV67GenerationTupleTraceRecomputesAndComposes();
  TestViewportRegistryV68TupleStatusTraceIsExactPrivateAndExplanatory();
  TestAllocatorReuseV63IndependentCleanTamperPrivacyAndFirstWins();
  TestViewportRegistryV59RejectionCausesAreExactPrivateAndFailClosed();
  TestViewportRegistryV59CleanRemovalAndExactCensor();
  TestViewportRegistryV59ExactPairRestartPolicyIsPublicAndFailClosed();
  TestViewportRegistryV59RequiresRemovalAndTerminalIsFirstWins();
  TestViewportRegistryV59RejectsForgedContractsAndIndependentCaps();
  TestViewportRegistryV59AdversarialEngagementLifecycleAndReports();
  TestViewportRegistryV62RecomputesCensusIntegrityAndPrivacy();
  TestNotifyBailDoneV58CleanExactAndOtherClasses();
  TestNotifyBailDoneV58AbsenceDirtyCapAndFirstWins();
  TestNotifyBailDoneV58BrokenSequenceAndRejectionReconciliation();
  TestManagerSlotTransferV56ExactPrivateAndTerminal();
  TestManagerSlotTransferV56AbsenceAndDirtyAreFailClosed();
  TestManagerSlotTransferV56RejectsBrokenEquations();
  TestRestartLevelV57ExactPrivateAndTerminal();
  TestRestartLevelV57AbsenceDirtyAndFirstWins();
  TestRestartLevelV57BrokenEquationsCannotComplete();
  TestRestartLevelV57CaptureRejectionsRequireTransportDisposition();
  TestLevelLaunchPredicateShapeV45ExactPrivateAndDedicated();
  TestLevelLaunchPredicateShapeV45AbsenceDirtyAndCapFailClosed();
  TestLevelLaunchPredicateShapeV45CaptureConservationAndTransparency();
  TestLevelLaunchFollowupV43RawCensusIsExactPrivateAndFirstWins();
  TestLevelLaunchFollowupV43AbsenceForgeryAndCapsFailClosed();
  TestLevelLaunchCoreV44CensusIsPrivateExactAndFirstWins();
  TestLevelLaunchCoreV44AbsenceForgeryUnknownAndCapFailClosed();
  TestLevelLaunchV42RawTerminalProofIsExactPrivateAndFirstWins();
  TestLevelLaunchV42AbsenceNonpoisoningAndDirtyEngagementPoisons();
  TestGuestQueueV46CleanPathIsExactPrivateAndTerminal();
  TestGuestQueueV46FaultStatusesAndShutdownCancellationAreVisible();
  TestGuestQueueV46TerminalGateFailsEveryIncompleteProof();
  TestGuestQueueV46HostMigrationIsNotGuestOwnerMismatch();
  TestDispatcherWrapperV21SnapshotIsDeterministicPrivateAndOverwriteOnly();
  TestDeterministicBoundedFixture();
  TestViolationsAndRecordCapAreExplicit();
  TestTraceLossAndThreadMismatchPreventCleanShutdown();
  TestFrontendUnavailableReasonsAreBoundedAndComplete();
  TestPauseCandidateIsRawBoundedAndClosed();
  TestAbsentMovieEvidenceDoesNotContaminateLifecycleShutdown();
  TestPauseIngressWrongOwnerAndPendingAreTerminallyVisible();
  TestMovieObservationsCollapseAndRemainPrivate();
  TestMovieReasonsNullabilitySequenceAndLossAreExact();
  TestPhaseClaimTraceIsOrderedExactAndPointerFree();
  TestStablePhaseClaimEvaluationsAreBoundedButExactlyCounted();
  TestPhaseClaimSourcesHaveIndependentCoalescingAndExactCounters();
  TestLoadingPhaseClaimTraceIsExactCoalescedAndPrivate();
  TestPhaseClaimEquationsRejectMalformedSourceReasonsAndRelations();
  TestPhaseClaimReductionFailuresRespectOptionalReset();
  TestFrontendPhaseClaimReasonVocabularyIsComplete();
  TestPrivateIdentityTokensAreRejected();
  TestSkaterTraceIsBoundedExactAndPrivate();
  TestSkaterReasonPrecedenceAndLifecycleFaults();
  TestSkaterRawIncompletePartialAndUnboundAreNeverUsable();
  TestLoadingScreenTraceIsExactCoalescedAndPrivate();
  TestLoadingScreenNormalizerV41AbsenceAndDirtyGateAreExact();
  TestLoadingScreenNormalizerV41ComposesUpstreamEvidenceGate();
  TestLoadingScreenFaultsAndAbsenceAreSeparated();
  TestLoadingScreenPrebindShutdownDiscardIsExactAndPrivate();
  TestLoadingScreenClosedReasonPrecedence();
  TestCameraAssignmentTraceIsCoalescedExactAndPrivate();
  TestCameraAssignmentReasonsCountersAndAbsence();
  TestCameraLifecycleV21AssignmentDispositionMatrixIsExactAndPrivate();
  TestCameraLifecycleV22PrivateOwnerCohortIsExactAndPrivate();
  TestCameraLifecycleV22PrivateOwnerCohortRejectsBrokenEquationsAndBounds();
  TestCameraLifecycleV22PrivateOwnerCohortSurvivesRecordCaps();
  TestCameraLifecycleV23RegistryProducerCensusIsExactAndPrivate();
  TestCameraLifecycleV23RegistryProducerRejectsBrokenIntegrity();
  TestCameraLifecycleV23RegistryProducerCannotFalseComplete();
  TestCameraLifecycleV23RegistryProducerSurvivesRecordCaps();
  TestCameraLifecycleV24RegistryPrebindBufferIsExactAndComplete();
  TestCameraLifecycleV24RegistryPrebindCannotFalseComplete();
  TestCameraLifecycleV25ConfigBootstrapIsExactCompleteAndPrivate();
  TestCameraLifecycleV25ConfigBootstrapRejectsBrokenEquations();
  TestCameraLifecycleV25ConfigBootstrapFaultsCannotFalseComplete();
  TestCameraLifecycleV25ConfigBootstrapPendingAndClosureAreExplicit();
  TestCameraLifecycleV27ConfigLossCensusReproducesThreeCandidateLoss();
  TestCameraLifecycleV27ConfigLossCensusCannotFalseComplete();
  TestCameraLifecycleV27ConfigLossCensusTerminalUnresolvedIsValid();
  TestCameraLifecycleV27LiveConfigLossCensusSeparatesOrderingFromTerminality();
  TestCameraLifecycleV13IsExactAndPointerFree();
  TestCameraLifecycleSequencePendingCorrelationAndReasons();
  TestCameraLifecycleSharedRecordCapCannotFalseComplete();
  TestCameraLifecycleRejectsImpossiblePublicContracts();
  TestActualStandaloneClearContractAndReasonClosure();
  TestCameraLifecycleV14OwnerMissingEnvelopeAndAggregation();
  TestCameraLifecycleV14ClausesSurviveSharedCap();
  TestCameraLifecycleV14AggregationCapLossIsExplicit();
  TestCameraLifecycleV14OverlappingBoundariesFinalizeCanonically();
  TestCameraLifecycleV14OrdinaryTrafficCannotStarveCriticalRecords();
  TestCameraLifecycleV14CriticalCapLossBalancesEquation();
  TestCameraLifecycleV14TerminalSealRejectsLateEvidence();
  TestCameraLifecycleV14TerminalSealFaultsCriticalAndEmptyBoundaries();
  TestCameraLifecycleV15UnavailableOrdinaryClearsCannotStarveCriticalTier();
  TestCameraCollectorV16MixedSequenceCapsReasonsAndPrivacy();
  TestCameraCollectorV18DestructorBracketFaultSerialization();
  TestCameraCollectorV16HistogramStressAndIngressDispositions();
  TestCameraCollectorV16LifecycleCannotSplitBatch();
  TestCameraLifecycleV28DistinctTerminalSummaryIsClosedIdempotentAndPrivate();
  TestCameraLifecycleV34TerminalBatchMatchesBoundaryAccountingAndProvenance();
  TestCameraLifecycleV34TerminalBatchIsAcceptedBeforeAndRejectedAfterSeal();
  TestCameraLifecycleV34MalformedTerminalTailIsRejectedAtomically();
  TestShutdownLifecycleV35PublishedSnapshotIsExactOrderedAndPrivate();
  TestShutdownLifecycleV35BranchesAndMissingStageClassification();
  TestShutdownLifecycleV35RejectsMalformedAndRegressiveObservations();
  TestShutdownLifecycleV35TerminalSealRejectsLateMutation();
  TestMainHandoffV36BoundaryAndTerminalAccountingIsExactPrivateAndCensored();
  TestMainHandoffV36OpenMalformedAndOrphanEvidenceCannotPass();
  TestMainHandoffV36ProducerModuloWrapIsExplicitAndExact();
  TestMainHandoffV36ProcessCaptureAnomalyCannotHideBehindCleanIngress();
  TestMainHandoffV36SealedGateReportIsCompleteButNotExactEvidence();
  TestMainHandoffV36OpenCaptureEpochAndActiveScopesFailClosed();
  TestMainHandoffV36OutsideCoordinatorProducerIsLegitimateWhenPartitioned();
  TestMainHandoffV36BudgetLossAndTerminalSealAreFailClosedImmutable();
  TestMainHandoffV37Aggregates5500ContiguousSpansLosslessly();
  TestMainHandoffV40AckFaultsAreCriticalPrivateAndImmutable();
  TestMainHandoffV40AckCutoffClassificationAndEquationsAreExact();
  TestMainHandoffV37SplitsRunsAndRetainsTerminalShape();
  TestMainHandoffV37CutoffCensoringIsBoundedAndExact();
  TestMainHandoffV37CriticalAndRunLossesAreSeparateAndImmutable();
  TestMainTailTaskVisitV38FourAxisRunIsExactPrivateAndSealed();
  TestMainTailTaskVisitV38TerminalProvenancePairFaultAndCutoff();
  TestMainTailTaskVisitV38BudgetsConserveAndFailClosed();
  TestMainTailTaskVisitV39OpaqueFaultsAreCritical();
  TestMainTailTaskVisitV39AllCutoffStatesAreExact();
  TestDispatchWindowV73ExactPrivateAndLimited();
  std::cout << "title state hook trace tests passed\n";
  return 0;
}
