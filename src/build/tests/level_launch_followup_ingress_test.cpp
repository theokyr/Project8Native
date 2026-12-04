#include "level_launch_followup_ingress.h"

#include <array>
#include <cstdlib>
#include <iostream>

namespace {

using namespace thps8::level_launch_followup;
constexpr BoundaryOwnerToken kOwner = 0x5252u;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

Snapshot GoodSnapshot(std::uint32_t token) {
  return {.coherent_state = ReadState::Stable,
          .manager_global_state = ReadState::Stable,
          .request_token_state = ReadState::Stable,
          .stored_request_state = ReadState::Stable,
          .launch_flag_state = ReadState::Stable,
          .manager_class = ManagerClass::Usable,
          .request_token = token,
          .stored_request = token,
          .launch_flag_byte = 1};
}

Observation Good(std::uint32_t token = 0x12345678u) {
  return {.operation = Operation::LaunchGame,
          .pre = GoodSnapshot(token),
          .post = GoodSnapshot(token),
          .manager_relation = ManagerRelation::Same};
}

void TestOwnerBoundOrderedDrain() {
  Ingress ingress(kOwner);
  const auto first = ingress.Submit(Good(1), kOwner);
  const auto second = ingress.Submit(Good(2), kOwner);
  Check(first.status == AdmissionStatus::Accepted && first.sequence == 1 &&
            second.status == AdmissionStatus::Accepted &&
            second.sequence == 2,
        "admission sequences are exact");

  std::array<Evidence, 2> untouched{};
  untouched[0].sequence = 99;
  const auto wrong = ingress.Drain(0x9999u, untouched);
  Check(wrong.status == DrainStatus::WrongBoundaryOwner && wrong.count == 0 &&
            ingress.Pending() == 2 && untouched[0].sequence == 99,
        "wrong-owner drain is nonconsuming and does not touch output");

  std::array<Evidence, 2> output{};
  const auto drained = ingress.Drain(kOwner, output);
  Check(drained.status == DrainStatus::Drained && drained.count == 2 &&
            output[0].sequence == 1 && output[1].sequence == 2 &&
            output[0].observation.pre.request_token == 1 &&
            output[1].observation.pre.request_token == 2 &&
            output[0].usable && output[1].usable,
        "owner drain retains exact FIFO order and structural evidence");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.submitted == 2 && counters.accepted == 2 &&
            counters.drained == 2 && counters.pending == 0 &&
            counters.wrong_owner_drains == 1 && counters.integrity,
        "submission and retention equations are exact");
}

void TestStructuralAndProducerFailuresRemainVisible() {
  Ingress ingress(kOwner);
  auto bad_operation = Good(1);
  bad_operation.operation = static_cast<Operation>(0xff);
  auto bad_structure = Good(2);
  bad_structure.post.stored_request = 3;
  Check(ingress.Submit(bad_operation, kOwner).status ==
                AdmissionStatus::Accepted &&
            ingress.Submit(bad_structure, kOwner).status ==
                AdmissionStatus::Accepted &&
            ingress.Submit(Good(3), 0x7777u).status ==
                AdmissionStatus::Accepted,
        "structurally incomplete observations remain transport-visible");

  std::array<Evidence, 3> output{};
  Check(ingress.Drain(kOwner, output).count == 3 &&
            !output[0].operation_match && !output[0].usable &&
            !output[1].structural_match && !output[1].usable &&
            !output[2].producer_owner_match && !output[2].usable,
        "derived usability fails closed for every structural class");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.operation_mismatches == 1 &&
            counters.structural_mismatches == 1 &&
            counters.producer_owner_mismatches == 1 && counters.integrity,
        "structural fault counters are exact without claiming semantics");
}

void TestCapacityClosureAndPartialDrain() {
  Ingress ingress(kOwner);
  for (std::size_t index = 0; index < Ingress::kCapacity; ++index) {
    Check(ingress.Submit(Good(static_cast<std::uint32_t>(index)), kOwner)
                  .status == AdmissionStatus::Accepted,
          "capacity-sized prefix is accepted");
  }
  Check(ingress.Submit(Good(), kOwner).status == AdmissionStatus::QueueFull,
        "overflow is explicit");

  std::array<Evidence, 3> prefix{};
  Check(ingress.Drain(kOwner, prefix).count == 3 &&
            ingress.Pending() == Ingress::kCapacity - 3,
        "small destination drains only an exact prefix");
  const auto overflow = ingress.SnapshotCounters();
  Check(overflow.submitted == Ingress::kCapacity + 1 &&
            overflow.accepted == Ingress::kCapacity && overflow.dropped == 1 &&
            overflow.drained == 3 &&
            overflow.pending == Ingress::kCapacity - 3 && !overflow.integrity,
        "overflow and retained partitions remain exact");

  ingress.Close();
  ingress.Close();
  Check(ingress.Submit(Good(), kOwner).status == AdmissionStatus::Closed,
        "closed ingress rejects new evidence");
  const auto closed = ingress.SnapshotCounters();
  Check(closed.rejected_closed == 1 &&
            closed.submitted == closed.accepted + closed.dropped +
                                    closed.rejected_closed &&
            closed.accepted == closed.drained + closed.pending &&
            !closed.integrity,
        "closed rejection is exactly conserved");
}

}  // namespace

int main() {
  TestOwnerBoundOrderedDrain();
  TestStructuralAndProducerFailuresRemainVisible();
  TestCapacityClosureAndPartialDrain();
  std::cout << "level launch followup ingress tests passed\n";
  return 0;
}
