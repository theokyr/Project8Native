#include "script_input_sequence.h"

#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

using namespace rexglue_script_input;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "script_input_sequence_test: " << message << '\n';
    std::exit(1);
  }
}

bool Neutral(const SequencePadState& pad) {
  return pad.buttons == 0 && pad.axes == std::array<std::int16_t, 4>{} &&
         pad.triggers == std::array<std::uint8_t, 2>{};
}

SequenceStep Button(std::uint16_t button, std::uint16_t key, int duration = 100) {
  SequenceStep step{.kind = SequenceStepKind::State, .duration_ms = duration};
  step.pad.buttons = button;
  step.pad.virtual_key = key;
  return step;
}

void LoadingStallPreservesEveryPulseAndNeutralRelease() {
  SequenceStep axis{.kind = SequenceStepKind::State, .duration_ms = 250};
  axis.pad.axes[0] = -20000;
  SequenceStep trigger{.kind = SequenceStepKind::State, .duration_ms = 100};
  trigger.pad.triggers[1] = 255;
  ScriptInputSequence sequence({
      {.kind = SequenceStepKind::Delay, .duration_ms = 50},
      Button(1, 11), Button(2, 12), axis, trigger,
      {.kind = SequenceStepKind::Mark, .value = "after", .ordinal = 1}});
  Check(Neutral(sequence.Poll(0, 0, {}).pad), "setup delay is neutral");
  auto result = sequence.Poll(5000, 5000, {});
  Check(result.status.logical_time_ms == 50 && Neutral(result.pad),
        "a long stall finishes only the current delay and discards overshoot");
  result = sequence.Poll(5001, 5001, {});
  Check(result.pad.buttons == 1 && result.pressed_key == 11,
        "first pulse is presented even though its old absolute window passed");
  result = sequence.Poll(9000, 9000, {});
  Check(Neutral(result.pad) && result.released_key == 11 &&
            result.status.logical_time_ms == 150 && !result.control,
        "pulse gets a separate neutral release without running later actions");
  result = sequence.Poll(9001, 9001, {});
  Check(result.pad.buttons == 2 && result.pressed_key == 12,
        "the second pulse begins after the observed release");
  result = sequence.Poll(20000, 20000, {});
  Check(Neutral(result.pad) && result.released_key == 12,
        "the second pulse also releases despite another loading stall");
  result = sequence.Poll(20001, 20001, {});
  Check(result.pad.axes[0] == -20000, "axis activation is observed");
  result = sequence.Poll(30000, 30000, {});
  Check(Neutral(result.pad), "axis release is observed");
  result = sequence.Poll(30001, 30001, {});
  Check(result.pad.triggers[1] == 255, "trigger activation is observed");
  result = sequence.Poll(40000, 40000, {});
  Check(Neutral(result.pad) && !result.control, "trigger release precedes the mark");
  result = sequence.Poll(40001, 40001, {});
  Check(result.control && result.control->value == "after" &&
            result.status.logical_time_ms == 600 && result.status.completed,
        "the mark follows all observed states on the logical sequence clock");
}

void CommandWaitAndMarkKeepSourceOrder() {
  ScriptInputSequence sequence({
      {.kind = SequenceStepKind::Command, .value = "warp", .ordinal = 1},
      {.kind = SequenceStepKind::Wait, .duration_ms = 1000, .value = "pose_ready"},
      {.kind = SequenceStepKind::Mark, .value = "capture", .ordinal = 1}});
  int observations = 0;
  bool ready = false;
  const auto condition = [&](std::string_view name) {
    Check(name == "pose_ready", "the named condition is preserved");
    ++observations;
    return ready;
  };
  auto result = sequence.Poll(100, 100, condition, false);
  Check(!result.control && result.status.step == 0,
        "missing command observer does not lose or overtake the command");
  result = sequence.Poll(200, 200, condition);
  Check(result.control && result.control->kind == SequenceStepKind::Command &&
            observations == 0, "command dispatch occurs before checking readiness");
  result = sequence.Poll(210, 210, condition);
  Check(result.wait_started && result.status.waiting && observations == 1 &&
            !result.control && Neutral(result.pad), "wait begins on a later state poll");
  result = sequence.Poll(500, 50000, condition);
  Check(result.status.waiting && result.status.logical_time_ms == 0 && observations == 2,
        "a wait freezes logical time despite advancing input time");
  ready = true;
  result = sequence.Poll(600, 60000, condition);
  Check(result.wait_ready && !result.control && Neutral(result.pad) && observations == 3,
        "readiness releases the wait with a neutral state before its mark");
  result = sequence.Poll(610, 60010, condition);
  Check(result.control && result.control->kind == SequenceStepKind::Mark &&
            result.control->value == "capture" && observations == 3,
        "capture occurs once after the acknowledged condition");
  Check(!sequence.Poll(9000, 90000, condition).control,
        "a completed sequence cannot repeat its mark");
}

void KeystrokeReadsCannotFastForwardAWaitOrPulse() {
  ScriptInputSequence sequence({
      {.kind = SequenceStepKind::Wait, .duration_ms = 1000, .value = "frontend"},
      Button(1, 11)});
  int observations = 0;
  const auto condition = [&](std::string_view) { ++observations; return false; };
  const auto waiting = sequence.Poll(0, 0, condition);
  for (int i = 0; i != 1000; ++i) {
    // The driver's keystroke path reads queued edges/status only, never Poll.
    const auto& status = sequence.status();
    Check(status.waiting && status.step == waiting.status.step &&
              status.logical_time_ms == 0 && observations == 1,
          "read-only consumers cannot advance or re-evaluate a sequence");
  }
}

void HostDeadlineFailsClosedWhenSimulationStops() {
  ScriptInputSequence sequence({
      {.kind = SequenceStepKind::Wait, .duration_ms = 500, .value = "skater"},
      {.kind = SequenceStepKind::Command, .value = "warp", .ordinal = 1},
      {.kind = SequenceStepKind::Mark, .value = "capture", .ordinal = 1}});
  Check(sequence.Poll(100, 0, {}).status.waiting, "missing condition observer stays pending");
  auto result = sequence.Poll(600, 0, [](std::string_view) { return false; });
  Check(result.wait_timeout && result.wait_elapsed_ms == 500 && result.status.failed &&
            !result.status.waiting && Neutral(result.pad),
        "host timeout expires even when poll/input time does not advance");
  for (int i = 0; i != 3; ++i) {
    result = sequence.Poll(10000 + i, 10000 + i, [](std::string_view) { return true; });
    Check(result.status.failed && !result.control && !result.wait_ready &&
              Neutral(result.pad), "late readiness cannot fire downstream work after failure");
  }
  ScriptInputSequence late({
      {.kind = SequenceStepKind::Wait, .duration_ms = 500, .value = "skater"}});
  (void)late.Poll(100, 0, {});
  Check(late.Poll(601, 1, [](std::string_view) { return true; }).wait_timeout,
        "a condition first observed after the deadline does not override timeout");
}

}  // namespace

int main() {
  LoadingStallPreservesEveryPulseAndNeutralRelease();
  CommandWaitAndMarkKeepSourceOrder();
  KeystrokeReadsCannotFastForwardAWaitOrPulse();
  HostDeadlineFailsClosedWhenSimulationStops();
  return 0;
}
