#include "title_state_source.h"

#include <cstdlib>
#include <iostream>
#include <type_traits>

namespace {

using namespace thps8::state;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

PhaseClaim Pause(std::uint64_t sequence, bool active, bool reset = true) {
  return PhaseClaim{SourceId::OfflinePauseTransition, sequence,
                    active ? std::optional{TitlePhase::PauseOrModal}
                           : std::nullopt,
                    reset ? std::optional{HistoryResetReason::PauseTransition}
                          : std::nullopt};
}

PhaseClaim Frontend(
    std::uint64_t sequence, bool active,
    std::optional<HistoryResetReason> reset = std::nullopt) {
  return PhaseClaim{SourceId::FrontendMap, sequence,
                    active ? std::optional{TitlePhase::Frontend}
                           : std::nullopt,
                    reset};
}

PhaseClaim Loading(
    std::uint64_t sequence, bool active,
    std::optional<HistoryResetReason> reset = std::nullopt) {
  return PhaseClaim{SourceId::LoadingScreenNormalized, sequence,
                    active ? std::optional{TitlePhase::Loading}
                           : std::nullopt,
                    reset};
}

void TestCommittedResolutionLifecycle() {
  PhaseClaimProjector projector;
  Check(projector.resolution() == PhaseResolution::NoClaims &&
            projector.resolved_phase() == TitlePhase::Unknown,
        "fresh projector exposes the no-claims resolution");

  const auto frontend = projector.Submit(Frontend(1, true));
  Check(frontend.accepted &&
            projector.resolution() == PhaseResolution::Agreed &&
            projector.resolved_phase() == TitlePhase::Frontend,
        "accepted positive claim commits the agreed resolution");

  const auto conflict = projector.Submit(Pause(1, true));
  Check(conflict.accepted &&
            projector.resolution() == PhaseResolution::Conflict &&
            projector.resolved_phase() == TitlePhase::Unknown,
        "conflicting accepted claims commit conflict separately from phase");

  const auto restored = projector.Submit(Pause(2, false));
  Check(restored.accepted &&
            projector.resolution() == PhaseResolution::Agreed &&
            projector.resolved_phase() == TitlePhase::Frontend,
        "withdrawal commits the restored remaining-source agreement");

  const auto no_claims = projector.Submit(Frontend(2, false));
  Check(no_claims.accepted &&
            projector.resolution() == PhaseResolution::NoClaims &&
            projector.resolved_phase() == TitlePhase::Unknown,
        "final withdrawal commits no-claims rather than conflict");
}

void TestPositiveWithdrawalAndOrdering() {
  PhaseClaimProjector projector;
  const auto positive = projector.Submit(Pause(1, true));
  Check(positive.accepted && positive.state_changed &&
            positive.resolution == PhaseResolution::Agreed &&
            positive.resolved_phase == TitlePhase::PauseOrModal,
        "proven pause claim projects PauseOrModal");
  Check(positive.observations.size == 2 &&
            std::get<HistoryResetObservation>(positive.observations.values[0])
                    .reason == HistoryResetReason::PauseTransition &&
            std::get<PhaseObservation>(positive.observations.values[1]).phase ==
                TitlePhase::PauseOrModal,
        "reset then phase ordering is deterministic");

  const auto withdrawn = projector.Submit(Pause(2, false));
  Check(withdrawn.accepted && withdrawn.state_changed &&
            withdrawn.resolution == PhaseResolution::NoClaims &&
            withdrawn.resolved_phase == TitlePhase::Unknown,
        "withdrawal projects Unknown rather than Gameplay");
  Check(withdrawn.observations.size == 2 &&
            std::get<HistoryResetObservation>(withdrawn.observations.values[0])
                    .reason == HistoryResetReason::PauseTransition &&
            std::get<PhaseObservation>(withdrawn.observations.values[1]).phase ==
                TitlePhase::Unknown,
        "withdrawal resets history before publishing Unknown");
}

void TestResetOnlyOncePerEdge() {
  PhaseClaimProjector projector;
  const auto first = projector.Submit(Pause(10, true));
  const auto repeated = projector.Submit(Pause(11, true));
  Check(first.observations.size == 2 && repeated.accepted &&
            repeated.observations.size == 0,
        "fresh duplicate state does not repeat phase or reset");
}

void TestUncertaintyWithdrawalUsesSourceInvalidation() {
  PhaseClaimProjector projector;
  Check(projector.Submit(Pause(1, true)).accepted,
        "pause source is initially active");
  auto invalidated = Pause(2, false);
  invalidated.history_reset = HistoryResetReason::SourceInvalidated;
  const auto result = projector.Submit(invalidated);
  Check(result.accepted && result.observations.size == 2 &&
            std::get<HistoryResetObservation>(result.observations.values[0])
                    .reason == HistoryResetReason::SourceInvalidated,
        "uncertain withdrawal has a distinct conservative reset reason");
}

void TestSequenceAndSourceRejections() {
  PhaseClaimProjector projector;
  Check(projector.Submit(Pause(0, true)).diagnostic ==
            ClaimDiagnostic::ZeroSequence,
        "sequence zero is rejected");
  Check(projector.Submit(Pause(4, true)).accepted,
        "first monotonic sequence is accepted");
  Check(projector.Submit(Pause(4, false)).diagnostic ==
            ClaimDiagnostic::StaleOrDuplicateSequence &&
            projector.Submit(Pause(3, false)).diagnostic ==
                ClaimDiagnostic::StaleOrDuplicateSequence,
        "duplicate and stale sequences are rejected");

  auto unknown = Pause(5, true);
  unknown.source = static_cast<SourceId>(255);
  Check(projector.Submit(unknown).diagnostic ==
            ClaimDiagnostic::UnknownSource,
        "unknown source is rejected");
}

void TestFrontendPositiveWithdrawalAndOrdering() {
  PhaseClaimProjector projector;
  const auto positive = projector.Submit(Frontend(1, true));
  Check(positive.accepted && positive.state_changed &&
            positive.resolution == PhaseResolution::Agreed &&
            positive.resolved_phase == TitlePhase::Frontend &&
            positive.observations.size == 1 &&
            std::get<PhaseObservation>(positive.observations.values[0]).phase ==
                TitlePhase::Frontend,
        "frontend source projects Frontend without inventing a reset");

  const auto withdrawn = projector.Submit(Frontend(2, false));
  Check(withdrawn.accepted && withdrawn.state_changed &&
            withdrawn.resolution == PhaseResolution::NoClaims &&
            withdrawn.resolved_phase == TitlePhase::Unknown &&
            withdrawn.observations.size == 1 &&
            std::get<PhaseObservation>(withdrawn.observations.values[0]).phase ==
                TitlePhase::Unknown,
        "normal frontend withdrawal resolves Unknown without a reset");
}

void TestFrontendSequenceAndPhaseRejections() {
  PhaseClaimProjector projector;
  Check(projector.Submit(Frontend(4, true)).accepted,
        "first frontend claim is accepted");
  Check(projector.Submit(Frontend(4, false)).diagnostic ==
            ClaimDiagnostic::StaleOrDuplicateSequence &&
            projector.Submit(Frontend(3, false)).diagnostic ==
                ClaimDiagnostic::StaleOrDuplicateSequence,
        "frontend duplicate and stale claims are rejected");

  auto gameplay = Frontend(5, true);
  gameplay.phase = TitlePhase::Gameplay;
  Check(projector.Submit(gameplay).diagnostic ==
            ClaimDiagnostic::InvalidSourceCombination,
        "frontend source rejects Gameplay");

  auto unsupported = Frontend(5, true);
  unsupported.phase = TitlePhase::Loading;
  Check(projector.Submit(unsupported).diagnostic ==
            ClaimDiagnostic::InvalidSourceCombination,
        "frontend source rejects every unsupported known phase");
}

void TestFrontendConflictAndWithdrawalRestore() {
  PhaseClaimProjector projector;
  Check(projector.Submit(Frontend(1, true)).resolved_phase ==
            TitlePhase::Frontend,
        "frontend establishes the remaining source");
  const auto conflict = projector.Submit(Pause(1, true));
  Check(conflict.accepted && conflict.resolution == PhaseResolution::Conflict &&
            conflict.resolved_phase == TitlePhase::Unknown,
        "pause and frontend conflict fails closed to Unknown");

  const auto withdrawn = projector.Submit(Pause(2, false));
  Check(withdrawn.accepted && withdrawn.resolution == PhaseResolution::Agreed &&
            withdrawn.resolved_phase == TitlePhase::Frontend,
        "pause withdrawal restores the remaining frontend source");
}

void TestFrontendResetSemantics() {
  PhaseClaimProjector projector;
  auto asserted_with_reset = Frontend(
      1, true, HistoryResetReason::SourceInvalidated);
  Check(projector.Submit(asserted_with_reset).diagnostic ==
            ClaimDiagnostic::InvalidSourceCombination,
        "frontend assertion cannot request an invalidation reset");
  Check(projector.Submit(Frontend(1, true)).accepted,
        "rejected frontend reset does not consume sequence");

  const auto invalidated = projector.Submit(
      Frontend(2, false, HistoryResetReason::SourceInvalidated));
  Check(invalidated.accepted && invalidated.state_changed &&
            invalidated.resolved_phase == TitlePhase::Unknown &&
            invalidated.observations.size == 2 &&
            std::get<HistoryResetObservation>(invalidated.observations.values[0])
                    .reason == HistoryResetReason::SourceInvalidated &&
            std::get<PhaseObservation>(invalidated.observations.values[1]).phase ==
                TitlePhase::Unknown,
        "torn frontend withdrawal resets before resolving Unknown");

  const auto normal_again = projector.Submit(Frontend(3, true));
  Check(normal_again.accepted && normal_again.observations.size == 1,
        "subsequent normal frontend assertion still has no reset");
  Check(projector.Submit(
            Frontend(4, false, HistoryResetReason::PauseTransition))
            .diagnostic == ClaimDiagnostic::InvalidSourceCombination,
        "frontend withdrawal rejects pause reset taxonomy");
}

void TestLoadingPositiveWithdrawalAndResetRejections() {
  PhaseClaimProjector projector;
  const auto positive = projector.Submit(Loading(1, true));
  Check(positive.accepted && positive.state_changed &&
            positive.resolution == PhaseResolution::Agreed &&
            positive.resolved_phase == TitlePhase::Loading &&
            positive.observations.size == 1 &&
            std::get<PhaseObservation>(positive.observations.values[0]).phase ==
                TitlePhase::Loading,
        "normalized loading assertion projects Loading without a reset");

  const auto withdrawn = projector.Submit(Loading(2, false));
  Check(withdrawn.accepted && withdrawn.state_changed &&
            withdrawn.resolution == PhaseResolution::NoClaims &&
            withdrawn.resolved_phase == TitlePhase::Unknown &&
            withdrawn.observations.size == 1 &&
            std::get<PhaseObservation>(withdrawn.observations.values[0]).phase ==
                TitlePhase::Unknown,
        "normalized inactive edge withdraws to Unknown without Gameplay");

  for (const auto reset : {HistoryResetReason::PauseTransition,
                           HistoryResetReason::SourceInvalidated}) {
    Check(projector.Submit(Loading(3, true, reset)).diagnostic ==
              ClaimDiagnostic::InvalidSourceCombination,
          "normalized loading source rejects every supported history reset");
  }
  auto unsupported_reset = Loading(3, true);
  unsupported_reset.history_reset = HistoryResetReason::Warp;
  Check(projector.Submit(unsupported_reset).diagnostic ==
            ClaimDiagnostic::InvalidHistoryReset,
        "normalized loading source rejects unsupported history reset taxonomy");
  Check(projector.Submit(Loading(3, true)).accepted,
        "rejected loading resets do not consume sequence");
}

void TestLoadingPhaseRejectionsAndConflictWithdrawal() {
  PhaseClaimProjector projector;
  for (const auto phase : {TitlePhase::Unknown, TitlePhase::Frontend,
                           TitlePhase::Gameplay, TitlePhase::PauseOrModal,
                           TitlePhase::ShuttingDown}) {
    auto invalid = Loading(1, true);
    invalid.phase = phase;
    Check(projector.Submit(invalid).diagnostic ==
              ClaimDiagnostic::InvalidSourceCombination,
          "normalized loading source rejects every non-Loading known phase");
  }

  Check(projector.Submit(Frontend(1, true)).accepted,
        "frontend source establishes a claim for loading conflict test");
  const auto conflict = projector.Submit(Loading(1, true));
  Check(conflict.accepted && conflict.resolution == PhaseResolution::Conflict &&
            conflict.resolved_phase == TitlePhase::Unknown,
        "frontend and loading claims conflict closed to Unknown");

  const auto restored = projector.Submit(Loading(2, false));
  Check(restored.accepted && restored.resolution == PhaseResolution::Agreed &&
            restored.resolved_phase == TitlePhase::Frontend,
        "loading withdrawal restores the remaining frontend claim");
}

void TestInvalidCombinations() {
  PhaseClaimProjector projector;
  auto gameplay = Pause(1, true);
  gameplay.phase = TitlePhase::Gameplay;
  Check(projector.Submit(gameplay).diagnostic ==
            ClaimDiagnostic::InvalidSourceCombination,
        "pause source cannot assert Gameplay");

  auto bad_phase = Pause(1, true);
  bad_phase.phase = static_cast<TitlePhase>(255);
  Check(projector.Submit(bad_phase).diagnostic ==
            ClaimDiagnostic::InvalidPhase,
        "unknown phase is rejected");

  auto bad_reset = Pause(1, true);
  bad_reset.history_reset = HistoryResetReason::Warp;
  Check(projector.Submit(bad_reset).diagnostic ==
            ClaimDiagnostic::InvalidHistoryReset,
        "source-specific reset taxonomy is enforced");

  auto missing_edge_reset = Pause(1, true, false);
  Check(projector.Submit(missing_edge_reset).diagnostic ==
            ClaimDiagnostic::InvalidSourceCombination,
        "pause transition edge cannot omit its history reset");
}

void TestConflictResolverFailsClosed() {
  TitlePhase resolved = TitlePhase::Gameplay;
  const std::array agreement{TitlePhase::PauseOrModal,
                             TitlePhase::PauseOrModal};
  Check(PhaseClaimProjector::ResolvePositivePhases(agreement, resolved) ==
            PhaseResolution::Agreed &&
            resolved == TitlePhase::PauseOrModal,
        "agreeing positive phases resolve exactly once");

  const std::array conflict{TitlePhase::PauseOrModal, TitlePhase::Loading};
  Check(PhaseClaimProjector::ResolvePositivePhases(conflict, resolved) ==
            PhaseResolution::Conflict &&
            resolved == TitlePhase::Unknown,
        "conflicting eligible phases fail closed to Unknown");

  Check(PhaseClaimProjector::ResolvePositivePhases({}, resolved) ==
            PhaseResolution::NoClaims &&
            resolved == TitlePhase::Unknown,
        "no claims resolves to Unknown");
}

void TestFixedCapacityShape() {
  static_assert(static_cast<unsigned>(SourceId::OfflinePauseTransition) == 0);
  static_assert(static_cast<unsigned>(SourceId::FrontendMap) == 1);
  static_assert(static_cast<unsigned>(SourceId::LoadingScreenNormalized) == 2);
  static_assert(kSourceCount == 3);
  static_assert(std::is_trivially_copyable_v<PhaseClaim>);
  static_assert(std::is_trivially_copyable_v<ObservationBatch>);
  PhaseClaimProjector projector;
  for (std::uint64_t sequence = 1; sequence != 1000; ++sequence) {
    Check(projector.Submit(Pause(sequence, (sequence & 1) != 0)).accepted,
          "fixed-capacity projector accepts a long monotonic stream");
  }
}

}  // namespace

int main() {
  TestCommittedResolutionLifecycle();
  TestPositiveWithdrawalAndOrdering();
  TestResetOnlyOncePerEdge();
  TestUncertaintyWithdrawalUsesSourceInvalidation();
  TestSequenceAndSourceRejections();
  TestFrontendPositiveWithdrawalAndOrdering();
  TestFrontendSequenceAndPhaseRejections();
  TestFrontendConflictAndWithdrawalRestore();
  TestFrontendResetSemantics();
  TestLoadingPositiveWithdrawalAndResetRejections();
  TestLoadingPhaseRejectionsAndConflictWithdrawal();
  TestInvalidCombinations();
  TestConflictResolverFailsClosed();
  TestFixedCapacityShape();
  return 0;
}
