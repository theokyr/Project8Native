#include "level_launch_ingress.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <type_traits>
#include <vector>

namespace {
using namespace thps8::level_launch;
constexpr BoundaryOwnerToken kOwner = 0x1111u;

void Check(bool value, const char *message) {
  if (!value) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

Observation Good(std::uint32_t level_id = 0xA1B2C3D4u) {
  return {.caller = CallerClass::LaunchLevel,
          .level_id = level_id,
          .manager_class = ManagerClass::Usable,
          .manager_global_state = ReadState::Stable,
          .manager_matches_global = true,
          .pre_level_id_state = ReadState::Stable,
          .pre_level_id_matches = true,
          .post_level_id_state = ReadState::Stable,
          .post_level_id_matches = true,
          .post_launch_flag_state = ReadState::Stable,
          .post_launch_flag_matches = true};
}

void TestCallerClosureAndUsability() {
  Check(ClassifyCaller(0x8217DB7Cu) == CallerClass::LaunchLevel &&
            ClassifyCaller(0) == CallerClass::Unknown &&
            ClassifyCaller(0x8217DB80u) == CallerClass::Unknown,
        "caller closure admits only the statically proven LR");
  static_assert(std::is_trivially_copyable_v<Observation>);
  static_assert(std::is_standard_layout_v<Observation>);

  Ingress ingress(kOwner);
  auto invalid = Good(2);
  invalid.post_launch_flag_matches = false;
  Check(ingress.Submit(Good(1), kOwner).status == AdmissionStatus::Accepted &&
            ingress.Submit(invalid, kOwner).status == AdmissionStatus::Accepted,
        "valid and invalid structural evidence is retained");
  std::array<Evidence, 2> out{};
  Check(ingress.Drain(kOwner, out).count == 2 && out[0].usable &&
            out[0].caller_match && out[0].structural_match &&
            out[0].observation.level_id == 1 && !out[1].usable &&
            out[1].caller_match && !out[1].structural_match,
        "only exact owner/caller/postcondition evidence is usable");
  Check(ingress.SnapshotCounters().post_launch_flag_mismatches == 1,
        "postcondition mismatch accounting is exact");
}

void TestEveryFailureCounter() {
  Ingress ingress(kOwner);
  auto observation = Good();
  observation.caller = CallerClass::Unknown;
  observation.manager_class = ManagerClass::Null;
  observation.manager_global_state = ReadState::Unavailable;
  observation.manager_matches_global = false;
  observation.pre_level_id_state = ReadState::Unavailable;
  observation.pre_level_id_matches = false;
  observation.post_level_id_state = ReadState::Unavailable;
  observation.post_level_id_matches = false;
  observation.post_launch_flag_state = ReadState::Unavailable;
  observation.post_launch_flag_matches = false;
  Check(ingress.Submit(observation, kOwner).status == AdmissionStatus::Accepted,
        "incomplete evidence remains observable");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.unknown_callers == 1 && counters.null_managers == 1 &&
            counters.unavailable_manager_globals == 1 &&
            counters.manager_mismatches == 0 &&
            counters.unavailable_pre_level_ids == 1 &&
            counters.pre_level_id_mismatches == 0 &&
            counters.unavailable_post_level_ids == 1 &&
            counters.post_level_id_mismatches == 0 &&
            counters.unavailable_post_launch_flags == 1 &&
            counters.post_launch_flag_mismatches == 0,
        "invalid reads are distinct from valid mismatches");

  auto mismatches = Good();
  mismatches.manager_matches_global = false;
  mismatches.pre_level_id_matches = false;
  mismatches.post_level_id_matches = false;
  mismatches.post_launch_flag_matches = false;
  (void)ingress.Submit(mismatches, kOwner);
  const auto updated = ingress.SnapshotCounters();
  Check(updated.manager_mismatches == 1 &&
            updated.pre_level_id_mismatches == 1 &&
            updated.post_level_id_mismatches == 1 &&
            updated.post_launch_flag_mismatches == 1,
        "valid mismatch counters are exact");

  auto misaligned = Good();
  misaligned.manager_class = ManagerClass::Misaligned;
  auto overflowing = Good();
  overflowing.manager_class = ManagerClass::AddressOverflow;
  auto torn = Good();
  torn.manager_global_state = ReadState::Torn;
  torn.pre_level_id_state = ReadState::Torn;
  torn.post_level_id_state = ReadState::Torn;
  torn.post_launch_flag_state = ReadState::Torn;
  (void)ingress.Submit(misaligned, kOwner);
  (void)ingress.Submit(overflowing, kOwner);
  (void)ingress.Submit(torn, kOwner);
  const auto partitioned = ingress.SnapshotCounters();
  Check(partitioned.null_managers == 1 &&
            partitioned.misaligned_managers == 1 &&
            partitioned.overflowing_managers == 1 &&
            partitioned.torn_manager_globals == 1 &&
            partitioned.torn_pre_level_ids == 1 &&
            partitioned.torn_post_level_ids == 1 &&
            partitioned.torn_post_launch_flags == 1,
        "pointer and torn-read fault classes remain disjoint");
}

void TestOwnershipClosureAndCapacity() {
  Ingress ingress(kOwner);
  (void)ingress.Submit(Good(), 0x2222u);
  std::array<Evidence, 1> out{};
  Check(ingress.Drain(0, out).status == DrainStatus::WrongBoundaryOwner &&
            ingress.Drain(0x3333u, out).status ==
                DrainStatus::WrongBoundaryOwner &&
            ingress.Pending() == 1,
        "wrong-owner drains consume nothing");
  Check(ingress.Drain(kOwner, out).count == 1 && !out[0].usable &&
            !out[0].producer_owner_match &&
            ingress.SnapshotCounters().producer_owner_mismatches == 1,
        "foreign producer evidence is retained but unusable");

  std::vector<std::thread> producers;
  for (int producer = 0; producer < 4; ++producer) {
    producers.emplace_back([&, producer] {
      for (int index = 0; index < 8; ++index) {
        Check(ingress.Submit(
                         Good(static_cast<std::uint32_t>(producer * 8 + index)),
                         kOwner)
                      .status == AdmissionStatus::Accepted,
              "MPSC admission succeeds inside capacity");
      }
    });
  }
  for (auto &producer : producers)
    producer.join();
  std::array<Evidence, 7> batch{};
  std::uint64_t expected_sequence = 2;
  std::size_t drained = 0;
  while (ingress.Pending() != 0) {
    const auto result = ingress.Drain(kOwner, batch);
    for (std::size_t index = 0; index < result.count; ++index) {
      Check(batch[index].sequence == expected_sequence++,
            "serialized MPSC sequence is monotonic");
    }
    drained += result.count;
  }
  Check(drained == 32, "partial drains consume all admitted evidence");

  for (std::size_t index = 0; index < Ingress::kCapacity; ++index) {
    Check(ingress.Submit(Good(), kOwner).status == AdmissionStatus::Accepted,
          "queue fills every fixed-capacity slot");
  }
  Check(ingress.Submit(Good(), kOwner).status == AdmissionStatus::QueueFull &&
            ingress.SnapshotCounters().dropped == 1,
        "overflow is explicit and counted");
}

void TestClose() {
  Ingress ingress(kOwner);
  ingress.Close();
  ingress.Close();
  Check(ingress.Closed() &&
            ingress.Submit(Good(), kOwner).status == AdmissionStatus::Closed &&
            ingress.SnapshotCounters().rejected_closed == 1,
        "close is idempotent and late evidence is rejected");
}

} // namespace

int main() {
  TestCallerClosureAndUsability();
  TestEveryFailureCounter();
  TestOwnershipClosureAndCapacity();
  TestClose();
  std::cout << "level launch capture foundation tests passed\n";
  return 0;
}
