#pragma once

#include "loading_screen_transition_ingress.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace thps8::loading_screen {

enum class NormalizationStatus : std::uint8_t {
  Normalized,
  EmptyBoundary,
  UnusableEvidence,
  SequenceZero,
  NoncontiguousSequence,
  Closed,
};

// Diagnostic-only reduction of an already owner-adjudicated boundary batch.
// This type has no title-state, guest-call, or publication dependency.
struct BoundaryNormalization {
  NormalizationStatus status = NormalizationStatus::EmptyBoundary;
  std::size_t input_count = 0;
  std::size_t output_count = 0;
  std::size_t error_count = 0;
  std::size_t usable_count = 0;
  std::size_t unusable_count = 0;
  std::size_t show_count = 0;
  std::size_t hide_count = 0;
  std::size_t establishment_count = 0;
  bool had_prior_state = false;
  bool initial_active = false;
  bool first_observed_active = false;
  bool final_active = false;
  std::size_t assertions = 0;
  std::size_t withdrawals = 0;
  std::size_t idempotent_repeats = 0;
  bool same_boundary_transient = false;
  bool state_invalidated = false;
  bool state_reestablished = false;
  bool input_output_error_equation_valid = false;
  bool transition_equation_valid = false;
  bool observation_equation_valid = false;
  bool operation_equation_valid = false;

  [[nodiscard]] bool equations_valid() const noexcept {
    return input_output_error_equation_valid && transition_equation_valid &&
           observation_equation_valid && operation_equation_valid;
  }
  [[nodiscard]] bool valid() const noexcept {
    return status == NormalizationStatus::Normalized &&
           equations_valid();
  }
};

// Pointer-free lifetime totals. Every value is the exact sum of the matching
// per-boundary result (or its status classification).
struct NormalizerCounters {
  std::uint64_t batches = 0;
  std::uint64_t normalized_batches = 0;
  std::uint64_t empty_batches = 0;
  std::uint64_t observations = 0;
  std::uint64_t outputs = 0;
  std::uint64_t errors = 0;
  std::uint64_t usable = 0;
  std::uint64_t unusable = 0;
  std::uint64_t show = 0;
  std::uint64_t hide = 0;
  std::uint64_t establishments = 0;
  std::uint64_t assertions = 0;
  std::uint64_t withdrawals = 0;
  std::uint64_t idempotent_repeats = 0;
  std::uint64_t transient_batches = 0;
  std::uint64_t invalid_batches = 0;
  std::uint64_t closed_rejections = 0;
  std::uint64_t sequence_zero_batches = 0;
  std::uint64_t noncontiguous_sequence_batches = 0;
  std::uint64_t state_invalidations = 0;
  std::uint64_t state_reestablishments = 0;

  [[nodiscard]] bool BatchEquationValid() const noexcept {
    return batches == normalized_batches + empty_batches + invalid_batches;
  }
  [[nodiscard]] bool InputOutputErrorEquationValid() const noexcept {
    return observations == outputs + errors;
  }
  [[nodiscard]] bool ObservationEquationValid() const noexcept {
    return observations == usable + unusable;
  }
  [[nodiscard]] bool OperationEquationValid() const noexcept {
    return usable == show + hide;
  }
  [[nodiscard]] bool TransitionEquationValid() const noexcept {
    return outputs == establishments + assertions + withdrawals +
                          idempotent_repeats;
  }
  [[nodiscard]] bool EquationsValid() const noexcept {
    return BatchEquationValid() && InputOutputErrorEquationValid() &&
           ObservationEquationValid() && OperationEquationValid() &&
           TransitionEquationValid();
  }
};

static_assert(std::is_trivially_copyable_v<NormalizerCounters>);
static_assert(std::is_standard_layout_v<NormalizerCounters>);

// Retains only the last normalized boolean and expected sequence across
// batches. Reduction is staged atomically; dirty input emits no normalized
// prefix and invalidates the retained boolean to Unknown.
class BoundaryNormalizer {
public:
  [[nodiscard]] BoundaryNormalization
  ProcessBoundary(std::span<const Evidence> observations) noexcept;

  [[nodiscard]] bool has_state() const noexcept { return has_state_; }
  [[nodiscard]] bool active() const noexcept { return active_; }
  [[nodiscard]] std::uint64_t expected_sequence() const noexcept {
    return expected_sequence_;
  }
  [[nodiscard]] bool closed() const noexcept { return closed_; }
  [[nodiscard]] NormalizerCounters SnapshotCounters() const noexcept {
    return counters_;
  }
  void Close() noexcept { closed_ = true; }
  // Lifecycle/test reset reopens the reducer and clears sequence, state,
  // re-establishment history, and every cumulative counter.
  void Reset() noexcept;

private:
  [[nodiscard]] static bool IsStrictlyUsable(const Evidence &evidence) noexcept;
  [[nodiscard]] BoundaryNormalization
  Record(BoundaryNormalization result) noexcept;

  bool has_state_ = false;
  bool active_ = false;
  std::uint64_t expected_sequence_ = 1;
  bool closed_ = false;
  bool reestablishment_pending_ = false;
  NormalizerCounters counters_{};
};

} // namespace thps8::loading_screen
