#include "manager_slot_transfer_v56.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace thps8::manager_slot_transfer_v56;
namespace {
void Check(bool value, const char *message) {
  if (!value) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}
struct Harness {
  std::uint32_t manager = 0x1000, proposed = 9;
  std::uint32_t current = 4, previous = 3;
  int reads = 0, originals = 0;
  int torn_read = 0;
  bool fail = false, update = true, throw_read = false, throw_original = false,
       throw_sink = false, accept_sink = true;
  std::vector<Observation> observations;
};
bool Read(void *opaque, std::uint32_t address, void *out, std::size_t size) {
  auto &h = *static_cast<Harness *>(opaque);
  ++h.reads;
  if (h.throw_read)
    throw std::runtime_error("read");
  if (h.fail || size != 4)
    return false;
  std::uint32_t value =
      address == h.manager + kCurrentOffset ? h.current : h.previous;
  if (h.torn_read != 0 && h.reads == h.torn_read)
    ++value;
  const std::array<std::uint8_t, 4> bytes{
      static_cast<std::uint8_t>(value >> 24),
      static_cast<std::uint8_t>(value >> 16),
      static_cast<std::uint8_t>(value >> 8),
      static_cast<std::uint8_t>(value)};
  std::memcpy(out, bytes.data(), bytes.size());
  return true;
}
void Original(void *opaque, void *, std::uint8_t *) {
  auto &h = *static_cast<Harness *>(opaque);
  ++h.originals;
  if (h.throw_original)
    throw std::runtime_error("original");
  if (h.update) {
    h.previous = h.current;
    h.current = h.proposed;
  }
}
bool Sink(void *opaque, Observation observation, ProducerToken) {
  auto &h = *static_cast<Harness *>(opaque);
  if (h.throw_sink)
    throw std::runtime_error("sink");
  h.observations.push_back(observation);
  return h.accept_sink;
}
CaptureOps Ops(Harness &h) { return {&h, &Original, &h, &Read, &h, &Sink}; }

void TestCallerAndRelations() {
  Check(ClassifyCaller(kCallerALr) == CallerClass::CallerA &&
            ClassifyCaller(kCallerBLr) == CallerClass::CallerB &&
            ClassifyCaller(kCallerCLr) == CallerClass::CallerC &&
            ClassifyCaller(kCallerCLr + 4) == CallerClass::Unknown,
        "caller classes exact");
  Harness h;
  CaptureCounters counters;
  CaptureAroundOriginal(Ops(h), nullptr, nullptr, h.manager, h.proposed,
                        CallerClass::CallerA, 7, counters);
  Check(h.originals == 1 && counters.original_attempts == 1 &&
            counters.original_returns == 1 && counters.original_inflight == 0,
        "original exactly once");
  const auto &o = h.observations.front();
  Check(o.manager == ManagerClass::Usable && o.pre_state == ReadState::Stable &&
            o.post_state == ReadState::Stable &&
            o.post_current_to_proposed == Relation::Equal && !o.poisoned,
        "stable neutral relation");
}
void TestReadStatesAndManagerClasses() {
  for (auto [manager, expected] :
       std::array{std::pair{0u, ManagerClass::Null},
                  std::pair{0x1001u, ManagerClass::Misaligned},
                  std::pair{0xFFFFFF60u, ManagerClass::Overflow}}) {
    Harness h;
    h.manager = manager;
    CaptureCounters c;
    CaptureAroundOriginal(Ops(h), nullptr, nullptr, manager, h.proposed,
                          CallerClass::CallerB, 1, c);
    Check(h.observations[0].manager == expected && h.originals == 1,
          "invalid manager classified without skipping retail");
  }
  Harness edge;
  edge.manager = 0xFFFFFF5Cu;
  CaptureCounters ce;
  CaptureAroundOriginal(Ops(edge), nullptr, nullptr, edge.manager,
                        edge.proposed, CallerClass::CallerB, 1, ce);
  Check(edge.observations[0].manager == ManagerClass::Usable,
        "largest aligned non-overflow manager usable");
  Harness unavailable;
  unavailable.fail = true;
  CaptureCounters cu;
  CaptureAroundOriginal(Ops(unavailable), nullptr, nullptr, unavailable.manager,
                        unavailable.proposed, CallerClass::CallerC, 1, cu);
  Check(unavailable.observations[0].post_state == ReadState::Unavailable,
        "unavailable explicit");
  Harness torn;
  torn.torn_read = 3;
  CaptureCounters ct;
  CaptureAroundOriginal(Ops(torn), nullptr, nullptr, torn.manager,
                        torn.proposed, CallerClass::CallerC, 1, ct);
  Check(torn.observations[0].pre_state == ReadState::Torn,
        "torn explicit independent of values");
  Harness post_torn;
  post_torn.torn_read = 7;
  CaptureCounters cpt;
  CaptureAroundOriginal(Ops(post_torn), nullptr, nullptr, post_torn.manager,
                        post_torn.proposed, CallerClass::CallerC, 1, cpt);
  Check(post_torn.observations[0].post_state == ReadState::Torn,
        "post torn explicit");
  Harness different;
  different.update = false;
  CaptureCounters cd;
  CaptureAroundOriginal(Ops(different), nullptr, nullptr, different.manager,
                        different.proposed, CallerClass::CallerA, 1, cd);
  Check(different.observations[0].post_current_to_proposed ==
            Relation::Different,
        "post different retained neutrally");
  Harness throwing;
  throwing.throw_read = true;
  CaptureCounters cx;
  CaptureAroundOriginal(Ops(throwing), nullptr, nullptr, throwing.manager,
                        throwing.proposed, CallerClass::CallerA, 1, cx);
  Check(throwing.originals == 1 &&
            throwing.observations[0].pre_state == ReadState::Unavailable,
        "diagnostic read exception cannot suppress retail");
}
void TestFaultAndSinkContainment() {
  Harness h;
  h.throw_original = true;
  CaptureCounters c;
  bool threw = false;
  try {
    CaptureAroundOriginal(Ops(h), nullptr, nullptr, h.manager, h.proposed,
                          CallerClass::CallerA, 1, c);
  } catch (...) {
    threw = true;
  }
  Check(threw && c.original_attempts == 1 && c.original_faults == 1 &&
            c.original_returns == 0 && c.original_inflight == 0 &&
            h.observations.empty(),
        "retail fault propagated and balanced");
  Harness sink;
  sink.throw_sink = true;
  CaptureCounters cs;
  CaptureAroundOriginal(Ops(sink), nullptr, nullptr, sink.manager,
                        sink.proposed, CallerClass::CallerA, 1, cs);
  Check(cs.sink_faults == 1 && cs.records_rejected == 1 && sink.originals == 1,
        "sink fault contained after retail");
  Harness rejected;
  rejected.accept_sink = false;
  CaptureCounters cr;
  CaptureAroundOriginal(Ops(rejected), nullptr, nullptr, rejected.manager,
                        rejected.proposed, CallerClass::CallerA, 1, cr);
  Check(cr.records_rejected == 1 && cr.sink_faults == 0,
        "sink false retained in accounting");
  Harness null_sink;
  auto null_ops = Ops(null_sink);
  null_ops.observe = nullptr;
  CaptureCounters cn;
  CaptureAroundOriginal(null_ops, nullptr, nullptr, null_sink.manager,
                        null_sink.proposed, CallerClass::CallerA, 1, cn);
  Check(cn.records_rejected == 1 && null_sink.originals == 1,
        "null sink cannot suppress retail");
  Harness unknown;
  CaptureCounters cuk;
  CaptureAroundOriginal(Ops(unknown), nullptr, nullptr, unknown.manager,
                        unknown.proposed, CallerClass::Unknown, 1, cuk);
  Check(cuk.unknown_callers == 1 && unknown.observations[0].poisoned,
        "unknown normal capture is retained and poisoned");
}
Observation Good() {
  return {.caller = CallerClass::CallerA,
          .manager = ManagerClass::Usable,
          .post_current_to_proposed = Relation::Equal,
          .pre_state = ReadState::Stable,
          .post_state = ReadState::Stable};
}
void TestTransportAndPrivacy() {
  static_assert(sizeof(Observation) <= 8);
  PrebindFifo pre;
  Check(pre.Buffer(Good(), 44) == PrebindStatus::Buffered, "prebind");
  Ingress ingress(44);
  pre.BindAndReplay(ingress);
  std::array<Evidence, 2> out{};
  Check(ingress.Drain(99, out) == 0 && ingress.Drain(44, out) == 1 &&
            out[0].usable,
        "owner-only lossless drain");
  auto ic = ingress.SnapshotCounters();
  auto pc = pre.SnapshotCounters();
  Check(ic.submitted == 1 && ic.accepted == 1 && ic.drained == 1 &&
            ic.wrong_owner_drains == 1 && ic.admission_integrity &&
            ic.retention_integrity && pc.observed == 1 && pc.retained == 1 &&
            pc.replayed == 1 && pc.bound && pc.closed &&
            pc.admission_integrity && pc.retention_integrity &&
            ingress.Closed() == false && pre.Bound() && pre.Closed(),
        "transport equations");
  Check(out[0].sequence == 1, "sequence begins at one");
  Ingress sequenced(8);
  (void)sequenced.Submit(Good(), 8);
  (void)sequenced.Submit(Good(), 8);
  std::array<Evidence, 1> one{};
  Check(sequenced.Drain(8, one) == 1 && one[0].sequence == 1 &&
            sequenced.SnapshotCounters().pending == 1 &&
            sequenced.Drain(8, one) == 1 && one[0].sequence == 2,
        "partial drain preserves monotonic sequence");
  Ingress full(1);
  for (std::size_t i = 0; i < Ingress::kCapacity; ++i)
    Check(full.Submit(Good(), 1).status == AdmissionStatus::Accepted,
          "capacity accepts");
  Check(full.Submit(Good(), 1).status == AdmissionStatus::Full,
        "capacity bounded");
  auto fc = full.SnapshotCounters();
  Check(fc.submitted == Ingress::kCapacity + 1 &&
            fc.accepted == Ingress::kCapacity && fc.full == 1 &&
            fc.admission_integrity && fc.retention_integrity,
        "full admission and retention equations");
  full.Close();
  full.Close();
  Check(full.Closed() &&
            full.Submit(Good(), 1).status == AdmissionStatus::Closed,
        "ingress close idempotent and rejects");
  Check(full.SnapshotCounters().closed, "ingress closed snapshot explicit");
  auto unknown = Good();
  unknown.caller = CallerClass::Unknown;
  unknown.poisoned = true;
  Ingress dirty(1);
  (void)dirty.Submit(unknown, 1);
  Check(dirty.Drain(1, out) == 1 && !out[0].usable,
        "unknown retained but unusable");
  auto diagnostic_pre = Good();
  diagnostic_pre.pre_state = ReadState::Unavailable;
  Ingress pre_diagnostic(1);
  (void)pre_diagnostic.Submit(diagnostic_pre, 1);
  Check(pre_diagnostic.Drain(1, out) == 1 && out[0].usable,
        "entry pre state is diagnostic only");
  for (auto unusable :
       std::array{Observation{.caller = CallerClass::CallerA,
                              .manager = ManagerClass::Usable,
                              .post_current_to_proposed = Relation::Unavailable,
                              .pre_state = ReadState::Stable,
                              .post_state = ReadState::Unavailable},
                  Observation{.caller = CallerClass::CallerA,
                              .manager = ManagerClass::Usable,
                              .post_current_to_proposed = Relation::Unavailable,
                              .pre_state = ReadState::Stable,
                              .post_state = ReadState::Torn},
                  Observation{.caller = CallerClass::CallerA,
                              .manager = ManagerClass::Usable,
                              .post_current_to_proposed = Relation::Different,
                              .pre_state = ReadState::Stable,
                              .post_state = ReadState::Stable}}) {
    Ingress relation_dirty(1);
    (void)relation_dirty.Submit(unusable, 1);
    Check(relation_dirty.Drain(1, out) == 1 && !out[0].usable,
          "post unavailable torn and different fail closed");
  }
  Ingress wrong_producer(3);
  (void)wrong_producer.Submit(Good(), 4);
  Check(wrong_producer.Drain(3, out) == 1 && !out[0].producer_match &&
            !out[0].usable &&
            wrong_producer.SnapshotCounters().producer_mismatches == 1,
        "wrong producer retained unusable");

  PrebindFifo partial;
  (void)partial.Buffer(Good(), 5);
  (void)partial.Buffer(Good(), 5);
  partial.Close();
  partial.Close();
  auto partial_counters = partial.SnapshotCounters();
  Check(!partial_counters.bound && partial_counters.closed &&
            partial_counters.shutdown_discards == 2 &&
            partial_counters.replay_failures == 0 &&
            partial_counters.admission_integrity &&
            partial_counters.retention_integrity,
        "shutdown discards distinct and close idempotent");
  Check(partial.Buffer(Good(), 5) == PrebindStatus::Closed,
        "closed prebind rejects");

  PrebindFifo overflow;
  for (std::size_t i = 0; i < PrebindFifo::kCapacity; ++i)
    Check(overflow.Buffer(Good(), 1) == PrebindStatus::Buffered,
          "prebind capacity accepts");
  Check(overflow.Buffer(Good(), 1) == PrebindStatus::Full,
        "prebind full explicit");
  Ingress saturated(1);
  for (std::size_t i = 0; i < Ingress::kCapacity; ++i)
    (void)saturated.Submit(Good(), 1);
  overflow.BindAndReplay(saturated);
  overflow.BindAndReplay(saturated);
  auto overflow_counters = overflow.SnapshotCounters();
  Check(overflow_counters.full == 1 &&
            overflow_counters.replay_failures == PrebindFifo::kCapacity &&
            overflow_counters.shutdown_discards == 0 &&
            overflow_counters.bound && overflow_counters.closed &&
            overflow_counters.admission_integrity &&
            overflow_counters.retention_integrity,
        "full replay failures exact and bind idempotent");
}
} // namespace
int main() {
  TestCallerAndRelations();
  TestReadStatesAndManagerClasses();
  TestFaultAndSinkContainment();
  TestTransportAndPrivacy();
  std::cout << "manager slot transfer V56 tests passed\n";
}
