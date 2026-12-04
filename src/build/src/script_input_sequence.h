#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rexglue_script_input {

enum class SequenceStepKind { Delay, State, Command, Mark, Wait };

struct SequencePadState {
  std::uint16_t buttons = 0;
  std::array<std::int16_t, 4> axes{};
  std::array<std::uint8_t, 2> triggers{};
  std::uint16_t virtual_key = 0;
};

struct SequenceStep {
  SequenceStepKind kind = SequenceStepKind::Delay;
  // State/delay duration or wait's host-time timeout.
  std::int64_t duration_ms = 0;
  std::string value{};
  SequencePadState pad{};
  std::size_t ordinal = 0;
};

struct SequenceStatus {
  bool waiting = false;
  bool failed = false;
  bool completed = false;
  std::size_t step = 0;  // Zero-based index; size when completed.
  std::int64_t logical_time_ms = 0;
  std::string wait_condition;
};

struct SequenceControlEvent {
  SequenceStepKind kind;
  std::string value;
  std::size_t ordinal;
};

struct SequencePollResult {
  SequencePadState pad;
  std::uint16_t pressed_key = 0;
  std::uint16_t released_key = 0;
  std::optional<SequenceControlEvent> control;
  bool wait_started = false;
  bool wait_ready = false;
  bool wait_timeout = false;
  std::string wait_condition;
  std::int64_t wait_elapsed_ms = 0;
  SequenceStatus status;
};

// Pure transition policy, serialized by its owning input driver. It never
// consults the host clock itself. One state poll can enter/finish at most one
// action; a pulse's active state and neutral release therefore both reach the
// guest even across a loading stall. Overshoot is discarded at every boundary
// rather than spending it on downstream actions. Commands, waits and marks
// retain source order even when their nominal logical timestamp is identical.
class ScriptInputSequence {
 public:
  explicit ScriptInputSequence(std::vector<SequenceStep> steps = {})
      : steps_(std::move(steps)) {
    status_.completed = steps_.empty();
  }

  [[nodiscard]] const SequenceStatus& status() const { return status_; }

  [[nodiscard]] SequencePollResult Poll(
      std::int64_t wall_ms, std::int64_t input_ms,
      const std::function<bool(std::string_view)>& condition,
      bool command_observer_ready = true) {
    SequencePollResult result;
    if (status_.failed || status_.completed) {
      result.status = status_;
      return result;
    }
    const auto& step = steps_[status_.step];
    const bool entering = !entered_;
    if (entering) {
      entered_ = true;
      step_input_ms_ = input_ms;
      step_wall_ms_ = wall_ms;
      step_logical_ms_ = status_.logical_time_ms;
    }
    switch (step.kind) {
      case SequenceStepKind::State:
        if (entering) {
          result.pad = step.pad;
          result.pressed_key = step.pad.virtual_key;
        } else if (input_ms - step_input_ms_ >= step.duration_ms) {
          status_.logical_time_ms = step_logical_ms_ + step.duration_ms;
          result.released_key = step.pad.virtual_key;
          Advance();  // Return neutral for this poll, including back-to-back pulses.
        } else {
          status_.logical_time_ms = step_logical_ms_ +
              std::max<std::int64_t>(0, input_ms - step_input_ms_);
          result.pad = step.pad;
        }
        break;
      case SequenceStepKind::Delay:
        status_.logical_time_ms = step_logical_ms_ + std::clamp<std::int64_t>(
            input_ms - step_input_ms_, 0, step.duration_ms);
        if (input_ms - step_input_ms_ >= step.duration_ms) Advance();
        break;
      case SequenceStepKind::Command:
        if (command_observer_ready) {
          result.control = SequenceControlEvent{step.kind, step.value, step.ordinal};
          Advance();
        }
        break;
      case SequenceStepKind::Mark:
        result.control = SequenceControlEvent{step.kind, step.value, step.ordinal};
        Advance();
        break;
      case SequenceStepKind::Wait:
        status_.waiting = true;
        status_.wait_condition = step.value;
        result.wait_started = entering;
        result.wait_condition = step.value;
        result.wait_elapsed_ms = std::max<std::int64_t>(0, wall_ms - step_wall_ms_);
        // Exactly one readiness observation per state poll, even when the
        // first observation is already true. No guest state is changed here.
        if (const bool ready = condition && condition(step.value);
            result.wait_elapsed_ms >= step.duration_ms) {
          result.wait_timeout = true;
          status_.failed = true;
          status_.waiting = false;
        } else if (ready) {
          result.wait_ready = true;
          Advance();
        }
        break;
    }
    result.status = status_;
    return result;
  }

 private:
  void Advance() {
    ++status_.step;
    entered_ = false;
    status_.waiting = false;
    status_.wait_condition.clear();
    status_.completed = status_.step == steps_.size();
  }

  std::vector<SequenceStep> steps_;
  SequenceStatus status_;
  bool entered_ = false;
  std::int64_t step_input_ms_ = 0;
  std::int64_t step_wall_ms_ = 0;
  std::int64_t step_logical_ms_ = 0;
};

}  // namespace rexglue_script_input
