#include "allocator_reuse_sidecar_v63.h"

#include <cstdlib>
#include <iostream>

namespace ar = thps8::allocator_reuse_sidecar_v63;

namespace {
constexpr ar::ProducerToken kProducer = 0xA11u;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

ar::CompletedObservation O(std::uintptr_t owner,
                           ar::ProducerToken producer = kProducer) {
  return {.owner = owner, .producer = producer};
}

void TestExactReuseAndFresh() {
  ar::Sidecar sidecar(kProducer);
  Check(sidecar.ObserveFree(O(0x1000)) == ar::FreeDisposition::Recorded,
        "completed free is retained");
  Check(sidecar.ObserveAllocation(O(0x1000)) ==
            ar::AllocationDisposition::ReuseCorrelated,
        "unique later same-address allocation correlates");
  Check(sidecar.ObserveAllocation(O(0x2000)) ==
            ar::AllocationDisposition::Fresh,
        "allocation without a tombstone is explicitly fresh");
  sidecar.Close();
  const auto c = sidecar.Snapshot();
  Check(c.accepted_frees == 1 && c.reuse_correlations == 1 &&
            c.fresh_allocations == 1 && c.outstanding_tombstones == 0 &&
            c.unmatched_frees == 0 && c.closed && c.equations && c.clean,
        "exact/fresh accounting closes cleanly");
}

void TestAllocationBeforeFree() {
  ar::Sidecar sidecar(kProducer);
  Check(sidecar.ObserveAllocation(O(0x3000)) ==
            ar::AllocationDisposition::Fresh,
        "allocation before any free cannot claim reuse");
  Check(sidecar.ObserveFree(O(0x3000)) == ar::FreeDisposition::Recorded,
        "later free remains unmatched, not retroactively correlated");
  sidecar.Close();
  const auto c = sidecar.Snapshot();
  Check(c.fresh_allocations == 1 && c.unmatched_frees == 1 &&
            c.rejected_allocations == 0 && c.equations && !c.clean,
        "allocation-before-free stays fresh and cannot correlate retroactively");
}

void TestDuplicateAndAmbiguous() {
  ar::Sidecar sidecar(kProducer);
  Check(sidecar.ObserveFree(O(0x5000)) == ar::FreeDisposition::Recorded,
        "first free recorded");
  Check(sidecar.ObserveFree(O(0x5000)) ==
            ar::FreeDisposition::DuplicateRecorded,
        "duplicate free retained as ambiguity evidence");
  Check(sidecar.ObserveAllocation(O(0x5000)) ==
            ar::AllocationDisposition::Ambiguous,
        "multiple tombstones cannot correlate");
  Check(sidecar.ObserveAllocation(O(0x6000)) ==
            ar::AllocationDisposition::Fresh,
        "ambiguity remains unconsumed and does not taint unrelated fresh allocation");
  sidecar.Close();
  const auto c = sidecar.Snapshot();
  Check(c.duplicate_frees == 1 && c.ambiguous_allocations == 1 &&
            c.fresh_allocations == 1 && c.outstanding_tombstones == 2 &&
            c.unmatched_frees == 2 &&
            c.equations && !c.clean,
        "duplicate ambiguity is bounded and equation-preserving");
}

void TestCapacity64And65() {
  ar::Sidecar sidecar(kProducer);
  for (std::uint64_t i = 0; i < ar::Sidecar::kTombstoneCapacity; ++i)
    Check(sidecar.ObserveFree(O(0x10000 + i)) ==
              ar::FreeDisposition::Recorded,
          "first 64 tombstones fit");
  Check(sidecar.ObserveFree(O(0x10000)) ==
            ar::FreeDisposition::CapacityLoss,
        "duplicate 65th tombstone fails capacity before duplicate retention");
  const auto c = sidecar.Snapshot();
  Check(c.accepted_frees == 64 && c.rejected_frees == 1 &&
            c.capacity_losses == 1 && c.duplicate_frees == 0 &&
            c.free_rejected_capacity == 1 && c.outstanding_tombstones == 64 &&
            c.equations && !c.clean,
        "capacity accounting is exact");
}

void TestAuthorityCloseAndLate() {
  ar::Sidecar sidecar(kProducer);
  Check(sidecar.ObserveFree(O(0)) == ar::FreeDisposition::Invalid,
        "invalid free rejected in its own partition");
  Check(sidecar.ObserveFree(O(1, 0xBAD)) ==
            ar::FreeDisposition::ProducerMismatch,
        "wrong producer rejected");
  Check(sidecar.ObserveAllocation(O(0)) ==
            ar::AllocationDisposition::Invalid,
        "invalid allocation rejected in its own partition");
  Check(sidecar.ObserveAllocation(O(1, 0xBAD)) ==
            ar::AllocationDisposition::ProducerMismatch,
        "wrong allocation producer rejected in its own partition");
  sidecar.Close();
  sidecar.Close();
  Check(sidecar.ObserveFree(O(1)) == ar::FreeDisposition::Closed &&
            sidecar.ObserveAllocation(O(1)) ==
                ar::AllocationDisposition::Closed,
        "late observations reject after idempotent close");
  const auto c = sidecar.Snapshot();
  Check(c.producer_mismatches == 2 && c.invalid_observations == 2 &&
            c.rejected_closed == 2 && c.late_frees == 1 &&
            c.late_allocations == 1 && c.free_rejected_invalid == 1 &&
            c.free_rejected_producer == 1 &&
            c.allocation_rejected_invalid == 1 &&
            c.allocation_rejected_producer == 1 &&
            c.free_rejected_closed == 1 &&
            c.allocation_rejected_closed == 1 && c.equations && !c.clean,
        "authority and late partitions are exact");
}

void TestRepeatedAddressCycles() {
  ar::Sidecar sidecar(kProducer);
  for (std::uint64_t cycle = 0; cycle < 8; ++cycle) {
    Check(sidecar.ObserveFree(O(0x7777)) ==
              ar::FreeDisposition::Recorded,
          "cycle free records after prior consumption");
    Check(sidecar.ObserveAllocation(O(0x7777)) ==
              ar::AllocationDisposition::ReuseCorrelated,
          "each cycle consumes its unique tombstone once");
  }
  sidecar.Close();
  const auto c = sidecar.Snapshot();
  Check(c.accepted_frees == 8 && c.reuse_correlations == 8 &&
            c.outstanding_tombstones == 0 && c.equations && c.clean,
        "repeated-address cycles remain reusable and clean");
}

void TestTrackedFreshReuseTerminalLineage() {
  ar::Sidecar sidecar(kProducer);
  Check(sidecar.ObserveAllocation(O(0x8800)) ==
            ar::AllocationDisposition::Fresh,
        "first exact allocation opens a fresh active generation");
  Check(sidecar.ObserveFree(O(0x8800)) == ar::FreeDisposition::Recorded,
        "free closes the tracked fresh generation");
  const auto reuse = sidecar.ObserveAllocationWithLineage(O(0x8800));
  Check(reuse.disposition == ar::AllocationDisposition::ReuseCorrelated &&
            reuse.known_lineage_reuse,
        "same-address allocation consumes the fresh-lineage tombstone");
  Check(sidecar.ObserveFree(O(0x8800)) == ar::FreeDisposition::Recorded,
        "terminal free closes the tracked reused generation");
  sidecar.Close();
  const auto c = sidecar.Snapshot();
  Check(c.fresh_allocations == 1 && c.frees_closed_fresh == 1 &&
            c.reuse_correlations == 1 && c.reuse_from_fresh == 1 &&
            c.frees_closed_reused == 1 && c.active_allocations == 0 &&
            c.tombstones_from_reused == 1 && c.tombstones_from_fresh == 0 &&
            c.tombstones_from_unknown == 0 && c.orphan_frees == 0 &&
            c.lineage_equations && c.lineage_clean && c.equations && !c.clean,
        "tracked two-generation lineage is complete while legacy unmatched gate stays false");
}

void TestOrphanReuseCannotAuthorizeGeneration() {
  ar::Sidecar sidecar(kProducer);
  Check(sidecar.ObserveFree(O(0x8810)) == ar::FreeDisposition::Recorded,
        "orphan free remains legacy census evidence");
  const auto reuse = sidecar.ObserveAllocationWithLineage(O(0x8810));
  Check(reuse.disposition == ar::AllocationDisposition::ReuseCorrelated &&
            !reuse.known_lineage_reuse,
        "address correlation from an orphan cannot authorize generation reuse");
}

void TestLineageRejectsOrphansAndActiveCollisions() {
  ar::Sidecar orphan(kProducer);
  Check(orphan.ObserveFree(O(0x9900)) == ar::FreeDisposition::Recorded,
        "unmatched free remains accepted by the legacy census");
  orphan.Close();
  const auto orphaned = orphan.Snapshot();
  Check(orphaned.orphan_frees == 1 &&
            orphaned.tombstones_from_unknown == 1 &&
            orphaned.lineage_equations && !orphaned.lineage_clean,
        "lineage gate rejects an orphan terminal tombstone");

  ar::Sidecar collision(kProducer);
  Check(collision.ObserveAllocation(O(0xAA00)) ==
            ar::AllocationDisposition::Fresh,
        "first active address is accepted");
  Check(collision.ObserveAllocation(O(0xAA00)) ==
            ar::AllocationDisposition::ActiveCollision,
        "second allocation at an already-active address fails closed");
  collision.Close();
  const auto collided = collision.Snapshot();
  Check(collided.active_collisions == 1 &&
            collided.allocation_rejected_active_collision == 1 &&
            collided.rejected_allocations == 1 && collided.equations &&
            collided.lineage_equations && !collided.clean &&
            !collided.lineage_clean,
        "active collision is partitioned and dirties both gates");
}

void TestActiveCapacity64And65() {
  ar::Sidecar sidecar(kProducer);
  for (std::uint64_t i = 0; i < ar::Sidecar::kTombstoneCapacity; ++i)
    Check(sidecar.ObserveAllocation(O(0xB000 + i)) ==
              ar::AllocationDisposition::Fresh,
          "first 64 active allocations fit");
  Check(sidecar.ObserveAllocation(O(0xC000)) ==
            ar::AllocationDisposition::ActiveCapacityLoss,
        "65th active allocation fails bounded");
  sidecar.Close();
  const auto c = sidecar.Snapshot();
  Check(c.active_allocations == 64 && c.active_fresh == 64 &&
            c.active_capacity_losses == 1 && c.capacity_losses == 1 &&
            c.allocation_rejected_active_capacity == 1 && c.equations &&
            c.lineage_equations && !c.clean && !c.lineage_clean,
        "active capacity loss is exact and equation-preserving");
}
}  // namespace

int main() {
  TestExactReuseAndFresh();
  TestAllocationBeforeFree();
  TestDuplicateAndAmbiguous();
  TestCapacity64And65();
  TestAuthorityCloseAndLate();
  TestRepeatedAddressCycles();
  TestTrackedFreshReuseTerminalLineage();
  TestOrphanReuseCannotAuthorizeGeneration();
  TestLineageRejectsOrphansAndActiveCollisions();
  TestActiveCapacity64And65();
  std::cout << "allocator reuse sidecar V63 tests passed\n";
}
