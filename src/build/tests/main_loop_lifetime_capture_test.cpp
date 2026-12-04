#include "main_loop_lifetime_capture.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {
using namespace thps8::main_loop_lifetime;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void TestMatchedActiveReentryAndOrphan() {
  (void)ResetCapture();
  Check(MainLoopEnter(CallerClass::ExpectedOwner,
                      OwnerRelation::BoundaryOwner) == EventStatus::Accepted,
        "expected owner entry is accepted");
  Check(MainLoopEnter(CallerClass::Other, OwnerRelation::AuxiliaryGuest) ==
            EventStatus::Reentered,
        "reentry is visible and rejected");
  auto snapshot = SnapshotCapture();
  Check(snapshot.entries == 1 && snapshot.active && snapshot.reentries == 1 &&
            snapshot.expected_caller_entries == 1 &&
            snapshot.boundary_owner_entries == 1 &&
            snapshot.BalanceEquationValid() && !snapshot.Valid(),
        "reentry fails validity without breaking pointer-free partitions");
  Check(MainLoopNormalReturn() == EventStatus::Accepted,
        "matched normal return closes the active loop");
  Check(MainLoopNormalReturn() == EventStatus::Orphan,
        "orphan normal return is visible and rejected");
  snapshot = SnapshotCapture();
  Check(snapshot.entries == 1 && snapshot.normal_returns == 1 &&
            !snapshot.active && snapshot.orphan_returns == 1 &&
            snapshot.BalanceEquationValid() && !snapshot.Valid(),
        "anomalies invalidate without corrupting the balance equation");
}

void TestStaleGenerationReturn() {
  (void)ResetCapture();
  (void)MainLoopEnter(CallerClass::ExpectedOwner,
                      OwnerRelation::BoundaryOwner);
  (void)ResetCapture();
  Check(MainLoopNormalReturn() == EventStatus::Invalid,
        "TLS rejects a stale return from the preceding generation");
  const auto snapshot = SnapshotCapture();
  Check(snapshot.entries == 0 && snapshot.normal_returns == 0 &&
            !snapshot.active && snapshot.generation_mismatches == 1 &&
            snapshot.BalanceEquationValid() && !snapshot.Valid(),
        "stale return cannot contaminate the new generation balance");
}

void TestGenerationIsolation() {
  const auto first = ResetCapture();
  (void)MainLoopEnter(CallerClass::Other, OwnerRelation::ZeroIdentity);
  const auto second = ResetCapture();
  const auto snapshot = SnapshotCapture();
  Check(second == first + 1 && snapshot.generation == second &&
            snapshot.entries == 0 && snapshot.zero_identity_entries == 0 &&
            !snapshot.active && snapshot.Valid(),
        "reset creates an empty isolated generation");
}

void TestMilestoneCutsBeforeAndAfterReturn() {
  (void)ResetCapture();
  (void)MainLoopEnter(CallerClass::ExpectedOwner,
                      OwnerRelation::BoundaryOwner);
  Check(ObserveMilestone(Milestone::TerminalSinkReturned) == EventStatus::Accepted,
        "first milestone is accepted while loop is active");
  (void)MainLoopNormalReturn();
  Check(ObserveMilestone(Milestone::SdkTerminateReturned) ==
            EventStatus::Accepted,
        "second milestone is accepted after normal return");
  const auto snapshot = SnapshotCapture();
  Check(snapshot.cuts[0].state == CutState::Active &&
            snapshot.cuts[0].entries == 1 &&
            snapshot.cuts[0].normal_returns == 0 &&
            snapshot.cuts[1].state == CutState::Returned &&
            snapshot.cuts[1].entries == 1 &&
            snapshot.cuts[1].normal_returns == 1 && snapshot.Valid(),
        "CAS milestone cuts preserve before/after-return classifications");
}

void TestDuplicateOrderAndInvalidFailures() {
  (void)ResetCapture();
  Check(ObserveMilestone(Milestone::SdkTerminateReturned) ==
            EventStatus::OutOfOrder,
        "SDK return cannot precede the terminal sink return");
  Check(ObserveMilestone(Milestone::TerminalSinkReturned) == EventStatus::Accepted,
        "terminal cut remains admissible after rejected order failure");
  Check(ObserveMilestone(Milestone::TerminalSinkReturned) ==
            EventStatus::Duplicate,
        "duplicate milestone is visible");
  Check(ObserveMilestone(static_cast<Milestone>(99)) == EventStatus::Invalid &&
            MainLoopEnter(static_cast<CallerClass>(99),
                          OwnerRelation::BoundaryOwner) == EventStatus::Invalid,
        "invalid closed-vocabulary events are counted");
  const auto snapshot = SnapshotCapture();
  Check(snapshot.out_of_order_milestones == 1 &&
            snapshot.duplicate_milestones == 1 && snapshot.invalid_events == 2,
        "milestone and enum failure classes remain separate");
}

void TestTruthfulShutdownPartialOrders() {
  (void)ResetCapture();
  Check(ObserveMilestone(Milestone::BoundaryOwnerGuestExit) ==
            EventStatus::Accepted &&
            ObserveMilestone(Milestone::TerminalSinkReturned) ==
                EventStatus::Accepted &&
            ObserveMilestone(Milestone::SdkTerminateReturned) ==
                EventStatus::Accepted,
        "guest-exit publication path permits owner exit before terminal");
  auto snapshot = SnapshotCapture();
  Check(snapshot.cuts[2].event_ordinal < snapshot.cuts[0].event_ordinal &&
            snapshot.MilestoneCutsValid() && snapshot.Valid(),
        "owner exit has no false ordering edge against terminal publication");

  (void)ResetCapture();
  Check(ObserveMilestone(Milestone::TerminalSinkReturned) ==
            EventStatus::Accepted &&
            ObserveMilestone(Milestone::SdkTerminateReturned) ==
                EventStatus::Accepted,
        "UI path accepts terminal then SDK return without owner exit");
  snapshot = SnapshotCapture();
  Check(snapshot.cuts[2].state == CutState::Unobserved && snapshot.Valid(),
        "absent owner exit remains an unobserved fact, not an inferred event");
}

void TestSealAndReset() {
  (void)ResetCapture();
  Check(SealCapture() == EventStatus::Accepted &&
            SealCapture() == EventStatus::Duplicate,
        "seal is monotonic and duplicate-visible");
  Check(MainLoopEnter(CallerClass::ExpectedOwner,
                      OwnerRelation::BoundaryOwner) == EventStatus::PostSeal &&
            ObserveMilestone(Milestone::TerminalSinkReturned) ==
                EventStatus::PostSeal,
        "post-seal mutations are rejected and visible");
  auto snapshot = SnapshotCapture();
  Check(snapshot.sealed && snapshot.duplicate_seals == 1 &&
            snapshot.post_seal_events == 2,
        "sealed snapshot retains post-seal anomaly count");
  (void)ResetCapture();
  snapshot = SnapshotCapture();
  Check(!snapshot.sealed && snapshot.post_seal_events == 0 && snapshot.Valid(),
        "reset clears seal and anomalies for a new generation");
}

void TestBoundedOverflow() {
  (void)ResetCapture();
  for (std::uint64_t index = 0; index < kMaximumEventsPerGeneration; ++index) {
    Check(MainLoopEnter(CallerClass::ExpectedOwner,
                        OwnerRelation::BoundaryOwner) == EventStatus::Accepted,
          "entries through the fixed generation capacity are accepted");
    Check(MainLoopNormalReturn() == EventStatus::Accepted,
          "returns through the fixed generation capacity are accepted");
  }
  Check(MainLoopEnter(CallerClass::ExpectedOwner,
                      OwnerRelation::BoundaryOwner) == EventStatus::Overflow,
        "the first entry beyond fixed capacity is rejected as overflow");
  const auto snapshot = SnapshotCapture();
  Check(snapshot.entries == kMaximumEventsPerGeneration &&
            snapshot.normal_returns == kMaximumEventsPerGeneration &&
            snapshot.overflows == 1 && snapshot.BalanceEquationValid() &&
            snapshot.CallerPartitionValid() && snapshot.OwnerPartitionValid() &&
            !snapshot.Valid(),
        "overflow invalidates while preserving all accounting equations");
}

void TestBoundaryOwnerResolution() {
  (void)ResetCapture();
  Check(MainLoopEnter(CallerClass::ExpectedOwner,
                      OwnerRelation::UnresolvedGuest) == EventStatus::Accepted,
        "pre-boundary nonzero guest entry remains unresolved");
  auto snapshot = SnapshotCapture();
  Check(snapshot.unresolved_guest_entries == 1 &&
            snapshot.boundary_owner_entries == 0 && snapshot.Valid(),
        "unresolved entry is a truthful owner-partition member");
  Check(ResolveCurrentScopeAsBoundaryOwner() == EventStatus::Accepted,
        "first proven boundary resolves the current TLS scope");
  snapshot = SnapshotCapture();
  Check(snapshot.unresolved_guest_entries == 0 &&
            snapshot.boundary_owner_entries == 1 &&
            snapshot.resolution_attempts == 1 &&
            snapshot.resolutions_accepted == 1 && snapshot.Valid(),
        "resolution atomically moves one entry between owner partitions");
  for (unsigned boundary = 0; boundary < 4000; ++boundary)
    Check(ResolveCurrentScopeAsBoundaryOwner() == EventStatus::Duplicate,
          "repeated boundaries recognize the already-resolved TLS scope");
  snapshot = SnapshotCapture();
  Check(snapshot.resolution_already_resolved == 4000 &&
            snapshot.ResolutionEquationValid() && snapshot.Valid(),
        "same-scope repeated resolution is visible, benign, and bounded");
  (void)MainLoopNormalReturn();

  Check(MainLoopEnter(CallerClass::ExpectedOwner,
                      OwnerRelation::UnresolvedGuest) == EventStatus::Accepted,
        "a later A918 scope is accepted on the reused TLS thread");
  Check(ResolveCurrentScopeAsBoundaryOwner() == EventStatus::Accepted,
        "the first boundary resolves the new TLS scope independently");
  snapshot = SnapshotCapture();
  Check(snapshot.entries == 2 && snapshot.boundary_owner_entries == 2 &&
            snapshot.unresolved_guest_entries == 0 && snapshot.Valid(),
        "idempotence does not suppress resolution of a later A918 scope");
  (void)MainLoopNormalReturn();

  (void)ResetCapture();
  Check(ResolveCurrentScopeAsBoundaryOwner() == EventStatus::Orphan,
        "resolution without an active TLS scope fails closed");
  snapshot = SnapshotCapture();
  Check(snapshot.resolution_no_active == 1 &&
            snapshot.ResolutionEquationValid() && !snapshot.Valid(),
        "no-active resolution is visible and invalidating");

  (void)ResetCapture();
  (void)MainLoopEnter(CallerClass::ExpectedOwner,
                      OwnerRelation::ZeroIdentity);
  Check(ResolveCurrentScopeAsBoundaryOwner() == EventStatus::Invalid,
        "zero identity cannot be promoted to boundary owner");
  snapshot = SnapshotCapture();
  Check(snapshot.zero_identity_entries == 1 &&
            snapshot.boundary_owner_entries == 0 &&
            snapshot.resolution_nonmatching == 1 && !snapshot.Valid(),
        "nonmatching resolution preserves the zero-identity partition");
  (void)MainLoopNormalReturn();

  (void)ResetCapture();
  (void)MainLoopEnter(CallerClass::ExpectedOwner,
                      OwnerRelation::UnresolvedGuest);
  (void)ResetCapture();
  Check(ResolveCurrentScopeAsBoundaryOwner() == EventStatus::Invalid,
        "resolution rejects a TLS scope retained from an older generation");
  snapshot = SnapshotCapture();
  Check(snapshot.entries == 0 && snapshot.unresolved_guest_entries == 0 &&
            snapshot.boundary_owner_entries == 0 &&
            snapshot.resolution_stale == 1 &&
            snapshot.ResolutionEquationValid() && !snapshot.Valid(),
        "stale resolution cannot move new-generation owner partitions");
}

void TestOriginalAdapterSurvivesContextClobber() {
  struct Context {
    CallerClass caller = CallerClass::ExpectedOwner;
    OwnerRelation relation = OwnerRelation::UnresolvedGuest;
    unsigned calls = 0;
  } context;
  (void)ResetCapture();
  const auto caller = context.caller;
  const auto relation = context.relation;
  const auto result = CaptureAroundOriginal(caller, relation, [&] {
    ++context.calls;
    Check(ResolveCurrentScopeAsBoundaryOwner() == EventStatus::Accepted,
          "retail boundary resolves the wrapper TLS scope");
    context.caller = CallerClass::Other;
    context.relation = OwnerRelation::ZeroIdentity;
    return 42;
  });
  const auto snapshot = SnapshotCapture();
  Check(result == 42 && context.calls == 1 && snapshot.entries == 1 &&
            snapshot.normal_returns == 1 &&
            snapshot.expected_caller_entries == 1 &&
            snapshot.unresolved_guest_entries == 0 &&
            snapshot.boundary_owner_entries == 1 && snapshot.Valid(),
        "adapter calls retail once and uses only pre-call classifications");
}

void TestPrivacyAndDeterministicJson() {
  (void)ResetCapture();
  (void)MainLoopEnter(CallerClass::Other, OwnerRelation::AuxiliaryGuest);
  (void)ObserveMilestone(Milestone::TerminalSinkReturned);
  const auto snapshot = SnapshotCapture();
  const auto first = SerializeJson(snapshot);
  const auto second = SerializeJson(snapshot);
  Check(first == second && first.size() < 2048,
        "serialization is deterministic and bounded");
  Check(first.find("0x") == std::string::npos &&
            first.find("address") == std::string::npos &&
            first.find("pointer") == std::string::npos &&
            first.find("auxiliary_guest") != std::string::npos,
        "serialized schema contains relations but no raw identity vocabulary");
  static_assert(std::is_trivially_copyable_v<Snapshot>);
  static_assert(std::is_standard_layout_v<Snapshot>);
}

} // namespace

int main() {
  TestMatchedActiveReentryAndOrphan();
  TestGenerationIsolation();
  TestStaleGenerationReturn();
  TestMilestoneCutsBeforeAndAfterReturn();
  TestDuplicateOrderAndInvalidFailures();
  TestTruthfulShutdownPartialOrders();
  TestSealAndReset();
  TestBoundedOverflow();
  TestBoundaryOwnerResolution();
  TestOriginalAdapterSurvivesContextClobber();
  TestPrivacyAndDeterministicJson();
  std::cout << "main_loop_lifetime_capture_test: PASS\n";
  return 0;
}
