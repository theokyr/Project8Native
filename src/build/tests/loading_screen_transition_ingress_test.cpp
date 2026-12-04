#include "loading_screen_transition_ingress.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <type_traits>
#include <vector>

namespace {

using namespace thps8::loading_screen;
constexpr BoundaryOwnerToken kOwner = 0x1111u;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

Observation Show(CallerClass caller = CallerClass::ScriptShow) {
  return {.operation = Operation::Show,
          .caller = caller,
          .active_byte = 1,
          .active_valid = true};
}

Observation Hide() {
  return {.operation = Operation::Hide,
          .caller = CallerClass::ScriptHide,
          .active_byte = 0,
          .active_valid = true};
}

void TestExactCallerClosureAndStructuralUsability() {
  Check(ClassifyCaller(0x821C9784u) == CallerClass::ScriptShow &&
            ClassifyCaller(0x823290A0u) == CallerClass::InternalShow &&
            ClassifyCaller(0x821C9918u) == CallerClass::ScriptHide &&
            ClassifyCaller(0) == CallerClass::Unknown,
        "exact show/hide LR closure is classified without retaining addresses");
  Check(ExpectedOperation(CallerClass::ScriptShow) == Operation::Show &&
            ExpectedOperation(CallerClass::InternalShow) == Operation::Show &&
            ExpectedOperation(CallerClass::ScriptHide) == Operation::Hide &&
            ExpectedOperation(CallerClass::Unknown) == Operation::Unknown,
        "caller classes have a closed expected-operation mapping");
  static_assert(std::is_trivially_copyable_v<Observation>);
  static_assert(std::is_standard_layout_v<Observation>);

  TransitionIngress ingress(kOwner);
  Check(ingress.Submit(Show(), kOwner).status == AdmissionStatus::Accepted &&
            ingress.Submit(Show(CallerClass::InternalShow), kOwner).status ==
                AdmissionStatus::Accepted &&
            ingress.Submit(Hide(), kOwner).status == AdmissionStatus::Accepted,
        "complete exact-closure observations are admitted");

  auto wrong_operation = Show();
  wrong_operation.operation = Operation::Hide;
  Check(ingress.Submit(wrong_operation, kOwner).status ==
            AdmissionStatus::Accepted,
        "caller-operation contradiction is retained diagnostically");
  auto bad_post = Show();
  bad_post.active_byte = 0;
  Check(ingress.Submit(bad_post, kOwner).status == AdmissionStatus::Accepted,
        "postcondition contradiction is retained diagnostically");
  auto invalid_active = Hide();
  invalid_active.active_valid = false;
  Check(ingress.Submit(invalid_active, kOwner).status ==
            AdmissionStatus::Accepted,
        "failed active-byte read is retained diagnostically");
  auto unknown = Show(CallerClass::Unknown);
  Check(ingress.Submit(unknown, kOwner).status == AdmissionStatus::Accepted,
        "unknown caller is retained diagnostically");
  Check(ingress.Submit(Show(), 0x2222u).status == AdmissionStatus::Accepted,
        "foreign producer is retained for owner adjudication");

  std::array<Evidence, 8> output{};
  const auto result = ingress.Drain(kOwner, output);
  Check(result.status == DrainStatus::Drained && result.count == output.size(),
        "all classification fixtures drain exactly once");
  Check(output[0].usable && output[1].usable && output[2].usable &&
            !output[3].usable && !output[4].usable && !output[5].usable &&
            !output[6].usable && !output[7].usable,
        "usability requires owner, exact caller-operation, complete reads, and "
        "postcondition");
  Check(output[0].caller_operation_match && output[0].postcondition_match &&
            output[0].producer_owner_match &&
            !output[3].caller_operation_match &&
            !output[4].postcondition_match && !output[7].producer_owner_match,
        "public evidence contains only derived booleans for private authority");

  const auto counters = ingress.SnapshotCounters();
  Check(counters.accepted == 8 && counters.unknown_callers == 1 &&
            counters.caller_operation_mismatches == 2 &&
            counters.invalid_active_reads == 1 &&
            counters.postcondition_mismatches == 2 &&
            counters.producer_owner_mismatches == 1 && counters.drained == 8,
        "contradiction and authority counters are exact");
}

void TestMpscOrderOverflowAndExplicitOwner() {
  TransitionIngress ingress(kOwner);
  std::vector<std::thread> producers;
  for (int producer = 0; producer < 4; ++producer) {
    producers.emplace_back([&] {
      for (int index = 0; index < 8; ++index) {
        Check(ingress.Submit(Show(), kOwner).status ==
                  AdmissionStatus::Accepted,
              "MPSC admission succeeds within bounded capacity");
      }
    });
  }
  for (auto &producer : producers)
    producer.join();

  std::array<Evidence, 7> batch{};
  std::uint64_t expected = 1;
  std::size_t total = 0;
  while (ingress.Pending() != 0) {
    const auto result = ingress.Drain(kOwner, batch);
    for (std::size_t index = 0; index < result.count; ++index) {
      Check(batch[index].sequence == expected++,
            "drain order follows serialized admission sequence");
    }
    total += result.count;
  }
  Check(total == 32, "partial drains consume all retained MPSC records");

  for (std::size_t index = 0; index < TransitionIngress::kCapacity; ++index) {
    Check(ingress.Submit(Hide(), kOwner).status == AdmissionStatus::Accepted,
          "capacity-sized second prefix is admitted");
  }
  const auto overflow = ingress.Submit(Hide(), kOwner);
  Check(overflow.status == AdmissionStatus::QueueFull && overflow.sequence == 0,
        "overflow is explicit and consumes no sequence");

  std::array<Evidence, 1> output{};
  Check(ingress.Drain(0, output).status == DrainStatus::WrongBoundaryOwner &&
            ingress.Drain(0x2222u, output).status ==
                DrainStatus::WrongBoundaryOwner &&
            ingress.Pending() == TransitionIngress::kCapacity,
        "zero and wrong owner cannot consume retained evidence");
  DrainResult migrated{};
  std::thread host([&] { migrated = ingress.Drain(kOwner, output); });
  host.join();
  Check(migrated.status == DrainStatus::Drained && migrated.count == 1,
        "same guest owner remains valid across host-thread migration");

  const auto counters = ingress.SnapshotCounters();
  Check(counters.accepted == 96 && counters.dropped == 1 &&
            counters.wrong_owner_drains == 2 && counters.drained == 33,
        "bounded admission, owner rejection, and drain totals are exact");
}

void TestCloseAndLateRejects() {
  TransitionIngress ingress(kOwner);
  Check(ingress.Submit(Show(), kOwner).status == AdmissionStatus::Accepted,
        "pre-close evidence is admitted");
  ingress.Close();
  ingress.Close();
  Check(ingress.Closed() &&
            ingress.Submit(Hide(), kOwner).status == AdmissionStatus::Closed &&
            ingress.Submit(Hide(), kOwner).status == AdmissionStatus::Closed &&
            ingress.Pending() == 1,
        "close is idempotent and preserves the retained prefix");

  std::array<Evidence, 1> output{};
  const auto drain = ingress.Drain(kOwner, output);
  Check(drain.status == DrainStatus::Drained && drain.count == 1 &&
            output[0].sequence == 1 && output[0].usable &&
            ingress.Pending() == 0,
        "the proven owner drains the complete pre-close prefix after Close");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.accepted == 1 && counters.rejected_closed == 2 &&
            counters.dropped == 0 && counters.drained == 1,
        "post-close drain and late rejection accounting are exact");
}

} // namespace

int main() {
  TestExactCallerClosureAndStructuralUsability();
  TestMpscOrderOverflowAndExplicitOwner();
  TestCloseAndLateRejects();
  std::cout << "loading screen transition foundation tests passed\n";
  return 0;
}
