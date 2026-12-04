#include "loading_screen_boundary_normalizer.h"

#include <limits>

namespace thps8::loading_screen {

BoundaryNormalization
BoundaryNormalizer::Record(BoundaryNormalization result) noexcept {
  ++counters_.batches;
  counters_.observations += result.input_count;
  counters_.outputs += result.output_count;
  counters_.errors += result.error_count;
  counters_.usable += result.usable_count;
  counters_.unusable += result.unusable_count;
  counters_.show += result.show_count;
  counters_.hide += result.hide_count;
  counters_.establishments += result.establishment_count;
  counters_.assertions += result.assertions;
  counters_.withdrawals += result.withdrawals;
  counters_.idempotent_repeats += result.idempotent_repeats;
  counters_.transient_batches += result.same_boundary_transient ? 1 : 0;
  counters_.state_invalidations += result.state_invalidated ? 1 : 0;
  counters_.state_reestablishments += result.state_reestablished ? 1 : 0;

  switch (result.status) {
  case NormalizationStatus::Normalized:
    ++counters_.normalized_batches;
    break;
  case NormalizationStatus::EmptyBoundary:
    ++counters_.empty_batches;
    break;
  case NormalizationStatus::SequenceZero:
    ++counters_.sequence_zero_batches;
    ++counters_.invalid_batches;
    break;
  case NormalizationStatus::NoncontiguousSequence:
    ++counters_.noncontiguous_sequence_batches;
    ++counters_.invalid_batches;
    break;
  case NormalizationStatus::Closed:
    ++counters_.closed_rejections;
    ++counters_.invalid_batches;
    break;
  case NormalizationStatus::UnusableEvidence:
    ++counters_.invalid_batches;
    break;
  }
  return result;
}

bool BoundaryNormalizer::IsStrictlyUsable(const Evidence &evidence) noexcept {
  const auto &observation = evidence.observation;
  const bool known_operation = observation.operation == Operation::Show ||
                               observation.operation == Operation::Hide;
  const bool post_state = observation.operation == Operation::Show
                              ? observation.active_byte == 1
                              : observation.active_byte == 0;
  return evidence.usable && evidence.producer_owner_match &&
         evidence.caller_operation_match &&
         evidence.postcondition_match && observation.active_valid &&
         known_operation && observation.caller != CallerClass::Unknown &&
         ExpectedOperation(observation.caller) == observation.operation &&
         post_state;
}

BoundaryNormalization BoundaryNormalizer::ProcessBoundary(
    std::span<const Evidence> observations) noexcept {
  BoundaryNormalization result{};
  result.input_count = observations.size();
  result.had_prior_state = has_state_;
  result.initial_active = active_;

  if (closed_) {
    result.status = NormalizationStatus::Closed;
    result.error_count = result.input_count;
    result.unusable_count = result.input_count;
    result.input_output_error_equation_valid = true;
    result.observation_equation_valid = true;
    result.operation_equation_valid = true;
    result.transition_equation_valid = true;
    return Record(result);
  }

  if (observations.empty()) {
    result.input_output_error_equation_valid = true;
    result.observation_equation_valid = true;
    result.operation_equation_valid = true;
    result.transition_equation_valid = true;
    return Record(result);
  }

  bool sequence_valid = true;
  bool sequence_zero = false;
  std::uint64_t expected = expected_sequence_;
  for (std::size_t index = 0; index < observations.size(); ++index) {
    const auto &evidence = observations[index];
    if (IsStrictlyUsable(evidence)) {
      ++result.usable_count;
      if (evidence.observation.operation == Operation::Show)
        ++result.show_count;
      else
        ++result.hide_count;
    } else {
      ++result.unusable_count;
    }
    if (evidence.sequence == 0) {
      sequence_zero = true;
      sequence_valid = false;
    } else if (expected == 0 || evidence.sequence != expected) {
      sequence_valid = false;
    }
    expected = evidence.sequence == std::numeric_limits<std::uint64_t>::max()
                   ? 0
                   : evidence.sequence + 1;
  }
  result.observation_equation_valid =
      result.input_count == result.usable_count + result.unusable_count;
  result.operation_equation_valid =
      result.usable_count == result.show_count + result.hide_count;

  if (result.unusable_count != 0 || !sequence_valid) {
    result.status = sequence_zero
                        ? NormalizationStatus::SequenceZero
                        : !sequence_valid
                              ? NormalizationStatus::NoncontiguousSequence
                              : NormalizationStatus::UnusableEvidence;
    result.error_count = result.input_count;
    result.input_output_error_equation_valid = true;
    result.transition_equation_valid = result.output_count == 0;
    result.state_invalidated = has_state_;
    has_state_ = false;
    active_ = false;
    reestablishment_pending_ = true;
    // Resynchronize only to the observed suffix. The failed boundary stays
    // rejected, while a subsequent exactly-next clean boundary may establish
    // a fresh diagnostic baseline.
    expected_sequence_ = expected;
    return Record(result);
  }

  bool current = has_state_ ? active_
                            : observations.front().observation.active_byte != 0;
  result.initial_active = current;
  result.first_observed_active =
      observations.front().observation.active_byte != 0;
  std::size_t start = 0;
  if (!has_state_)
    start = result.establishment_count = 1;

  for (std::size_t index = start; index < observations.size(); ++index) {
    const bool next = observations[index].observation.active_byte != 0;
    if (next == current) {
      ++result.idempotent_repeats;
    } else if (next) {
      ++result.assertions;
    } else {
      ++result.withdrawals;
    }
    current = next;
  }

  result.status = NormalizationStatus::Normalized;
  result.output_count = result.input_count;
  result.final_active = current;
  result.same_boundary_transient =
      result.show_count != 0 && result.hide_count != 0;
  result.input_output_error_equation_valid =
      result.input_count == result.output_count + result.error_count;
  result.transition_equation_valid =
      result.output_count == result.establishment_count + result.assertions +
                                 result.withdrawals +
                                 result.idempotent_repeats;

  result.state_reestablished = !has_state_ && reestablishment_pending_;
  has_state_ = true;
  active_ = current;
  expected_sequence_ = expected;
  reestablishment_pending_ = false;
  return Record(result);
}

void BoundaryNormalizer::Reset() noexcept {
  has_state_ = false;
  active_ = false;
  expected_sequence_ = 1;
  closed_ = false;
  reestablishment_pending_ = false;
  counters_ = {};
}

} // namespace thps8::loading_screen
