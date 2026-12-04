#include "restart_level_v57_request.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <type_traits>
#include <vector>

using namespace thps8::restart_level_v57;
namespace {
void Check(bool value, const char *message) {
  if (!value) { std::cerr << message << '\n'; std::exit(1); }
}
struct Harness {
  Capture *capture = nullptr;
  void *expected_context = reinterpret_cast<void *>(0x1234);
  std::uint8_t *expected_base = reinterpret_cast<std::uint8_t *>(0x5678);
  int outer_calls = 0, consumer_calls = 0, consumers_from_outer = 0;
  int ordered_nesting = 0;
  std::size_t overflow_remaining = 0;
  bool overflow_throw = false, overflow_open_rejected = false;
  bool throw_outer = false, throw_consumer = false, pointers_ok = true;
  std::vector<Observation> records;
};
bool Sink(void *, Observation, ProducerToken) noexcept;
void Consumer(void *opaque, void *context, std::uint8_t *base) {
  auto &h = *static_cast<Harness *>(opaque); ++h.consumer_calls;
  h.pointers_ok &= context == h.expected_context && base == h.expected_base;
  if (h.throw_consumer) throw std::runtime_error("consumer");
}
void Outer(void *opaque, void *context, std::uint8_t *base) {
  auto &h = *static_cast<Harness *>(opaque); ++h.outer_calls;
  h.pointers_ok &= context == h.expected_context && base == h.expected_base;
  if (h.ordered_nesting == 1) {
    h.ordered_nesting = 2;
    CaptureOuterOriginal(*h.capture, &h, &Outer, context, base,
                         kRestartLevelCallerLr, 30, &h, &Sink);
    h.ordered_nesting = 1;
    CallConsumerOriginal(*h.capture, &h, &Consumer, context, base,
                         kConsumerCallerLr);
  } else if (h.ordered_nesting == 2) {
    CallConsumerOriginal(*h.capture, &h, &Consumer, context, base,
                         kConsumerCallerLr);
  } else if (h.overflow_remaining != 0) {
    --h.overflow_remaining;
    CaptureOuterOriginal(*h.capture, &h, &Outer, context, base,
                         kRestartLevelCallerLr + 4, 40, &h, &Sink);
    return;
  } else if (h.overflow_throw || h.overflow_open_rejected) {
    auto rejected = h.capture->OpenQualifiedScope(context, base, 50);
    h.overflow_open_rejected = !rejected;
    CallConsumerOriginal(*h.capture, &h, &Consumer, context, base,
                         kConsumerCallerLr);
    if (h.overflow_throw)
      throw std::runtime_error("overflow leaf");
  }
  for (int i = 0; i < h.consumers_from_outer; ++i)
    CallConsumerOriginal(*h.capture, &h, &Consumer, context, base,
                         kConsumerCallerLr);
  if (h.throw_outer) throw std::runtime_error("outer");
}
bool Sink(void *opaque, Observation observation, ProducerToken) noexcept {
  static_cast<Harness *>(opaque)->records.push_back(observation); return true;
}
bool RejectSink(void *, Observation, ProducerToken) noexcept { return false; }

static_assert(std::is_move_constructible_v<Scope>);
static_assert(!std::is_move_assignable_v<Scope>);

void TestQualifiedObservedAndAbsent() {
  for (int count : {0, 1}) {
    Capture capture; Harness h{.capture = &capture, .consumers_from_outer = count};
    CaptureOuterOriginal(capture, &h, &Outer, h.expected_context,
                         h.expected_base, kRestartLevelCallerLr, 7, &h, &Sink);
    const auto c = capture.SnapshotCounters();
    Check(h.outer_calls == 1 && h.consumer_calls == count && h.pointers_ok,
          "retail receives exact context and base");
    Check(h.records.size() == 1 && !h.records[0].poisoned &&
              h.records[0].consumer == (count == 1 ? ConsumerShape::Observed
                                                   : ConsumerShape::NotObserved),
          "normal qualified outer publishes observed or absent");
    Check(c.outer_calls == 1 && c.outer_qualified == 1 &&
              c.outer_original_attempts == 1 && c.outer_original_returns == 1 &&
              c.outer_original_faults == 0 && c.outer_original_inflight == 0 &&
              c.consumer_original_attempts == static_cast<unsigned>(count) &&
              c.consumer_original_returns == static_cast<unsigned>(count) &&
              c.consumer_original_inflight == 0 &&
              c.scopes_admitted == 1 && c.scopes_closed_normal == 1 &&
              c.records_published == 1 && !capture.Active(),
          "qualified accounting closes exactly");
  }
}
void TestUnqualifiedAndTransparentCalls() {
  Capture capture; Harness h{.capture = &capture, .consumers_from_outer = 1};
  auto enclosing = capture.OpenQualifiedScope(h.expected_context, h.expected_base, 6);
  CaptureOuterOriginal(capture, &h, &Outer, h.expected_context,
                       h.expected_base, kRestartLevelCallerLr + 4, 7, &h, &Sink);
  Check(enclosing.CloseNormal(&h, &Sink), "enclosing qualified scope closes");
  Check(h.outer_calls == 1 && h.consumer_calls == 1 && h.records.size() == 1 &&
            h.records[0].consumer == ConsumerShape::NotObserved,
        "unknown nested outer cannot correlate into enclosing scope");
  auto c = capture.SnapshotCounters();
  Check(c.outer_unqualified == 1 && c.correlation_barriers_entered == 1 &&
            c.correlation_barriers_exited == 1 &&
            c.consumer_calls_suppressed == 1,
        "unqualified outer suppression barrier is balanced");
  auto scope = capture.OpenQualifiedScope(h.expected_context, h.expected_base, 7);
  CallConsumerOriginal(capture, &h, &Consumer, h.expected_context,
                       h.expected_base, kConsumerCallerLr + 4);
  CallConsumerOriginal(capture, &h, &Consumer,
                       reinterpret_cast<void *>(0x9999), h.expected_base,
                       kConsumerCallerLr);
  CallConsumerOriginal(capture, &h, &Consumer, h.expected_context,
                       reinterpret_cast<std::uint8_t *>(0x7777),
                       kConsumerCallerLr);
  Check(scope.CloseNormal(&h, &Sink), "transparent scope closes");
  Check(!h.records.back().poisoned &&
            h.records.back().consumer == ConsumerShape::NotObserved,
        "unrelated lr and foreign context stay transparent");
  c = capture.SnapshotCounters();
  Check(c.consumer_unrelated_lr_ignored == 1 &&
            c.consumer_foreign_ignored == 2,
        "transparent diagnostics counted");
}
void TestCapacityBarrierAndConservation() {
  Capture capture; Harness h{.capture = &capture, .consumers_from_outer = 1};
  std::vector<Scope> scopes; scopes.reserve(Capture::kMaxScopeDepth);
  for (std::size_t i = 0; i < Capture::kMaxScopeDepth; ++i)
    scopes.emplace_back(capture.OpenQualifiedScope(h.expected_context,
                                                   h.expected_base, i + 1));
  CaptureOuterOriginal(capture, &h, &Outer, h.expected_context,
                       h.expected_base, kRestartLevelCallerLr, 99, &h, &Sink);
  auto c = capture.SnapshotCounters();
  Check(c.scopes_requested == Capture::kMaxScopeDepth + 1 &&
            c.scopes_requested ==
                c.scopes_admitted + c.scopes_rejected_capacity &&
            c.scopes_rejected_capacity == 1 &&
            c.correlation_barriers_entered == 1 &&
            c.correlation_barriers_exited == 1 &&
            c.consumer_calls_suppressed == 1,
        "depth plus one rejection is conserved and barrier balanced");
  while (!scopes.empty()) { scopes.back().CloseFault(); scopes.pop_back(); }
  Check(!capture.Active() &&
            capture.SnapshotCounters().scopes_discarded_fault ==
                Capture::kMaxScopeDepth,
        "capacity regression leaves no active scopes");
}
void TestOrderedQualifiedBarrierQualifiedCorrelation() {
  Capture capture; Harness h{.capture = &capture, .ordered_nesting = 1};
  auto outer_a = capture.OpenQualifiedScope(h.expected_context,
                                             h.expected_base, 10);
  CaptureOuterOriginal(capture, &h, &Outer, h.expected_context,
                       h.expected_base, kRestartLevelCallerLr + 4, 20, &h,
                       &Sink);
  CallConsumerOriginal(capture, &h, &Consumer, h.expected_context,
                       h.expected_base, kConsumerCallerLr);
  Check(outer_a.CloseNormal(&h, &Sink), "qualified A closes after nested chain");
  Check(h.records.size() == 2 &&
            h.records[0].consumer == ConsumerShape::Observed &&
            h.records[1].consumer == ConsumerShape::Observed &&
            !h.records[0].poisoned && !h.records[1].poisoned,
        "qualified C and later A observe independently");
  const auto c = capture.SnapshotCounters();
  Check(c.outer_unqualified == 1 && c.outer_qualified == 1 &&
            c.consumer_observed == 2 && c.consumer_calls_suppressed == 1 &&
            c.correlation_barriers_entered == 1 &&
            c.correlation_barriers_exited == 1 &&
            c.scopes_closed_normal == 2 && !capture.Active(),
        "A barrier C ordering prevents B leak without suppressing C");
}
void TestCorrelationOverflowNormalAndFaultUnwind() {
  for (bool throwing : {false, true}) {
    Capture capture;
    Harness h{.capture = &capture,
              .overflow_remaining = Capture::kMaxCorrelationDepth + 3,
              .overflow_throw = throwing,
              .overflow_open_rejected = true};
    auto outer = capture.OpenQualifiedScope(h.expected_context,
                                             h.expected_base, 1);
    bool threw = false;
    try {
      CaptureOuterOriginal(capture, &h, &Outer, h.expected_context,
                           h.expected_base, kRestartLevelCallerLr + 4, 2, &h,
                           &Sink);
    } catch (...) {
      threw = true;
    }
    Check(threw == throwing && h.overflow_open_rejected,
          "overflow path rejects qualified open and preserves throw");
    auto c = capture.SnapshotCounters();
    const auto outer_invocations = Capture::kMaxCorrelationDepth + 4;
    Check(c.outer_calls == outer_invocations &&
              c.outer_original_attempts == outer_invocations &&
              c.outer_original_returns == (throwing ? 0 : outer_invocations) &&
              c.outer_original_faults == (throwing ? outer_invocations : 0) &&
              c.outer_original_inflight == 0 &&
              c.correlation_overflow_entered > 0 &&
              c.correlation_overflow_entered ==
                  c.correlation_overflow_exited &&
              c.correlation_overflow_depth == 0 &&
              c.correlation_overflow_peak > 0 &&
              c.consumer_calls_suppressed == 1 &&
              c.correlation_barriers_entered ==
                  c.correlation_barriers_exited,
          "overflow normal and fault unwind balance without wrong pop");
    h.overflow_throw = false;
    CallConsumerOriginal(capture, &h, &Consumer, h.expected_context,
                         h.expected_base, kConsumerCallerLr);
    Check(outer.CloseNormal(&h, &Sink) &&
              h.records.back().consumer == ConsumerShape::Observed &&
              !h.records.back().poisoned && !capture.Active(),
          "enclosing qualified frame survives overflow unwind");
  }
}
void TestDuplicateAndNestedLifo() {
  Capture capture; Harness h{.capture = &capture};
  auto outer = capture.OpenQualifiedScope(h.expected_context, h.expected_base, 1);
  auto inner = capture.OpenQualifiedScope(h.expected_context, h.expected_base, 2);
  CallConsumerOriginal(capture, &h, &Consumer, h.expected_context,
                       h.expected_base, kConsumerCallerLr);
  Check(!outer.CloseNormal(&h, &Sink), "non-LIFO close rejected");
  Check(inner.CloseNormal(&h, &Sink), "inner closes first");
  CallConsumerOriginal(capture, &h, &Consumer, h.expected_context,
                       h.expected_base, kConsumerCallerLr);
  CallConsumerOriginal(capture, &h, &Consumer, h.expected_context,
                       h.expected_base, kConsumerCallerLr);
  Check(outer.CloseNormal(&h, &Sink), "outer remains valid after early close attempt");
  Check(h.records.size() == 2 && !h.records[0].poisoned &&
            h.records[1].poisoned &&
            h.records[1].consumer == ConsumerShape::Observed,
        "duplicate poisons and cannot claim observed");
  const auto c = capture.SnapshotCounters();
  Check(c.duplicate_faults == 1 && c.consumer_observed == 3 &&
            c.scopes_closed_normal == 2 && !capture.Active(),
        "nested LIFO accounting exact");
}
void TestFaultDiscardAndInflight() {
  Capture capture; Harness h{.capture = &capture, .throw_outer = true};
  bool threw = false;
  try { CaptureOuterOriginal(capture, &h, &Outer, h.expected_context,
                             h.expected_base, kRestartLevelCallerLr, 1, &h, &Sink); }
  catch (...) { threw = true; }
  auto c = capture.SnapshotCounters();
  Check(threw && c.outer_original_attempts == 1 && c.outer_original_faults == 1 &&
            c.outer_original_returns == 0 && c.outer_original_inflight == 0 &&
            c.scopes_discarded_fault == 1 && h.records.empty() && !capture.Active(),
        "outer fault propagates and discards scope");
  Capture consumer_capture; Harness hc{.capture = &consumer_capture, .throw_consumer = true};
  auto scope = consumer_capture.OpenQualifiedScope(hc.expected_context, hc.expected_base, 1);
  threw = false;
  try { CallConsumerOriginal(consumer_capture, &hc, &Consumer, hc.expected_context,
                             hc.expected_base, kConsumerCallerLr); }
  catch (...) { threw = true; }
  scope.CloseFault(); c = consumer_capture.SnapshotCounters();
  Check(threw && c.consumer_original_attempts == 1 &&
            c.consumer_original_faults == 1 && c.consumer_original_returns == 0 &&
            c.consumer_original_inflight == 0 && c.consumer_observed == 0 &&
            c.scopes_discarded_fault == 1,
        "consumer fault propagates without false observation");
}
Observation Good() { return {ConsumerShape::Observed, false}; }
void TestBoundedTransport() {
  PrebindFifo pre; Check(pre.Buffer(Good(), 44) == PrebindStatus::Buffered, "prebind buffers");
  Ingress ingress(44); pre.BindAndReplay(ingress);
  std::array<Evidence, 2> out{};
  Check(ingress.Drain(99, out) == 0 && ingress.Drain(44, out) == 1 && out[0].usable,
        "owner-only replay drain");
  auto pc = pre.SnapshotCounters(); auto ic = ingress.SnapshotCounters();
  Check(pc.observed == 1 && pc.retained == 1 && pc.replayed == 1 && pc.bound &&
            pc.closed && pc.admission_integrity && pc.retention_integrity &&
            ic.accepted == 1 && ic.drained == 1 && ic.wrong_owner_drains == 1 &&
            ic.admission_integrity && ic.retention_integrity,
        "transport equations exact");
  Ingress full(1);
  for (std::size_t i = 0; i < Ingress::kCapacity; ++i)
    Check(full.Submit(Good(), 1).status == AdmissionStatus::Accepted, "capacity accepts");
  Check(full.Submit(Good(), 1).status == AdmissionStatus::Full, "ingress bounded");
  full.Close(); Check(full.Submit(Good(), 1).status == AdmissionStatus::Closed, "closed rejects");
  Observation bad{ConsumerShape::Observed, true}; Ingress dirty(2);
  (void)dirty.Submit(bad, 2); Check(dirty.Drain(2, out) == 1 && !out[0].usable, "poison unusable");
  Ingress wrong(3); (void)wrong.Submit(Good(), 4);
  Check(wrong.Drain(3, out) == 1 && !out[0].producer_match && !out[0].usable,
        "producer mismatch unusable");
  PrebindFifo shutdown; (void)shutdown.Buffer(Good(), 1); shutdown.Close(); shutdown.Close();
  const auto sc = shutdown.SnapshotCounters();
  Check(sc.shutdown_discards == 1 && sc.closed && !sc.bound &&
            sc.admission_integrity && sc.retention_integrity &&
            shutdown.Buffer(Good(), 1) == PrebindStatus::Closed,
        "prebind shutdown bounded and explicit");
  PrebindFifo overflow;
  for (std::size_t i = 0; i < PrebindFifo::kCapacity; ++i)
    Check(overflow.Buffer(Good(), 1) == PrebindStatus::Buffered,
          "prebind capacity accepts");
  Check(overflow.Buffer(Good(), 1) == PrebindStatus::Full,
        "prebind overflow explicit");
  Ingress saturated(1);
  for (std::size_t i = 0; i < Ingress::kCapacity; ++i)
    (void)saturated.Submit(Good(), 1);
  overflow.BindAndReplay(saturated);
  const auto oc = overflow.SnapshotCounters();
  Check(oc.full == 1 && oc.replay_failures == PrebindFifo::kCapacity &&
            oc.bound && oc.closed && oc.admission_integrity &&
            oc.retention_integrity,
        "prebind overflow and replay failures conserved");
}
void TestSinkFailureAccounting() {
  Capture capture; Harness h{.capture = &capture};
  auto null_scope = capture.OpenQualifiedScope(h.expected_context, h.expected_base, 1);
  Check(!null_scope.CloseNormal(nullptr, nullptr), "null sink rejects");
  auto reject_scope = capture.OpenQualifiedScope(h.expected_context, h.expected_base, 1);
  Check(!reject_scope.CloseNormal(nullptr, &RejectSink), "false sink rejects");
  const auto c = capture.SnapshotCounters();
  Check(c.scopes_closed_normal == 2 && c.records_rejected == 2 &&
            c.records_published == 0,
        "sink rejection accounting exact");
}
} // namespace
int main() {
  TestQualifiedObservedAndAbsent(); TestUnqualifiedAndTransparentCalls();
  TestCapacityBarrierAndConservation(); TestDuplicateAndNestedLifo();
  TestOrderedQualifiedBarrierQualifiedCorrelation();
  TestCorrelationOverflowNormalAndFaultUnwind();
  TestFaultDiscardAndInflight(); TestBoundedTransport(); TestSinkFailureAccounting();
  std::cout << "restart level V57 request tests passed\n";
}
