#include "pause_state_reader.h"

#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

using namespace thps8::state;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "pause_state_reader_test: " << message << '\n';
    std::exit(1);
  }
}

struct ScriptedReader {
  std::vector<std::uint8_t> values;
  std::size_t calls = 0;
  std::size_t fail_on_call = 0;
  bool contract_violation = false;

  static bool Read(void* context, std::uint32_t address, void* destination,
                   std::size_t byte_count) {
    auto& reader = *static_cast<ScriptedReader*>(context);
    ++reader.calls;
    if (address != kPauseStateByte || byte_count != 1u) {
      reader.contract_violation = true;
      return false;
    }
    if (reader.fail_on_call == reader.calls ||
        reader.calls > reader.values.size()) {
      return false;
    }
    *static_cast<std::uint8_t*>(destination) =
        reader.values[reader.calls - 1u];
    return true;
  }
};

PauseReadResult Read(ScriptedReader& reader, PauseReaderLimits limits = {}) {
  return ReadPauseState(&ScriptedReader::Read, &reader, limits);
}

void ReadsStableRunningAndPausedStates() {
  ScriptedReader running{{0u, 0u, 0u, 0u}};
  const auto running_result = Read(running);
  Check(running_result.state == PauseReadState::Running &&
            running_result.reason == PauseUnavailableReason::None &&
            running_result.reads_attempted == 4u,
        "four stable zero reads report running");
  Check(!running.contract_violation,
        "the callback receives only the canonical one-byte read");

  ScriptedReader paused{{0xffu, 0xffu, 0xffu, 0xffu}};
  const auto paused_result = Read(paused);
  Check(paused_result.state == PauseReadState::Paused &&
            paused_result.reason == PauseUnavailableReason::None &&
            paused_result.reads_attempted == 4u,
        "every stable nonzero byte reports paused");
}

void RejectsTornReads() {
  ScriptedReader adjacent{{0u, 1u, 1u, 1u}};
  const auto adjacent_result = Read(adjacent);
  Check(adjacent_result.state == PauseReadState::Unavailable &&
            adjacent_result.reason == PauseUnavailableReason::TornSnapshot &&
            adjacent_result.reads_attempted == 2u,
        "a tear within one paired observation fails closed immediately");

  ScriptedReader between_passes{{0u, 0u, 1u, 1u}};
  const auto between_result = Read(between_passes);
  Check(between_result.state == PauseReadState::Unavailable &&
            between_result.reason ==
                PauseUnavailableReason::TornSnapshot &&
            between_result.reads_attempted == 4u,
        "two internally stable but different passes cannot publish state");
}

void BoundsCallbackReadsExactly() {
  ScriptedReader zero_budget{{0u, 0u, 0u, 0u}};
  const auto zero_result = Read(zero_budget, {.max_reads = 0});
  Check(zero_result.reason ==
            PauseUnavailableReason::ReadBudgetExhausted &&
            zero_result.reads_attempted == 0u && zero_budget.calls == 0u,
        "a zero budget performs no callback reads");

  ScriptedReader short_budget{{0u, 0u, 0u, 0u}};
  const auto short_result = Read(short_budget, {.max_reads = 3});
  Check(short_result.reason ==
            PauseUnavailableReason::ReadBudgetExhausted &&
            short_result.reads_attempted == 3u && short_budget.calls == 3u,
        "the shared budget cannot be exceeded by the second pass");
}

void ClosesReadFailuresDeterministically() {
  ScriptedReader failed{{0u, 0u, 0u, 0u}};
  failed.fail_on_call = 3u;
  const auto failed_result = Read(failed);
  Check(failed_result.state == PauseReadState::Unavailable &&
            failed_result.reason == PauseUnavailableReason::ReadFailure &&
            failed_result.reads_attempted == 3u,
        "a callback failure in either pass remains unavailable");

  const auto missing = ReadPauseState(nullptr, nullptr);
  Check(missing.state == PauseReadState::Unavailable &&
            missing.reason == PauseUnavailableReason::ReadFailure &&
            missing.reads_attempted == 0u,
        "a missing callback fails closed without attempting a read");
}

}  // namespace

int main() {
  ReadsStableRunningAndPausedStates();
  RejectsTornReads();
  BoundsCallbackReadsExactly();
  ClosesReadFailuresDeterministically();
  return 0;
}
