#include "movie_transition_ingress.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <type_traits>
#include <vector>

namespace {

using namespace thps8::movie;
constexpr BoundaryOwnerToken kOwner = 0x1111;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

MovieUpdaterObservation Observation() {
  return {
      .caller = MovieCallerClass::MediaMovieUpdater,
      .global_gate_byte = 1,
      .global_gate_valid = true,
      .enabled_byte = 1,
      .enabled_valid = true,
      .playing_latch_byte = 1,
      .playing_latch_valid = true,
      .primary_present = true,
      .primary_present_valid = true,
      .primary_plus_64_word = 0,
      .primary_plus_64_word_valid = true,
      .secondary_present = false,
      .secondary_present_valid = true,
      .caller_state_byte = 7,
  };
}

void TestClassificationAndUsability() {
  Check(ClassifyMovieCaller(0x822DEA34) ==
            MovieCallerClass::MediaMovieUpdater,
        "recovered updater LR is classified");
  Check(ClassifyMovieCaller(0) == MovieCallerClass::Unknown,
        "unknown LR stays explicit");
  static_assert(std::is_trivially_copyable_v<MovieUpdaterObservation>);
  static_assert(std::is_standard_layout_v<MovieUpdaterObservation>);

  MovieTransitionIngress ingress;
  Check(ingress.Submit(Observation(), kOwner).status == AdmissionStatus::Accepted,
        "corroborated observation is admitted");
  auto unknown = Observation();
  unknown.caller = MovieCallerClass::Unknown;
  Check(ingress.Submit(unknown, kOwner).status == AdmissionStatus::Accepted,
        "unknown caller observation is retained diagnostically");
  auto disabled = Observation();
  disabled.enabled_byte = 0;
  Check(ingress.Submit(disabled, kOwner).status == AdmissionStatus::Accepted,
        "disabled observation is retained diagnostically");
  auto gate_clear = Observation();
  gate_clear.global_gate_byte = 0;
  Check(ingress.Submit(gate_clear, kOwner).status == AdmissionStatus::Accepted,
        "gate-clear observation is retained diagnostically");
  auto foreign_producer = Observation();
  Check(ingress.Submit(foreign_producer, 0x2222).status ==
            AdmissionStatus::Accepted,
        "foreign-producer observation is retained diagnostically");

  std::array<MovieTransitionEvidence, 5> output{};
  Check(ingress.Drain(kOwner, output).count == output.size(),
        "all usability fixtures drain");
  Check(output[0].usable, "complete known updater evidence is usable");
  Check(!output[1].usable && output[2].usable && output[3].usable &&
            !output[4].usable && output[0].producer_owner_match &&
            !output[4].producer_owner_match,
        "usability is structural, independent of observed byte values");
  Check(ingress.Counters().producer_owner_mismatches == 1,
        "the second main-token producer mismatch is counted exactly");
}

void TestReadInvalidityAndConditionalQueuedRead() {
  MovieTransitionIngress ingress;
  auto invalid = Observation();
  invalid.primary_plus_64_word_valid = false;
  invalid.primary_plus_64_word = 0;
  Check(ingress.Submit(invalid, kOwner).status == AdmissionStatus::Accepted,
        "invalid nested read is retained diagnostically");
  auto no_primary = Observation();
  no_primary.primary_present = false;
  no_primary.primary_plus_64_word_valid = false;
  Check(ingress.Submit(no_primary, kOwner).status == AdmissionStatus::Accepted,
        "absent primary observation is retained diagnostically");
  auto invalid_gate = Observation();
  invalid_gate.global_gate_valid = false;
  Check(ingress.Submit(invalid_gate, kOwner).status == AdmissionStatus::Accepted,
        "invalid gate read is retained diagnostically");

  std::array<MovieTransitionEvidence, 3> output{};
  Check(ingress.Drain(kOwner, output).count == output.size(),
        "read-validity fixtures drain exactly");
  Check(!output[0].usable && output[1].usable && !output[2].usable,
        "queued word is required only when the primary pointer is present");
}

void TestMpscOrderAndOverflow() {
  MovieTransitionIngress ingress;
  std::vector<std::thread> producers;
  for (int producer = 0; producer < 4; ++producer) {
    producers.emplace_back([&] {
      for (int index = 0; index < 8; ++index) {
        Check(ingress.Submit(Observation(), kOwner).status ==
                  AdmissionStatus::Accepted,
              "MPSC admission succeeds within capacity");
      }
    });
  }
  for (auto& producer : producers) producer.join();

  std::array<MovieTransitionEvidence, 7> batch{};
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
  Check(total == 32, "partial drains consume all MPSC records once");

  for (std::size_t index = 0; index < MovieTransitionIngress::kCapacity;
       ++index) {
    Check(ingress.Submit(Observation(), kOwner).status == AdmissionStatus::Accepted,
          "capacity-sized second prefix is admitted");
  }
  const auto overflow = ingress.Submit(Observation(), kOwner);
  Check(overflow.status == AdmissionStatus::QueueFull &&
            overflow.sequence == 0,
        "overflow is explicit and receives no sequence");
  const auto counters = ingress.Counters();
  Check(counters.accepted == 96 && counters.dropped == 1 &&
            counters.drained == 32,
        "accepted, dropped, and drained totals are exact");
}

void TestBoundaryOwnerAndHostMigration() {
  MovieTransitionIngress ingress;
  std::array<MovieTransitionEvidence, 1> output{};
  Check(ingress.Drain(kOwner, output).status == DrainStatus::Drained,
        "first drain binds explicit guest owner token");
  Check(ingress.Submit(Observation(), kOwner).status == AdmissionStatus::Accepted,
        "migration fixture is admitted");

  DrainResult migrated{};
  std::thread host([&] { migrated = ingress.Drain(kOwner, output); });
  host.join();
  Check(migrated.status == DrainStatus::Drained && migrated.count == 1,
        "same guest token survives host-thread migration");

  Check(ingress.Submit(Observation(), kOwner).status == AdmissionStatus::Accepted,
        "foreign-owner fixture is admitted");
  Check(ingress.Drain(0x2222, output).status ==
            DrainStatus::WrongBoundaryOwner &&
            ingress.Pending() == 1,
        "foreign guest owner cannot consume retained evidence");
  Check(ingress.Drain(0, output).status == DrainStatus::WrongBoundaryOwner,
        "absent guest owner also fails closed");
  Check(ingress.Drain(kOwner, output).count == 1,
        "bound owner subsequently drains retained evidence");
  Check(ingress.Counters().wrong_owner_drains == 2,
        "wrong-owner attempts are counted exactly");
}

void TestCloseAndExactLateRejects() {
  MovieTransitionIngress ingress;
  Check(ingress.Submit(Observation(), kOwner).status == AdmissionStatus::Accepted,
        "pre-close fixture is admitted");
  Check(!ingress.Closed(), "fresh ingress reports open");
  ingress.Close();
  ingress.Close();
  Check(ingress.Closed(), "Close is observable and idempotent");
  Check(ingress.Submit(Observation(), kOwner).status == AdmissionStatus::Closed &&
            ingress.Submit(Observation(), kOwner).status == AdmissionStatus::Closed,
        "late observations are explicitly rejected");
  Check(ingress.Pending() == 1, "close preserves pre-close evidence");
  const auto counters = ingress.Counters();
  Check(counters.accepted == 1 && counters.dropped == 0 &&
            counters.rejected_closed == 2 &&
            counters.wrong_owner_drains == 0 &&
            counters.producer_owner_mismatches == 0 && counters.drained == 0,
        "terminal accounting is exact");
}

}  // namespace

int main() {
  TestClassificationAndUsability();
  TestReadInvalidityAndConditionalQueuedRead();
  TestMpscOrderAndOverflow();
  TestBoundaryOwnerAndHostMigration();
  TestCloseAndExactLateRejects();
  std::cout << "movie transition ingress tests passed\n";
  return 0;
}
