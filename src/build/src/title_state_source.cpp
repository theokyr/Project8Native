#include "title_state_source.h"

namespace thps8::state {
namespace {

bool IsKnownSource(SourceId source) noexcept {
  return static_cast<std::size_t>(source) < kSourceCount;
}

bool IsEligible(SourceId source) noexcept {
  // This switch is the closed promotion gate. A source is added only after
  // its complete boundary contract is proven in the evidence ledger.
  return source == SourceId::OfflinePauseTransition ||
         source == SourceId::FrontendMap ||
         source == SourceId::LoadingScreenNormalized;
}

bool IsKnownPhase(TitlePhase phase) noexcept {
  return static_cast<unsigned>(phase) <=
         static_cast<unsigned>(TitlePhase::ShuttingDown);
}

ClaimDiagnostic ValidateCombination(const PhaseClaim& claim) noexcept {
  if (claim.phase && !IsKnownPhase(*claim.phase)) {
    return ClaimDiagnostic::InvalidPhase;
  }
  if (claim.history_reset &&
      *claim.history_reset != HistoryResetReason::PauseTransition &&
      *claim.history_reset != HistoryResetReason::SourceInvalidated) {
    return ClaimDiagnostic::InvalidHistoryReset;
  }

  switch (claim.source) {
    case SourceId::OfflinePauseTransition:
      if (claim.phase && *claim.phase != TitlePhase::PauseOrModal) {
        return ClaimDiagnostic::InvalidSourceCombination;
      }
      return ClaimDiagnostic::None;
    case SourceId::FrontendMap:
      if (claim.phase && *claim.phase != TitlePhase::Frontend) {
        return ClaimDiagnostic::InvalidSourceCombination;
      }
      // Stable frontend edges do not invalidate interpolation history. An
      // unavailable or torn active source may conservatively withdraw with a
      // distinct invalidation reset, but a positive assertion never may.
      if (claim.history_reset &&
          (claim.phase || *claim.history_reset !=
                              HistoryResetReason::SourceInvalidated)) {
        return ClaimDiagnostic::InvalidSourceCombination;
      }
      return ClaimDiagnostic::None;
    case SourceId::LoadingScreenNormalized:
      if (claim.phase && *claim.phase != TitlePhase::Loading) {
        return ClaimDiagnostic::InvalidSourceCombination;
      }
      // A normalized loading edge establishes only Loading or withdrawal. It
      // does not establish load-generation or interpolation-history semantics.
      if (claim.history_reset) {
        return ClaimDiagnostic::InvalidSourceCombination;
      }
      return ClaimDiagnostic::None;
    case SourceId::Count:
      return ClaimDiagnostic::InvalidSourceCombination;
  }
  return ClaimDiagnostic::InvalidSourceCombination;
}

}  // namespace

PhaseResolution PhaseClaimProjector::ResolvePositivePhases(
    std::span<const TitlePhase> phases, TitlePhase& resolved_phase) noexcept {
  if (phases.empty()) {
    resolved_phase = TitlePhase::Unknown;
    return PhaseResolution::NoClaims;
  }

  const TitlePhase candidate = phases.front();
  for (const TitlePhase phase : phases.subspan(1)) {
    if (phase != candidate) {
      resolved_phase = TitlePhase::Unknown;
      return PhaseResolution::Conflict;
    }
  }
  resolved_phase = candidate;
  return PhaseResolution::Agreed;
}

ClaimResult PhaseClaimProjector::Submit(const PhaseClaim& claim) noexcept {
  ClaimResult result;
  result.resolution = resolution_;
  result.resolved_phase = resolved_phase_;

  if (!IsKnownSource(claim.source)) {
    result.diagnostic = ClaimDiagnostic::UnknownSource;
    return result;
  }
  if (!IsEligible(claim.source)) {
    result.diagnostic = ClaimDiagnostic::SourceNotEligible;
    return result;
  }
  if (claim.sequence == 0) {
    result.diagnostic = ClaimDiagnostic::ZeroSequence;
    return result;
  }

  SourceState& source = sources_[static_cast<std::size_t>(claim.source)];
  if (claim.sequence <= source.last_sequence) {
    result.diagnostic = ClaimDiagnostic::StaleOrDuplicateSequence;
    return result;
  }
  if (const auto invalid = ValidateCombination(claim);
      invalid != ClaimDiagnostic::None) {
    result.diagnostic = invalid;
    return result;
  }

  const bool source_edge = source.phase != claim.phase;
  if (source_edge && claim.source == SourceId::OfflinePauseTransition &&
      !claim.history_reset) {
    result.diagnostic = ClaimDiagnostic::InvalidSourceCombination;
    return result;
  }
  source.last_sequence = claim.sequence;
  source.phase = claim.phase;

  std::array<TitlePhase, kSourceCount> positives{};
  std::size_t positive_count = 0;
  for (std::size_t i = 0; i < sources_.size(); ++i) {
    if (IsEligible(static_cast<SourceId>(i)) && sources_[i].phase) {
      positives[positive_count++] = *sources_[i].phase;
    }
  }

  TitlePhase next_phase = TitlePhase::Unknown;
  result.resolution = ResolvePositivePhases(
      std::span<const TitlePhase>{positives.data(), positive_count}, next_phase);
  result.accepted = true;
  result.resolved_phase = next_phase;
  resolution_ = result.resolution;

  // A reset request is meaningful only on a newly accepted source edge.
  // Fresh repeated observations may advance source sequence, but never reset
  // interpolation history a second time. Invalidate retained history before
  // publishing the new phase, matching the spine's lifecycle ordering.
  if (source_edge && claim.history_reset) {
    result.observations.values[result.observations.size++] =
        HistoryResetObservation{*claim.history_reset};
    result.state_changed = true;
  }
  if (next_phase != resolved_phase_) {
    result.observations.values[result.observations.size++] =
        PhaseObservation{next_phase};
    result.state_changed = true;
    resolved_phase_ = next_phase;
  }
  return result;
}

}  // namespace thps8::state
