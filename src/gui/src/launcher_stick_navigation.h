#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>

namespace thps {

using LauncherStickDeviceId = std::uint64_t;

enum class LauncherStickAxis : std::uint8_t {
  Horizontal = 0,
  Vertical = 1,
};

enum class LauncherNavigationDirection : std::uint8_t {
  Up = 0,
  Down = 1,
  Left = 2,
  Right = 3,
};

struct LauncherNavigationEvent {
  LauncherStickDeviceId device = 0;
  LauncherNavigationDirection direction = LauncherNavigationDirection::Up;

  friend bool operator==(const LauncherNavigationEvent&,
                         const LauncherNavigationEvent&) = default;
};

// Turns the launcher's left stick into discrete edge and held-repeat
// navigation. The policy owns only current-process device state; SDL
// opening/closing, the monotonic clock, and RmlUi delivery remain with the
// caller.
class LauncherStickNavigationPolicy final {
 public:
  using Clock = std::chrono::steady_clock;
  using TimePoint = Clock::time_point;

  static constexpr std::int32_t kEngageThreshold = 19660;
  static constexpr std::int32_t kReleaseThreshold = 13107;
  static constexpr std::chrono::milliseconds kInitialRepeatDelay{400};
  static constexpr std::chrono::milliseconds kRepeatCadence{100};

  void ConnectGamepad(LauncherStickDeviceId device) {
    if (device == 0) return;
    const auto at = LowerBound(device);
    if (at != gamepads_.end() && at->device == device) return;
    gamepads_.insert(at, {.device = device,
                          .horizontal = 0,
                          .vertical = 0,
                          .engaged = std::nullopt});
  }

  [[nodiscard]] bool DisconnectGamepad(LauncherStickDeviceId device) {
    const auto at = LowerBound(device);
    if (at == gamepads_.end() || at->device != device) return false;
    if (repeat_owner_ && repeat_owner_->event.device == device)
      repeat_owner_.reset();
    gamepads_.erase(at);
    return true;
  }

  [[nodiscard]] std::optional<LauncherNavigationEvent> ObserveLeftAxis(
      LauncherStickDeviceId device, LauncherStickAxis axis,
      std::int16_t value, TimePoint now = TimePoint{}) {
    const auto at = LowerBound(device);
    if (at == gamepads_.end() || at->device != device) return std::nullopt;

    switch (axis) {
      case LauncherStickAxis::Horizontal:
        at->horizontal = value;
        break;
      case LauncherStickAxis::Vertical:
        at->vertical = value;
        break;
      default:
        return std::nullopt;
    }

    // Repeat ownership follows only the component which produced its
    // direction. Releasing that component cancels repeat immediately even if
    // a cached orthogonal deflection keeps the whole-stick engagement latch
    // alive; the cached component is still never promoted.
    if (repeat_owner_ && repeat_owner_->event.device == device &&
        DirectionReleased(repeat_owner_->event.direction, *at))
      repeat_owner_.reset();

    if (at->engaged) {
      if (const auto reversal = DirectReversal(*at->engaged, axis, *at)) {
        at->engaged = *reversal;
        BeginRepeat(device, *reversal, now);
        return LauncherNavigationEvent{device, *reversal};
      }
      // Do not promote a cached diagonal component when SDL reports the two
      // axes returning to center in separate events. The whole stick must be
      // inside the release band before a later excursion can navigate again.
      if (Magnitude(at->horizontal) > kReleaseThreshold ||
          Magnitude(at->vertical) > kReleaseThreshold)
        return std::nullopt;
      at->engaged.reset();
    }

    const std::int32_t horizontal = Magnitude(at->horizontal);
    const std::int32_t vertical = Magnitude(at->vertical);
    if (horizontal < kEngageThreshold && vertical < kEngageThreshold)
      return std::nullopt;

    // Vertical wins exact ties because the launcher is primarily a stack of
    // rows. Once engaged, the selected direction owns the whole stick until
    // both axes release; only a fresh same-axis sign reversal can bypass that.
    LauncherNavigationDirection direction;
    if (vertical >= horizontal) {
      direction = at->vertical < 0 ? LauncherNavigationDirection::Up
                                   : LauncherNavigationDirection::Down;
    } else {
      direction = at->horizontal < 0 ? LauncherNavigationDirection::Left
                                     : LauncherNavigationDirection::Right;
    }
    at->engaged = direction;
    BeginRepeat(device, direction, now);
    return LauncherNavigationEvent{device, direction};
  }

  // Returns at most one pulse per UI-loop poll. A late poll rebases from the
  // observed time instead of replaying missed intervals as a catch-up burst.
  [[nodiscard]] std::optional<LauncherNavigationEvent> PollRepeat(
      TimePoint now) {
    if (!repeat_owner_) return std::nullopt;
    const auto at = LowerBound(repeat_owner_->event.device);
    if (at == gamepads_.end() ||
        at->device != repeat_owner_->event.device || !at->engaged ||
        *at->engaged != repeat_owner_->event.direction ||
        DirectionReleased(repeat_owner_->event.direction, *at)) {
      repeat_owner_.reset();
      return std::nullopt;
    }
    if (now < repeat_owner_->deadline) return std::nullopt;

    const LauncherNavigationEvent event = repeat_owner_->event;
    repeat_owner_->deadline = now + kRepeatCadence;
    return event;
  }

 private:
  struct GamepadState {
    LauncherStickDeviceId device = 0;
    std::int16_t horizontal = 0;
    std::int16_t vertical = 0;
    std::optional<LauncherNavigationDirection> engaged;
  };

  struct RepeatOwner {
    LauncherNavigationEvent event;
    TimePoint deadline;
  };

  using Iterator = std::vector<GamepadState>::iterator;

  [[nodiscard]] Iterator LowerBound(LauncherStickDeviceId device) {
    return std::lower_bound(
        gamepads_.begin(), gamepads_.end(), device,
        [](const GamepadState& gamepad, LauncherStickDeviceId sought) {
          return gamepad.device < sought;
        });
  }

  [[nodiscard]] static constexpr std::int32_t Magnitude(
      std::int16_t value) noexcept {
    const std::int32_t widened = value;
    return widened < 0 ? -widened : widened;
  }

  [[nodiscard]] static constexpr bool DirectionReleased(
      LauncherNavigationDirection direction,
      const GamepadState& state) noexcept {
    switch (direction) {
      case LauncherNavigationDirection::Up:
        return state.vertical >= -kReleaseThreshold;
      case LauncherNavigationDirection::Down:
        return state.vertical <= kReleaseThreshold;
      case LauncherNavigationDirection::Left:
        return state.horizontal >= -kReleaseThreshold;
      case LauncherNavigationDirection::Right:
        return state.horizontal <= kReleaseThreshold;
    }
    return true;
  }

  void BeginRepeat(LauncherStickDeviceId device,
                   LauncherNavigationDirection direction, TimePoint now) {
    repeat_owner_ = RepeatOwner{{device, direction},
                                now + kInitialRepeatDelay};
  }

  [[nodiscard]] static constexpr std::optional<LauncherNavigationDirection>
  DirectReversal(LauncherNavigationDirection direction,
                 LauncherStickAxis observed_axis,
                 const GamepadState& state) noexcept {
    const bool horizontal_released =
        Magnitude(state.horizontal) <= kReleaseThreshold;
    const bool vertical_released =
        Magnitude(state.vertical) <= kReleaseThreshold;
    switch (direction) {
      case LauncherNavigationDirection::Up:
        if (observed_axis == LauncherStickAxis::Vertical &&
            state.vertical >= kEngageThreshold && horizontal_released)
          return LauncherNavigationDirection::Down;
        break;
      case LauncherNavigationDirection::Down:
        if (observed_axis == LauncherStickAxis::Vertical &&
            state.vertical <= -kEngageThreshold && horizontal_released)
          return LauncherNavigationDirection::Up;
        break;
      case LauncherNavigationDirection::Left:
        if (observed_axis == LauncherStickAxis::Horizontal &&
            state.horizontal >= kEngageThreshold && vertical_released)
          return LauncherNavigationDirection::Right;
        break;
      case LauncherNavigationDirection::Right:
        if (observed_axis == LauncherStickAxis::Horizontal &&
            state.horizontal <= -kEngageThreshold && vertical_released)
          return LauncherNavigationDirection::Left;
        break;
    }
    return std::nullopt;
  }

  std::vector<GamepadState> gamepads_;
  std::optional<RepeatOwner> repeat_owner_;
};

// Right-stick viewport scrolling (plan §2.3). Unlike the left stick this is
// analogue: speed follows deflection, so a long licence list can be flicked
// through and a small nudge moves a line. The policy owns only the latest
// vertical value per device and turns it into a per-poll scroll step from the
// caller's monotonic clock; SDL and RmlUi stay with the caller.
class LauncherScrollPolicy final {
 public:
  using Clock = std::chrono::steady_clock;
  using TimePoint = Clock::time_point;

  static constexpr std::int32_t kDeadzone = 8000;
  // dp per second at full deflection, shaped by a squared response curve.
  static constexpr float kMaxSpeed = 1100.0f;
  // A stalled UI loop must not turn into one giant jump.
  static constexpr std::chrono::milliseconds kMaxStep{50};

  void ConnectGamepad(LauncherStickDeviceId device) {
    if (device == 0) return;
    for (const auto& pad : pads_)
      if (pad.device == device) return;
    pads_.push_back({device, 0});
  }

  [[nodiscard]] bool DisconnectGamepad(LauncherStickDeviceId device) {
    for (auto it = pads_.begin(); it != pads_.end(); ++it) {
      if (it->device == device) {
        pads_.erase(it);
        if (pads_.empty()) last_.reset();
        return true;
      }
    }
    return false;
  }

  void ObserveRightVertical(LauncherStickDeviceId device, std::int16_t value) {
    for (auto& pad : pads_) {
      if (pad.device == device) {
        pad.vertical = value;
        return;
      }
    }
  }

  // Positive = scroll content down (stick pushed down). Returns 0 when no
  // admitted device is outside the deadzone. The first poll after a release
  // starts a fresh clock rather than integrating the idle gap.
  [[nodiscard]] float Poll(TimePoint now) {
    std::int32_t strongest = 0;
    for (const auto& pad : pads_) {
      const std::int32_t v = pad.vertical;
      if ((v < 0 ? -v : v) > (strongest < 0 ? -strongest : strongest))
        strongest = v;
    }
    const std::int32_t magnitude = strongest < 0 ? -strongest : strongest;
    if (magnitude <= kDeadzone) {
      last_.reset();
      return 0.0f;
    }
    if (!last_) {
      last_ = now;
      return 0.0f;
    }
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - *last_);
    last_ = now;
    if (elapsed < std::chrono::milliseconds{0}) return 0.0f;
    if (elapsed > kMaxStep) elapsed = kMaxStep;
    const float span = 32767.0f - static_cast<float>(kDeadzone);
    float t = (static_cast<float>(magnitude) - static_cast<float>(kDeadzone)) /
              span;
    if (t > 1.0f) t = 1.0f;
    const float speed = kMaxSpeed * t * t;
    const float step = speed * (static_cast<float>(elapsed.count()) / 1000.0f);
    return strongest < 0 ? -step : step;
  }

 private:
  struct Pad {
    LauncherStickDeviceId device = 0;
    std::int16_t vertical = 0;
  };
  std::vector<Pad> pads_;
  std::optional<TimePoint> last_;
};

}  // namespace thps
