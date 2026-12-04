#include "notify_bail_done_v58_capture.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <vector>

using namespace thps8::notify_bail_done_v58;
namespace {
void Check(bool value, const char *message) {
  if (!value) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}
struct Harness {
  void *expected_context = reinterpret_cast<void *>(0x1234);
  std::uint8_t *expected_base = reinterpret_cast<std::uint8_t *>(0x5678);
  int original_calls = 0;
  std::uint64_t return_r3 = 1;
  bool pointers_ok = true, throw_original = false, throw_sink = false,
       accept_sink = true;
  std::vector<Observation> observations;
};
std::uint64_t Original(void *opaque, void *context, std::uint8_t *base) {
  auto &h = *static_cast<Harness *>(opaque);
  ++h.original_calls;
  h.pointers_ok &= context == h.expected_context && base == h.expected_base;
  if (h.throw_original)
    throw std::runtime_error("retail");
  return h.return_r3;
}
bool Sink(void *opaque, Observation observation, ProducerToken) {
  auto &h = *static_cast<Harness *>(opaque);
  if (h.throw_sink)
    throw std::runtime_error("sink");
  h.observations.push_back(observation);
  return h.accept_sink;
}
CaptureOps Ops(Harness &h) { return {&h, &Original, &h, &Sink}; }
Observation Expected() {
  return {.caller = CallerClass::ExpectedDirect,
          .input_r3 = InputR3Class::Zero,
          .script = ScriptClass::Zero,
          .normal_return = ReturnClass::ExactOne};
}

void TestClassificationAndTransparentNormalCall() {
  static_assert(sizeof(Observation) <= 4);
  static_assert(std::is_same_v<decltype(Observation::caller), CallerClass>);
  static_assert(std::is_same_v<decltype(Observation::input_r3), InputR3Class>);
  static_assert(std::is_same_v<decltype(Observation::script), ScriptClass>);
  static_assert(
      std::is_same_v<decltype(Observation::normal_return), ReturnClass>);
  Check(ClassifyCaller(kExpectedDirectCallerLr) ==
                CallerClass::ExpectedDirect &&
            ClassifyCaller(kExpectedDirectCallerLr + 4) == CallerClass::Other,
        "caller classes are exact and neutral");
  Check(ClassifyCaller(0x100000000ull + kExpectedDirectCallerLr) ==
            CallerClass::Other,
        "caller compares the full 64-bit LR");
  Check(ClassifyInputR3(0) == InputR3Class::Zero &&
            ClassifyInputR3(0x100000000ull) == InputR3Class::Nonzero &&
            ClassifyScript(0) == ScriptClass::Zero &&
            ClassifyScript(0x100000000ull) == ScriptClass::Nonzero,
        "inputs retain full-width zero versus nonzero classes");
  Check(ClassifyReturn(1) == ReturnClass::ExactOne &&
            ClassifyReturn(0x100000001ull) == ReturnClass::Other,
        "return compares exact full-width one");

  for (auto [lr, r3, r4, expected_caller, expected_input, expected_script] :
       std::array{std::tuple{kExpectedDirectCallerLr, 0ull, 0ull,
                             CallerClass::ExpectedDirect, InputR3Class::Zero,
                             ScriptClass::Zero},
                  std::tuple{kExpectedDirectCallerLr + 4, 0x100000000ull,
                             0x100000000ull, CallerClass::Other,
                             InputR3Class::Nonzero, ScriptClass::Nonzero}}) {
    Harness h;
    CaptureCounters counters;
    const auto result = CaptureAroundOriginal(
        Ops(h), h.expected_context, h.expected_base, lr, r3, r4, 7, counters);
    Check(
        h.original_calls == 1 && h.pointers_ok && counters.calls == 1 &&
            counters.original_attempts == 1 && counters.original_returns == 1 &&
            counters.original_faults == 0 && counters.original_inflight == 0 &&
            counters.records_published == 1 && h.observations.size() == 1 &&
            result == 1 &&
            counters.calls ==
                counters.expected_direct + counters.other_callers &&
            counters.calls ==
                counters.input_r3_zero + counters.input_r3_nonzero &&
            counters.calls == counters.script_zero + counters.script_nonzero &&
            counters.original_attempts == counters.original_returns +
                                              counters.original_faults +
                                              counters.original_inflight &&
            counters.original_returns ==
                counters.return_exact_one + counters.return_other &&
            counters.original_returns ==
                counters.records_published + counters.records_rejected,
        "normal path calls retail exactly once with transparent arguments");
    const Observation observation = h.observations.front();
    Check(observation.caller == expected_caller &&
              observation.input_r3 == expected_input &&
              observation.script == expected_script &&
              observation.normal_return == ReturnClass::ExactOne,
          "normal observation contains only bounded classes");
  }

  Harness other_result;
  other_result.return_r3 = 0x100000001ull;
  CaptureCounters other_counters;
  const auto returned =
      CaptureAroundOriginal(Ops(other_result), other_result.expected_context,
                            other_result.expected_base, kExpectedDirectCallerLr,
                            0, 0, 9, other_counters);
  Check(returned == 0x100000001ull && other_result.original_calls == 1 &&
            other_result.observations.size() == 1 &&
            other_result.observations[0].normal_return == ReturnClass::Other &&
            other_counters.original_returns == 1 &&
            other_counters.return_exact_one == 0 &&
            other_counters.return_other == 1 &&
            other_counters.original_returns ==
                other_counters.return_exact_one + other_counters.return_other,
        "non-exact full-width return is preserved and partitioned");
}

void TestFaultAndSinkContainment() {
  Harness fault;
  fault.throw_original = true;
  CaptureCounters fault_counters;
  bool threw = false;
  try {
    (void)CaptureAroundOriginal(Ops(fault), fault.expected_context,
                                fault.expected_base, kExpectedDirectCallerLr, 0,
                                0, 1, fault_counters);
  } catch (const std::runtime_error &) {
    threw = true;
  }
  Check(threw && fault.original_calls == 1 &&
            fault_counters.original_attempts == 1 &&
            fault_counters.original_returns == 0 &&
            fault_counters.original_faults == 1 &&
            fault_counters.original_inflight == 0 &&
            fault.observations.empty() &&
            fault_counters.records_published == 0 &&
            fault_counters.records_rejected == 0,
        "retail fault propagates without a false normal observation");

  Harness throwing_sink;
  throwing_sink.throw_sink = true;
  CaptureCounters sink_counters;
  (void)CaptureAroundOriginal(Ops(throwing_sink),
                              throwing_sink.expected_context,
                              throwing_sink.expected_base,
                              kExpectedDirectCallerLr, 0, 0, 1, sink_counters);
  Check(throwing_sink.original_calls == 1 && sink_counters.sink_faults == 1 &&
            sink_counters.records_rejected == 1 &&
            sink_counters.original_inflight == 0,
        "sink fault is contained after retail returns");

  Harness rejecting;
  rejecting.accept_sink = false;
  CaptureCounters rejected_counters;
  (void)CaptureAroundOriginal(Ops(rejecting), rejecting.expected_context,
                              rejecting.expected_base, kExpectedDirectCallerLr,
                              0, 0, 1, rejected_counters);
  Check(rejecting.original_calls == 1 &&
            rejected_counters.records_rejected == 1 &&
            rejected_counters.sink_faults == 0,
        "sink rejection is explicit");

  Harness null_sink;
  CaptureOps null_ops = Ops(null_sink);
  null_ops.observe = nullptr;
  CaptureCounters null_counters;
  (void)CaptureAroundOriginal(null_ops, null_sink.expected_context,
                              null_sink.expected_base, kExpectedDirectCallerLr,
                              0, 0, 1, null_counters);
  Check(null_sink.original_calls == 1 && null_counters.records_rejected == 1,
        "null sink cannot suppress retail");
}

struct ModelPpcContext {
  std::array<std::uint64_t, 96> words{};
};
struct ContextHarness {
  std::uint8_t *expected_base = nullptr;
  int calls = 0;
  bool base_ok = true;
};
std::uint64_t MutatingOriginal(void *opaque, void *guest_context,
                               std::uint8_t *base) {
  auto &h = *static_cast<ContextHarness *>(opaque);
  auto &context = *static_cast<ModelPpcContext *>(guest_context);
  ++h.calls;
  h.base_ok &= base == h.expected_base;
  for (std::size_t i = 0; i < context.words.size(); ++i)
    context.words[i] =
        (context.words[i] << (i % 13)) ^ (0x9E3779B97F4A7C15ull + i * 17);
  context.words[3] = 1;
  return context.words[3];
}
void TestFullContextMatchesOriginalOnlyOracle() {
  ModelPpcContext initial{};
  for (std::size_t i = 0; i < initial.words.size(); ++i)
    initial.words[i] = 0xA5A5000000000000ull ^ (i * 0x0102030405060708ull);
  ModelPpcContext oracle = initial;
  ModelPpcContext wrapped = initial;
  std::array<std::uint8_t, 8> base{};
  ContextHarness oracle_h{.expected_base = base.data()};
  ContextHarness wrapped_h{.expected_base = base.data()};
  (void)MutatingOriginal(&oracle_h, &oracle, base.data());

  CaptureCounters counters;
  const CaptureOps ops{.original_context = &wrapped_h,
                       .original = &MutatingOriginal};
  const auto result =
      CaptureAroundOriginal(ops, &wrapped, base.data(), kExpectedDirectCallerLr,
                            initial.words[3], 0, 5, counters);
  Check(oracle_h.calls == 1 && wrapped_h.calls == 1 && oracle_h.base_ok &&
            wrapped_h.base_ok && result == 1 &&
            std::memcmp(&oracle, &wrapped, sizeof(oracle)) == 0,
        "capture preserves every modeled PPCContext byte from retail");
}

void CheckCapturePartitions(const CaptureCounters &counters,
                            std::uint64_t expected_calls, const char *message) {
  Check(counters.calls == expected_calls &&
            counters.calls ==
                counters.expected_direct + counters.other_callers &&
            counters.calls ==
                counters.input_r3_zero + counters.input_r3_nonzero &&
            counters.calls == counters.script_zero + counters.script_nonzero &&
            counters.original_attempts == counters.calls &&
            counters.original_attempts == counters.original_returns +
                                              counters.original_faults +
                                              counters.original_inflight &&
            counters.original_returns ==
                counters.return_exact_one + counters.return_other &&
            counters.original_returns ==
                counters.records_published + counters.records_rejected,
        message);
}

struct ReentrantHarness {
  CaptureOps ops{};
  CaptureCounters *counters = nullptr;
  void *expected_context = nullptr;
  std::uint8_t *expected_base = nullptr;
  int original_calls = 0, sink_calls = 0;
  int original_depth = 0, sink_depth = 0;
  bool recurse_from_original = false, recurse_from_sink = false;
  bool pointers_ok = true;
};
std::uint64_t ReentrantOriginal(void *opaque, void *guest_context,
                                std::uint8_t *base) {
  auto &h = *static_cast<ReentrantHarness *>(opaque);
  ++h.original_calls;
  h.pointers_ok &=
      guest_context == h.expected_context && base == h.expected_base;
  if (h.recurse_from_original && h.original_depth == 0) {
    ++h.original_depth;
    (void)CaptureAroundOriginal(h.ops, guest_context, base,
                                kExpectedDirectCallerLr + 4, 0x100000000ull,
                                0x100000000ull, 77, *h.counters);
    --h.original_depth;
  }
  return 1;
}
bool ReentrantSink(void *opaque, Observation, ProducerToken) {
  auto &h = *static_cast<ReentrantHarness *>(opaque);
  ++h.sink_calls;
  if (h.recurse_from_sink && h.sink_depth == 0) {
    ++h.sink_depth;
    (void)CaptureAroundOriginal(h.ops, h.expected_context, h.expected_base,
                                kExpectedDirectCallerLr + 4, 0x100000000ull,
                                0x100000000ull, 77, *h.counters);
    --h.sink_depth;
  }
  return true;
}
void TestBoundedReentrantOriginalAndSink() {
  for (const bool from_original : {true, false}) {
    CaptureCounters counters;
    std::array<std::uint8_t, 8> guest{};
    std::array<std::uint8_t, 8> base{};
    ReentrantHarness h{.counters = &counters,
                       .expected_context = guest.data(),
                       .expected_base = base.data(),
                       .recurse_from_original = from_original,
                       .recurse_from_sink = !from_original};
    h.ops = {.original_context = &h,
             .original = &ReentrantOriginal,
             .observation_context = &h,
             .observe = &ReentrantSink};
    const auto result =
        CaptureAroundOriginal(h.ops, h.expected_context, h.expected_base,
                              kExpectedDirectCallerLr, 0, 0, 77, counters);
    Check(result == 1 && h.original_calls == 2 && h.sink_calls == 2 &&
              h.pointers_ok && counters.original_inflight == 0 &&
              counters.original_attempts == 2 &&
              counters.original_returns == 2 && counters.original_faults == 0 &&
              counters.records_published == 2 &&
              counters.records_rejected == 0 && counters.expected_direct == 1 &&
              counters.other_callers == 1 && counters.input_r3_zero == 1 &&
              counters.input_r3_nonzero == 1 && counters.script_zero == 1 &&
              counters.script_nonzero == 1 && counters.return_exact_one == 2 &&
              counters.return_other == 0,
          from_original ? "one-level recursive retail call remains balanced"
                        : "one-level reentrant sink call remains balanced");
    CheckCapturePartitions(counters, 2,
                           from_original
                               ? "recursive-retail capture partitions conserve"
                               : "reentrant-sink capture partitions conserve");
  }
}

void TestIngressOwnerCapacityAndConservation() {
  Ingress ingress(44);
  Check(ingress.Submit(Expected(), 44).status == AdmissionStatus::Accepted,
        "ingress accepts");
  std::array<Evidence, 2> output{};
  Check(ingress.Drain(99, output) == 0 && ingress.Drain(44, output) == 1 &&
            output[0].producer_match && output[0].usable &&
            output[0].sequence == 1,
        "owner-only drain yields usable direct evidence");
  auto counters = ingress.SnapshotCounters();
  Check(counters.submitted == 1 && counters.accepted == 1 &&
            counters.drained == 1 && counters.pending == 0 &&
            counters.wrong_owner_drains == 1 && counters.admission_integrity &&
            counters.retention_integrity,
        "ingress conservation holds after drain");

  Observation other = Expected();
  other.caller = CallerClass::Other;
  Ingress open_reachability(5);
  (void)open_reachability.Submit(other, 5);
  Check(
      open_reachability.Drain(5, output) == 1 && output[0].producer_match &&
          output[0].usable,
      "other caller is retained neutrally while indirect reachability is open");

  Observation other_result = Expected();
  other_result.normal_return = ReturnClass::Other;
  Ingress noncanonical(5);
  (void)noncanonical.Submit(other_result, 5);
  Check(noncanonical.Drain(5, output) == 1 && output[0].producer_match &&
            !output[0].usable,
        "non-exact-one return remains retained but unusable");

  Ingress wrong_producer(6);
  (void)wrong_producer.Submit(Expected(), 7);
  Check(wrong_producer.Drain(6, output) == 1 && !output[0].producer_match &&
            !output[0].usable &&
            wrong_producer.SnapshotCounters().producer_mismatches == 1,
        "producer mismatch is retained but unusable");

  Ingress full(1);
  for (std::size_t i = 0; i < Ingress::kCapacity; ++i)
    Check(full.Submit(Expected(), 1).status == AdmissionStatus::Accepted,
          "fixed ingress capacity accepts through bound");
  Check(full.Submit(Expected(), 1).status == AdmissionStatus::Full,
        "fixed ingress capacity rejects overflow");
  counters = full.SnapshotCounters();
  Check(counters.submitted == Ingress::kCapacity + 1 &&
            counters.accepted == Ingress::kCapacity && counters.full == 1 &&
            counters.pending == Ingress::kCapacity &&
            counters.admission_integrity && counters.retention_integrity,
        "full ingress equations remain exact");
  full.Close();
  full.Close();
  Check(full.Closed() &&
            full.Submit(Expected(), 1).status == AdmissionStatus::Closed &&
            full.SnapshotCounters().rejected_closed == 1,
        "ingress close is idempotent and rejects later admission");
}

void TestPrebindReplayOverflowAndShutdown() {
  PrebindFifo prebind;
  Check(prebind.Buffer(Expected(), 8) == PrebindStatus::Buffered,
        "prebind buffers");
  Ingress ingress(8);
  prebind.BindAndReplay(ingress);
  prebind.BindAndReplay(ingress);
  const auto replay = prebind.SnapshotCounters();
  Check(replay.observed == 1 && replay.retained == 1 && replay.replayed == 1 &&
            replay.replay_failures == 0 && replay.pending == 0 &&
            replay.bound && replay.closed && replay.admission_integrity &&
            replay.retention_integrity,
        "prebind replay is one-shot and conserved");

  PrebindFifo full;
  for (std::size_t i = 0; i < PrebindFifo::kCapacity; ++i)
    Check(full.Buffer(Expected(), 1) == PrebindStatus::Buffered,
          "fixed prebind capacity accepts through bound");
  Check(full.Buffer(Expected(), 1) == PrebindStatus::Full,
        "fixed prebind capacity rejects overflow");
  Ingress saturated(1);
  for (std::size_t i = 0; i < Ingress::kCapacity; ++i)
    (void)saturated.Submit(Expected(), 1);
  full.BindAndReplay(saturated);
  const auto overflow = full.SnapshotCounters();
  Check(overflow.full == 1 &&
            overflow.replay_failures == PrebindFifo::kCapacity &&
            overflow.shutdown_discards == 0 && overflow.bound &&
            overflow.closed && overflow.admission_integrity &&
            overflow.retention_integrity,
        "prebind replay failures are explicit and conserved");

  PrebindFifo shutdown;
  (void)shutdown.Buffer(Expected(), 3);
  (void)shutdown.Buffer(Expected(), 3);
  shutdown.Close();
  shutdown.Close();
  const auto closed = shutdown.SnapshotCounters();
  Check(closed.shutdown_discards == 2 && closed.pending == 0 && !closed.bound &&
            closed.closed && closed.admission_integrity &&
            closed.retention_integrity &&
            shutdown.Buffer(Expected(), 3) == PrebindStatus::Closed,
        "prebind shutdown discard and rejection are explicit");
}
} // namespace

int main() {
  TestClassificationAndTransparentNormalCall();
  TestFaultAndSinkContainment();
  TestFullContextMatchesOriginalOnlyOracle();
  TestBoundedReentrantOriginalAndSink();
  TestIngressOwnerCapacityAndConservation();
  TestPrebindReplayOverflowAndShutdown();
  std::cout << "notify bail done V58 capture tests passed\n";
}
