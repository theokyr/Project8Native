#pragma once

#include "title_state_types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace thps8::state {

// Stable semantic producers, not guest addresses or hook identities. A source
// becomes projection-eligible only after its complete boundary contract is
// Proven in the title-state evidence ledger.
enum class SourceId : std::uint8_t {
  OfflinePauseTransition,
  // Positive claims are Frontend only. A normal withdrawal has no phase and
  // no reset; SourceInvalidated is reserved for a torn active-source read.
  FrontendMap,
  // Positive claims are Loading only. Clean normalized inactive edges withdraw
  // to no claim; neither edge authorizes a history reset.
  LoadingScreenNormalized,
  Count,
};

inline constexpr std::size_t kSourceCount =
    static_cast<std::size_t>(SourceId::Count);

struct PhaseClaim {
  SourceId source = SourceId::OfflinePauseTransition;
  std::uint64_t sequence = 0;
  // nullopt withdraws this source. It never implies Gameplay.
  std::optional<TitlePhase> phase;
  std::optional<HistoryResetReason> history_reset;
};

enum class ClaimDiagnostic : std::uint8_t {
  None,
  UnknownSource,
  SourceNotEligible,
  ZeroSequence,
  StaleOrDuplicateSequence,
  InvalidPhase,
  InvalidHistoryReset,
  InvalidSourceCombination,
};

enum class PhaseResolution : std::uint8_t {
  NoClaims,
  Agreed,
  Conflict,
};

struct ObservationBatch {
  // A claim can publish at most one resolved phase and one history reset.
  std::array<Observation, 2> values{};
  std::size_t size = 0;

  [[nodiscard]] std::span<const Observation> span() const noexcept {
    return {values.data(), size};
  }
};

struct ClaimResult {
  bool accepted = false;
  bool state_changed = false;
  ClaimDiagnostic diagnostic = ClaimDiagnostic::None;
  PhaseResolution resolution = PhaseResolution::NoClaims;
  TitlePhase resolved_phase = TitlePhase::Unknown;
  ObservationBatch observations;
};

// SDK-independent, allocation-free projection authority. Submit and consume
// this object only on the title-state spine's sole-writer boundary.
class PhaseClaimProjector {
 public:
  [[nodiscard]] ClaimResult Submit(const PhaseClaim& claim) noexcept;

  [[nodiscard]] TitlePhase resolved_phase() const noexcept {
    return resolved_phase_;
  }

  [[nodiscard]] PhaseResolution resolution() const noexcept {
    return resolution_;
  }

  // Pure conflict resolver used by the bounded per-source projector. Inputs
  // are already-validated positive claims from eligible sources.
  [[nodiscard]] static PhaseResolution ResolvePositivePhases(
      std::span<const TitlePhase> phases,
      TitlePhase& resolved_phase) noexcept;

 private:
  struct SourceState {
    std::uint64_t last_sequence = 0;
    std::optional<TitlePhase> phase;
  };

  std::array<SourceState, kSourceCount> sources_{};
  PhaseResolution resolution_ = PhaseResolution::NoClaims;
  TitlePhase resolved_phase_ = TitlePhase::Unknown;
};

}  // namespace thps8::state
