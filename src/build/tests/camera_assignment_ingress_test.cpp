#include "camera_assignment_ingress.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <type_traits>
#include <vector>

namespace {
using namespace thps8::camera_assignment;
constexpr BoundaryOwnerToken kOwner = 0x1111u;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

Observation Good(CandidateKind kind = CandidateKind::CandidateAttach,
                 CallerClass caller = CallerClass::PathA) {
  return {.caller = caller,
          .kind = kind,
          .owner_present = true,
          .requested_present = true,
          .pre_read_valid = true,
          .post_read_valid = true,
          .retail_postcondition_match = true};
}

void TestClosureCandidatesAndCounters() {
  Check(ClassifyCaller(0x822CF0A0u) == CallerClass::PathA &&
            ClassifyCaller(0x82291E8Cu) == CallerClass::PathB &&
            ClassifyCaller(0x82396BDCu) == CallerClass::PathC &&
            ClassifyCaller(0x822CF09Cu) == CallerClass::Unknown &&
            ClassifyCaller(0x822CF0A4u) == CallerClass::Unknown &&
            ClassifyCaller(0x82291E88u) == CallerClass::Unknown &&
            ClassifyCaller(0x82291E90u) == CallerClass::Unknown &&
            ClassifyCaller(0x82396BD8u) == CallerClass::Unknown &&
            ClassifyCaller(0x82396BE0u) == CallerClass::Unknown &&
            ClassifyCaller(0) == CallerClass::Unknown,
        "only exact direct-return closure is classified");
  static_assert(std::is_trivially_copyable_v<Observation>);
  static_assert(std::is_standard_layout_v<Observation>);

  AssignmentIngress ingress(kOwner);
  for (const auto kind :
       {CandidateKind::CandidateAttach, CandidateKind::CandidateDetach,
        CandidateKind::CandidateReplace, CandidateKind::CandidateUnchanged})
    Check(ingress.Submit(Good(kind), kOwner).status ==
              AdmissionStatus::Accepted,
          "candidate admitted");
  auto unavailable = Good(CandidateKind::Unavailable);
  unavailable.pre_read_valid = false;
  unavailable.post_read_valid = false;
  unavailable.retail_postcondition_match = false;
  const auto unavailable_admission = ingress.Submit(unavailable, kOwner);
  Check(unavailable_admission.status == AdmissionStatus::Accepted &&
            unavailable_admission.sequence == 5,
        "unavailable interval is retained in sequence");
  const auto unknown_admission = ingress.Submit(
      Good(CandidateKind::CandidateAttach, CallerClass::Unknown), kOwner);
  Check(unknown_admission.status == AdmissionStatus::Accepted &&
            unknown_admission.sequence == 6,
        "unknown caller is retained in sequence");
  const auto foreign_admission = ingress.Submit(Good(), 0x2222u);
  Check(foreign_admission.status == AdmissionStatus::Accepted &&
            foreign_admission.sequence == 7,
        "foreign producer is retained in sequence");
  auto mismatch = Good();
  mismatch.retail_postcondition_match = false;
  const auto mismatch_admission = ingress.Submit(mismatch, kOwner);
  Check(mismatch_admission.status == AdmissionStatus::Accepted &&
            mismatch_admission.sequence == 8,
        "postcondition mismatch is retained in sequence");

  std::array<Evidence, 8> output{};
  Check(ingress.Drain(kOwner, output).count == output.size(), "all drain");
  Check(output[0].usable && output[1].usable && output[2].usable &&
            output[3].usable && !output[4].usable && !output[5].usable &&
            !output[6].usable && !output[6].producer_owner_match &&
            !output[7].usable,
        "candidate usability requires complete reads, closure, and owner");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.accepted == 8 && counters.unknown_callers == 1 &&
            counters.unavailable_intervals == 1 &&
            counters.invalid_pre_reads == 1 &&
            counters.invalid_post_reads == 1 &&
            counters.retail_postcondition_mismatches == 1 &&
            counters.producer_owner_mismatches == 1 && counters.drained == 8,
        "classification and owner counters are exact");
}

void TestMpscCapacityAndHostMigration() {
  AssignmentIngress ingress(kOwner);
  std::vector<std::thread> producers;
  for (int producer = 0; producer < 4; ++producer)
    producers.emplace_back([&] {
      for (int index = 0; index < 8; ++index)
        Check(ingress.Submit(Good(), kOwner).status ==
                  AdmissionStatus::Accepted,
              "MPSC admission fits capacity");
    });
  for (auto &producer : producers)
    producer.join();

  std::array<Evidence, 64> output{};
  Check(ingress.Drain(0, output).status == DrainStatus::WrongBoundaryOwner &&
            ingress.Drain(0x2222u, output).status ==
                DrainStatus::WrongBoundaryOwner &&
            ingress.Pending() == 32,
        "wrong owners consume nothing");
  DrainResult migrated{};
  std::thread host([&] { migrated = ingress.Drain(kOwner, output); });
  host.join();
  Check(migrated.count == 32, "same guest owner survives host migration");
  for (std::size_t index = 0; index < migrated.count; ++index)
    Check(output[index].sequence == index + 1, "serialized order is exact");

  for (std::size_t index = 0; index < AssignmentIngress::kCapacity; ++index)
    Check(ingress.Submit(Good(), kOwner).status == AdmissionStatus::Accepted,
          "every capacity admission succeeds");
  const auto overflow = ingress.Submit(Good(), kOwner);
  Check(overflow.status == AdmissionStatus::QueueFull && overflow.sequence == 0,
        "fixed capacity overflow is explicit");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.accepted == 96 && counters.dropped == 1 &&
            counters.wrong_owner_drains == 2 && counters.drained == 32,
        "MPSC, overflow, and owner totals are exact");
}

void TestCloseRetainsPrefix() {
  AssignmentIngress ingress(kOwner);
  const auto first =
      ingress.Submit(Good(CandidateKind::CandidateReplace), kOwner);
  const auto second =
      ingress.Submit(Good(CandidateKind::CandidateUnchanged), kOwner);
  Check(first.status == AdmissionStatus::Accepted && first.sequence == 1 &&
            second.status == AdmissionStatus::Accepted && second.sequence == 2,
        "pre-close prefix admissions are exact");
  ingress.Close();
  ingress.Close();
  const auto closed = ingress.Submit(Good(), kOwner);
  Check(ingress.Closed() && closed.status == AdmissionStatus::Closed &&
            closed.sequence == 0 && ingress.Pending() == 2,
        "close rejects late records and retains prefix");
  std::array<Evidence, 4> output{};
  const auto result = ingress.Drain(kOwner, output);
  const auto counters = ingress.SnapshotCounters();
  Check(result.count == 2 && output[0].sequence == 1 &&
            output[1].sequence == 2 && ingress.Pending() == 0 &&
            counters.accepted == 2 && counters.rejected_closed == 1 &&
            counters.drained == 2,
        "post-close drain has exact retained and drained accounting");
}
} // namespace

int main() {
  TestClosureCandidatesAndCounters();
  TestMpscCapacityAndHostMigration();
  TestCloseRetainsPrefix();
  return 0;
}
