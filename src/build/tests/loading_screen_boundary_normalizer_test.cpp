#include "loading_screen_boundary_normalizer.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

namespace {

using namespace thps8::loading_screen;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

Evidence Clean(std::uint64_t sequence, bool active) {
  const auto operation = active ? Operation::Show : Operation::Hide;
  const auto caller = active ? CallerClass::ScriptShow : CallerClass::ScriptHide;
  return {.observation = {.operation = operation,
                          .caller = caller,
                          .active_byte = static_cast<std::uint8_t>(active),
                          .active_valid = true},
          .sequence = sequence,
          .usable = true,
          .producer_owner_match = true,
          .caller_operation_match = true,
          .postcondition_match = true};
}

void TestBaselinePersistenceAndPerBoundaryEvents() {
  BoundaryNormalizer normalizer;
  const std::array first{Clean(1, false), Clean(2, false)};
  const auto baseline = normalizer.ProcessBoundary(first);
  Check(baseline.valid() && !baseline.had_prior_state &&
            !baseline.initial_active && !baseline.first_observed_active &&
            !baseline.final_active && baseline.assertions == 0 &&
            baseline.withdrawals == 0 && baseline.idempotent_repeats == 1 &&
            !baseline.same_boundary_transient && normalizer.has_state() &&
            !normalizer.active(),
        "first clean record establishes a baseline and repeats are exact");

  const std::array second{Clean(3, true), Clean(4, true)};
  const auto asserted = normalizer.ProcessBoundary(second);
  Check(asserted.valid() && asserted.had_prior_state &&
            !asserted.initial_active && asserted.first_observed_active &&
            asserted.final_active && asserted.assertions == 1 &&
            asserted.withdrawals == 0 && asserted.idempotent_repeats == 1 &&
            !asserted.same_boundary_transient && normalizer.active(),
        "a later boundary compares its first record with retained state");

  const std::array third{Clean(5, false)};
  const auto withdrawn = normalizer.ProcessBoundary(third);
  Check(withdrawn.valid() && withdrawn.initial_active &&
            !withdrawn.final_active && withdrawn.withdrawals == 1 &&
            withdrawn.assertions == 0 && withdrawn.idempotent_repeats == 0,
        "a later one-record boundary can withdraw retained state");
}

void TestSameBoundaryTransientAndEquations() {
  BoundaryNormalizer normalizer;
  const std::array baseline{Clean(1, false)};
  Check(normalizer.ProcessBoundary(baseline).valid(),
        "inactive baseline is accepted");

  const std::array transient{Clean(2, true), Clean(3, true), Clean(4, false)};
  const auto result = normalizer.ProcessBoundary(transient);
  Check(result.valid() && !result.initial_active && !result.final_active &&
            result.assertions == 1 && result.withdrawals == 1 &&
            result.idempotent_repeats == 1 &&
            result.same_boundary_transient && result.input_count == 3 &&
            result.output_count == 3 && result.error_count == 0 &&
            result.input_output_error_equation_valid &&
            result.transition_equation_valid && !normalizer.active(),
        "Show-to-Hide is a same-boundary transient, not persistent Loading");
}

void TestFailuresAreTransactionalAndFailClosed() {
  BoundaryNormalizer normalizer;
  const std::array baseline{Clean(1, true)};
  Check(normalizer.ProcessBoundary(baseline).valid() && normalizer.active(),
        "active baseline is retained");

  auto unusable = Clean(2, false);
  unusable.usable = false;
  unusable.sequence = 3;
  const std::array dirty{Clean(2, false), unusable, Clean(4, false)};
  const auto rejected = normalizer.ProcessBoundary(dirty);
  Check(!rejected.valid() &&
            rejected.status == NormalizationStatus::UnusableEvidence &&
            rejected.input_count == 3 && rejected.output_count == 0 &&
            rejected.error_count == 3 &&
            rejected.input_output_error_equation_valid &&
            rejected.transition_equation_valid && !normalizer.has_state(),
        "one unusable record rejects the entire batch and invalidates state");

  const std::array gap{Clean(6, false), Clean(8, true)};
  const auto noncontiguous = normalizer.ProcessBoundary(gap);
  Check(!noncontiguous.valid() &&
            noncontiguous.status ==
                NormalizationStatus::NoncontiguousSequence &&
            noncontiguous.output_count == 0 && noncontiguous.error_count == 2 &&
            !normalizer.has_state(),
        "sequence gaps fail closed and keep diagnostic state unknown");

  const std::array wrap{Clean(std::numeric_limits<std::uint64_t>::max(), false),
                        Clean(1, true)};
  Check(normalizer.ProcessBoundary(wrap).status ==
            NormalizationStatus::NoncontiguousSequence &&
            !normalizer.has_state(),
        "sequence wrap is not treated as contiguous");

  const std::array spoofed = [] {
    auto value = Clean(2, true);
    value.observation.active_byte = 0;
    return std::array{value};
  }();
  Check(normalizer.ProcessBoundary(spoofed).status ==
            NormalizationStatus::UnusableEvidence &&
            !normalizer.has_state(),
        "derived usable=true cannot bypass the structural contract");

  const auto empty = normalizer.ProcessBoundary({});
  Check(!empty.valid() && empty.status == NormalizationStatus::EmptyBoundary &&
            empty.input_count == 0 && empty.output_count == 0 &&
            empty.error_count == 0 &&
            empty.input_output_error_equation_valid &&
            empty.transition_equation_valid && !normalizer.has_state(),
        "empty batches are explicit, balanced, and non-mutating");

  const std::array reestablish{Clean(3, false)};
  const auto clean_again = normalizer.ProcessBoundary(reestablish);
  Check(clean_again.valid() && clean_again.establishment_count == 1 &&
            normalizer.has_state() && !normalizer.active(),
        "the exactly-next clean batch can re-establish after dirty evidence");

  normalizer.Close();
  normalizer.Close();
  const std::array after_close{Clean(4, true)};
  const auto closed = normalizer.ProcessBoundary(after_close);
  Check(closed.status == NormalizationStatus::Closed &&
            closed.output_count == 0 && closed.error_count == 1 &&
            closed.input_count == closed.unusable_count &&
            closed.observation_equation_valid &&
            closed.operation_equation_valid &&
            normalizer.has_state() && !normalizer.active(),
        "Close is idempotent and post-close reduction fails closed");

  const auto totals = normalizer.SnapshotCounters();
  Check(totals.batches == 8 && totals.normalized_batches == 2 &&
            totals.empty_batches == 1 && totals.invalid_batches == 5 &&
            totals.observations == 11 && totals.outputs == 2 &&
            totals.errors == 9 && totals.usable == 8 &&
            totals.unusable == 3 && totals.show == 3 && totals.hide == 5 &&
            totals.establishments == 2 && totals.assertions == 0 &&
            totals.withdrawals == 0 && totals.idempotent_repeats == 0 &&
            totals.transient_batches == 0 && totals.closed_rejections == 1 &&
            totals.sequence_zero_batches == 0 &&
            totals.noncontiguous_sequence_batches == 2 &&
            totals.state_invalidations == 1 &&
            totals.state_reestablishments == 1 && totals.EquationsValid(),
        "dirty, empty, recovery, and closed summaries accumulate exactly");

  normalizer.Reset();
  const auto reset = normalizer.SnapshotCounters();
  Check(!normalizer.has_state() && !normalizer.active() &&
            !normalizer.closed() && normalizer.expected_sequence() == 1 &&
            reset.batches == 0 && reset.observations == 0 &&
            reset.EquationsValid(),
        "Reset clears all lifecycle state and cumulative diagnostic counters");
}

void TestZeroSequenceIsDistinctAndCanReestablish() {
  BoundaryNormalizer normalizer;
  const std::array zero{Clean(0, true)};
  const auto rejected = normalizer.ProcessBoundary(zero);
  Check(rejected.status == NormalizationStatus::SequenceZero &&
            rejected.usable_count == 1 && rejected.unusable_count == 0 &&
            rejected.observation_equation_valid &&
            rejected.operation_equation_valid && !normalizer.has_state() &&
            normalizer.expected_sequence() == 1,
        "zero sequence is a sequencing error, not structural unusability");

  const std::array next{Clean(1, true)};
  const auto reestablished = normalizer.ProcessBoundary(next);
  Check(reestablished.valid() && reestablished.establishment_count == 1 &&
            reestablished.final_active && normalizer.expected_sequence() == 2,
        "a clean globally expected record re-establishes after sequence zero");
  const auto counters = normalizer.SnapshotCounters();
  Check(counters.batches == 2 && counters.normalized_batches == 1 &&
            counters.invalid_batches == 1 &&
            counters.sequence_zero_batches == 1 &&
            counters.observations == 2 && counters.outputs == 1 &&
            counters.errors == 1 && counters.usable == 2 &&
            counters.show == 2 && counters.establishments == 1 &&
            counters.state_invalidations == 0 &&
            counters.state_reestablishments == 1 && counters.EquationsValid(),
        "sequence-zero rejection and recovery counters are exact");
}

void TestDuplicateAndReverseSequencesFailClosed() {
  BoundaryNormalizer duplicate_normalizer;
  const std::array duplicate{Clean(1, false), Clean(1, true)};
  const auto duplicate_result =
      duplicate_normalizer.ProcessBoundary(duplicate);
  Check(duplicate_result.status ==
            NormalizationStatus::NoncontiguousSequence &&
            duplicate_result.output_count == 0 &&
            duplicate_result.error_count == duplicate.size() &&
            !duplicate_normalizer.has_state(),
        "a duplicate sequence rejects the whole boundary batch");

  BoundaryNormalizer reverse_normalizer;
  const std::array reverse{Clean(2, false), Clean(1, true)};
  const auto reverse_result = reverse_normalizer.ProcessBoundary(reverse);
  Check(reverse_result.status ==
            NormalizationStatus::NoncontiguousSequence &&
            reverse_result.output_count == 0 &&
            reverse_result.error_count == reverse.size() &&
            !reverse_normalizer.has_state(),
        "a reversed sequence rejects the whole boundary batch");
}

void TestArtifactShapedCumulativeCounters() {
  BoundaryNormalizer normalizer;
  constexpr std::size_t kRepeatedHides = 3035;
  std::vector<Evidence> hides;
  hides.reserve(kRepeatedHides);
  for (std::uint64_t sequence = 1; sequence <= kRepeatedHides; ++sequence)
    hides.push_back(Clean(sequence, false));

  const auto repeated = normalizer.ProcessBoundary(hides);
  Check(repeated.valid() && repeated.establishment_count == 1 &&
            repeated.hide_count == kRepeatedHides &&
            repeated.idempotent_repeats == kRepeatedHides - 1 &&
            !repeated.same_boundary_transient && repeated.equations_valid(),
        "artifact-shaped repeated hides retain exact idempotent cardinality");

  const std::array transient_one{Clean(3036, true), Clean(3037, false)};
  const std::array transient_two{Clean(3038, true), Clean(3039, false)};
  Check(normalizer.ProcessBoundary(transient_one).same_boundary_transient &&
            normalizer.ProcessBoundary(transient_two).same_boundary_transient &&
            !normalizer.active(),
        "multiple boundaries independently classify transient Show-to-Hide");

  const auto counters = normalizer.SnapshotCounters();
  Check(counters.batches == 3 && counters.normalized_batches == 3 &&
            counters.empty_batches == 0 && counters.invalid_batches == 0 &&
            counters.observations == 3039 && counters.outputs == 3039 &&
            counters.errors == 0 && counters.usable == 3039 &&
            counters.unusable == 0 && counters.show == 2 &&
            counters.hide == 3037 && counters.establishments == 1 &&
            counters.assertions == 2 && counters.withdrawals == 2 &&
            counters.idempotent_repeats == 3034 &&
            counters.transient_batches == 2 &&
            counters.state_invalidations == 0 &&
            counters.state_reestablishments == 0 && counters.EquationsValid(),
        "cumulative snapshot exactly sums artifact-shaped boundary summaries");
}

} // namespace

int main() {
  TestBaselinePersistenceAndPerBoundaryEvents();
  TestSameBoundaryTransientAndEquations();
  TestFailuresAreTransactionalAndFailClosed();
  TestZeroSequenceIsDistinctAndCanReestablish();
  TestDuplicateAndReverseSequencesFailClosed();
  TestArtifactShapedCumulativeCounters();
  std::cout << "loading screen boundary normalizer tests passed\n";
  return 0;
}
