#include "camera_continuity_ingress.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <type_traits>
using namespace thps8::camera_continuity;
using namespace thps8::camera_lifecycle;
namespace {
constexpr BoundaryOwner kOwner = 0x1111;
void Check(bool c, const char *m) {
  if (!c) {
    std::cerr << m << '\n';
    std::exit(1);
  }
}
Observation Create() {
  return {.kind = OuterKind::Create,
          .caller = CallerRole::RoleA,
          .status = CompositionStatus::Complete,
          .owner_present = true,
          .post_read_valid = true,
          .post_zero = true,
          .postcondition_match = true};
}
Observation Assign() {
  return {.kind = OuterKind::Assignment,
          .caller = CallerRole::RoleA,
          .clear_role = ClearRole::RoleD,
          .status = CompositionStatus::Complete,
          .owner_present = true,
          .nested_clear_seen = true,
          .pre_read_valid = true,
          .post_read_valid = true,
          .postcondition_match = true};
}
Observation Retire() {
  auto o = Assign();
  o.kind = OuterKind::LogicalRetire;
  o.clear_role = ClearRole::RoleE;
  o.post_zero = true;
  return o;
}
Observation CollectorPreClear() {
  return {.kind = OuterKind::StandaloneClear,
          .caller = CallerRole::Unknown,
          .clear_role = ClearRole::RoleJ,
          .status = CompositionStatus::OrphanClear,
          .owner_present = true,
          .pre_read_valid = true,
          .post_read_valid = true,
          .post_zero = true,
          .postcondition_match = true};
}
Observation RoleHClear() {
  auto o = CollectorPreClear();
  o.clear_role = ClearRole::RoleH;
  return o;
}
constexpr std::size_t AssignmentCaller(CallerRole role) {
  return static_cast<std::size_t>(role);
}
constexpr std::size_t Temporal(MissingOwnerTemporal temporal) {
  return static_cast<std::size_t>(temporal);
}
constexpr std::size_t RegistryCaller(
    thps8::camera_registry_producer::Caller caller) {
  using thps8::camera_registry_producer::Caller;
  switch (caller) {
    case Caller::CanonicalCreate: return 0;
    case Caller::SetupPrimary: return 1;
    case Caller::SetupSecondary: return 2;
    case Caller::Config: return 3;
    case Caller::Unknown: return 4;
  }
  return 4;
}
constexpr std::size_t RegistryDisposition(
    RegistryProducerDisposition disposition) {
  return static_cast<std::size_t>(disposition);
}
constexpr std::size_t LossCause(ConfigCandidateLossCause cause) {
  return static_cast<std::size_t>(cause);
}
constexpr std::size_t LossWitness(ConfigCandidateLossWitness witness) {
  return static_cast<std::size_t>(witness);
}
void CheckConfigLossEquations(const ConfigBootstrapCounters &b,
                              const char *message);
thps8::camera_registry_producer::Observation RegistryProducer(
    thps8::camera_registry_producer::Caller caller) {
  return {.caller = caller,
          .descriptor_present = true,
          .post_read_valid = true,
          .owner_present = true};
}
thps8::camera_registry_producer::Observation ConfigProducer(
    bool slot_read_valid = true, bool slot_zero = true) {
  auto o = RegistryProducer(thps8::camera_registry_producer::Caller::Config);
  o.slot_read_valid = slot_read_valid;
  o.slot_zero = slot_zero;
  return o;
}
thps8::camera_collector::SweepObservation CompleteSweep() {
  return {.caller = thps8::camera_collector::CallerRole::Periodic,
          .complete = true,
          .original_returned = true,
          .caller_known = true,
          .pre_scan_valid = true,
          .post_scan_valid = true,
          .pool_read_valid = true,
          .count_delta_matches = true,
          .no_additions = true,
          .no_unexpected_removals = true,
          .no_reuse = true,
          .survivor_order_preserved = true,
          .all_removal_candidates_complete = true};
}
thps8::camera_collector::PrivateRemovalEnvelope Removal(std::uint32_t owner) {
  return {.observation = {.status =
                              thps8::camera_collector::RemovalStatus::Complete,
                          .clear_returned = true,
                          .teardown_clear_returned = true,
                          .teardown_returned = true,
                          .allocator_returned = true,
                          .postcondition_known = true,
                          .node_absent_post = true},
          .private_owner = owner};
}
Admission Put(Ingress &q, Observation o, std::uint32_t owner, CheckedSlot pre,
              CheckedSlot post, std::uint32_t request,
              BoundaryOwner producer = kOwner) {
  return q.Submit(o, owner, pre, post, request, producer);
}
void TestLearningMismatchRecovery() {
  Ingress q(kOwner);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  Put(q, Assign(), 1, {true, 0}, {true, 7}, 7);
  Put(q, Assign(), 1, {true, 6}, {true, 8}, 8);
  Put(q, Assign(), 1, {true, 7}, {true, 9}, 9);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  std::array<Evidence, 5> out{};
  Check(q.Drain(kOwner, out) == 5 && out[0].continuity_valid &&
            out[1].continuity_valid && !out[2].continuity_valid &&
            !out[3].continuity_valid && out[4].continuity_valid,
        "pre disagreement persists until create recovery");
  auto c = q.SnapshotCounters();
  Check(c.prior_disagreements == 1 && c.continuity_losses == 2 &&
            c.address_restarts == 1,
        "mismatch accounting");
}
void TestStructuralAndProducer() {
  Ingress q(kOwner);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  auto unknown = Assign();
  unknown.caller = CallerRole::Unknown;
  Put(q, unknown, 1, {true, 0}, {true, 2}, 2);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  auto bad = Assign();
  bad.postcondition_match = false;
  Put(q, bad, 1, {true, 0}, {true, 2}, 2);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  auto bad_read = Assign();
  bad_read.pre_read_valid = false;
  Put(q, bad_read, 1, {}, {true, 2}, 2);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  Put(q, Assign(), 1, {true, 0}, {true, 2}, 2, 0x2222);
  auto c = q.SnapshotCounters();
  Check(c.structural_invalid == 3 && c.producer_owner_mismatches == 1 &&
            c.continuity_losses == 4,
        "invalid and producer accounting exact");
  std::array<Evidence, 8> out{};
  Check(q.Drain(kOwner, out) == 8 &&
            out[1].reason == EvidenceReason::StructuralInvalid &&
            out[3].reason == EvidenceReason::StructuralInvalid &&
            out[5].reason == EvidenceReason::StructuralInvalid &&
            out[7].reason == EvidenceReason::ProducerOwnerMismatch,
        "each invalid record carries a closed neutral reason");
}

void TestReasonPrecedence() {
  Ingress q(kOwner);
  auto both = Assign();
  both.caller = CallerRole::Unknown;
  Put(q, both, 1, {}, {}, 0, 0x2222);
  Put(q, Assign(), 2, {true, 0}, {true, 2}, 2);
  Put(q, Create(), 3, {}, {true, 0}, 0);
  Put(q, Assign(), 3, {true, 1}, {true, 2}, 2);
  std::array<Evidence, 4> out{};
  Check(q.Drain(kOwner, out) == 4 &&
            out[0].reason == EvidenceReason::ProducerOwnerMismatch &&
            out[1].reason == EvidenceReason::ContinuityUnavailable &&
            out[2].reason == EvidenceReason::ContinuityAvailable &&
            out[3].reason == EvidenceReason::PriorDisagreement &&
            out[0].provisional_generation == 0 &&
            out[1].provisional_generation == 0 &&
            out[2].provisional_generation == 1 &&
            out[3].provisional_generation == 0 &&
            out[0].assignment_disposition ==
                AssignmentDisposition::ProducerOwnerMismatch &&
            out[1].assignment_disposition ==
                AssignmentDisposition::MissingEntry &&
            out[2].assignment_disposition == AssignmentDisposition::NotAssignment &&
            out[3].assignment_disposition ==
                AssignmentDisposition::PriorDisagreement,
        "reason precedence is producer, structural, missing, disagreement, valid");
}
void TestAssignmentDispositionsUsePreMutationState() {
  {
    Ingress q(kOwner);
    Put(q, Create(), 1, {}, {true, 0}, 0);
    Put(q, Assign(), 1, {true, 0}, {true, 7}, 7);
    std::array<Evidence, 2> out{};
    q.Drain(kOwner, out);
    Check(out[0].assignment_disposition == AssignmentDisposition::NotAssignment &&
              out[1].assignment_disposition == AssignmentDisposition::Available,
          "create sentinel and available assignment dispositions are exact");
  }
  {
    Ingress q(kOwner);
    Put(q, Create(), 2, {}, {true, 0}, 0);
    Put(q, Retire(), 2, {true, 0}, {true, 0}, 0);
    Put(q, Assign(), 2, {true, 0}, {true, 7}, 7);
    std::array<Evidence, 3> out{};
    q.Drain(kOwner, out);
    Check(out[2].assignment_disposition ==
              AssignmentDisposition::LogicalRetirePending,
          "pending-retire disposition is captured before revocation");
  }
  {
    Ingress q(kOwner);
    Put(q, Create(), 3, {}, {true, 0}, 0);
    auto bad_retire = Retire();
    bad_retire.post_zero = false;
    bad_retire.postcondition_match = false;
    Put(q, bad_retire, 3, {true, 0}, {true, 7}, 0);
    Put(q, Assign(), 3, {true, 0}, {true, 7}, 7);
    std::array<Evidence, 3> out{};
    q.Drain(kOwner, out);
    Check(out[2].assignment_disposition ==
              AssignmentDisposition::InvalidLogicalRetire,
          "invalid-retire disposition is captured before generic invalidation");
  }
  {
    Ingress q(kOwner);
    Put(q, Create(), 4, {}, {true, 0}, 0);
    auto bad_assignment = Assign();
    bad_assignment.postcondition_match = false;
    Put(q, bad_assignment, 4, {true, 0}, {true, 7}, 7);
    Put(q, Assign(), 4, {true, 0}, {true, 7}, 7);
    std::array<Evidence, 3> out{};
    q.Drain(kOwner, out);
    Check(out[1].assignment_disposition ==
              AssignmentDisposition::StructuralInvalid &&
              out[2].assignment_disposition ==
                  AssignmentDisposition::InvalidEntry,
          "structural and pre-existing invalid dispositions remain distinct");
  }
}
void TestMissingOwnerTemporalPerCaller() {
  Ingress q(kOwner);
  for (const auto caller : {CallerRole::RoleA, CallerRole::RoleB,
                            CallerRole::RoleC}) {
    auto assignment = Assign();
    assignment.caller = caller;
    Put(q, assignment, 40, {true, 0}, {true, 7}, 7);
    Put(q, assignment, 40, {true, 0}, {true, 8}, 8);
  }
  const auto cohorts = q.SnapshotCounters().private_owner_cohorts;
  for (const auto caller : {CallerRole::RoleA, CallerRole::RoleB,
                            CallerRole::RoleC}) {
    const auto index = AssignmentCaller(caller);
    Check(cohorts.missing_assignments_by_caller_and_temporal
                  [index][Temporal(MissingOwnerTemporal::FirstUnseen)] == 1 &&
              cohorts.missing_assignments_by_caller_and_temporal
                  [index][Temporal(MissingOwnerTemporal::RepeatUnseen)] == 1 &&
              cohorts.distinct_missing_owners_by_caller[index] == 1,
          "each assignment caller has independent first/repeat history");
  }
  Check(cohorts.missing_assignment_observations == 6 &&
            cohorts.distinct_missing_owners == 1 && cohorts.complete,
        "per-caller temporal accounting preserves the shared owner set");
}
void TestRoleHTerminalIntersectionIsNonretroactive() {
  {
    Ingress q(kOwner);
    Put(q, RoleHClear(), 50, {true, 9}, {true, 0}, 0);
    Put(q, Assign(), 50, {true, 0}, {true, 7}, 7);
    const auto c = q.SnapshotCounters().private_owner_cohorts;
    Check(c.missing_assignments_by_caller_and_temporal
                  [AssignmentCaller(CallerRole::RoleA)]
                  [Temporal(MissingOwnerTemporal::PriorRoleH)] == 1 &&
              c.terminal_intersection == 1 &&
              c.terminal_intersection_by_caller
                  [AssignmentCaller(CallerRole::RoleA)] ==
                  1,
          "RoleH before missing assignment classifies prior-role-h");
  }
  {
    Ingress q(kOwner);
    Put(q, Assign(), 51, {true, 0}, {true, 7}, 7);
    Put(q, RoleHClear(), 51, {true, 7}, {true, 0}, 0);
    const auto c = q.SnapshotCounters().private_owner_cohorts;
    Check(c.missing_assignments_by_caller_and_temporal
                  [AssignmentCaller(CallerRole::RoleA)]
                  [Temporal(MissingOwnerTemporal::FirstUnseen)] == 1 &&
              c.missing_assignments_by_caller_and_temporal
                  [AssignmentCaller(CallerRole::RoleA)]
                  [Temporal(MissingOwnerTemporal::PriorRoleH)] == 0 &&
              c.terminal_intersection == 1 &&
              c.terminal_intersection_by_caller
                  [AssignmentCaller(CallerRole::RoleA)] ==
                  1,
          "later RoleH intersects terminal sets without rewriting history");
  }
}
void TestRoleHInvalidationFailsClosed() {
  for (const bool wrong_producer : {false, true}) {
    Ingress q(kOwner);
    auto role_h = RoleHClear();
    if (!wrong_producer)
      role_h.postcondition_match = false;
    Put(q, role_h, 60, {true, 3}, {true, 0}, 0,
        wrong_producer ? 0x2222 : kOwner);
    Put(q, Assign(), 60, {true, 0}, {true, 7}, 7);
    std::array<Evidence, 2> out{};
    Check(q.Drain(kOwner, out) == out.size() &&
              out[1].assignment_disposition ==
                  AssignmentDisposition::MissingEntry &&
              out[1].reason == EvidenceReason::ContinuityUnavailable,
          "RoleH diagnostics do not alter missing-entry admission semantics");
    const auto c = q.SnapshotCounters().private_owner_cohorts;
    Check(!c.complete && c.invalidations == 1 &&
              c.temporal_classification_unavailable == 1 &&
              c.missing_assignments_by_caller_and_temporal
                  [AssignmentCaller(CallerRole::RoleA)]
                  [Temporal(MissingOwnerTemporal::InvalidatedUnavailable)] ==
                  1,
          "malformed and wrong-producer RoleH invalidate temporal census");
  }
}
void TestCensusLossPreservesCountsAndMarksUnavailable() {
  {
    Ingress q(kOwner);
    Put(q, Assign(), 70, {true, 0}, {true, 7}, 7);
    auto ownerless = Assign();
    ownerless.owner_present = false;
    Put(q, ownerless, 0, {}, {}, 0);
    Put(q, Assign(), 71, {true, 0}, {true, 8}, 8);
    const auto c = q.SnapshotCounters().private_owner_cohorts;
    Check(c.missing_assignment_observations == 2 &&
              c.distinct_missing_owners == 1 && c.invalidations == 1 &&
              c.temporal_classification_unavailable == 1 &&
              c.missing_assignments_by_caller_and_temporal
                  [AssignmentCaller(CallerRole::RoleA)]
                  [Temporal(MissingOwnerTemporal::FirstUnseen)] == 1 &&
              c.missing_assignments_by_caller_and_temporal
                  [AssignmentCaller(CallerRole::RoleA)]
                  [Temporal(MissingOwnerTemporal::InvalidatedUnavailable)] ==
                  1,
          "epoch loss preserves prior census and accounts later unavailable");
  }
  {
    Ingress q(kOwner);
    Put(q, Assign(), 80, {true, 0}, {true, 7}, 7);
    for (std::size_t i = 1; i < Ingress::kCapacity; ++i)
      Put(q, Create(), 100, {}, {true, 0}, 0);
    Check(Put(q, Create(), 101, {}, {true, 0}, 0).status == AdmitStatus::Full,
          "queue overflow triggers the census loss boundary");
    std::array<Evidence, Ingress::kCapacity> out{};
    q.Drain(kOwner, out);
    Put(q, Assign(), 81, {true, 0}, {true, 8}, 8);
    const auto c = q.SnapshotCounters().private_owner_cohorts;
    Check(c.missing_assignment_observations == 2 &&
              c.distinct_missing_owners == 1 && c.invalidations == 1 &&
              c.temporal_classification_unavailable == 1,
          "queue loss preserves census totals and marks later classification unavailable");
  }
}
void TestOwnerCohortCapacityFailsClosedWithoutAdmissionChange() {
  Ingress q(kOwner);
  constexpr std::uint32_t kOwners = 257;
  for (std::uint32_t owner = 1; owner <= kOwners; ++owner) {
    const auto admitted = Put(q, Assign(), owner, {true, 0}, {true, 7}, 7);
    Check(admitted.status == AdmitStatus::Accepted,
          "private cohort capacity never rejects lifecycle evidence");
    std::array<Evidence, 1> out{};
    Check(q.Drain(kOwner, out) == 1 &&
              out[0].assignment_disposition ==
                  AssignmentDisposition::MissingEntry &&
              out[0].reason == EvidenceReason::ContinuityUnavailable &&
              !out[0].continuity_valid,
          "cohort census remains sidecar-only at and beyond capacity");
  }
  const auto c = q.SnapshotCounters();
  Check(c.accepted == kOwners && c.dropped == 0 &&
            c.private_owner_cohorts.missing_assignment_observations ==
                kOwners &&
            c.private_owner_cohorts.distinct_missing_owners == kOwners - 1 &&
            c.private_owner_cohorts.owner_set_overflows == 1 &&
            c.private_owner_cohorts.invalidations == 1 &&
            c.private_owner_cohorts.temporal_classification_unavailable == 1 &&
            !c.private_owner_cohorts.complete,
        "owner cohort overflow is closed, exact, and admission-neutral");
}
void TestRegistryCorrelationBothOrdersAndDeduplication() {
  using thps8::camera_registry_producer::Caller;
  constexpr std::array registry_callers = {
      Caller::CanonicalCreate, Caller::SetupPrimary,
      Caller::SetupSecondary, Caller::Config};
  constexpr std::array assignment_callers = {
      CallerRole::RoleA, CallerRole::RoleB, CallerRole::RoleC};
  Ingress q(kOwner);
  std::uint32_t owner = 1000;
  for (const auto registry_caller : registry_callers) {
    for (const auto assignment_caller : assignment_callers) {
      auto assignment = Assign();
      assignment.caller = assignment_caller;

      q.SubmitRegistryProducer(RegistryProducer(registry_caller), owner,
                               kOwner);
      q.SubmitRegistryProducer(RegistryProducer(registry_caller), owner,
                               kOwner);
      Put(q, assignment, owner, {true, 0}, {true, 7}, 7);
      Put(q, assignment, owner, {true, 0}, {true, 8}, 8);
      ++owner;

      Put(q, assignment, owner, {true, 0}, {true, 7}, 7);
      Put(q, assignment, owner, {true, 0}, {true, 8}, 8);
      q.SubmitRegistryProducer(RegistryProducer(registry_caller), owner,
                               kOwner);
      q.SubmitRegistryProducer(RegistryProducer(registry_caller), owner,
                               kOwner);
      ++owner;
    }
  }

  const auto c = q.SnapshotCounters().registry_producer_correlation;
  Check(c.complete && c.registry_observations == 48 &&
            c.invalidations == 0 && c.unavailable == 0,
        "registry correlation remains complete across both temporal orders");
  for (const auto registry_caller : registry_callers) {
    const auto registry = RegistryCaller(registry_caller);
    Check(c.registry_observations_by_caller_and_disposition
                  [registry][RegistryDisposition(
                      RegistryProducerDisposition::Available)] == 12 &&
              c.distinct_registry_owners_by_caller[registry] == 6,
          "all four registry callers retain exact observation and owner counts");
    for (const auto assignment_caller : assignment_callers) {
      Check(c.terminal_intersection_by_registry_and_assignment_caller
                    [registry][AssignmentCaller(assignment_caller)] == 2,
            "both temporal orders intersect once and duplicates do not recount");
    }
  }
  for (const auto assignment_caller : assignment_callers) {
    Check(c.distinct_missing_owners_by_assignment_caller
                  [AssignmentCaller(assignment_caller)] == 8,
          "assignment caller membership deduplicates independently");
  }
}
void TestRegistryCorrelationNonmatchAndLifecycleIsolation() {
  using thps8::camera_registry_producer::Caller;
  Ingress q(kOwner);
  const auto first = Put(q, Assign(), 2000, {true, 0}, {true, 7}, 7);
  q.SubmitRegistryProducer(RegistryProducer(Caller::Config), 2001, kOwner);
  const auto second = Put(q, Assign(), 2002, {true, 0}, {true, 8}, 8);
  const auto c = q.SnapshotCounters();
  const auto &correlation = c.registry_producer_correlation;
  Check(first.status == AdmitStatus::Accepted && first.sequence == 1 &&
            second.status == AdmitStatus::Accepted && second.sequence == 2 &&
            q.Pending() == 2 && c.accepted == 2 && c.dropped == 0,
        "registry observations do not alter lifecycle admission or sequencing");
  Check(correlation.terminal_intersection_by_registry_and_assignment_caller
                [RegistryCaller(Caller::Config)]
                [AssignmentCaller(CallerRole::RoleA)] ==
            0 &&
            correlation.distinct_registry_owners_by_caller
                [RegistryCaller(Caller::Config)] == 1 &&
            correlation.distinct_missing_owners_by_assignment_caller
                [AssignmentCaller(CallerRole::RoleA)] == 2,
        "different private owners never correlate");
  std::array<Evidence, 2> out{};
  Check(q.Drain(kOwner, out) == out.size() &&
            out[0].assignment_disposition ==
                AssignmentDisposition::MissingEntry &&
            out[1].assignment_disposition ==
                AssignmentDisposition::MissingEntry &&
            out[0].reason == EvidenceReason::ContinuityUnavailable &&
            out[1].reason == EvidenceReason::ContinuityUnavailable &&
            !out[0].continuity_valid && !out[1].continuity_valid,
        "registry correlation leaves lifecycle Evidence unchanged");
}
void TestRegistryDispositionPrecedenceAndFailClosed() {
  using thps8::camera_registry_producer::Caller;
  struct Case {
    const char *name;
    thps8::camera_registry_producer::Observation observation;
    std::uint32_t owner;
    BoundaryOwner producer;
    RegistryProducerDisposition expected;
    std::size_t caller;
  };
  auto unknown = RegistryProducer(Caller::Unknown);
  unknown.descriptor_present = false;
  unknown.post_read_valid = false;
  unknown.owner_present = false;
  auto missing = RegistryProducer(Caller::CanonicalCreate);
  missing.descriptor_present = false;
  missing.post_read_valid = false;
  missing.owner_present = false;
  auto unreadable = RegistryProducer(Caller::SetupPrimary);
  unreadable.post_read_valid = false;
  auto null_owner = RegistryProducer(Caller::SetupSecondary);
  auto absent_nonzero = RegistryProducer(Caller::Config);
  absent_nonzero.owner_present = false;
  const std::array cases = {
      Case{"producer precedence", unknown, 0, 0x2222,
           RegistryProducerDisposition::ProducerMismatch, 4},
      Case{"unknown caller precedence", unknown, 0, kOwner,
           RegistryProducerDisposition::UnknownCaller, 4},
      Case{"missing descriptor precedence", missing, 0, kOwner,
           RegistryProducerDisposition::DescriptorMissing, 0},
      Case{"unreadable owner precedence", unreadable, 3100, kOwner,
           RegistryProducerDisposition::OwnerUnreadable, 1},
      Case{"null owner", null_owner, 0, kOwner,
           RegistryProducerDisposition::OwnerNull, 2},
      Case{"absent nonzero owner", absent_nonzero, 3101, kOwner,
           RegistryProducerDisposition::OwnerNull, 3},
  };
  for (const auto &test : cases) {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(test.observation, test.owner, test.producer);
    const auto c = q.SnapshotCounters().registry_producer_correlation;
    Check(!c.complete && c.invalidations == 1 &&
              c.registry_observations == 1 &&
              c.registry_observations_by_caller_and_disposition
                  [test.caller][RegistryDisposition(test.expected)] == 1 &&
              c.distinct_registry_owners_by_caller[test.caller] == 0,
          test.name);
  }

  Ingress invalid_caller(kOwner);
  auto malformed = RegistryProducer(static_cast<Caller>(0xFF));
  invalid_caller.SubmitRegistryProducer(malformed, 3000, kOwner);
  const auto malformed_counters =
      invalid_caller.SnapshotCounters().registry_producer_correlation;
  Check(!malformed_counters.complete && malformed_counters.invalidations == 1 &&
            malformed_counters.registry_observations_by_caller_and_disposition
                [4][RegistryDisposition(
                       RegistryProducerDisposition::UnknownCaller)] == 1,
        "out-of-range registry caller is bounded to unknown and fails closed");
}
void TestRegistryPostInvalidationIsUnavailable() {
  using thps8::camera_registry_producer::Caller;
  Ingress q(kOwner);
  auto malformed = RegistryProducer(Caller::CanonicalCreate);
  malformed.descriptor_present = false;
  q.SubmitRegistryProducer(malformed, 4000, kOwner);
  q.SubmitRegistryProducer(RegistryProducer(Caller::Config), 4001, kOwner);
  Put(q, Assign(), 4001, {true, 0}, {true, 7}, 7);
  const auto c = q.SnapshotCounters().registry_producer_correlation;
  Check(!c.complete && c.invalidations == 1 && c.unavailable == 2 &&
            c.registry_observations_by_caller_and_disposition
                [RegistryCaller(Caller::Config)]
                [RegistryDisposition(
                    RegistryProducerDisposition::CensusUnavailable)] == 1 &&
            c.distinct_registry_owners_by_caller
                [RegistryCaller(Caller::Config)] == 0 &&
            c.distinct_missing_owners_by_assignment_caller
                [AssignmentCaller(CallerRole::RoleA)] == 0,
        "post-invalidation registry and assignment observations are unavailable");
}
void TestRegistryCorrelationCapacity65FailsClosed() {
  using thps8::camera_registry_producer::Caller;
  Ingress q(kOwner);
  for (std::uint32_t owner = 1;
       owner <= Ingress::kRegistryCorrelationCapacity + 1; ++owner) {
    q.SubmitRegistryProducer(RegistryProducer(Caller::SetupPrimary), owner,
                             kOwner);
  }
  const auto c = q.SnapshotCounters().registry_producer_correlation;
  Check(!c.complete && c.registry_observations == 65 &&
            c.distinct_registry_owners_by_caller
                [RegistryCaller(Caller::SetupPrimary)] == 64 &&
            c.owner_set_overflows == 1 && c.invalidations == 1 &&
            c.unavailable == 1 &&
            c.registry_observations_by_caller_and_disposition
                [RegistryCaller(Caller::SetupPrimary)]
                [RegistryDisposition(RegistryProducerDisposition::Available)] ==
                64 &&
            c.registry_observations_by_caller_and_disposition
                [RegistryCaller(Caller::SetupPrimary)]
                [RegistryDisposition(
                    RegistryProducerDisposition::CensusUnavailable)] == 1,
        "the 65th private owner invalidates the bounded correlation census");
  Check(q.Pending() == 0 && q.SnapshotCounters().accepted == 0,
        "correlation capacity has no lifecycle admission side effects");
}
void TestAssignmentCorrelationCapacity65FailsClosed() {
  using thps8::camera_registry_producer::Caller;
  Ingress q(kOwner);
  for (std::uint32_t owner = 1;
       owner <= Ingress::kRegistryCorrelationCapacity + 1; ++owner) {
    const auto admitted =
        Put(q, Assign(), owner, {true, 0}, {true, 7}, 7);
    Check(admitted.status == AdmitStatus::Accepted,
          "assignment correlation capacity never rejects lifecycle evidence");
  }
  auto c = q.SnapshotCounters();
  const auto &at_capacity = c.registry_producer_correlation;
  Check(c.accepted == 65 && c.dropped == 0 && q.Pending() == 65 &&
            !at_capacity.complete && at_capacity.owner_set_overflows == 1 &&
            at_capacity.invalidations == 1 && at_capacity.unavailable == 1 &&
            at_capacity.distinct_missing_owners_by_assignment_caller
                [AssignmentCaller(CallerRole::RoleA)] == 64,
        "the 65th MissingEntry invalidates correlation without changing admission");

  q.SubmitRegistryProducer(RegistryProducer(Caller::CanonicalCreate), 1,
                           kOwner);
  c = q.SnapshotCounters();
  const auto &after_producer = c.registry_producer_correlation;
  Check(!after_producer.complete && after_producer.invalidations == 1 &&
            after_producer.unavailable == 2 &&
            after_producer.registry_observations_by_caller_and_disposition
                [RegistryCaller(Caller::CanonicalCreate)]
                [RegistryDisposition(
                    RegistryProducerDisposition::CensusUnavailable)] == 1 &&
            after_producer.distinct_registry_owners_by_caller
                [RegistryCaller(Caller::CanonicalCreate)] == 0 &&
            after_producer.terminal_intersection_by_registry_and_assignment_caller
                [RegistryCaller(Caller::CanonicalCreate)]
                [AssignmentCaller(CallerRole::RoleA)] == 0 &&
            c.accepted == 65 && q.Pending() == 65,
        "assignment overflow erases membership and withholds later producer intersection");
}
void TestRegistryEpochLossErasesMembershipWithoutLeak() {
  using thps8::camera_registry_producer::Caller;
  Ingress q(kOwner);
  q.SubmitRegistryProducer(RegistryProducer(Caller::CanonicalCreate), 5000,
                           kOwner);
  for (std::size_t i = 0; i < Ingress::kCapacity; ++i)
    Put(q, Create(), 6000, {}, {true, 0}, 0);
  Check(Put(q, Create(), 7000, {}, {true, 0}, 0).status == AdmitStatus::Full,
        "queue overflow establishes the shared epoch-loss boundary");
  std::array<Evidence, Ingress::kCapacity> out{};
  Check(q.Drain(kOwner, out) == out.size(), "overflow fixture drains exactly");
  Put(q, Assign(), 5000, {true, 0}, {true, 7}, 7);
  q.SubmitRegistryProducer(RegistryProducer(Caller::CanonicalCreate), 5000,
                           kOwner);
  const auto c = q.SnapshotCounters().registry_producer_correlation;
  Check(!c.complete && c.invalidations == 1 && c.unavailable == 2 &&
            c.distinct_registry_owners_by_caller
                [RegistryCaller(Caller::CanonicalCreate)] == 1 &&
            c.distinct_missing_owners_by_assignment_caller
                [AssignmentCaller(CallerRole::RoleA)] == 0 &&
            c.terminal_intersection_by_registry_and_assignment_caller
                [RegistryCaller(Caller::CanonicalCreate)]
                [AssignmentCaller(CallerRole::RoleA)] == 0,
        "epoch invalidation erases membership and cannot leak a later intersection");
}
void TestOutOfRangeCallerFailsClosedBeforeCohortIndexing() {
  Ingress q(kOwner);
  auto assignment = Assign();
  assignment.caller = static_cast<CallerRole>(0xFF);
  Put(q, assignment, 90, {true, 0}, {true, 7}, 7);
  std::array<Evidence, 1> out{};
  const auto c = q.SnapshotCounters();
  Check(q.Drain(kOwner, out) == 1 && !out[0].continuity_valid &&
            out[0].reason == EvidenceReason::StructuralInvalid &&
            out[0].assignment_disposition ==
                AssignmentDisposition::StructuralInvalid &&
            c.private_owner_cohorts.missing_assignment_observations == 0 &&
            c.private_owner_cohorts.distinct_missing_owners == 0 &&
            c.private_owner_cohorts.complete,
        "out-of-range caller is rejected before private cohort indexing");
}
void TestRoleHExactContractTable() {
  struct RoleHCase {
    const char *name;
    Observation observation;
    std::uint32_t owner = 91;
    CheckedSlot pre{true, 4};
    CheckedSlot post{true, 0};
    BoundaryOwner producer = kOwner;
  };
  const auto valid = RoleHCase{"valid", RoleHClear()};
  {
    Ingress q(kOwner);
    Put(q, valid.observation, valid.owner, valid.pre, valid.post, 0,
        valid.producer);
    const auto c = q.SnapshotCounters().private_owner_cohorts;
    Check(c.complete && c.invalidations == 0 &&
              c.distinct_role_h_owners == 1,
          "exact RoleH control receives private cohort credit");
  }

  std::array<RoleHCase, 13> malformed{};
  for (auto &test : malformed)
    test = valid;
  malformed[0].name = "producer";
  malformed[0].producer = 0x2222;
  malformed[1].name = "zero owner";
  malformed[1].owner = 0;
  malformed[2].name = "owner absent";
  malformed[2].observation.owner_present = false;
  malformed[3].name = "outer kind";
  malformed[3].observation.kind = OuterKind::LogicalRetire;
  malformed[4].name = "caller";
  malformed[4].observation.caller = CallerRole::RoleA;
  malformed[5].name = "composition status";
  malformed[5].observation.status = CompositionStatus::Complete;
  malformed[6].name = "nested clear";
  malformed[6].observation.nested_clear_seen = true;
  malformed[7].name = "checked pre";
  malformed[7].pre.valid = false;
  malformed[8].name = "checked post";
  malformed[8].post.valid = false;
  malformed[9].name = "public pre read";
  malformed[9].observation.pre_read_valid = false;
  malformed[10].name = "public post read";
  malformed[10].observation.post_read_valid = false;
  malformed[11].name = "nonzero post";
  malformed[11].post.value = 1;
  malformed[12].name = "postcondition";
  malformed[12].observation.postcondition_match = false;

  for (const auto &test : malformed) {
    Ingress q(kOwner);
    Put(q, test.observation, test.owner, test.pre, test.post, 0,
        test.producer);
    Put(q, Assign(), 91, {true, 0}, {true, 7}, 7);
    const auto c = q.SnapshotCounters().private_owner_cohorts;
    Check(!c.complete && c.invalidations == 1 &&
              c.distinct_role_h_owners == 0 &&
              c.temporal_classification_unavailable == 1 &&
              c.missing_assignments_by_caller_and_temporal
                  [AssignmentCaller(CallerRole::RoleA)]
                  [Temporal(MissingOwnerTemporal::InvalidatedUnavailable)] ==
                  1,
          test.name);
  }

  for (const auto mutation : {0, 1}) {
    Ingress q(kOwner);
    auto test = valid;
    test.name = mutation == 0 ? "public post zero" : "clear role selector";
    if (mutation == 0)
      test.observation.post_zero = false;
    else
      test.observation.clear_role = ClearRole::RoleI;
    Put(q, test.observation, test.owner, test.pre, test.post, 0,
        test.producer);
    Put(q, Assign(), 91, {true, 0}, {true, 7}, 7);
    const auto c = q.SnapshotCounters().private_owner_cohorts;
    if (mutation == 0) {
      Check(!c.complete && c.invalidations == 1 &&
                c.distinct_role_h_owners == 0 &&
                c.temporal_classification_unavailable == 1,
            test.name);
    } else {
      Check(c.complete && c.invalidations == 0 &&
                c.distinct_role_h_owners == 0 &&
                c.missing_assignment_observations == 1,
            "non-RoleH observations do not invalidate the RoleH census");
    }
  }
}
void TestMultiCallerTerminalIntersectionDeduplicatesOwners() {
  Ingress q(kOwner);
  auto role_b = Assign();
  role_b.caller = CallerRole::RoleB;
  auto role_c = Assign();
  role_c.caller = CallerRole::RoleC;
  Put(q, Assign(), 92, {true, 0}, {true, 7}, 7);
  Put(q, role_b, 92, {true, 0}, {true, 8}, 8);
  Put(q, RoleHClear(), 92, {true, 8}, {true, 0}, 0);
  Put(q, RoleHClear(), 92, {true, 0}, {true, 0}, 0);
  Put(q, Assign(), 92, {true, 0}, {true, 9}, 9);
  Put(q, role_c, 92, {true, 0}, {true, 10}, 10);
  const auto c = q.SnapshotCounters().private_owner_cohorts;
  Check(c.distinct_missing_owners == 1 && c.distinct_role_h_owners == 1 &&
            c.terminal_intersection == 1 &&
            c.terminal_intersection_by_caller
                    [AssignmentCaller(CallerRole::RoleA)] ==
                1 &&
            c.terminal_intersection_by_caller
                    [AssignmentCaller(CallerRole::RoleB)] ==
                1 &&
            c.terminal_intersection_by_caller
                    [AssignmentCaller(CallerRole::RoleC)] ==
                1 &&
            c.missing_assignments_by_caller_and_temporal
                [AssignmentCaller(CallerRole::RoleA)]
                [Temporal(MissingOwnerTemporal::PriorRoleH)] == 1 &&
            c.missing_assignments_by_caller_and_temporal
                [AssignmentCaller(CallerRole::RoleC)]
                [Temporal(MissingOwnerTemporal::PriorRoleH)] == 1,
        "terminal intersection deduplicates owner while preserving caller membership");
}
void TestResetErasesPrivateMembershipAndInvalidationIsOneWay() {
  Ingress q(kOwner);
  Put(q, Assign(), 93, {true, 0}, {true, 7}, 7);
  auto ownerless = Assign();
  ownerless.owner_present = false;
  Put(q, ownerless, 0, {}, {}, 0);
  Put(q, RoleHClear(), 93, {true, 7}, {true, 0}, 0);
  auto malformed = RoleHClear();
  malformed.postcondition_match = false;
  Put(q, malformed, 94, {true, 7}, {true, 0}, 0);
  Put(q, malformed, 95, {true, 7}, {true, 0}, 0, 0x2222);
  Put(q, Assign(), 93, {true, 0}, {true, 8}, 8);
  const auto c = q.SnapshotCounters().private_owner_cohorts;
  Check(!c.complete && c.invalidations == 1 &&
            c.distinct_missing_owners == 1 &&
            c.distinct_role_h_owners == 0 &&
            c.terminal_intersection == 0 &&
            c.temporal_classification_unavailable == 1,
        "reset discards membership and repeated loss causes do not recount invalidation");
}
void TestStandaloneClearCannotMasqueradeAsCreate() {
  Ingress q(kOwner);
  auto standalone = Create();
  standalone.kind = OuterKind::StandaloneClear;
  standalone.clear_role = ClearRole::RoleI;
  Put(q, standalone, 1, {}, {true, 0}, 0);
  std::array<Evidence, 1> out{};
  Check(q.Drain(kOwner, out) == 1 && !out[0].continuity_valid &&
            out[0].provisional_generation == 0,
        "standalone clear is structurally rejected");
  const auto counters = q.SnapshotCounters();
  Check(counters.structural_invalid == 1 &&
            counters.continuity_losses == 1 &&
            counters.generation_begins == 0,
        "standalone clear cannot begin generation");
}
void TestCollectorPreClearTracksActiveSlotWithoutPublicContinuity() {
  Ingress q(kOwner);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  Put(q, Assign(), 1, {true, 0}, {true, 7}, 7);
  Put(q, CollectorPreClear(), 1, {true, 7}, {true, 0}, 0);
  Put(q, Assign(), 1, {true, 0}, {true, 9}, 9);
  std::array<Evidence, 4> out{};
  Check(q.Drain(kOwner, out) == out.size() && out[0].continuity_valid &&
            out[1].continuity_valid && !out[2].continuity_valid &&
            out[2].reason == EvidenceReason::StructuralInvalid &&
            out[2].provisional_generation == 0 && out[3].continuity_valid &&
            out[3].provisional_generation == 1,
        "exact collector pre-clear privately updates an active slot");
  const auto c = q.SnapshotCounters();
  Check(c.structural_invalid == 1 && c.continuity_losses == 1 &&
            c.prior_disagreements == 0 && c.epoch_resets == 0,
        "collector pre-clear remains public dirty evidence without poisoning state");
}
void TestMalformedCollectorPreClearRemainsFailClosed() {
  {
    Ingress q(kOwner);
    Put(q, Create(), 1, {}, {true, 0}, 0);
    Put(q, CollectorPreClear(), 1, {true, 0}, {true, 0}, 0, 0x2222);
    Put(q, Assign(), 1, {true, 0}, {true, 7}, 7);
    std::array<Evidence, 3> out{};
    q.Drain(kOwner, out);
    Check(out[1].reason == EvidenceReason::ProducerOwnerMismatch &&
              out[1].provisional_generation == 0 &&
              !out[2].continuity_valid,
          "wrong-producer RoleJ clear invalidates its owner");
  }
  {
    Ingress q(kOwner);
    Put(q, Create(), 1, {}, {true, 0}, 0);
    auto owner_missing = CollectorPreClear();
    owner_missing.owner_present = false;
    owner_missing.pre_read_valid = false;
    owner_missing.post_read_valid = false;
    owner_missing.post_zero = false;
    owner_missing.postcondition_match = false;
    Put(q, owner_missing, 0, {}, {}, 0);
    Put(q, Assign(), 1, {true, 0}, {true, 7}, 7);
    std::array<Evidence, 3> out{};
    q.Drain(kOwner, out);
    Check(out[1].provisional_generation == 0 &&
              !out[2].continuity_valid &&
              q.SnapshotCounters().epoch_resets == 1,
          "ownerless RoleJ clear resets the continuity epoch");
  }
  {
    Ingress q(kOwner);
    Put(q, Create(), 1, {}, {true, 0}, 0);
    auto wrong_role = CollectorPreClear();
    wrong_role.clear_role = ClearRole::RoleH;
    Put(q, wrong_role, 1, {true, 0}, {true, 0}, 0);
    Put(q, Assign(), 1, {true, 0}, {true, 7}, 7);
    std::array<Evidence, 3> out{};
    q.Drain(kOwner, out);
    Check(!out[2].continuity_valid,
          "non-RoleJ standalone clear remains a revoking contradiction");
  }
}
void TestUnavailableOwnerResetsEpoch() {
  Ingress q(kOwner);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  auto orphan = Assign();
  orphan.owner_present = false;
  Put(q, orphan, 0, {}, {}, 0, kOwner);
  Put(q, Assign(), 1, {true, 0}, {true, 2}, 2);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  std::array<Evidence, 4> out{};
  q.Drain(kOwner, out);
  Check(!out[1].continuity_valid && !out[2].continuity_valid &&
            out[3].continuity_valid,
        "unavailable owner resets whole epoch until create recovery");
}
void TestOwnerOverlapAndRoleConsistency() {
  Ingress q(kOwner);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  auto fabricated = Assign();
  Put(q, fabricated, 0, {true, 0}, {true, 2}, 2, 0x2222);
  Put(q, Assign(), 1, {true, 0}, {true, 2}, 2);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  auto wrong_role = Assign();
  wrong_role.clear_role = ClearRole::Unknown;
  Put(q, wrong_role, 1, {true, 0}, {true, 2}, 2);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  auto contradictory = Assign();
  contradictory.post_zero = true;
  Put(q, contradictory, 1, {true, 0}, {true, 2}, 2);
  auto c = q.SnapshotCounters();
  Check(c.producer_owner_mismatches == 1 && c.structural_invalid == 3 &&
            c.epoch_resets == 1 && c.continuity_losses == 4,
        "overlap counts one loss/reset and role contradictions are invalid");
  std::array<Evidence, 7> out{};
  q.Drain(kOwner, out);
  Check(!out[1].continuity_valid && !out[2].continuity_valid &&
            out[3].continuity_valid,
        "public-present private-zero resets epoch until create recovery");
}
void TestQueueEpochRecovery() {
  Ingress q(kOwner);
  for (std::size_t i = 0; i < Ingress::kCapacity; ++i)
    Check(Put(q, Create(), 1, {}, {true, 0}, 0).status == AdmitStatus::Accepted,
          "fill queue");
  Check(Put(q, Create(), 999, {}, {true, 0}, 0).status == AdmitStatus::Full,
        "overflow");
  std::array<Evidence, 128> out{};
  q.Drain(kOwner, out);
  Put(q, Assign(), 1, {true, 0}, {true, 2}, 2);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  std::array<Evidence, 2> recovery{};
  q.Drain(kOwner, recovery);
  Check(!recovery[0].continuity_valid && recovery[1].continuity_valid,
        "overflow epoch recovers only at create");
  auto c = q.SnapshotCounters();
  Check(c.dropped == 1 && c.epoch_resets == 1 && c.continuity_losses == 2,
        "overflow/loss exact");
}
void TestRetireReuseAndSaturation() {
  Ingress q(kOwner);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  Put(q, Retire(), 1, {true, 0}, {true, 0}, 0);
  Put(q, Create(), 65, {}, {true, 0}, 0);
  for (std::uint32_t i = 2; i <= 64; ++i)
    Put(q, Create(), i, {}, {true, 0}, 0);
  Put(q, Create(), 1000, {}, {true, 0}, 0);
  auto c = q.SnapshotCounters();
  Check(c.retirements == 0 && c.table_full == 1 && c.epoch_resets == 1 &&
            c.continuity_losses == 1,
        "logical retire remains pending and saturation reset is exact");
  std::array<Evidence, 67> out{};
  Check(q.Drain(kOwner, out) == out.size() &&
            out[65].reason == EvidenceReason::TableCapacityExhausted &&
            out.back().reason == EvidenceReason::ContinuityAvailable,
        "table saturation is carried by the affected record");
  static_assert(std::is_standard_layout_v<Evidence>);
}
void TestCollectorBatchOrderAndCompletion() {
  Ingress q(kOwner);
  Put(q, Create(), 1, {}, {true, 0}, 0);
  Put(q, Retire(), 1, {true, 0}, {true, 0}, 0);
  const std::array removals = {Removal(1), Removal(99)};
  const auto admitted = q.SubmitCollectorBatch(CompleteSweep(), removals,
                                                kOwner);
  Check(admitted.status == AdmitStatus::Accepted && admitted.sequence == 3,
        "collector batch returns its sweep sequence");
  std::array<Evidence, 5> out{};
  Check(q.Drain(kOwner, out) == out.size() &&
            out[2].kind == EvidenceKind::CollectorSweep &&
            out[3].kind == EvidenceKind::PhysicalRemoval &&
            out[4].kind == EvidenceKind::PhysicalRemoval &&
            out[2].sequence == 3 && out[3].sequence == 4 &&
            out[4].sequence == 5,
        "collector batch is sweep-first and sequence-contiguous");
  Check(out[3].continuity_valid && out[3].provisional_generation == 1 &&
            out[3].reason == EvidenceReason::ContinuityAvailable &&
            !out[4].continuity_valid &&
            out[4].reason == EvidenceReason::UncorrelatedPhysicalRemoval,
        "physical completion is correlated without publishing identity");
  const auto c = q.SnapshotCounters();
  Check(c.batch_accepted == 1 && c.records_accepted == 3 &&
            c.complete_sweeps == 1 && c.completed_removals == 1 &&
            c.uncorrelated_removals == 1 && c.retirements == 1,
        "accepted collector batch counters are exact");
}
void TestCollectorWholeBatchCapacity() {
  Ingress q(kOwner);
  for (std::size_t i = 0; i < Ingress::kCapacity - 1; ++i)
    Put(q, Create(), 1, {}, {true, 0}, 0);
  const std::array removals = {Removal(1)};
  const auto rejected = q.SubmitCollectorBatch(CompleteSweep(), removals,
                                                kOwner);
  Check(rejected.status == AdmitStatus::Full && rejected.sequence == 0 &&
            q.Pending() == Ingress::kCapacity - 1,
        "collector capacity rejection is whole-batch");
  const auto c = q.SnapshotCounters();
  Check(c.batch_dropped == 1 && c.records_lost == 2 &&
            c.batch_accepted == 0 && c.records_accepted == 0 &&
            c.epoch_resets == 1 && c.continuity_losses == 1,
        "whole-batch loss and epoch invalidation are exact");
  std::array<Evidence, Ingress::kCapacity - 1> drained{};
  Check(q.Drain(kOwner, drained) == drained.size() &&
            Put(q, Create(), 1, {}, {true, 0}, 0).sequence ==
                Ingress::kCapacity,
        "rejected batch consumes no sequence numbers");
}
void TestCollectorProducerMismatchIsPointerFree() {
  Ingress q(kOwner);
  Put(q, Create(), 7, {}, {true, 0}, 0);
  Put(q, Retire(), 7, {true, 0}, {true, 0}, 0);
  const std::array removals = {Removal(7)};
  q.SubmitCollectorBatch(CompleteSweep(), removals, 0xDEADBEEF);
  std::array<Evidence, 4> out{};
  Check(q.Drain(kOwner, out) == out.size() &&
            out[2].reason == EvidenceReason::ProducerOwnerMismatch &&
            out[3].reason == EvidenceReason::ProducerOwnerMismatch &&
            !out[2].continuity_valid && !out[3].continuity_valid,
        "producer token is compared but not reflected in public evidence");
  const auto c = q.SnapshotCounters();
  Check(c.collector_producer_mismatches == 1 &&
            c.withheld_removals == 1 && c.retirements == 0,
        "producer mismatch withholds the physical mutation");
  static_assert(std::is_standard_layout_v<Evidence>);
  static_assert(std::is_trivially_copyable_v<Evidence>);
}
void TestInvalidLogicalRetirePhysicalCleanup() {
  Ingress q(kOwner);
  Put(q, Create(), 3, {}, {true, 0}, 0);
  auto invalid = Retire();
  invalid.postcondition_match = false;
  Put(q, invalid, 3, {true, 0}, {true, 0}, 0);
  const std::array removals = {Removal(3)};
  q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
  Put(q, Create(), 3, {}, {true, 0}, 0);
  std::array<Evidence, 5> out{};
  Check(q.Drain(kOwner, out) == out.size() &&
            out[3].reason ==
                EvidenceReason::PhysicalAfterInvalidLogicalRetire &&
            out[3].physical_removal.teardown_clear_returned &&
            !out[3].continuity_valid && out[4].continuity_valid &&
            out[4].provisional_generation == 2,
        "collector-only RoleC fact preserves invalid logical provenance without validating it");
  const auto c = q.SnapshotCounters();
  Check(c.removals_after_invalid_logical_retire == 1 &&
            c.completed_removals == 0 && c.retirements == 0 &&
            c.address_restarts == 0,
        "invalid logical cleanup and subsequent reuse are exact");
}
void TestCollectorPreClearPreservesRetirePhaseOnlyWhenCoherent() {
  {
    Ingress q(kOwner);
    Put(q, Create(), 3, {}, {true, 0}, 0);
    Put(q, Assign(), 3, {true, 0}, {true, 7}, 7);
    auto invalid = Retire();
    invalid.post_zero = false;
    invalid.postcondition_match = false;
    Put(q, invalid, 3, {true, 7}, {true, 7}, 0);
    auto nonzero_clear = CollectorPreClear();
    nonzero_clear.post_zero = false;
    nonzero_clear.postcondition_match = false;
    Put(q, nonzero_clear, 3, {true, 7}, {true, 7}, 0);
    const std::array removals = {Removal(3)};
    q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
    std::array<Evidence, 6> out{};
    Check(q.Drain(kOwner, out) == out.size() &&
              out[3].reason == EvidenceReason::StructuralInvalid &&
              out[3].provisional_generation == 0 &&
              out[5].reason ==
                  EvidenceReason::PhysicalAfterInvalidLogicalRetire &&
              !out[5].continuity_valid &&
              out[5].provisional_generation == 1,
          "coherent RoleJ clear preserves invalid-retire provenance");
    const auto c = q.SnapshotCounters();
    Check(c.removals_after_invalid_logical_retire == 1 &&
              c.completed_removals == 0 && c.retirements == 0,
          "invalid-retire cleanup remains continuity-invalid");
  }
  {
    Ingress q(kOwner);
    Put(q, Create(), 4, {}, {true, 0}, 0);
    Put(q, Assign(), 4, {true, 0}, {true, 8}, 8);
    Put(q, Retire(), 4, {true, 8}, {true, 0}, 0);
    Put(q, CollectorPreClear(), 4, {true, 0}, {true, 0}, 0);
    const std::array removals = {Removal(4)};
    q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
    std::array<Evidence, 6> out{};
    Check(q.Drain(kOwner, out) == out.size() && out[5].continuity_valid &&
              out[5].reason == EvidenceReason::ContinuityAvailable,
          "coherent RoleJ clear preserves a valid pending retirement");
  }
  {
    Ingress q(kOwner);
    Put(q, Create(), 5, {}, {true, 0}, 0);
    auto invalid = Retire();
    invalid.postcondition_match = false;
    Put(q, invalid, 5, {true, 0}, {true, 0}, 0);
    Put(q, CollectorPreClear(), 5, {true, 9}, {true, 0}, 0);
    const std::array removals = {Removal(5)};
    q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
    std::array<Evidence, 5> out{};
    Check(q.Drain(kOwner, out) == out.size() &&
              out[4].reason == EvidenceReason::UncorrelatedPhysicalRemoval,
          "RoleJ pre-slot disagreement revokes invalid-retire provenance");
  }
  {
    Ingress q(kOwner);
    Put(q, Create(), 6, {}, {true, 0}, 0);
    Put(q, Assign(), 6, {true, 0}, {true, 8}, 8);
    Put(q, Retire(), 6, {true, 8}, {true, 0}, 0);
    auto nonzero_clear = CollectorPreClear();
    nonzero_clear.post_zero = false;
    nonzero_clear.postcondition_match = false;
    Put(q, nonzero_clear, 6, {true, 0}, {true, 7}, 0);
    const std::array removals = {Removal(6)};
    q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
    std::array<Evidence, 6> out{};
    Check(q.Drain(kOwner, out) == out.size() &&
              out[5].reason == EvidenceReason::UncorrelatedPhysicalRemoval &&
              !out[5].continuity_valid,
          "nonzero RoleJ post-state revokes a pending retirement");
    const auto c = q.SnapshotCounters();
    Check(c.completed_removals == 0 && c.retirements == 0 &&
              c.uncorrelated_removals == 1,
          "revoked pending retirement cannot false-complete");
  }
}
void TestNonRetireInvalidRemovalIsUncorrelated() {
  Ingress q(kOwner);
  Put(q, Create(), 4, {}, {true, 0}, 0);
  auto invalid = Assign();
  invalid.postcondition_match = false;
  Put(q, invalid, 4, {true, 0}, {true, 0}, 0);
  const std::array removals = {Removal(4)};
  q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
  std::array<Evidence, 4> out{};
  Check(q.Drain(kOwner, out) == out.size() &&
            out[3].reason == EvidenceReason::UncorrelatedPhysicalRemoval &&
            !out[3].continuity_valid,
        "invalid assignment cannot masquerade as invalid logical retire");
  const auto c = q.SnapshotCounters();
  Check(c.uncorrelated_removals == 1 &&
            c.removals_after_invalid_logical_retire == 0 &&
            c.retirements == 0,
        "generic invalid removal accounting stays provenance-neutral");
}
void TestPendingRetireContradictionRevokesCompletion() {
  for (const auto contradictory : {Assign(), Retire()}) {
    Ingress q(kOwner);
    Put(q, Create(), 9, {}, {true, 0}, 0);
    Put(q, Retire(), 9, {true, 0}, {true, 0}, 0);
    Put(q, contradictory, 9, {true, 0}, {true, 0}, 0);
    const std::array removals = {Removal(9)};
    q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
    std::array<Evidence, 5> out{};
    Check(q.Drain(kOwner, out) == out.size() &&
              !out[2].continuity_valid &&
              out[4].reason == EvidenceReason::UncorrelatedPhysicalRemoval &&
              !out[4].continuity_valid,
          "event after pending retire revokes physical completion");
    const auto c = q.SnapshotCounters();
    Check(c.completed_removals == 0 && c.retirements == 0 &&
              c.uncorrelated_removals == 1,
          "revoked pending retirement cannot later complete");
  }
}
void TestDirtyAndUncorrelatedRemovalDoNotMutate() {
  Ingress q(kOwner);
  Put(q, Create(), 5, {}, {true, 0}, 0);
  Put(q, Retire(), 5, {true, 0}, {true, 0}, 0);
  auto dirty = CompleteSweep();
  dirty.complete = false;
  const std::array pending = {Removal(5)};
  q.SubmitCollectorBatch(dirty, pending, kOwner);
  auto incomplete_removal = Removal(5);
  incomplete_removal.observation.status =
      thps8::camera_collector::RemovalStatus::MissingTeardown;
  const std::array dirty_removal = {incomplete_removal};
  q.SubmitCollectorBatch(CompleteSweep(), dirty_removal, kOwner);
  q.SubmitCollectorBatch(CompleteSweep(), pending, kOwner);

  Put(q, Create(), 6, {}, {true, 0}, 0);
  const std::array active = {Removal(6)};
  q.SubmitCollectorBatch(CompleteSweep(), active, kOwner);
  Put(q, Assign(), 6, {true, 0}, {true, 9}, 9);
  std::array<Evidence, 12> out{};
  Check(q.Drain(kOwner, out) == out.size() &&
            out[3].reason == EvidenceReason::StructuralInvalid &&
            out[5].reason == EvidenceReason::StructuralInvalid &&
            out[7].continuity_valid &&
            out[10].reason == EvidenceReason::UncorrelatedPhysicalRemoval &&
            out[11].continuity_valid,
        "dirty and active-entry physical evidence never mutate continuity");
  const auto c = q.SnapshotCounters();
  Check(c.incomplete_sweeps == 1 && c.complete_sweeps == 3 &&
            c.withheld_removals == 2 && c.completed_removals == 1 &&
            c.uncorrelated_removals == 1,
        "dirty and uncorrelated removal counters are exact");
}
void TestAddressReuseAroundPhysicalRemoval() {
  Ingress q(kOwner);
  Put(q, Create(), 8, {}, {true, 0}, 0);
  Put(q, Retire(), 8, {true, 0}, {true, 0}, 0);
  Put(q, Create(), 8, {}, {true, 0}, 0);
  const std::array removals = {Removal(8)};
  q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
  Put(q, Assign(), 8, {true, 0}, {true, 4}, 4);
  Put(q, Retire(), 8, {true, 4}, {true, 0}, 0);
  q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
  Put(q, Create(), 8, {}, {true, 0}, 0);
  std::array<Evidence, 10> out{};
  Check(q.Drain(kOwner, out) == out.size() &&
            out[4].reason == EvidenceReason::UncorrelatedPhysicalRemoval &&
            out[5].continuity_valid && out[8].continuity_valid &&
            out[9].provisional_generation == 3,
        "reuse before removal protects the new generation; reuse after starts next");
  const auto c = q.SnapshotCounters();
  Check(c.address_restarts == 1 && c.uncorrelated_removals == 1 &&
            c.completed_removals == 1 && c.retirements == 1 &&
            c.generation_begins == 3,
        "address reuse counters around physical removal are exact");
}
void TestCollectorCloseAndDrainOwner() {
  Ingress q(kOwner);
  const std::array removals = {Removal(1), Removal(2)};
  q.Close();
  const auto rejected = q.SubmitCollectorBatch(CompleteSweep(), removals,
                                                kOwner);
  Check(rejected.status == AdmitStatus::Closed && q.Pending() == 0,
        "closed ingress rejects the whole collector batch");
  const auto c = q.SnapshotCounters();
  Check(c.batch_closed == 1 && c.records_lost == 3 &&
            c.records_accepted == 0,
        "closed collector loss is exact");

  Ingress retained(kOwner);
  retained.SubmitCollectorBatch(CompleteSweep(), {}, kOwner);
  std::array<Evidence, 1> out{};
  Check(retained.Drain(0x2222, out) == 0 && retained.Pending() == 1 &&
            retained.Drain(kOwner, out) == 1 && out[0].sequence == 1,
        "collector evidence obeys the existing drain owner contract");
}
void TestWrongOwnerDrainRetainsEvidence() {
  Ingress q(kOwner);
  Check(Put(q, Create(), 1, {}, {true, 0}, 0).status ==
            AdmitStatus::Accepted &&
            q.Pending() == 1,
        "seed retained evidence");
  std::array<Evidence, 1> out{};
  Check(q.Drain(0, out) == 0 && q.Pending() == 1,
        "zero-owner drain retains pending evidence");
  Check(q.Drain(0x2222, out) == 0 && q.Pending() == 1,
        "wrong-owner drain retains pending evidence");
  Check(q.Drain(kOwner, out) == 1 && q.Pending() == 0 &&
            out[0].sequence == 1,
        "correct owner drains retained evidence exactly once");
  const auto counters = q.SnapshotCounters();
  Check(counters.wrong_owner == 2 && counters.accepted == 1 &&
            counters.drained == 1,
        "wrong-owner drain accounting is exact");
}
void TestCloseRejectsWithoutDiscardingPending() {
  Ingress q(kOwner);
  Check(Put(q, Create(), 1, {}, {true, 0}, 0).status ==
            AdmitStatus::Accepted,
        "seed pre-close evidence");
  q.Close();
  const auto rejected = Put(q, Assign(), 1, {true, 0}, {true, 2}, 2);
  Check(rejected.status == AdmitStatus::Closed && rejected.sequence == 0 &&
            q.Pending() == 1,
        "closed admission is aggregate-only and preserves pending evidence");
  std::array<Evidence, 1> out{};
  Check(q.Drain(kOwner, out) == 1 && out[0].sequence == 1 &&
            q.Pending() == 0,
        "correct owner may drain retained evidence after close");
  const auto counters = q.SnapshotCounters();
  Check(counters.closed == 1 && counters.accepted == 1 &&
            counters.drained == 1,
        "close rejection and retained drain accounting are exact");
}
void TestConfigBootstrapExactAdmissionAndNoRebootstrap() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 101, kOwner);
  const auto admitted = Put(q, Assign(), 101, {true, 0}, {true, 7}, 7);
  const auto repeated = Put(q, Assign(), 101, {true, 7}, {true, 8}, 8);
  Check(admitted.status == AdmitStatus::Accepted &&
            repeated.status == AdmitStatus::Accepted,
        "config bootstrap assignments admitted");
  std::array<Evidence, 2> out{};
  Check(q.Drain(kOwner, out) == 2 && out[0].continuity_valid &&
            out[0].assignment_disposition == AssignmentDisposition::Available &&
            out[0].provisional_generation == 1 && out[1].continuity_valid &&
            out[1].provisional_generation == 1,
        "first exact assignment bootstraps one stable generation");
  const auto b = q.SnapshotCounters().config_bootstrap;
  Check(b.candidates_observed == 1 && b.candidates_eligible == 1 &&
            b.candidates_retained == 1 && b.candidates_consumed == 1 &&
            b.candidates_pending == 0 && b.bootstrap_admissions == 1 &&
            b.bootstrap_assignment_available == 1 &&
            b.config_generations == 1,
        "bootstrap admission counters are exact and pointer-free");
}
void TestConfigCandidatesMatchExactlyAndDeduplicate() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 201, kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 202, kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 203, kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 202, kOwner);
  Put(q, Assign(), 202, {true, 0}, {true, 9}, 9);
  Put(q, Assign(), 204, {true, 0}, {true, 9}, 9);
  std::array<Evidence, 2> out{};
  q.Drain(kOwner, out);
  Check(out[0].continuity_valid && !out[1].continuity_valid &&
            out[1].assignment_disposition == AssignmentDisposition::MissingEntry,
        "only the matching private config candidate bootstraps");
  const auto b = q.SnapshotCounters().config_bootstrap;
  Check(b.candidates_observed == 4 && b.candidates_eligible == 4 &&
            b.candidates_retained == 3 && b.candidates_pending == 2 &&
            b.candidates_consumed == 1 && b.candidate_duplicates == 1 &&
            b.bootstrap_admissions == 1 &&
            b.candidates_eligible ==
                b.candidates_retained + b.candidate_duplicates &&
            b.candidates_retained == b.candidates_consumed +
                                         b.candidate_losses +
                                         b.candidates_unmatched +
                                         b.canonical_supersessions +
                                         b.candidates_pending,
        "candidate set deduplicates without exposing owner identities");
}
void TestConfigCallerAndSlotExclusions() {
  using Caller = thps8::camera_registry_producer::Caller;
  Ingress q(kOwner);
  for (const auto caller : {Caller::CanonicalCreate, Caller::SetupPrimary,
                            Caller::SetupSecondary, Caller::Unknown}) {
    auto o = RegistryProducer(caller);
    o.slot_read_valid = true;
    o.slot_zero = true;
    q.SubmitRegistryProducer(o, 300 + static_cast<std::uint32_t>(caller),
                             kOwner);
  }
  q.SubmitRegistryProducer(ConfigProducer(false, true), 310, kOwner);
  q.SubmitRegistryProducer(ConfigProducer(true, false), 311, kOwner);
  Put(q, Assign(), 310, {true, 0}, {true, 1}, 1);
  Put(q, Assign(), 311, {true, 0}, {true, 1}, 1);
  const auto b = q.SnapshotCounters().config_bootstrap;
  Check(b.candidates_observed == 2 && b.candidates_rejected == 2 &&
            b.candidates_eligible == 0 && b.bootstrap_admissions == 0,
        "only readable zero-slot Config observations become candidates");
}
void TestMalformedAssignmentDoesNotConsumeCandidate() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 401, kOwner);
  auto malformed = Assign();
  malformed.postcondition_match = false;
  Put(q, malformed, 401, {true, 0}, {true, 7}, 7);
  Put(q, Assign(), 401, {true, 0}, {true, 7}, 7, 0x2222);
  auto before = q.SnapshotCounters().config_bootstrap;
  Check(before.candidates_pending == 1 && before.candidates_consumed == 0,
        "malformed and wrong-producer assignments do not consume candidate");
  Put(q, Assign(), 401, {true, 0}, {true, 7}, 7);
  const auto after = q.SnapshotCounters().config_bootstrap;
  Check(after.candidates_pending == 0 && after.candidates_consumed == 1 &&
            after.bootstrap_admissions == 1,
        "later exact assignment consumes candidate once");
}
void TestCanonicalSupersedeAndCollision() {
  {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), 501, kOwner);
    q.SubmitRegistryProducer(RegistryProducer(
                                 thps8::camera_registry_producer::Caller::CanonicalCreate),
                             501, kOwner);
    Put(q, Assign(), 501, {true, 0}, {true, 4}, 4);
    const auto b = q.SnapshotCounters().config_bootstrap;
    Check(b.canonical_supersessions == 1 && b.candidates_pending == 0 &&
              b.bootstrap_admissions == 0,
          "canonical registry producer supersedes pending config candidate");
  }
  {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), 502, kOwner);
    Put(q, Assign(), 502, {true, 0}, {true, 4}, 4);
    Put(q, Create(), 502, {}, {true, 0}, 0);
    const auto b = q.SnapshotCounters().config_bootstrap;
    Check(b.canonical_bootstrap_collisions == 1 && !b.complete &&
              b.candidate_invalidations == 1,
          "canonical create after bootstrap records a fail-closed collision");
  }
}
void TestConfigCandidateCapacityAndInvalidation() {
  Ingress q(kOwner);
  for (std::uint32_t i = 1; i <= Ingress::kConfigCandidateCapacity + 1; ++i)
    q.SubmitRegistryProducer(ConfigProducer(), 600 + i, kOwner);
  auto b = q.SnapshotCounters().config_bootstrap;
  Check(!b.complete && b.candidate_overflows == 1 &&
            b.candidate_invalidations == 1 && b.candidates_pending == 0 &&
            b.candidate_losses == Ingress::kConfigCandidateCapacity + 1,
        "65th unique candidate invalidates and wipes bounded private set");
  Put(q, Assign(), 601, {true, 0}, {true, 2}, 2);
  Check(q.SnapshotCounters().config_bootstrap.bootstrap_admissions == 0,
        "overflowed candidate set cannot bootstrap");

  Ingress prebind(kOwner);
  prebind.SubmitRegistryProducer(ConfigProducer(), 700, kOwner);
  prebind.InvalidatePrebindRegistryCorrelation();
  b = prebind.SnapshotCounters().config_bootstrap;
  Check(!b.complete && b.candidate_losses == 1 && b.candidates_pending == 0,
        "prebind invalidation wipes candidate membership");

  Ingress reset(kOwner);
  reset.SubmitRegistryProducer(ConfigProducer(), 701, kOwner);
  for (std::size_t i = 0; i < Ingress::kCapacity; ++i)
    Put(reset, Assign(), 1000 + static_cast<std::uint32_t>(i), {true, 0},
        {true, 1}, 1);
  Check(Put(reset, Assign(), 2000, {true, 0}, {true, 1}, 1).status ==
            AdmitStatus::Full,
        "full queue exercises epoch reset");
  b = reset.SnapshotCounters().config_bootstrap;
  Check(!b.complete && b.candidate_losses == 1 && b.candidates_pending == 0,
        "epoch reset wipes pending config candidates");
}
void TestConfigCandidateTerminalNonResurrection() {
  {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), 801, kOwner);
    Put(q, Retire(), 801, {true, 0}, {true, 0}, 0);
    Put(q, Assign(), 801, {true, 0}, {true, 3}, 3);
    const auto b = q.SnapshotCounters().config_bootstrap;
    Check(b.candidate_losses == 1 && b.bootstrap_admissions == 0,
          "logical retire consumes pending candidate without resurrection");
  }
  {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), 802, kOwner);
    Put(q, RoleHClear(), 802, {true, 3}, {true, 0}, 0);
    Put(q, Assign(), 802, {true, 0}, {true, 3}, 3);
    Check(q.SnapshotCounters().config_bootstrap.bootstrap_admissions == 0,
          "standalone clear prevents config resurrection");
  }
  {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), 803, kOwner);
    const std::array removals = {Removal(803)};
    q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
    Put(q, Assign(), 803, {true, 0}, {true, 3}, 3);
    Check(q.SnapshotCounters().config_bootstrap.bootstrap_admissions == 0,
          "physical removal prevents config resurrection");
  }
}
void TestCoherentRoleJPreservesConfigCandidateForBootstrap() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 804, kOwner);

  Put(q, CollectorPreClear(), 804, {true, 3}, {true, 0}, 0);
  auto before = q.SnapshotCounters().config_bootstrap;
  Check(before.candidates_pending == 1 && before.candidate_losses == 0 &&
            before.candidates_consumed == 0 &&
            before.bootstrap_admissions == 0 &&
            before.candidate_role_j_preservations == 1,
        "coherent RoleJ preserves an exact pending config candidate");
  CheckConfigLossEquations(before,
                           "preserved RoleJ leaves loss equations closed");

  auto role_b = Assign();
  role_b.caller = CallerRole::RoleB;
  Put(q, role_b, 804, {true, 0}, {true, 3}, 3);
  std::array<Evidence, 2> out{};
  Check(q.Drain(kOwner, out) == out.size() &&
            out[1].assignment_disposition == AssignmentDisposition::Available &&
            out[1].continuity_valid && out[1].provisional_generation == 1,
        "later valid RoleB assignment bootstraps the preserved candidate");

  const auto after = q.SnapshotCounters().config_bootstrap;
  Check(after.candidates_pending == 0 && after.candidates_consumed == 1 &&
            after.bootstrap_admissions == 1 &&
            after.bootstrap_assignment_available == 1 &&
            after.config_generations == 1 && after.candidate_losses == 0 &&
            after.candidate_role_j_preservations == 1,
        "preserved candidate is consumed exactly once by RoleB bootstrap");
  CheckConfigLossEquations(after,
                           "RoleJ-preserved bootstrap loss equations close");
}
void TestCoherentNonzeroPostRoleJAlsoPreservesConfigCandidate() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 810, kOwner);
  auto role_j = CollectorPreClear();
  role_j.post_zero = false;
  role_j.postcondition_match = false;
  Put(q, role_j, 810, {true, 3}, {true, 4}, 0);

  auto b = q.SnapshotCounters().config_bootstrap;
  Check(b.candidates_pending == 1 && b.candidate_losses == 0 &&
            b.candidate_role_j_preservations == 1,
        "coherent nonzero-post RoleJ preserves the pending candidate");
  Put(q, Assign(), 810, {true, 0}, {true, 5}, 5);
  b = q.SnapshotCounters().config_bootstrap;
  Check(b.candidates_pending == 0 && b.candidates_consumed == 1 &&
            b.bootstrap_admissions == 1 && b.candidate_losses == 0 &&
            b.candidate_role_j_preservations == 1,
        "nonzero-post RoleJ preservation remains eligible for bootstrap");
  CheckConfigLossEquations(
      b, "nonzero-post RoleJ preservation loss equations close");
}
void TestRepeatedAndCandidateFreeRoleJPreservationAccounting() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 811, kOwner);
  Put(q, CollectorPreClear(), 811, {true, 3}, {true, 0}, 0);
  Put(q, CollectorPreClear(), 811, {true, 3}, {true, 0}, 0);
  auto b = q.SnapshotCounters().config_bootstrap;
  Check(b.candidates_pending == 1 && b.candidate_losses == 0 &&
            b.candidate_role_j_preservations == 2,
        "each coherent RoleJ is counted while one candidate stays pending");

  Put(q, CollectorPreClear(), 812, {true, 3}, {true, 0}, 0);
  b = q.SnapshotCounters().config_bootstrap;
  Check(b.candidates_pending == 1 && b.candidate_losses == 0 &&
            b.candidate_role_j_preservations == 2,
        "coherent RoleJ without a matching candidate is not a preservation");
  CheckConfigLossEquations(
      b, "repeated and candidate-free RoleJ loss equations close");
}
void TestRoleJPreservationRequiresEveryCoherenceDiscriminator() {
  enum class Mutation {
    OwnerAbsent,
    Kind,
    Caller,
    ClearRole,
    Status,
    NestedClear,
    CheckedPreInvalid,
    CheckedPostInvalid,
    PublicPreInvalid,
    PublicPostInvalid,
    PostZeroMismatch,
    PostconditionMismatch,
  };
  constexpr std::array mutations = {
      Mutation::OwnerAbsent,       Mutation::Kind,
      Mutation::Caller,            Mutation::ClearRole,
      Mutation::Status,            Mutation::NestedClear,
      Mutation::CheckedPreInvalid, Mutation::CheckedPostInvalid,
      Mutation::PublicPreInvalid,  Mutation::PublicPostInvalid,
      Mutation::PostZeroMismatch,  Mutation::PostconditionMismatch,
  };
  std::uint32_t owner = 820;
  for (const auto mutation : mutations) {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), owner, kOwner);
    auto role_j = CollectorPreClear();
    CheckedSlot pre{true, 3};
    CheckedSlot post{true, 0};
    switch (mutation) {
      case Mutation::OwnerAbsent: role_j.owner_present = false; break;
      case Mutation::Kind: role_j.kind = OuterKind::LogicalRetire; break;
      case Mutation::Caller: role_j.caller = CallerRole::RoleA; break;
      case Mutation::ClearRole: role_j.clear_role = ClearRole::RoleH; break;
      case Mutation::Status:
        role_j.status = CompositionStatus::Complete;
        break;
      case Mutation::NestedClear: role_j.nested_clear_seen = true; break;
      case Mutation::CheckedPreInvalid: pre.valid = false; break;
      case Mutation::CheckedPostInvalid: post.valid = false; break;
      case Mutation::PublicPreInvalid: role_j.pre_read_valid = false; break;
      case Mutation::PublicPostInvalid: role_j.post_read_valid = false; break;
      case Mutation::PostZeroMismatch: role_j.post_zero = false; break;
      case Mutation::PostconditionMismatch:
        role_j.postcondition_match = false;
        break;
    }
    Put(q, role_j, owner, pre, post, 0);
    Put(q, Assign(), owner, {true, 0}, {true, 5}, 5);
    const auto b = q.SnapshotCounters().config_bootstrap;
    Check(b.candidate_role_j_preservations == 0 &&
              b.candidates_pending == 0 && b.candidate_losses == 1 &&
              b.bootstrap_admissions == 0,
          "one-field RoleJ mutation consumes candidate fail closed");
    CheckConfigLossEquations(
        b, "one-field RoleJ mutation loss equations close");
    ++owner;
  }

  // A null private owner cannot identify the non-null candidate, so the
  // existing invalid-owner epoch reset globally terminalizes it fail closed.
  Ingress null_owner(kOwner);
  null_owner.SubmitRegistryProducer(ConfigProducer(), owner, kOwner);
  auto role_j = CollectorPreClear();
  role_j.owner_present = false;
  Put(null_owner, role_j, 0, {true, 3}, {true, 0}, 0);
  auto b = null_owner.SnapshotCounters().config_bootstrap;
  Check(b.candidate_role_j_preservations == 0 &&
            b.candidates_pending == 0 && b.candidate_losses == 1 &&
            b.loss_by_cause[LossCause(
                ConfigCandidateLossCause::BulkInvalidation)] == 1,
        "zero owner resets the epoch and terminalizes pending candidates");
  Put(null_owner, Assign(), owner, {true, 0}, {true, 5}, 5);
  b = null_owner.SnapshotCounters().config_bootstrap;
  Check(b.candidates_pending == 0 && b.candidate_losses == 1 &&
            b.bootstrap_admissions == 0,
        "zero-owner observation cannot enable later candidate bootstrap");
  CheckConfigLossEquations(b, "zero-owner RoleJ loss equations close");
}
void TestPreservedRoleJCandidateTerminatesExactlyOnce() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 813, kOwner);
  Put(q, CollectorPreClear(), 813, {true, 3}, {true, 0}, 0);
  Put(q, RoleHClear(), 813, {true, 3}, {true, 0}, 0);
  Put(q, Retire(), 813, {true, 0}, {true, 0}, 0);
  Put(q, Assign(), 813, {true, 0}, {true, 5}, 5);

  const auto b = q.SnapshotCounters().config_bootstrap;
  Check(b.candidate_role_j_preservations == 1 &&
            b.candidates_pending == 0 && b.candidate_losses == 1 &&
            b.bootstrap_admissions == 0 &&
            b.loss_by_cause[LossCause(
                ConfigCandidateLossCause::StandaloneRoleH)] == 1 &&
            b.loss_by_cause[LossCause(
                ConfigCandidateLossCause::LogicalRetire)] == 0,
        "preserved candidate terminalizes once and cannot resurrect");
  CheckConfigLossEquations(
      b, "preserved-then-terminal loss equations close exactly once");
}
void TestCanonicalSupersessionAfterRoleJPreservation() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 814, kOwner);
  Put(q, CollectorPreClear(), 814, {true, 3}, {true, 0}, 0);
  q.SubmitRegistryProducer(
      RegistryProducer(
          thps8::camera_registry_producer::Caller::CanonicalCreate),
      814, kOwner);
  Put(q, Assign(), 814, {true, 0}, {true, 5}, 5);

  const auto b = q.SnapshotCounters().config_bootstrap;
  Check(b.candidate_role_j_preservations == 1 &&
            b.canonical_supersessions == 1 && b.candidates_pending == 0 &&
            b.candidates_consumed == 0 && b.candidate_losses == 0 &&
            b.bootstrap_admissions == 0,
        "canonical producer supersedes a RoleJ-preserved candidate once");
  CheckConfigLossEquations(
      b, "canonical supersession after RoleJ leaves losses closed");
}
void TestMalformedRoleJStillConsumesConfigCandidateFailClosed() {
  {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), 805, kOwner);
    auto malformed = CollectorPreClear();
    malformed.postcondition_match = false;
    Put(q, malformed, 805, {true, 3}, {true, 0}, 0);
    Put(q, Assign(), 805, {true, 0}, {true, 3}, 3);
    const auto b = q.SnapshotCounters().config_bootstrap;
    const auto role_j =
        LossCause(ConfigCandidateLossCause::StandaloneRoleJ);
    Check(b.candidates_pending == 0 && b.candidate_losses == 1 &&
              b.candidates_consumed == 0 && b.bootstrap_admissions == 0 &&
              b.candidate_role_j_preservations == 0 &&
              b.loss_by_cause[role_j] == 1 &&
              b.loss_by_cause_and_witness
                      [role_j][LossWitness(ConfigCandidateLossWitness::
                                               StructuralInvalid)] == 1,
          "malformed RoleJ consumes the candidate and cannot resurrect it");
    CheckConfigLossEquations(
        b, "malformed RoleJ fail-closed loss equations close");
  }
  {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), 806, kOwner);
    Put(q, CollectorPreClear(), 806, {true, 3}, {true, 0}, 0, 0x2222);
    Put(q, Assign(), 806, {true, 0}, {true, 3}, 3);
    const auto b = q.SnapshotCounters().config_bootstrap;
    const auto role_j =
        LossCause(ConfigCandidateLossCause::StandaloneRoleJ);
    Check(b.candidates_pending == 0 && b.candidate_losses == 1 &&
              b.candidates_consumed == 0 && b.bootstrap_admissions == 0 &&
              b.candidate_role_j_preservations == 0 &&
              b.loss_by_cause[role_j] == 1 &&
              b.loss_by_cause_and_witness
                      [role_j][LossWitness(ConfigCandidateLossWitness::
                                               ProducerMismatch)] == 1,
          "wrong-producer RoleJ consumes the candidate and cannot resurrect it");
    CheckConfigLossEquations(
        b, "wrong-producer RoleJ fail-closed loss equations close");
  }
}
void TestRoleJExceptionDoesNotChangeOtherConfigTerminalPaths() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 807, kOwner);
  Put(q, RoleHClear(), 807, {true, 3}, {true, 0}, 0);
  q.SubmitRegistryProducer(ConfigProducer(), 808, kOwner);
  Put(q, Retire(), 808, {true, 0}, {true, 0}, 0);
  q.SubmitRegistryProducer(ConfigProducer(), 809, kOwner);
  auto other = RoleHClear();
  other.clear_role = ClearRole::RoleI;
  Put(q, other, 809, {true, 3}, {true, 0}, 0);

  const auto b = q.SnapshotCounters().config_bootstrap;
  Check(b.candidates_pending == 0 && b.candidate_losses == 3 &&
            b.candidate_role_j_preservations == 0 &&
            b.loss_by_cause[LossCause(
                ConfigCandidateLossCause::StandaloneRoleH)] == 1 &&
            b.loss_by_cause[LossCause(
                ConfigCandidateLossCause::LogicalRetire)] == 1 &&
            b.loss_by_cause[LossCause(
                ConfigCandidateLossCause::OtherStandalone)] == 1,
        "RoleH, logical retire, and other standalone clears remain terminal");
  CheckConfigLossEquations(
      b, "non-RoleJ terminal path loss equations remain closed");

  Put(q, Assign(), 807, {true, 0}, {true, 3}, 3);
  Put(q, Assign(), 808, {true, 0}, {true, 3}, 3);
  Put(q, Assign(), 809, {true, 0}, {true, 3}, 3);
  const auto after = q.SnapshotCounters().config_bootstrap;
  Check(after.bootstrap_admissions == 0 && after.candidate_losses == 3 &&
            after.candidates_pending == 0,
        "terminal config losses neither double-account nor resurrect");
  CheckConfigLossEquations(
      after, "post-assignment terminal loss equations remain closed");
}
void TestConfigOriginRetireRemovalClosureAndClose() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 901, kOwner);
  Put(q, Assign(), 901, {true, 0}, {true, 5}, 5);
  Put(q, Retire(), 901, {true, 5}, {true, 0}, 0);
  const std::array removals = {Removal(901)};
  q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
  const auto b = q.SnapshotCounters().config_bootstrap;
  Check(b.logical_retire_closures == 1 && b.physical_removal_closures == 1,
        "config generation closes through logical retire and physical removal");

  Ingress terminal(kOwner);
  terminal.SubmitRegistryProducer(ConfigProducer(), 902, kOwner);
  terminal.SubmitRegistryProducer(ConfigProducer(), 903, kOwner);
  Check(!terminal.SnapshotCounters().config_bootstrap.ingress_closed,
        "config bootstrap reports live ingress before Close");
  terminal.Close();
  const auto first_close = terminal.SnapshotCounters().config_bootstrap;
  Check(first_close.ingress_closed && first_close.candidates_unmatched == 2 &&
            first_close.candidates_pending == 0 && first_close.complete,
        "Close terminally reports unmatched candidates without invalidation");
  terminal.Close();
  const auto t = terminal.SnapshotCounters().config_bootstrap;
  Check(t.ingress_closed &&
            t.candidates_unmatched == first_close.candidates_unmatched &&
            t.candidates_pending == 0,
        "repeated Close keeps ingress_closed true and unmatched exact-once");
  Check(t.candidates_observed == t.candidates_rejected + t.candidates_eligible &&
            t.candidates_retained == t.candidates_consumed +
                                         t.candidate_losses +
                                         t.candidates_unmatched +
                                         t.candidates_pending,
        "terminal public counter equations close without private identities");
  static_assert(!std::is_pointer_v<decltype(t.candidates_observed)>);
}
void TestConfigCloseCensorsLiveGenerationExactlyOnce() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 904, kOwner);
  Put(q, Assign(), 904, {true, 0}, {true, 5}, 5);
  q.SubmitRegistryProducer(ConfigProducer(), 905, kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 906, kOwner);

  const auto live = q.SnapshotCounters().config_bootstrap;
  Check(live.candidates_pending == 2 && live.candidates_consumed == 1 &&
            live.bootstrap_admissions == 1 && live.config_generations == 1 &&
            live.terminal_censored_at_close == 0 && !live.ingress_closed,
        "one admitted config generation and two candidates remain live");

  q.Close();
  const auto first_close = q.SnapshotCounters().config_bootstrap;
  Check(first_close.ingress_closed && first_close.candidates_pending == 0 &&
            first_close.candidates_unmatched == 2 &&
            first_close.terminal_censored_at_close == 1,
        "Close terminally partitions pending candidates and active generation");
  Check(first_close.candidate_losses == live.candidate_losses &&
            first_close.terminal_config_losses ==
                live.terminal_config_losses &&
            first_close.active_removal_losses == live.active_removal_losses &&
            first_close.logical_retire_closures ==
                live.logical_retire_closures &&
            first_close.physical_removal_closures ==
                live.physical_removal_closures &&
            first_close.complete == live.complete,
        "terminal snapshot does not invent semantic loss or lifecycle closure");
  Check(first_close.candidates_retained ==
                first_close.candidates_consumed +
                    first_close.candidate_losses +
                    first_close.candidates_unmatched +
                    first_close.canonical_supersessions +
                    first_close.candidates_pending &&
            first_close.config_generations ==
                first_close.physical_removal_closures +
                    first_close.terminal_config_losses +
                    first_close.terminal_censored_at_close,
        "terminal candidate and generation partitions are exact");

  q.Close();
  const auto repeated_close = q.SnapshotCounters().config_bootstrap;
  Check(repeated_close.candidates_unmatched ==
                first_close.candidates_unmatched &&
            repeated_close.terminal_censored_at_close ==
                first_close.terminal_censored_at_close &&
            repeated_close.candidate_losses == first_close.candidate_losses &&
            repeated_close.terminal_config_losses ==
                first_close.terminal_config_losses &&
            repeated_close.active_removal_losses ==
                first_close.active_removal_losses &&
            repeated_close.logical_retire_closures ==
                first_close.logical_retire_closures &&
            repeated_close.physical_removal_closures ==
                first_close.physical_removal_closures,
        "repeated Close leaves every terminal disposition exact-once");

  static_assert(
      std::is_same_v<
          decltype(ConfigBootstrapCounters{}.terminal_censored_at_close),
                     std::uint64_t>);
  static_assert(!std::is_pointer_v<
                decltype(ConfigBootstrapCounters{}.terminal_censored_at_close)>);
}
void TestConfigCloseCensorsPendingRetirementExactlyOnce() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 907, kOwner);
  Put(q, Assign(), 907, {true, 0}, {true, 5}, 5);
  Put(q, Retire(), 907, {true, 5}, {true, 0}, 0);

  const auto pending_retire = q.SnapshotCounters().config_bootstrap;
  Check(pending_retire.config_generations == 1 &&
            pending_retire.logical_retire_closures == 1 &&
            pending_retire.physical_removal_closures == 0 &&
            pending_retire.terminal_config_losses == 0 &&
            pending_retire.terminal_censored_at_close == 0,
        "config generation reaches logical-retire-pending before Close");

  q.Close();
  const auto first_close = q.SnapshotCounters().config_bootstrap;
  Check(first_close.ingress_closed &&
            first_close.terminal_censored_at_close == 1 &&
            first_close.candidate_losses == pending_retire.candidate_losses &&
            first_close.terminal_config_losses ==
                pending_retire.terminal_config_losses &&
            first_close.active_removal_losses ==
                pending_retire.active_removal_losses &&
            first_close.logical_retire_closures ==
                pending_retire.logical_retire_closures &&
            first_close.physical_removal_closures ==
                pending_retire.physical_removal_closures &&
            first_close.complete == pending_retire.complete,
        "Close censors pending retirement without semantic loss or closure");
  Check(first_close.candidates_retained ==
                first_close.candidates_consumed +
                    first_close.candidate_losses +
                    first_close.candidates_unmatched +
                    first_close.canonical_supersessions +
                    first_close.candidates_pending &&
            first_close.config_generations ==
                first_close.physical_removal_closures +
                    first_close.terminal_config_losses +
                    first_close.terminal_censored_at_close,
        "pending-retirement terminal partitions remain exact");

  q.Close();
  const auto repeated_close = q.SnapshotCounters().config_bootstrap;
  Check(repeated_close.terminal_censored_at_close == 1 &&
            repeated_close.logical_retire_closures == 1 &&
            repeated_close.physical_removal_closures == 0 &&
            repeated_close.terminal_config_losses == 0,
        "repeated Close does not double-censor pending retirement");
}
void TestActiveConfigRemovalFailsClosedAndCannotResurrect() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 910, kOwner);
  Put(q, Assign(), 910, {true, 0}, {true, 5}, 5);
  const std::array removals = {Removal(910)};
  q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
  Put(q, Assign(), 910, {true, 0}, {true, 6}, 6);
  std::array<Evidence, 4> out{};
  Check(q.Drain(kOwner, out) == 4 && out[0].continuity_valid &&
            !out[2].continuity_valid &&
            out[2].reason == EvidenceReason::UncorrelatedPhysicalRemoval &&
            !out[3].continuity_valid &&
            out[3].assignment_disposition == AssignmentDisposition::MissingEntry,
        "authoritative active removal clears config generation and prevents resurrection");
  const auto b = q.SnapshotCounters().config_bootstrap;
  Check(!b.complete && b.terminal_config_losses == 1 &&
            b.active_removal_losses == 1 && b.candidate_invalidations == 1 &&
            b.bootstrap_admissions == 1,
        "active config removal is an explicit fail-closed terminal loss");
}
void TestRegistryConfigAfterCloseCannotRepopulate() {
  Ingress q(kOwner);
  q.Close();
  q.SubmitRegistryProducer(ConfigProducer(), 920, kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 920, kOwner);
  const auto b = q.SnapshotCounters().config_bootstrap;
  Check(!b.complete && b.candidates_observed == 2 &&
            b.candidates_rejected == 2 && b.closed_rejections == 2 &&
            b.candidates_eligible == 0 && b.candidates_retained == 0 &&
            b.candidates_pending == 0 && b.bootstrap_admissions == 0,
        "registry Config observations after Close are counted but never retained");
}
void TestNonzeroAssignmentConsumesCandidateAsLoss() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 930, kOwner);
  Put(q, Assign(), 930, {true, 4}, {true, 5}, 5);
  auto b = q.SnapshotCounters().config_bootstrap;
  Check(!b.complete && b.candidate_losses == 1 &&
            b.candidates_pending == 0 && b.candidates_consumed == 0 &&
            b.bootstrap_admissions == 0 && b.candidate_invalidations == 1,
        "matching nonzero-pre assignment consumes candidate as fail-closed loss");
  Put(q, Assign(), 930, {true, 0}, {true, 5}, 5);
  b = q.SnapshotCounters().config_bootstrap;
  Check(b.bootstrap_admissions == 0 && b.candidates_consumed == 0,
        "later zero-pre assignment cannot reuse lost candidate");
}
void TestConfigGenerationDisagreementTerminatesExactlyOnce() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 940, kOwner);
  Put(q, Assign(), 940, {true, 0}, {true, 5}, 5);
  Put(q, Assign(), 940, {true, 4}, {true, 6}, 6);
  auto b = q.SnapshotCounters().config_bootstrap;
  Check(!b.complete && b.terminal_config_losses == 1 &&
            b.physical_removal_closures == 0,
        "prior disagreement terminates config generation exactly once");

  const std::array removals = {Removal(940)};
  q.SubmitCollectorBatch(CompleteSweep(), removals, kOwner);
  Put(q, Assign(), 940, {true, 0}, {true, 7}, 7);
  std::array<Evidence, 5> out{};
  Check(q.Drain(kOwner, out) == 5 && out[0].continuity_valid &&
            !out[1].continuity_valid &&
            out[1].reason == EvidenceReason::PriorDisagreement &&
            !out[3].continuity_valid &&
            out[3].reason == EvidenceReason::UncorrelatedPhysicalRemoval &&
            !out[4].continuity_valid &&
            out[4].assignment_disposition == AssignmentDisposition::MissingEntry,
        "invalid config generation is physically cleared and cannot resurrect");
  b = q.SnapshotCounters().config_bootstrap;
  Check(!b.complete && b.terminal_config_losses == 1 &&
            b.physical_removal_closures == 0,
        "physical cleanup does not double-count terminal loss or clean closure");
}
void CheckConfigLossEquations(const ConfigBootstrapCounters &b,
                              const char *message) {
  std::uint64_t cause_sum = 0;
  std::uint64_t matrix_sum = 0;
  for (std::size_t cause = 0; cause < b.kLossCauseCount; ++cause) {
    cause_sum += b.loss_by_cause[cause];
    std::uint64_t row_sum = 0;
    for (std::size_t witness = 0; witness < b.kLossWitnessCount; ++witness)
      row_sum += b.loss_by_cause_and_witness[cause][witness];
    Check(row_sum == b.loss_by_cause[cause], message);
    matrix_sum += row_sum;
  }
  Check(cause_sum == b.candidate_losses && matrix_sum == b.candidate_losses,
        message);
}
void TestConfigLossCauseAndWitnessCensus() {
  {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), 1001, kOwner);
    Put(q, RoleHClear(), 1001, {true, 3}, {true, 0}, 0);
    q.SubmitRegistryProducer(ConfigProducer(), 1002, kOwner);
    auto malformed_h = RoleHClear();
    malformed_h.postcondition_match = false;
    Put(q, malformed_h, 1002, {true, 3}, {true, 0}, 0);
    q.SubmitRegistryProducer(ConfigProducer(), 1003, kOwner);
    Put(q, RoleHClear(), 1003, {true, 3}, {true, 0}, 0, 0x2222);
    q.SubmitRegistryProducer(ConfigProducer(), 1004, kOwner);
    Put(q, CollectorPreClear(), 1004, {true, 3}, {true, 0}, 0);
    q.SubmitRegistryProducer(ConfigProducer(), 1005, kOwner);
    auto malformed_j = CollectorPreClear();
    malformed_j.postcondition_match = false;
    Put(q, malformed_j, 1005, {true, 3}, {true, 0}, 0);
    q.SubmitRegistryProducer(ConfigProducer(), 1006, kOwner);
    auto other = RoleHClear();
    other.clear_role = ClearRole::RoleI;
    Put(q, other, 1006, {true, 3}, {true, 0}, 0);
    q.SubmitRegistryProducer(ConfigProducer(), 1007, kOwner);
    Put(q, Retire(), 1007, {true, 0}, {true, 0}, 0);
    q.SubmitRegistryProducer(ConfigProducer(), 1008, kOwner);
    Put(q, Assign(), 1008, {true, 4}, {true, 5}, 5);

    const auto b = q.SnapshotCounters().config_bootstrap;
    Check(b.candidate_losses == 8 && b.candidates_pending == 0 &&
              b.loss_by_cause[LossCause(
                  ConfigCandidateLossCause::StandaloneRoleH)] == 3 &&
              b.loss_by_cause[LossCause(
                  ConfigCandidateLossCause::StandaloneRoleJ)] == 1 &&
              b.loss_by_cause[LossCause(
                  ConfigCandidateLossCause::OtherStandalone)] == 1 &&
              b.loss_by_cause[LossCause(
                  ConfigCandidateLossCause::LogicalRetire)] == 1 &&
              b.loss_by_cause[LossCause(
                  ConfigCandidateLossCause::AssignmentNonzeroPre)] == 1 &&
              b.loss_by_cause[LossCause(
                  ConfigCandidateLossCause::BulkInvalidation)] == 1,
          "lifecycle loss causes form an exact closed census");
    Check(b.loss_by_cause_and_witness
                  [LossCause(ConfigCandidateLossCause::StandaloneRoleH)]
                  [LossWitness(ConfigCandidateLossWitness::
                                   ExactRoleSpecificShape)] == 1 &&
              b.loss_by_cause_and_witness
                  [LossCause(ConfigCandidateLossCause::StandaloneRoleH)]
                  [LossWitness(
                      ConfigCandidateLossWitness::StructuralInvalid)] == 1 &&
              b.loss_by_cause_and_witness
                  [LossCause(ConfigCandidateLossCause::StandaloneRoleH)]
                  [LossWitness(
                      ConfigCandidateLossWitness::ProducerMismatch)] == 1 &&
              b.loss_by_cause_and_witness
                  [LossCause(ConfigCandidateLossCause::StandaloneRoleJ)]
                  [LossWitness(
                      ConfigCandidateLossWitness::StructuralInvalid)] == 1,
          "RoleH remains terminal while only malformed RoleJ becomes a loss");
    CheckConfigLossEquations(b, "lifecycle loss matrix equations close");
  }
  {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), 1010, kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), 1011, kOwner);
    const std::array authoritative = {Removal(1010)};
    q.SubmitCollectorBatch(CompleteSweep(), authoritative, kOwner);
    auto incomplete = CompleteSweep();
    incomplete.complete = false;
    const std::array nonauthoritative = {Removal(1011)};
    q.SubmitCollectorBatch(incomplete, nonauthoritative, kOwner);
    const auto b = q.SnapshotCounters().config_bootstrap;
    const auto physical = LossCause(ConfigCandidateLossCause::PhysicalRemoval);
    Check(b.candidate_losses == 2 && b.loss_by_cause[physical] == 2 &&
              b.loss_by_cause_and_witness
                      [physical][LossWitness(ConfigCandidateLossWitness::
                                                AuthoritativePhysicalRemoval)] ==
                  1 &&
              b.loss_by_cause_and_witness
                      [physical][LossWitness(ConfigCandidateLossWitness::
                                                NonAuthoritativePhysicalRemoval)] ==
                  1,
          "authoritative and nonauthoritative removals are separately witnessed");
    CheckConfigLossEquations(b, "physical loss matrix equations close");
  }
  {
    Ingress q(kOwner);
    for (std::uint32_t owner = 1020; owner < 1023; ++owner)
      q.SubmitRegistryProducer(ConfigProducer(), owner, kOwner);
    q.InvalidatePrebindRegistryCorrelation();
    const auto b = q.SnapshotCounters().config_bootstrap;
    const auto bulk = LossCause(ConfigCandidateLossCause::BulkInvalidation);
    Check(b.candidate_losses == 3 && b.loss_by_cause[bulk] == 3 &&
              b.loss_by_cause_and_witness
                      [bulk][LossWitness(ConfigCandidateLossWitness::Bulk)] ==
                  3 &&
              b.lost_candidate_unsequenced == 3,
          "bulk invalidation records every pending candidate without identity");
    CheckConfigLossEquations(b, "bulk loss matrix equations close");
  }
  {
    Ingress q(kOwner);
    for (std::uint32_t owner = 1;
         owner <= Ingress::kConfigCandidateCapacity + 1; ++owner)
      q.SubmitRegistryProducer(ConfigProducer(), 2000 + owner, kOwner);
    const auto b = q.SnapshotCounters().config_bootstrap;
    Check(b.loss_by_cause[LossCause(
                  ConfigCandidateLossCause::OverflowOrOther)] == 1 &&
              b.loss_by_cause_and_witness
                      [LossCause(ConfigCandidateLossCause::OverflowOrOther)]
                      [LossWitness(ConfigCandidateLossWitness::Bulk)] == 1 &&
              b.loss_by_cause[LossCause(
                  ConfigCandidateLossCause::BulkInvalidation)] ==
                  Ingress::kConfigCandidateCapacity,
          "candidate overflow accounts the triggering and wiped candidates separately");
    CheckConfigLossEquations(b, "overflow loss matrix equations close");
  }
}
void TestLostConfigCandidateStrictTemporalCorrelation() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 3001, kOwner);
  Put(q, RoleHClear(), 3001, {true, 2}, {true, 0}, 0);

  auto malformed = Assign();
  malformed.postcondition_match = false;
  Put(q, malformed, 3001, {true, 0}, {true, 4}, 4);
  Put(q, Assign(), 3999, {true, 0}, {true, 4}, 4);
  Put(q, Assign(), 3001, {true, 0}, {true, 4}, 4, 0x2222);
  auto role_b = Assign();
  role_b.caller = CallerRole::RoleB;
  Put(q, role_b, 3001, {true, 0}, {true, 4}, 4);
  Put(q, Assign(), 3001, {true, 0}, {true, 5}, 5);

  auto b = q.SnapshotCounters().config_bootstrap;
  const auto role_h = LossCause(ConfigCandidateLossCause::StandaloneRoleH);
  Check(b.lost_candidate_correlations == 1 &&
            b.lost_candidate_correlations_by_cause_and_assignment_caller
                [role_h][AssignmentCaller(CallerRole::RoleB)] == 1 &&
            b.lost_candidate_correlations_by_cause_and_assignment_caller
                [role_h][AssignmentCaller(CallerRole::RoleA)] == 0 &&
            b.loss_to_assignment_distance_min == 4 &&
            b.loss_to_assignment_distance_max == 4 &&
            b.loss_to_assignment_distance_sum == 4,
        "only the first strictly-later valid matching assignment correlates once");

  Ingress same_event(kOwner);
  same_event.SubmitRegistryProducer(ConfigProducer(), 3002, kOwner);
  Put(same_event, Assign(), 3002, {true, 7}, {true, 8}, 8);
  b = same_event.SnapshotCounters().config_bootstrap;
  Check(b.candidate_losses == 1 && b.lost_candidate_correlations == 0,
        "a loss-producing assignment cannot correlate with itself");
  Put(same_event, Assign(), 3002, {true, 0}, {true, 8}, 8);
  b = same_event.SnapshotCounters().config_bootstrap;
  Check(b.lost_candidate_correlations == 1 &&
            b.loss_to_assignment_distance_min == 1 &&
            b.loss_to_assignment_distance_max == 1 &&
            b.loss_to_assignment_distance_sum == 1,
        "the next valid matching assignment correlates at exact distance one");
}
void TestLostConfigCandidateDistancesAndUnresolvedClose() {
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 3101, kOwner);
  Put(q, RoleHClear(), 3101, {true, 2}, {true, 0}, 0);
  Put(q, Assign(), 3101, {true, 0}, {true, 4}, 4);
  q.SubmitRegistryProducer(ConfigProducer(), 3102, kOwner);
  Put(q, RoleHClear(), 3102, {true, 2}, {true, 0}, 0);
  Put(q, Assign(), 9991, {true, 0}, {true, 4}, 4);
  Put(q, Assign(), 9992, {true, 0}, {true, 4}, 4);
  auto role_c = Assign();
  role_c.caller = CallerRole::RoleC;
  Put(q, role_c, 3102, {true, 0}, {true, 4}, 4);
  q.SubmitRegistryProducer(ConfigProducer(), 3103, kOwner);
  Put(q, RoleHClear(), 3103, {true, 2}, {true, 0}, 0);
  q.Close();
  q.Close();
  const auto b = q.SnapshotCounters().config_bootstrap;
  const auto cause = LossCause(ConfigCandidateLossCause::StandaloneRoleH);
  Check(b.lost_candidate_correlations == 2 &&
            b.lost_candidate_correlations_by_cause_and_assignment_caller
                    [cause][AssignmentCaller(CallerRole::RoleA)] == 1 &&
            b.lost_candidate_correlations_by_cause_and_assignment_caller
                    [cause][AssignmentCaller(CallerRole::RoleC)] == 1 &&
            b.loss_to_assignment_distance_min == 1 &&
            b.loss_to_assignment_distance_max == 3 &&
            b.loss_to_assignment_distance_sum == 4 &&
            b.lost_candidate_unresolved_terminal == 1,
        "distance aggregates and unresolved close accounting are exact-once");
}
void TestLostConfigCandidateCorrelationFailsClosed() {
  {
    Ingress q(kOwner);
    q.SubmitRegistryProducer(ConfigProducer(), 3201, kOwner);
    Put(q, RoleHClear(), 3201, {true, 2}, {true, 0}, 0);
    q.SubmitRegistryProducer(ConfigProducer(), 3201, kOwner);
    const auto b = q.SnapshotCounters().config_bootstrap;
    Check(!b.lost_candidate_correlation_complete &&
              b.lost_candidate_owner_reuse_ambiguities == 1 &&
              b.lost_candidate_invalidations == 1,
          "private owner reuse invalidates correlation before ambiguity");
  }
  {
    Ingress q(kOwner);
    for (std::uint32_t owner = 1;
         owner <= Ingress::kLostConfigCandidateCapacity + 1; ++owner) {
      q.SubmitRegistryProducer(ConfigProducer(), 3300 + owner, kOwner);
      Put(q, RoleHClear(), 3300 + owner, {true, 2}, {true, 0}, 0);
      std::array<Evidence, 1> out{};
      Check(q.Drain(kOwner, out) == 1, "loss cohort fixture drains exactly");
    }
    const auto b = q.SnapshotCounters().config_bootstrap;
    Check(!b.lost_candidate_correlation_complete &&
              b.candidate_losses == 65 &&
              b.lost_candidate_cohort_overflows == 1 &&
              b.lost_candidate_invalidations == 1,
          "the 65th lost owner invalidates the bounded private cohort");
    CheckConfigLossEquations(b, "65th-owner loss equations remain exact");
  }
  {
    Ingress q(kOwner);
    for (std::uint32_t owner = 1;
         owner <= Ingress::kConfigCandidateCapacity + 1; ++owner)
      q.SubmitRegistryProducer(ConfigProducer(), 3400 + owner, kOwner);
    const auto b = q.SnapshotCounters().config_bootstrap;
    Check(!b.lost_candidate_correlation_complete &&
              b.lost_candidate_unsequenced ==
                  Ingress::kConfigCandidateCapacity + 1 &&
              b.lost_candidate_cohort_overflows == 1,
          "overflow and bulk losses are unsequenced and fail closed");
  }
}
void TestLostConfigCandidateCountersArePrivateAndPointerFree() {
  using B = ConfigBootstrapCounters;
  static_assert(std::is_standard_layout_v<B>);
  static_assert(std::is_trivially_copyable_v<B>);
  static_assert(!std::is_pointer_v<decltype(B{}.loss_by_cause)>);
  static_assert(!std::is_pointer_v<
                decltype(B{}.loss_by_cause_and_witness)>);
  static_assert(!std::is_pointer_v<decltype(
                B{}.lost_candidate_correlations_by_cause_and_assignment_caller)>);
  Ingress q(kOwner);
  q.SubmitRegistryProducer(ConfigProducer(), 3501, kOwner);
  Put(q, RoleHClear(), 3501, {true, 2}, {true, 0}, 0);
  Put(q, Assign(), 3501, {true, 0}, {true, 4}, 4);
  std::array<Evidence, 2> out{};
  Check(q.Drain(kOwner, out) == out.size() &&
            out[0].observation.owner_present &&
            out[1].observation.owner_present,
        "public evidence exposes only presence booleans, never private owners");
  static_assert(!std::is_pointer_v<decltype(out[0].observation)>);
}
} // namespace
int main() {
  TestLearningMismatchRecovery();
  TestStructuralAndProducer();
  TestReasonPrecedence();
  TestAssignmentDispositionsUsePreMutationState();
  TestMissingOwnerTemporalPerCaller();
  TestRoleHTerminalIntersectionIsNonretroactive();
  TestRoleHInvalidationFailsClosed();
  TestCensusLossPreservesCountsAndMarksUnavailable();
  TestOwnerCohortCapacityFailsClosedWithoutAdmissionChange();
  TestRegistryCorrelationBothOrdersAndDeduplication();
  TestRegistryCorrelationNonmatchAndLifecycleIsolation();
  TestRegistryDispositionPrecedenceAndFailClosed();
  TestRegistryPostInvalidationIsUnavailable();
  TestRegistryCorrelationCapacity65FailsClosed();
  TestAssignmentCorrelationCapacity65FailsClosed();
  TestRegistryEpochLossErasesMembershipWithoutLeak();
  TestOutOfRangeCallerFailsClosedBeforeCohortIndexing();
  TestRoleHExactContractTable();
  TestMultiCallerTerminalIntersectionDeduplicatesOwners();
  TestResetErasesPrivateMembershipAndInvalidationIsOneWay();
  TestStandaloneClearCannotMasqueradeAsCreate();
  TestCollectorPreClearTracksActiveSlotWithoutPublicContinuity();
  TestMalformedCollectorPreClearRemainsFailClosed();
  TestUnavailableOwnerResetsEpoch();
  TestOwnerOverlapAndRoleConsistency();
  TestQueueEpochRecovery();
  TestRetireReuseAndSaturation();
  TestWrongOwnerDrainRetainsEvidence();
  TestCloseRejectsWithoutDiscardingPending();
  TestCollectorBatchOrderAndCompletion();
  TestCollectorWholeBatchCapacity();
  TestCollectorProducerMismatchIsPointerFree();
  TestInvalidLogicalRetirePhysicalCleanup();
  TestCollectorPreClearPreservesRetirePhaseOnlyWhenCoherent();
  TestNonRetireInvalidRemovalIsUncorrelated();
  TestPendingRetireContradictionRevokesCompletion();
  TestDirtyAndUncorrelatedRemovalDoNotMutate();
  TestAddressReuseAroundPhysicalRemoval();
  TestCollectorCloseAndDrainOwner();
  TestConfigBootstrapExactAdmissionAndNoRebootstrap();
  TestConfigCandidatesMatchExactlyAndDeduplicate();
  TestConfigCallerAndSlotExclusions();
  TestMalformedAssignmentDoesNotConsumeCandidate();
  TestCanonicalSupersedeAndCollision();
  TestConfigCandidateCapacityAndInvalidation();
  TestConfigCandidateTerminalNonResurrection();
  TestCoherentRoleJPreservesConfigCandidateForBootstrap();
  TestCoherentNonzeroPostRoleJAlsoPreservesConfigCandidate();
  TestRepeatedAndCandidateFreeRoleJPreservationAccounting();
  TestRoleJPreservationRequiresEveryCoherenceDiscriminator();
  TestPreservedRoleJCandidateTerminatesExactlyOnce();
  TestCanonicalSupersessionAfterRoleJPreservation();
  TestMalformedRoleJStillConsumesConfigCandidateFailClosed();
  TestRoleJExceptionDoesNotChangeOtherConfigTerminalPaths();
  TestConfigOriginRetireRemovalClosureAndClose();
  TestConfigCloseCensorsLiveGenerationExactlyOnce();
  TestConfigCloseCensorsPendingRetirementExactlyOnce();
  TestActiveConfigRemovalFailsClosedAndCannotResurrect();
  TestRegistryConfigAfterCloseCannotRepopulate();
  TestNonzeroAssignmentConsumesCandidateAsLoss();
  TestConfigGenerationDisagreementTerminatesExactlyOnce();
  TestConfigLossCauseAndWitnessCensus();
  TestLostConfigCandidateStrictTemporalCorrelation();
  TestLostConfigCandidateDistancesAndUnresolvedClose();
  TestLostConfigCandidateCorrelationFailsClosed();
  TestLostConfigCandidateCountersArePrivateAndPointerFree();
}
