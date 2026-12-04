#include "skater_lifetime_ingress.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <type_traits>
#include <vector>

namespace {
using namespace thps8::skater;
constexpr BoundaryOwnerToken kOwner = 0x1111u;
constexpr ObjectToken kObject = 0x2222u;

void Check(bool value, const char* message) {
  if (!value) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

RegistryObservation Observation(RegistryCallerClass caller) {
  const bool registration = caller == RegistryCallerClass::FinalAttach ||
                            caller == RegistryCallerClass::RekeyInsert;
  return {.caller = caller,
          .manager_global_valid = true,
          .manager_matches_global = true,
          .object_present = true,
          .post_key_valid = true,
          .requested_key_matches_post = registration,
          .post_links_valid = true,
          .link_shape = registration ? LinkShape::Attached
                                     : LinkShape::Detached};
}

PrivateRegistryEnvelope Tokens(KeyToken key = 1,
                               BoundaryOwnerToken owner = kOwner,
                               ObjectToken object = kObject) {
  return {.producer = owner,
          .object = object,
          .key = key,
          .key_valid = true};
}

void TestClosureAndFinalCandidates() {
  Check(ClassifyRegisterCaller(0x8217FF2C) ==
            RegistryCallerClass::RekeyInsert &&
            ClassifyRegisterCaller(0x821802D0) ==
                RegistryCallerClass::FinalAttach &&
            ClassifyUnregisterCaller(0x8217FF1C) ==
                RegistryCallerClass::RekeyRemove &&
            ClassifyUnregisterCaller(0x8217CC9C) ==
                RegistryCallerClass::FinalDetach &&
            ClassifyRegisterCaller(0) == RegistryCallerClass::Unknown &&
            ClassifyUnregisterCaller(0) == RegistryCallerClass::Unknown,
        "the four-LR closure is exact");
  static_assert(std::is_trivially_copyable_v<RegistryObservation>);
  static_assert(std::is_standard_layout_v<RegistryObservation>);

  SkaterLifetimeIngress ingress(kOwner);
  Check(ingress.Submit(Observation(RegistryCallerClass::FinalAttach), Tokens())
                .status == AdmissionStatus::Accepted,
        "final attach fixture is admitted");
  Check(ingress.Submit(Observation(RegistryCallerClass::FinalDetach), Tokens())
                .status == AdmissionStatus::Accepted,
        "final detach fixture is admitted");
  auto invalid = Observation(RegistryCallerClass::FinalAttach);
  invalid.manager_matches_global = false;
  Check(ingress.Submit(invalid, Tokens()).status == AdmissionStatus::Accepted,
        "invalid structural fixture is retained");
  auto unknown = Observation(RegistryCallerClass::Unknown);
  Check(ingress.Submit(unknown, Tokens()).status == AdmissionStatus::Accepted,
        "unknown caller fixture is retained");
  std::array<RegistryEvidence, 4> out{};
  Check(ingress.Drain(kOwner, out).count == out.size(),
        "final-candidate fixtures drain once");
  Check(out[0].kind == CandidateKind::CandidateBegin && out[0].usable &&
            out[1].kind == CandidateKind::CandidateEnd && out[1].usable &&
            out[2].kind == CandidateKind::Raw && !out[2].usable &&
            out[3].kind == CandidateKind::Raw && !out[3].usable,
        "final labels remain structural candidates and failures remain raw");
  const auto counters = ingress.Counters();
  Check(counters.manager_mismatches == 1 &&
            counters.structural_failures == 2 &&
            counters.unknown_callers == 1,
        "mismatch and structural totals are exact");
}

void TestAtomicRekeyPairing() {
  for (const bool changed : {false, true}) {
    SkaterLifetimeIngress ingress(kOwner);
    const auto remove = ingress.Submit(
        Observation(RegistryCallerClass::RekeyRemove), Tokens(10));
    const auto insert = ingress.Submit(
        Observation(RegistryCallerClass::RekeyInsert),
        Tokens(changed ? 11 : 10));
    Check(remove.status == AdmissionStatus::Accepted &&
              insert.status == AdmissionStatus::Accepted &&
              remove.sequence == insert.sequence && ingress.Pending() == 1,
          "adjacent remove/insert publishes one logical record");
    std::array<RegistryEvidence, 1> out{};
    Check(ingress.Drain(kOwner, out).count == 1,
          "paired rekey drains as one record");
    Check(out[0].kind == CandidateKind::CandidateRekey && out[0].usable &&
              out[0].key_changed == changed &&
              ingress.Counters().accepted == 2 &&
              ingress.Counters().completed_rekeys == 1 &&
              ingress.Counters().incomplete_rekeys == 0,
          "atomic rekey preserves only changed/unchanged classification");
  }

  SkaterLifetimeIngress mismatch(kOwner);
  Check(mismatch.Submit(Observation(RegistryCallerClass::RekeyRemove),
                        Tokens(1)).status == AdmissionStatus::Accepted,
        "mismatch remove fixture is admitted");
  Check(mismatch.Submit(Observation(RegistryCallerClass::RekeyInsert),
                        Tokens(2, kOwner, 0x9999)).status ==
            AdmissionStatus::Accepted,
        "mismatch insert fixture is admitted");
  std::array<RegistryEvidence, 2> mismatch_out{};
  Check(mismatch.Drain(kOwner, mismatch_out).count == mismatch_out.size(),
        "mismatch fixture drains both records");
  Check(mismatch_out[0].kind == CandidateKind::IncompleteRekey &&
            mismatch_out[1].kind == CandidateKind::Raw &&
            !mismatch_out[0].usable && !mismatch_out[1].usable &&
            mismatch.Counters().rekey_orphans == 1 &&
            mismatch.Counters().incomplete_rekeys == 1,
        "wrong object breaks pairing without begin/end candidates");

  SkaterLifetimeIngress intervening(kOwner);
  Check(intervening.Submit(Observation(RegistryCallerClass::RekeyRemove),
                           Tokens()).status == AdmissionStatus::Accepted,
        "intervening fixture remove is admitted");
  Check(intervening.Submit(Observation(RegistryCallerClass::FinalAttach),
                           Tokens()).status == AdmissionStatus::Accepted,
        "intervening fixture attach is admitted");
  std::array<RegistryEvidence, 2> intervening_out{};
  Check(intervening.Drain(kOwner, intervening_out).count ==
            intervening_out.size(),
        "intervening fixture drains both records");
  Check(intervening_out[0].kind == CandidateKind::IncompleteRekey &&
            intervening_out[1].kind == CandidateKind::CandidateBegin,
        "an intervening call orphans the remove before its own classification");
}

void TestDrainBetweenAdjacentRekeyHooks() {
  SkaterLifetimeIngress ingress(kOwner);
  const auto remove = ingress.Submit(
      Observation(RegistryCallerClass::RekeyRemove), Tokens(10));
  Check(remove.status == AdmissionStatus::Accepted,
        "scheduled remove is admitted");

  std::array<RegistryEvidence, 1> early{};
  DrainResult between{};
  std::thread boundary([&] { between = ingress.Drain(kOwner, early); });
  boundary.join();
  Check(between.status == DrainStatus::Drained && between.count == 0 &&
            ingress.Pending() == 1,
        "a boundary between adjacent hooks preserves the pending remove");

  const auto insert = ingress.Submit(
      Observation(RegistryCallerClass::RekeyInsert), Tokens(11));
  Check(insert.status == AdmissionStatus::Accepted &&
            insert.sequence == remove.sequence && ingress.Pending() == 1,
        "the following matching insert completes the preserved transaction");
  Check(ingress.Drain(kOwner, early).count == 1 &&
            early[0].kind == CandidateKind::CandidateRekey &&
            early[0].key_changed && early[0].usable &&
            ingress.Counters().completed_rekeys == 1 &&
            ingress.Counters().incomplete_rekeys == 0,
        "drain scheduling cannot split an adjacent rekey pair");
}

void TestOwnerDrainMigrationAndClose() {
  SkaterLifetimeIngress ingress(kOwner);
  Check(ingress.Submit(Observation(RegistryCallerClass::FinalAttach), Tokens())
                .status == AdmissionStatus::Accepted,
        "owner fixture attach is admitted");
  std::array<RegistryEvidence, 1> out{};
  Check(ingress.Drain(0x9999, out).status ==
            DrainStatus::WrongBoundaryOwner &&
            ingress.Pending() == 1,
        "the first nonempty wrong-owner drain cannot poison ownership");
  Check(ingress.Drain(0, out).status == DrainStatus::WrongBoundaryOwner &&
            ingress.Pending() == 1,
        "zero owner consumes nothing");
  Check(ingress.Drain(kOwner, out).count == 1 &&
            out[0].producer_owner_match && out[0].usable,
        "the externally proven owner still drains after wrong first attempts");

  Check(ingress.Submit(Observation(RegistryCallerClass::FinalDetach), Tokens())
                .status == AdmissionStatus::Accepted,
        "migration fixture detach is admitted");
  DrainResult migrated{};
  std::thread host([&] { migrated = ingress.Drain(kOwner, out); });
  host.join();
  Check(migrated.count == 1,
        "same guest token survives host-thread migration");
  Check(ingress.Submit(Observation(RegistryCallerClass::FinalAttach),
                       Tokens(1, 0x3333)).status == AdmissionStatus::Accepted,
        "foreign producer fixture is admitted");
  Check(ingress.Drain(0x4444, out).status ==
            DrainStatus::WrongBoundaryOwner &&
            ingress.Pending() == 1,
        "foreign boundary owner consumes nothing");
  Check(ingress.Drain(kOwner, out).count == 1 &&
            !out[0].producer_owner_match && !out[0].usable &&
            ingress.Counters().producer_owner_mismatches == 1,
        "foreign producer is retained but unusable and counted");

  SkaterLifetimeIngress closing(kOwner);
  Check(closing.Submit(Observation(RegistryCallerClass::RekeyRemove), Tokens())
                .status == AdmissionStatus::Accepted,
        "closing fixture remove is admitted");
  closing.Close();
  closing.Close();
  Check(closing.Closed() && closing.Pending() == 1 &&
            closing.Submit(Observation(RegistryCallerClass::FinalAttach),
                           Tokens()).status == AdmissionStatus::Closed,
        "close flushes pending evidence and rejects late observations");
  Check(closing.Drain(kOwner, out).count == 1,
        "close-materialized incomplete rekey drains once");
  const auto counters = closing.Counters();
  Check(out[0].kind == CandidateKind::IncompleteRekey &&
            counters.accepted == 1 && counters.incomplete_rekeys == 1 &&
            counters.rekey_orphans == 1 && counters.rejected_closed == 1,
        "close accounting is idempotent and exact");
}

void TestCapacityAndMpsc() {
  SkaterLifetimeIngress ingress(kOwner);
  std::vector<std::thread> producers;
  for (int producer = 0; producer < 4; ++producer) {
    producers.emplace_back([&, producer] {
      for (int index = 0; index < 8; ++index) {
        const auto admission = ingress.Submit(
            Observation(RegistryCallerClass::FinalAttach),
            Tokens(1, kOwner, 0x1000u + producer));
        Check(admission.status == AdmissionStatus::Accepted,
              "MPSC admission succeeds inside capacity");
      }
    });
  }
  for (auto& producer : producers) producer.join();
  std::array<RegistryEvidence, 7> batch{};
  std::uint64_t expected = 1;
  std::size_t total = 0;
  while (ingress.Pending() != 0) {
    const auto result = ingress.Drain(kOwner, batch);
    for (std::size_t index = 0; index < result.count; ++index) {
      Check(batch[index].sequence == expected++,
            "serialized admission order is monotonic");
    }
    total += result.count;
  }
  Check(total == 32, "partial drains consume every MPSC record once");

  for (std::size_t index = 0; index < SkaterLifetimeIngress::kCapacity;
       ++index) {
    Check(ingress.Submit(Observation(RegistryCallerClass::FinalAttach), Tokens())
                  .status == AdmissionStatus::Accepted,
          "capacity fixture fills each available slot");
  }
  Check(ingress.Submit(Observation(RegistryCallerClass::FinalAttach), Tokens())
                .status == AdmissionStatus::QueueFull &&
            ingress.Counters().dropped == 1,
        "bounded overflow is explicit and exactly counted");
}

}  // namespace

int main() {
  TestClosureAndFinalCandidates();
  TestAtomicRekeyPairing();
  TestDrainBetweenAdjacentRekeyHooks();
  TestOwnerDrainMigrationAndClose();
  TestCapacityAndMpsc();
  std::cout << "skater lifetime foundation tests passed\n";
  return 0;
}
