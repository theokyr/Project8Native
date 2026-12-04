#include "viewport_registry_membership_ingress_v59.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
using namespace thps8::viewport_registry_membership_v59;
namespace tuple_v67 = thps8::viewport_registry_generation_tuple_v67;
void Check(bool value, const char *message) {
  if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}

void TestCorrelationSequenceAndCensorPartition() {
  Ingress ingress(77, 70);
  const std::array insertions{InsertionInput{11, 101, 70, true},
                              InsertionInput{12, 102, 70, true}};
  const auto admitted = ingress.AdmitInsertions(insertions);
  Check(admitted.status == AdmissionStatus::Accepted && admitted.count == 2 &&
            admitted.first_event_sequence == 1, "atomic insertion accepted");
  const std::array removals{CollectorRemovalInput{11, 101, 70, true}};
  Check(ingress.AdmitRemovals(removals).status == AdmissionStatus::Accepted,
        "complete exact pair removal accepted");
  ingress.Close(); ingress.Close();
  std::array<PublicEvent, 3> events{};
  Check(ingress.Drain(77, events).count == 3 &&
            events[0].kind == EventKind::Began &&
            events[1].event_sequence == 2 &&
            events[2].kind == EventKind::Removed &&
            events[2].event_sequence == 3,
        "owner FIFO and event sequence exact");
  std::array<PublicEvent, 1> tail{};
  Check(ingress.Drain(77, tail).count == 1 &&
            tail[0].kind == EventKind::TerminalCensored &&
            tail[0].event_sequence == 4, "active lifetime terminal-censored");
  const auto c = ingress.SnapshotCounters();
  Check(c.admitted == 2 && c.removed == 1 && c.terminal_censored == 1 &&
            c.active == 0 && c.events_published == 4 &&
            c.events_drained == 4 && c.events_pending == 0 &&
            c.equations && c.clean, "terminal partitions and equations exact");
}

void TestWrongOwnerDrainIsNonconsumingAndDirty() {
  Ingress ingress(77, 70);
  const std::array insertion{InsertionInput{11, 101, 70, true}};
  Check(ingress.AdmitInsertions(insertion).status == AdmissionStatus::Accepted,
        "wrong-owner fixture admitted");
  std::array<PublicEvent, 1> event{};
  Check(ingress.Drain(9, event).status == DrainStatus::WrongBoundaryOwner &&
            event[0].event_sequence == 0,
        "wrong owner cannot consume or publish output");
  const auto rejected = ingress.SnapshotCounters();
  Check(rejected.wrong_owner_drains == 1 && rejected.events_pending == 1 &&
            rejected.events_drained == 0 && rejected.equations &&
            !rejected.clean,
        "wrong owner is explicit, equation-preserving, and dirty");
  Check(ingress.Drain(77, event).count == 1 &&
            event[0].event_sequence == 1,
        "queued event remains available to boundary owner");
}

void TestAtomicFailuresAndExactPairRestart() {
  Ingress ingress(5, 50);
  const std::array good{InsertionInput{1, 2, 50, true}};
  Check(ingress.AdmitInsertions(good).status == AdmissionStatus::Accepted,
        "initial pair accepted");
  const std::array collision{InsertionInput{3, 2, 50, true},
                             InsertionInput{4, 5, 50, true}};
  Check(ingress.AdmitInsertions(collision).status == AdmissionStatus::Collision &&
            ingress.SnapshotCounters().active == 1,
        "collision rejects whole batch");
  const std::array wrong{CollectorRemovalInput{1, 9, 50, true}};
  Check(ingress.AdmitRemovals(wrong).status == AdmissionStatus::UnknownRemoval &&
            ingress.SnapshotCounters().removed == 0,
        "owner mismatch rejects whole removal batch");
  const std::array exact{CollectorRemovalInput{1, 2, 50, true}};
  Check(ingress.AdmitRemovals(exact).status == AdmissionStatus::Accepted,
        "exact pair closes");
  Check(ingress.AdmitInsertions(good).status == AdmissionStatus::Accepted,
        "closed exact identity starts a fresh generation");
  const std::array active_duplicate{InsertionInput{1, 2, 50, true}};
  Check(ingress.AdmitInsertions(active_duplicate).status ==
            AdmissionStatus::Collision,
        "active exact pair remains a collision");
  const auto c = ingress.SnapshotCounters();
  Check(c.reuse == 0 && c.collisions == 2 && c.unmatched_removals == 1 &&
            c.first_use_admitted == 1 && c.exact_pair_reuse_admitted == 1 &&
            c.insertion_rejected_collision == 3 &&
            c.insertion_rejected_reuse == 0 &&
            c.removal_rejected_unmatched == 1 && !c.clean && c.equations,
        "directional rejection causes partition whole rejected batches");
  std::array<PublicEvent, 4> events{};
  Check(ingress.Drain(5, events).count == 3, "three public events drained");
  Check(events[0].generation == 1 && events[1].generation == 1 &&
            events[2].generation == 2 && events[2].kind == EventKind::Began &&
            events[3].event_sequence == 0,
        "exact restart publishes a fresh monotonic generation");
}

void TestPartialAliasesAndMixedBatchFailClosed() {
  Ingress ingress(5, 50);
  const std::array first{InsertionInput{1, 2, 50, true}};
  const std::array removal{CollectorRemovalInput{1, 2, 50, true}};
  Check(ingress.AdmitInsertions(first).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(removal).status == AdmissionStatus::Accepted,
        "alias fixture establishes tombstone");
  const std::array node_alias{InsertionInput{1, 3, 50, true}};
  const std::array owner_alias{InsertionInput{4, 2, 50, true}};
  Check(ingress.AdmitInsertions(node_alias).status == AdmissionStatus::Reuse &&
            ingress.AdmitInsertions(owner_alias).status == AdmissionStatus::Reuse,
        "either partial identity alias fails closed");
  const std::array mixed{InsertionInput{1, 2, 50, true},
                         InsertionInput{8, 2, 50, true}};
  Check(ingress.AdmitInsertions(mixed).status == AdmissionStatus::Reuse &&
            ingress.SnapshotCounters().active == 0,
        "mixed exact-plus-alias batch preflights atomically");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.first_use_admitted == 1 &&
            counters.exact_pair_reuse_admitted == 0 && counters.reuse == 3 &&
            counters.insertion_rejected_reuse == 4 && counters.equations &&
            !counters.clean,
        "partial aliases remain dirty while restart accounting reconciles");
}

void TestExactRestartAndFreshPairBatchSucceedsAtomically() {
  Ingress ingress(5, 50);
  const std::array first{InsertionInput{1, 2, 50, true}};
  const std::array first_removal{CollectorRemovalInput{1, 2, 50, true}};
  std::array<PublicEvent, 4> events{};
  Check(ingress.AdmitInsertions(first).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(first_removal).status ==
                AdmissionStatus::Accepted &&
            ingress.Drain(5, events).count == 2,
        "mixed-success fixture establishes and drains one tombstone");
  const std::array mixed{InsertionInput{1, 2, 50, true},
                         InsertionInput{8, 9, 50, true}};
  Check(ingress.AdmitInsertions(mixed).status == AdmissionStatus::Accepted,
        "exact restart and fresh pair commit in one insertion batch");
  const std::array removals{CollectorRemovalInput{1, 2, 50, true},
                            CollectorRemovalInput{8, 9, 50, true}};
  Check(ingress.AdmitRemovals(removals).status == AdmissionStatus::Accepted &&
            ingress.Drain(5, events).count == 4,
        "mixed generation batch closes both pairs exactly");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.admitted == 3 && counters.first_use_admitted == 2 &&
            counters.exact_pair_reuse_admitted == 1 && counters.removed == 3 &&
            counters.active == 0 && counters.rejected_insertions == 0 &&
            counters.rejected_removals == 0 && counters.equations &&
            counters.clean,
        "mixed exact-restart and fresh-pair accounting stays clean");
}

void TestRepeatedExactCyclesDeduplicateHistoryAndCloseCensors() {
  Ingress ingress(5, 50);
  const std::array insertion{InsertionInput{1, 2, 50, true}};
  const std::array removal{CollectorRemovalInput{1, 2, 50, true}};
  std::array<PublicEvent, 2> drained{};
  for (std::size_t cycle = 0; cycle < 80; ++cycle) {
    Check(ingress.AdmitInsertions(insertion).status == AdmissionStatus::Accepted,
          "repeated exact insertion accepted");
    Check(ingress.AdmitRemovals(removal).status == AdmissionStatus::Accepted,
          "repeated exact removal accepted without history growth");
    Check(ingress.Drain(5, drained).count == 2,
          "repeated cycle drains its two lifecycle events");
  }
  Check(ingress.AdmitInsertions(insertion).status == AdmissionStatus::Accepted,
        "exact pair can restart once more before close");
  ingress.Close();
  Check(ingress.Drain(5, drained).count == 2 &&
            drained[0].generation == 81 &&
            drained[1].kind == EventKind::TerminalCensored &&
            drained[1].generation == 81,
        "close censors the latest exact-pair generation");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.admitted == 81 && counters.first_use_admitted == 1 &&
            counters.exact_pair_reuse_admitted == 80 &&
            counters.removed == 80 && counters.terminal_censored == 1 &&
            counters.tombstone_capacity_loss == 0 && counters.equations &&
            counters.clean,
        "repeated exact cycles retain one unique tombstone and stay clean");
}

void TestUniqueHistoryCapacityOnlyChargesNewPairs() {
  Ingress ingress(5, 50);
  std::array<PublicEvent, 2> drained{};
  for (std::size_t i = 0; i < Ingress::kTombstoneCapacity; ++i) {
    const std::array insertion{InsertionInput{100 + i, 1000 + i, 50, true}};
    const std::array removal{CollectorRemovalInput{100 + i, 1000 + i, 50, true}};
    Check(ingress.AdmitInsertions(insertion).status == AdmissionStatus::Accepted &&
              ingress.AdmitRemovals(removal).status == AdmissionStatus::Accepted &&
              ingress.Drain(5, drained).count == 2,
          "unique history fixture fills exactly");
  }
  const std::array exact{InsertionInput{100, 1000, 50, true}};
  const std::array exact_removal{CollectorRemovalInput{100, 1000, 50, true}};
  Check(ingress.AdmitInsertions(exact).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(exact_removal).status == AdmissionStatus::Accepted,
        "full unique history still permits exact restart and removal");
  const std::array fresh{InsertionInput{999, 9999, 50, true}};
  const std::array fresh_removal{CollectorRemovalInput{999, 9999, 50, true}};
  Check(ingress.AdmitInsertions(fresh).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(fresh_removal).status ==
                AdmissionStatus::CapacityLoss &&
            ingress.SnapshotCounters().active == 1,
        "new unique tombstone capacity failure is atomic");
}

void TestFixedCapacityAtomicity() {
  Ingress ingress(1, 10);
  std::array<InsertionInput, Ingress::kActiveCapacity> full{};
  for (std::size_t i = 0; i < full.size(); ++i)
    full[i] = {100 + i, 1000 + i, 10, true};
  Check(ingress.AdmitInsertions(full).count == full.size(), "active cap fills");
  const std::array extra{InsertionInput{999, 9999, 10, true}};
  Check(ingress.AdmitInsertions(extra).status == AdmissionStatus::CapacityLoss &&
            ingress.SnapshotCounters().active == full.size(),
        "capacity failure has no partial mutation");
}

void TestProducerOwnershipAndClosePreflight() {
  Ingress mismatch(1, 10);
  const std::array bad_insert{InsertionInput{1, 2, 11, true}};
  Check(mismatch.AdmitInsertions(bad_insert).status == AdmissionStatus::Invalid,
        "wrong insertion producer rejected");
  const std::array good_insert{InsertionInput{1, 2, 10, true}};
  Check(mismatch.AdmitInsertions(good_insert).status == AdmissionStatus::Accepted,
        "expected insertion producer accepted");
  const std::array bad_remove{CollectorRemovalInput{1, 2, 11, true}};
  Check(mismatch.AdmitRemovals(bad_remove).status == AdmissionStatus::Invalid,
        "wrong removal producer rejected");
  const auto mismatches = mismatch.SnapshotCounters();
  Check(mismatches.insertion_producer_mismatches == 1 &&
            mismatches.removal_producer_mismatches == 1 &&
            mismatches.rejected_insertions == 1 &&
            mismatches.rejected_removals == 1 &&
            mismatches.insertion_rejected_producer == 1 &&
            mismatches.removal_rejected_producer == 1 && mismatches.equations &&
            !mismatches.clean, "producer rejection reconciles exactly");

  Ingress saturated(1, 10);
  std::array<InsertionInput, Ingress::kActiveCapacity> first{};
  std::array<CollectorRemovalInput, Ingress::kActiveCapacity> removals{};
  std::array<InsertionInput, Ingress::kActiveCapacity> second{};
  for (std::size_t i = 0; i < first.size(); ++i) {
    first[i] = {100 + i, 1000 + i, 10, true};
    removals[i] = {100 + i, 1000 + i, 10, true};
    second[i] = {10000 + i, 20000 + i, 10, true};
  }
  Check(saturated.AdmitInsertions(first).count == first.size() &&
            saturated.AdmitRemovals(removals).count == removals.size() &&
            saturated.AdmitInsertions(second).count == second.size(),
        "event queue saturated with active suffix");
  saturated.Close();
  const auto closed = saturated.SnapshotCounters();
  Check(closed.closed && closed.active == second.size() &&
            closed.terminal_censored == 0 &&
            closed.event_capacity_loss == second.size() &&
            closed.events_published == closed.admitted + closed.removed &&
            closed.equations && !closed.clean,
        "close capacity failure retains active state without partial censor");
}

void TestOversizedRemovalHasDistinctDiagnosticDisposition() {
  Ingress ingress(1, 10);
  std::array<CollectorRemovalInput, Ingress::kActiveCapacity + 1> oversized{};
  for (std::size_t i = 0; i < oversized.size(); ++i)
    oversized[i] = {100 + i, 1000 + i, 10, true};
  Check(ingress.AdmitRemovals(oversized).status ==
            AdmissionStatus::CapacityLoss,
        "oversized removal remains the same admission decision");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.rejected_removals == oversized.size() &&
            counters.removal_rejected_batch_capacity == oversized.size() &&
            counters.removal_rejected_unmatched == 0 &&
            counters.unmatched_removals == oversized.size() && counters.equations,
        "oversized removal is distinct in exact diagnostics while legacy aggregate remains");
}

void TestV62RelationCensusIsDiagnosticOnly() {
  Ingress ingress(5, 50);
  const std::array first{InsertionInput{1, 2, 50, true, 7, true}};
  const std::array removed{CollectorRemovalInput{1, 2, 50, true, 7, true}};
  Check(ingress.AdmitInsertions(first).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(removed).status == AdmissionStatus::Accepted,
        "V62 fixture establishes a relation-bearing tombstone");
  const std::array alias{InsertionInput{1, 3, 50, true, 9, true}};
  Check(ingress.AdmitInsertions(alias).status == AdmissionStatus::Reuse,
        "singleton node-only alias remains rejected by V61 policy");
  const auto before = ingress.SnapshotCounters();
  const std::array key_only{CollectorRemovalInput{8, 9, 50, true, 9, true}};
  Check(ingress.AdmitRemovals(key_only).status == AdmissionStatus::UnknownRemoval,
        "relation-only removal remains unmatched");
  auto census = ingress.SnapshotRelationCensus();
  Check(census.key_only_matches == 1 &&
            census.unique_exact_triple_correlations == 0 &&
            census.unresolved_rejected_entries == 1,
        "key-only evidence cannot consume a rejected identity");
  const std::array exact{CollectorRemovalInput{1, 3, 50, true, 9, true}};
  Check(ingress.AdmitRemovals(exact).status == AdmissionStatus::UnknownRemoval,
        "exact diagnostic correlation does not alter V61 removal admission");
  census = ingress.SnapshotRelationCensus();
  const auto after = ingress.SnapshotCounters();
  Check(census.orientations[static_cast<std::size_t>(
                TombstoneOrientation::NodeOnly)] == 1 &&
            census.unique_exact_triple_correlations == 1 &&
            census.unresolved_rejected_entries == 0 && census.equations &&
            before.admitted == after.admitted && before.removed == after.removed,
        "unique exact triple consumes only the private diagnostic ledger");
}

void TestV62RelationCensusAmbiguityCapacityInvalidAndShutdown() {
  Ingress ingress(5, 50);
  const std::array first{InsertionInput{1, 2, 50, true, 7, true}};
  const std::array removed{CollectorRemovalInput{1, 2, 50, true, 7, true}};
  Check(ingress.AdmitInsertions(first).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(removed).status == AdmissionStatus::Accepted,
        "V62 stress fixture establishes one tombstone");
  const std::array owner_alias{InsertionInput{3, 2, 50, true, 8, true}};
  Check(ingress.AdmitInsertions(owner_alias).status == AdmissionStatus::Reuse,
        "owner-only orientation is classified without admission");
  const std::array invalid_alias{InsertionInput{1, 4, 50, true, 0, false}};
  Check(ingress.AdmitInsertions(invalid_alias).status == AdmissionStatus::Reuse,
        "relation-invalid partial alias preserves V61 rejection");
  const std::array duplicate_alias{InsertionInput{1, 5, 50, true, 9, true}};
  Check(ingress.AdmitInsertions(duplicate_alias).status == AdmissionStatus::Reuse &&
            ingress.AdmitInsertions(duplicate_alias).status == AdmissionStatus::Reuse,
        "duplicate rejected triples are retained for ambiguity detection");
  const std::array ambiguous_removal{
      CollectorRemovalInput{1, 5, 50, true, 9, true}};
  Check(ingress.AdmitRemovals(ambiguous_removal).status ==
            AdmissionStatus::UnknownRemoval,
        "ambiguous diagnostic triple remains a V61 unmatched removal");
  for (std::size_t i = 0; i < Ingress::kRejectedEntryCapacity; ++i) {
    const std::array alias{
        InsertionInput{1, 100 + i, 50, true, 1000u +
            static_cast<std::uint32_t>(i), true}};
    Check(ingress.AdmitInsertions(alias).status == AdmissionStatus::Reuse,
          "capacity stress alias remains rejected");
  }
  ingress.Close();
  const auto census = ingress.SnapshotRelationCensus();
  Check(census.orientations[static_cast<std::size_t>(
                TombstoneOrientation::OwnerOnly)] == 1 &&
            census.insertion_relation_invalid == 1 &&
            census.ambiguous_exact_triple_correlations == 1 &&
            census.rejected_entry_capacity_loss > 0 && census.closed &&
            census.unresolved_rejected_entries > 0 && census.equations &&
            !census.clean,
        "V62 capacity, invalidity, ambiguity, and terminal unresolved accounting reconcile");
}

void TestV62ExhaustiveOrientationClassifier() {
  const std::array<PrivatePairView, 0> empty{};
  const std::array exact{PrivatePairView{1, 2}};
  const std::array node{PrivatePairView{1, 8}};
  const std::array owner{PrivatePairView{9, 2}};
  const std::array exact_partial{PrivatePairView{1, 2},
                                 PrivatePairView{1, 8}};
  const std::array split{PrivatePairView{1, 8}, PrivatePairView{9, 2}};
  const std::array ambiguous{PrivatePairView{1, 8},
                             PrivatePairView{1, 9}};
  Check(ClassifyTombstoneOrientation(empty, 1, 2) ==
            TombstoneOrientation::Neither &&
            ClassifyTombstoneOrientation(exact, 1, 2) ==
                TombstoneOrientation::ExactOnly &&
            ClassifyTombstoneOrientation(node, 1, 2) ==
                TombstoneOrientation::NodeOnly &&
            ClassifyTombstoneOrientation(owner, 1, 2) ==
                TombstoneOrientation::OwnerOnly &&
            ClassifyTombstoneOrientation(exact_partial, 1, 2) ==
                TombstoneOrientation::ExactPlusPartial &&
            ClassifyTombstoneOrientation(split, 1, 2) ==
                TombstoneOrientation::SplitPartial &&
            ClassifyTombstoneOrientation(ambiguous, 1, 2) ==
                TombstoneOrientation::AmbiguousPartial,
        "V62 classifier exhaustively scans exact, partial, split, and ambiguous history");
}

void TestAllocatorOwnerRestartAuthorizationIsNarrowAndOneShot() {
  Ingress ingress(5, 50);
  const std::array first{InsertionInput{1, 2, 50, true}};
  const std::array first_removal{CollectorRemovalInput{1, 2, 50, true}};
  Check(ingress.AdmitInsertions(first).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(first_removal).status ==
                AdmissionStatus::Accepted,
        "allocator restart fixture establishes first tombstone");

  const std::array owner_without_auth{InsertionInput{3, 2, 50, true}};
  Check(ingress.AdmitInsertions(owner_without_auth).status ==
            AdmissionStatus::Reuse,
        "owner-only restart requires explicit authorization");
  const std::array owner_with_auth{
      InsertionInput{3, 2, 50, true, 0, false, true}};
  Check(ingress.AdmitInsertions(owner_with_auth).status ==
            AdmissionStatus::Accepted,
        "authorized singleton owner-only restart is admitted");
  const std::array second_removal{CollectorRemovalInput{3, 2, 50, true}};
  Check(ingress.AdmitRemovals(second_removal).status ==
            AdmissionStatus::Accepted,
        "authorized owner restart closes without consuming old tombstone");

  const std::array third_generation{
      InsertionInput{4, 2, 50, true, 0, false, true}};
  Check(ingress.AdmitInsertions(third_generation).status ==
            AdmissionStatus::Reuse,
        "third owner generation is ambiguous and fails closed");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.admitted == 2 && counters.first_use_admitted == 1 &&
            counters.exact_pair_reuse_admitted == 0 &&
            counters.allocator_owner_restart_admitted == 1 &&
            counters.rejected_insertions == 2 && counters.equations,
        "owner restart has a distinct admission partition");
}

void TestAllocatorOwnerRestartAuthorizationRejectsOtherShapes() {
  Ingress ingress(5, 50);
  const std::array first{InsertionInput{1, 2, 50, true}};
  const std::array first_removal{CollectorRemovalInput{1, 2, 50, true}};
  Check(ingress.AdmitInsertions(first).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(first_removal).status ==
                AdmissionStatus::Accepted,
        "authorization shape fixture establishes tombstone");

  const std::array node_only{
      InsertionInput{1, 3, 50, true, 0, false, true}};
  Check(ingress.AdmitInsertions(node_only).status == AdmissionStatus::Reuse,
        "authorization cannot admit node-only restart");

  const std::array unknown{
      InsertionInput{8, 9, 50, true, 0, false, true}};
  Check(ingress.AdmitInsertions(unknown).status == AdmissionStatus::Reuse,
        "authorization with no owner tombstone fails closed");

  const std::array second{InsertionInput{8, 9, 50, true}};
  const std::array second_removal{CollectorRemovalInput{8, 9, 50, true}};
  Check(ingress.AdmitInsertions(second).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(second_removal).status ==
                AdmissionStatus::Accepted,
        "ordinary first-use fixture establishes second tombstone");

  const std::array multi{
      InsertionInput{4, 2, 50, true, 0, false, true},
      InsertionInput{10, 11, 50, true, 0, false, true}};
  Check(ingress.AdmitInsertions(multi).status == AdmissionStatus::Reuse,
        "authorization cannot admit owner-only member of a batch");

  const std::array split_partial{
      InsertionInput{1, 9, 50, true, 0, false, true}};
  Check(ingress.AdmitInsertions(split_partial).status ==
            AdmissionStatus::Reuse,
        "authorization cannot admit another partial orientation");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.allocator_owner_restart_admitted == 0 &&
            counters.first_use_admitted == 2 &&
            counters.exact_pair_reuse_admitted == 0 && counters.equations,
        "rejected authorization shapes do not enter restart partition");
}

tuple_v67::OpaqueDescriptorTuple TupleForZeroMask(std::uint8_t mask) {
  return {.word_0c = (mask & 1) ? 0u : 10u,
          .word_10 = (mask & 2) ? 0u : 20u,
          .word_14 = (mask & 4) ? 0u : 30u};
}

tuple_v67::OpaqueDescriptorTuple TupleForEqualityMask(
    const tuple_v67::OpaqueDescriptorTuple &right, std::uint8_t mask) {
  return {.word_0c = (mask & 1) ? right.word_0c : right.word_0c + 1,
          .word_10 = (mask & 2) ? right.word_10 : right.word_10 + 1,
          .word_14 = (mask & 4) ? right.word_14 : right.word_14 + 1};
}

void TestV67AllInsertionRemovalMasksAndEquations() {
  Ingress ingress(5, 50);
  for (std::uint8_t mask = 0; mask < 8; ++mask) {
    const auto collector_tuple = TupleForZeroMask(mask);
    const auto producer_tuple = TupleForEqualityMask(collector_tuple, mask);
    const std::array insertion{InsertionInput{
        .node = static_cast<PrivateNodeToken>(100 + mask),
        .owner = static_cast<PrivateOwnerToken>(1000 + mask),
        .producer = 50, .complete = true,
        .generation_tuple = producer_tuple,
        .tuple_status = tuple_v67::ProducerTupleStatus::Complete}};
    const std::array removal{CollectorRemovalInput{
        .node = static_cast<PrivateNodeToken>(100 + mask),
        .owner = static_cast<PrivateOwnerToken>(1000 + mask),
        .producer = 50, .envelope_complete = true,
        .generation_tuple = collector_tuple,
        .tuple_status = tuple_v67::CollectorTupleStatus::Complete}};
    Check(ingress.AdmitInsertions(insertion).status == AdmissionStatus::Accepted &&
              ingress.AdmitRemovals(removal).status == AdmissionStatus::Accepted,
          "V67 exhaustive mask generation accepted");
  }
  ingress.Close();
  const auto census = ingress.SnapshotGenerationTupleCensus();
  for (std::size_t mask = 0; mask < 8; ++mask) {
    Check(census.insertion_zero_masks[mask] == 1,
          "every insertion zero mask has one observation");
    Check(census.removal_equality_masks[mask] == 1,
          "every within-generation equality mask has one observation");
    Check(census.removal_zero_masks[mask] == 1,
          "every removal zero mask has one observation");
  }
  Check(census.insertion_complete == 8 && census.removal_complete == 8 &&
            census.insertion_incomplete == 0 && census.removal_incomplete == 0 &&
            census.equations && !census.clean,
        "V67 exhaustive masks reconcile and unequal generations are diagnostic dirty");
}

void TestV67RestartMasksIncompleteAndThirdGeneration() {
  for (std::uint8_t mask = 0; mask < 8; ++mask) {
    Ingress ingress(5, 50);
    const auto first_tuple = TupleForZeroMask(0);
    const auto second_tuple = TupleForEqualityMask(first_tuple, mask);
    const std::array first{InsertionInput{
        .node = 1, .owner = 2, .producer = 50, .complete = true,
        .generation_tuple = first_tuple,
        .tuple_status = tuple_v67::ProducerTupleStatus::Complete}};
    const std::array remove_first{CollectorRemovalInput{
        .node = 1, .owner = 2, .producer = 50, .envelope_complete = true,
        .generation_tuple = first_tuple,
        .tuple_status = tuple_v67::CollectorTupleStatus::Complete}};
    const std::array restart{InsertionInput{
        .node = 3, .owner = 2, .producer = 50, .complete = true,
        .allocator_owner_restart_authorized = true,
        .generation_tuple = second_tuple,
        .tuple_status = tuple_v67::ProducerTupleStatus::Complete}};
    const std::array remove_restart{CollectorRemovalInput{
        .node = 3, .owner = 2, .producer = 50, .envelope_complete = true,
        .generation_tuple = second_tuple,
        .tuple_status = tuple_v67::CollectorTupleStatus::Complete}};
    Check(ingress.AdmitInsertions(first).status == AdmissionStatus::Accepted &&
              ingress.AdmitRemovals(remove_first).status == AdmissionStatus::Accepted &&
              ingress.AdmitInsertions(restart).status == AdmissionStatus::Accepted &&
              ingress.AdmitRemovals(remove_restart).status == AdmissionStatus::Accepted,
          "V67 owner restart mask fixture accepted");
    const std::array third{InsertionInput{
        .node = 4, .owner = 2, .producer = 50, .complete = true,
        .allocator_owner_restart_authorized = true,
        .generation_tuple = first_tuple,
        .tuple_status = tuple_v67::ProducerTupleStatus::Complete}};
    Check(ingress.AdmitInsertions(third).status == AdmissionStatus::Reuse,
          "V67 tuple cannot authorize ambiguous third generation");
    const auto census = ingress.SnapshotGenerationTupleCensus();
    Check(census.allocator_owner_restart_equality_masks[mask] == 1 &&
              census.allocator_owner_restart_incomplete == 0 && census.equations,
          "V67 owner restart equality mask reconciles");
  }

  Ingress incomplete(5, 50);
  const std::array first{InsertionInput{.node = 1, .owner = 2, .producer = 50,
      .complete = true}};
  const std::array remove_first{CollectorRemovalInput{.node = 1, .owner = 2,
      .producer = 50, .envelope_complete = true}};
  const std::array restart{InsertionInput{.node = 3, .owner = 2, .producer = 50,
      .complete = true, .allocator_owner_restart_authorized = true}};
  const std::array remove_restart{CollectorRemovalInput{.node = 3, .owner = 2,
      .producer = 50, .envelope_complete = true}};
  Check(incomplete.AdmitInsertions(first).status == AdmissionStatus::Accepted &&
            incomplete.AdmitRemovals(remove_first).status == AdmissionStatus::Accepted &&
            incomplete.AdmitInsertions(restart).status == AdmissionStatus::Accepted &&
            incomplete.AdmitRemovals(remove_restart).status == AdmissionStatus::Accepted,
        "V67 incomplete tuple statuses do not influence lifecycle admission");
  incomplete.Close();
  const auto census = incomplete.SnapshotGenerationTupleCensus();
  Check(census.insertion_incomplete == 2 && census.removal_incomplete == 2 &&
            census.allocator_owner_restart_incomplete == 1 && census.equations &&
            !census.clean,
        "V67 incomplete partitions reconcile without identity exposure");
}

void TestV67TupleNonInfluenceOnRejectedTransactions() {
  Ingress ingress(5, 50);
  const auto tuple = TupleForZeroMask(7);
  const std::array first{InsertionInput{.node = 1, .owner = 2, .producer = 50,
      .complete = true, .generation_tuple = tuple,
      .tuple_status = tuple_v67::ProducerTupleStatus::Complete}};
  const std::array removal{CollectorRemovalInput{.node = 1, .owner = 2,
      .producer = 50, .envelope_complete = true, .generation_tuple = tuple,
      .tuple_status = tuple_v67::CollectorTupleStatus::Complete}};
  Check(ingress.AdmitInsertions(first).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(removal).status == AdmissionStatus::Accepted,
        "V67 noninfluence fixture established");
  const auto before = ingress.SnapshotGenerationTupleCensus();
  const std::array node_only{InsertionInput{.node = 1, .owner = 9,
      .producer = 50, .complete = true, .generation_tuple = tuple,
      .tuple_status = tuple_v67::ProducerTupleStatus::Complete}};
  const std::array owner_only{InsertionInput{.node = 9, .owner = 2,
      .producer = 50, .complete = true, .generation_tuple = tuple,
      .tuple_status = tuple_v67::ProducerTupleStatus::Complete}};
  const std::array invalid{InsertionInput{.node = 8, .owner = 8,
      .producer = 51, .complete = true, .generation_tuple = tuple,
      .tuple_status = tuple_v67::ProducerTupleStatus::Complete}};
  Check(ingress.AdmitInsertions(node_only).status == AdmissionStatus::Reuse &&
            ingress.AdmitInsertions(owner_only).status == AdmissionStatus::Reuse &&
            ingress.AdmitInsertions(invalid).status == AdmissionStatus::Invalid,
        "V67 tuples do not change rejection orientations or producer checks");
  const auto after = ingress.SnapshotGenerationTupleCensus();
  Check(after.insertion_complete == before.insertion_complete &&
            after.insertion_incomplete == before.insertion_incomplete &&
            after.equations,
        "rejected tuple inputs never enter V67 accepted census");
}

void TestV67CleanCapacityAndSnapshotTamperInvariants() {
  const auto tuple = TupleForZeroMask(3);
  Ingress clean(5, 50);
  const std::array insertion{InsertionInput{.node = 1, .owner = 2,
      .producer = 50, .complete = true, .generation_tuple = tuple,
      .tuple_status = tuple_v67::ProducerTupleStatus::Complete}};
  const std::array removal{CollectorRemovalInput{.node = 1, .owner = 2,
      .producer = 50, .envelope_complete = true, .generation_tuple = tuple,
      .tuple_status = tuple_v67::CollectorTupleStatus::Complete}};
  Check(clean.AdmitInsertions(insertion).status == AdmissionStatus::Accepted &&
            clean.AdmitRemovals(removal).status == AdmissionStatus::Accepted,
        "V67 clean fixture closes one equal generation");
  clean.Close();
  auto copy = clean.SnapshotGenerationTupleCensus();
  Check(copy.closed && copy.equations && copy.clean &&
            copy.removal_equality_masks[7] == 1,
        "V67 clean requires closed fully equal complete lifecycle");
  copy.removal_equality_masks[7] = 999;
  copy.equations = false;
  const auto untampered = clean.SnapshotGenerationTupleCensus();
  Check(untampered.removal_equality_masks[7] == 1 && untampered.equations,
        "V67 pointer-free census snapshot tampering cannot mutate ingress");

  Ingress capacity(5, 50);
  std::array<InsertionInput, Ingress::kActiveCapacity + 1> oversized{};
  for (std::size_t i = 0; i < oversized.size(); ++i) {
    oversized[i] = {.node = 100 + i, .owner = 1000 + i,
                    .producer = 50, .complete = true,
                    .generation_tuple = tuple,
                    .tuple_status = tuple_v67::ProducerTupleStatus::Complete};
  }
  Check(capacity.AdmitInsertions(oversized).status ==
            AdmissionStatus::CapacityLoss,
        "V67 oversized accepted-candidate batch still follows V59 capacity result");
  const auto rejected = capacity.SnapshotGenerationTupleCensus();
  Check(rejected.insertion_complete == 0 && rejected.insertion_incomplete == 0 &&
            rejected.equations,
        "V67 capacity rejection contributes no diagnostic tuple classification");
}

void TestV68AcceptedStatusDisaggregation() {
  using tuple_v67::CollectorTupleStatus;
  using tuple_v67::ProducerTupleStatus;
  Ingress ingress(5, 50);
  PrivateNodeToken next_node = 100;
  PrivateOwnerToken next_owner = 1000;
  const auto tuple = TupleForZeroMask(0);
  const auto admit_and_remove = [&](ProducerTupleStatus producer_status,
                                    CollectorTupleStatus collector_status) {
    const auto node = next_node++;
    const auto owner = next_owner++;
    const std::array insertion{InsertionInput{
        .node = node, .owner = owner, .producer = 50, .complete = true,
        .generation_tuple = tuple, .tuple_status = producer_status}};
    const std::array removal{CollectorRemovalInput{
        .node = node, .owner = owner, .producer = 50,
        .envelope_complete = true, .generation_tuple = tuple,
        .tuple_status = collector_status}};
    Check(ingress.AdmitInsertions(insertion).status == AdmissionStatus::Accepted &&
              ingress.AdmitRemovals(removal).status == AdmissionStatus::Accepted,
          "V68 status fixture remains admission-neutral");
  };

  for (std::size_t i = 0;
       i < static_cast<std::size_t>(ProducerTupleStatus::Count); ++i) {
    admit_and_remove(static_cast<ProducerTupleStatus>(i),
                     CollectorTupleStatus::Changed);
  }
  for (std::size_t i = 0;
       i < static_cast<std::size_t>(CollectorTupleStatus::Count); ++i) {
    if (i == static_cast<std::size_t>(CollectorTupleStatus::Changed)) continue;
    admit_and_remove(ProducerTupleStatus::Complete,
                     static_cast<CollectorTupleStatus>(i));
  }
  admit_and_remove(static_cast<ProducerTupleStatus>(99),
                   static_cast<CollectorTupleStatus>(99));
  admit_and_remove(ProducerTupleStatus::Complete,
                   static_cast<CollectorTupleStatus>(99));

  const auto census = ingress.SnapshotGenerationTupleCensus();
  for (std::size_t i = 0;
       i < static_cast<std::size_t>(ProducerTupleStatus::Count); ++i) {
    const auto expected =
        i == static_cast<std::size_t>(ProducerTupleStatus::Complete) ? 6u : 1u;
    Check(census.insertion_producer_statuses[i] == expected &&
              census.removal_producer_statuses[i] == expected,
          "V68 partitions every valid producer status at both boundaries");
  }
  for (const auto count : census.removal_collector_statuses)
    Check(count == 1, "V68 partitions every collector status after complete producer");
  Check(census.insertion_producer_status_invalid == 1 &&
            census.removal_producer_status_invalid == 1 &&
            census.removal_collector_status_invalid == 1,
        "V68 invalid enum values are isolated without affecting admission");
  Check(census.insertion_complete == 6 && census.insertion_incomplete == 6 &&
            census.removal_complete == 1 && census.removal_incomplete == 11,
        "V68 status buckets bind exactly to legacy V67 partitions");
  Check(census.status_equations && !census.status_valid,
        "V68 equations reconcile while invalid status validity fails closed");
  Check(census.equations && !census.clean,
        "invalid V68 status does not alter legacy V67 equation semantics");
}

void TestV68RejectedTransactionsAndProducerPrecedence() {
  using tuple_v67::CollectorTupleStatus;
  using tuple_v67::ProducerTupleStatus;
  Ingress ingress(5, 50);
  const std::array rejected{InsertionInput{
      .node = 1, .owner = 2, .producer = 51, .complete = true,
      .tuple_status = ProducerTupleStatus::DescriptorReadFailed}};
  Check(ingress.AdmitInsertions(rejected).status == AdmissionStatus::Invalid,
        "V68 rejected insertion fixture rejected transactionally");
  auto census = ingress.SnapshotGenerationTupleCensus();
  Check(census.insertion_producer_statuses[2] == 0 && census.status_equations,
        "V68 rejected insertion contributes no status census");

  const std::array insertion{InsertionInput{
      .node = 3, .owner = 4, .producer = 50, .complete = true,
      .tuple_status = ProducerTupleStatus::Unstable}};
  const std::array removal{CollectorRemovalInput{
      .node = 3, .owner = 4, .producer = 50, .envelope_complete = true,
      .tuple_status = static_cast<CollectorTupleStatus>(99)}};
  Check(ingress.AdmitInsertions(insertion).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(removal).status == AdmissionStatus::Accepted,
        "V68 producer-incomplete fixture accepted");
  census = ingress.SnapshotGenerationTupleCensus();
  Check(census.removal_producer_statuses[4] == 1 &&
            census.removal_collector_status_invalid == 0 &&
            census.removal_incomplete == 1 && census.status_valid,
        "V68 retained producer incompleteness takes precedence over collector status");
}

void TestV68StatusEquationOverflowFailsClosed() {
  const auto maximum = std::numeric_limits<std::uint64_t>::max();
  GenerationTupleCensusCounters census{};
  census.insertion_producer_statuses[0] = maximum;
  census.insertion_producer_statuses[1] = 1;
  Check(!EvaluateGenerationTupleStatusEquations(census, 0, 0),
        "V68 insertion status accumulation overflow fails closed");

  census = {};
  census.removal_producer_statuses[0] = maximum;
  census.removal_producer_statuses[1] = 1;
  Check(!EvaluateGenerationTupleStatusEquations(census, 0, 0),
        "V68 removal producer accumulation overflow fails closed");

  census = {};
  census.removal_collector_statuses[0] = maximum;
  census.removal_collector_statuses[1] = 1;
  Check(!EvaluateGenerationTupleStatusEquations(census, 0, 0),
        "V68 collector accumulation overflow fails closed");

  census = {};
  census.insertion_producer_statuses[0] = maximum;
  census.insertion_producer_status_invalid = 1;
  census.insertion_incomplete = maximum;
  Check(!EvaluateGenerationTupleStatusEquations(census, 0, 0),
        "V68 status total plus invalid overflow fails closed");

  census = {};
  census.insertion_producer_statuses[1] = maximum;
  census.insertion_complete = maximum;
  census.insertion_incomplete = 1;
  Check(!EvaluateGenerationTupleStatusEquations(census, maximum, 0),
        "V68 insertion complete plus incomplete binding overflow fails closed");

  census = {};
  census.removal_producer_statuses[1] = maximum;
  census.removal_collector_statuses[1] = maximum;
  census.removal_complete = maximum;
  census.removal_incomplete = 1;
  Check(!EvaluateGenerationTupleStatusEquations(census, 0, maximum),
        "V68 removal complete plus incomplete binding overflow fails closed");
}
}  // namespace

int main() {
  TestCorrelationSequenceAndCensorPartition();
  TestWrongOwnerDrainIsNonconsumingAndDirty();
  TestAtomicFailuresAndExactPairRestart();
  TestPartialAliasesAndMixedBatchFailClosed();
  TestExactRestartAndFreshPairBatchSucceedsAtomically();
  TestRepeatedExactCyclesDeduplicateHistoryAndCloseCensors();
  TestUniqueHistoryCapacityOnlyChargesNewPairs();
  TestFixedCapacityAtomicity();
  TestProducerOwnershipAndClosePreflight();
  TestOversizedRemovalHasDistinctDiagnosticDisposition();
  TestV62RelationCensusIsDiagnosticOnly();
  TestV62RelationCensusAmbiguityCapacityInvalidAndShutdown();
  TestV62ExhaustiveOrientationClassifier();
  TestAllocatorOwnerRestartAuthorizationIsNarrowAndOneShot();
  TestAllocatorOwnerRestartAuthorizationRejectsOtherShapes();
  TestV67AllInsertionRemovalMasksAndEquations();
  TestV67RestartMasksIncompleteAndThirdGeneration();
  TestV67TupleNonInfluenceOnRejectedTransactions();
  TestV67CleanCapacityAndSnapshotTamperInvariants();
  TestV68AcceptedStatusDisaggregation();
  TestV68RejectedTransactionsAndProducerPrecedence();
  TestV68StatusEquationOverflowFailsClosed();
}
