#include "pause_transition_ingress.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <type_traits>
#include <vector>

namespace {

using namespace thps8::pause;
constexpr BoundaryOwnerToken kOwner = 0x1111;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

PauseSetterObservation Observation(
    PauseCallerClass caller = PauseCallerClass::PauseGame,
    std::uint8_t value = 1) {
  return {.caller = caller,
          .requested_low_byte = value,
          .global_byte = value,
          .owner_plus_18_byte = value,
          .guest_owner_thread = true};
}

void TestClosedCallerClassification() {
  Check(ClassifyPauseCaller(0x821C8E0C) == PauseCallerClass::PauseGame,
        "PauseGame LR is classified");
  Check(ClassifyPauseCaller(0x821C8E50) == PauseCallerClass::UnPauseGame,
        "UnPauseGame LR is classified");
  Check(ClassifyPauseCaller(0x82198460) ==
            PauseCallerClass::DirectPause82198460,
        "first internal pause caller is classified");
  Check(ClassifyPauseCaller(0x821984B8) ==
            PauseCallerClass::DirectUnpause821984B8,
        "internal unpause caller is classified");
  Check(ClassifyPauseCaller(0x8217D3E8) ==
            PauseCallerClass::DirectCaller8217D3E8,
        "remaining direct caller is classified");
  Check(ClassifyPauseCaller(0) == PauseCallerClass::Unknown,
        "unrecognized LR stays explicitly unknown");
  static_assert(std::is_trivially_copyable_v<PauseSetterObservation>);
  static_assert(std::is_standard_layout_v<PauseSetterObservation>);
}

void TestFailClosedEvidenceAndExactCounters() {
  PauseTransitionIngress ingress;
  Check(ingress.Submit(Observation()).status == AdmissionStatus::Accepted,
        "consistent known observation is accepted");

  auto mismatch = Observation();
  mismatch.global_byte = 0;
  Check(ingress.Submit(mismatch).status == AdmissionStatus::Accepted,
        "mismatch is retained as evidence");
  Check(ingress.Submit(Observation(PauseCallerClass::Unknown)).status ==
            AdmissionStatus::Accepted,
        "unknown caller is retained as fail-closed evidence");
  auto foreign_owner = Observation();
  foreign_owner.guest_owner_thread = false;
  Check(ingress.Submit(foreign_owner).status == AdmissionStatus::Accepted,
        "wrong-thread setter observation is retained");

  std::array<PauseTransitionEvidence, 4> output{};
  const auto drain = ingress.Drain(kOwner, output);
  Check(drain.status == DrainStatus::Drained && drain.count == 4,
        "boundary owner drains admitted evidence");
  Check(output[0].usable, "fully corroborated observation is usable");
  Check(!output[1].usable && !output[2].usable && !output[3].usable,
        "mismatch, unknown caller, and wrong owner all fail closed");
  for (std::size_t index = 0; index < output.size(); ++index) {
    Check(output[index].sequence == index + 1,
          "single-producer sequence is deterministic");
  }
  const auto counters = ingress.Counters();
  Check(counters.accepted == 4 && counters.dropped == 0 &&
            counters.mismatches == 1 && counters.drained == 4,
        "accepted, dropped, mismatch, and drained counters are exact");
}

void TestBoundedOverflowIsExplicit() {
  PauseTransitionIngress ingress;
  for (std::size_t index = 0; index < PauseTransitionIngress::kCapacity;
       ++index) {
    const auto admission = ingress.Submit(Observation());
    Check(admission.status == AdmissionStatus::Accepted &&
              admission.sequence == index + 1,
          "capacity-sized prefix is admitted in sequence");
  }
  auto dropped_mismatch = Observation();
  dropped_mismatch.owner_plus_18_byte = 0;
  const auto overflow = ingress.Submit(dropped_mismatch);
  Check(overflow.status == AdmissionStatus::QueueFull &&
            overflow.sequence == 0,
        "overflow is explicit and receives no sequence");
  const auto counters = ingress.Counters();
  Check(counters.accepted == PauseTransitionIngress::kCapacity &&
            counters.dropped == 1 && counters.mismatches == 1 &&
            ingress.Pending() ==
                                         PauseTransitionIngress::kCapacity,
        "overflow, mismatch, and capacity counters remain exact");
}

void TestMpscOrderingAndPartialDrain() {
  PauseTransitionIngress ingress;
  std::vector<std::thread> producers;
  for (int producer = 0; producer < 4; ++producer) {
    producers.emplace_back([&] {
      for (int index = 0; index < 8; ++index) {
        Check(ingress.Submit(Observation()).status ==
                  AdmissionStatus::Accepted,
              "MPSC admission succeeds within capacity");
      }
    });
  }
  for (auto& producer : producers) producer.join();

  std::array<PauseTransitionEvidence, 7> batch{};
  std::uint64_t expected_sequence = 1;
  std::size_t total = 0;
  while (ingress.Pending() != 0) {
    const auto result = ingress.Drain(kOwner, batch);
    Check(result.status == DrainStatus::Drained,
          "owner partial drain succeeds");
    for (std::size_t index = 0; index < result.count; ++index) {
      Check(batch[index].sequence == expected_sequence++,
            "MPSC drain order follows admission sequence");
    }
    total += result.count;
  }
  Check(total == 32 && ingress.Counters().drained == 32,
        "partial drains consume every admitted record exactly once");
}

void TestGuestOwnerSurvivesHostMigrationAndWrongGuestFailsClosed() {
  PauseTransitionIngress ingress;
  std::array<PauseTransitionEvidence, 1> output{};
  Check(ingress.Drain(kOwner, output).status == DrainStatus::Drained,
        "first drain binds boundary ownership");
  Check(ingress.Submit(Observation()).status == AdmissionStatus::Accepted,
        "record is queued for migrated host fixture");

  DrainResult migrated{};
  std::thread migrated_host(
      [&] { migrated = ingress.Drain(kOwner, output); });
  migrated_host.join();
  Check(migrated.status == DrainStatus::Drained && migrated.count == 1,
        "same guest owner continues draining after host-thread migration");

  Check(ingress.Submit(Observation()).status == AdmissionStatus::Accepted,
        "record is queued for wrong guest fixture");

  DrainResult foreign{};
  std::thread other([&] { foreign = ingress.Drain(0x2222, output); });
  other.join();
  Check(foreign.status == DrainStatus::WrongBoundaryOwner &&
            foreign.count == 0 && ingress.Pending() == 1,
        "different guest owner fails closed without consuming evidence");
  Check(ingress.Counters().wrong_owner_drains == 1,
        "wrong guest owner is counted exactly");
  Check(ingress.Drain(kOwner, output).count == 1,
        "bound owner can subsequently consume retained evidence");
}

void TestCloseRejectsAndCountsLateAdmissions() {
  PauseTransitionIngress ingress;
  Check(ingress.Submit(Observation()).status == AdmissionStatus::Accepted,
        "pre-close evidence is retained");
  ingress.Close();
  ingress.Close();
  Check(ingress.Submit(Observation()).status == AdmissionStatus::Closed,
        "post-close admission is explicitly rejected");
  Check(ingress.Pending() == 1,
        "closure preserves previously retained evidence");
  const auto counters = ingress.Counters();
  Check(counters.accepted == 1 && counters.rejected_closed == 1,
        "closed rejection accounting is exact and idempotent");
}

}  // namespace

int main() {
  TestClosedCallerClassification();
  TestFailClosedEvidenceAndExactCounters();
  TestBoundedOverflowIsExplicit();
  TestMpscOrderingAndPartialDrain();
  TestGuestOwnerSurvivesHostMigrationAndWrongGuestFailsClosed();
  TestCloseRejectsAndCountsLateAdmissions();
  std::cout << "pause transition ingress tests passed\n";
  return 0;
}
