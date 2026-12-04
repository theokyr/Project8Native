#include "launcher_input_source.h"

#include <algorithm>
#include <utility>

namespace thps {

bool LauncherInputSourceTracker::SetActive(LauncherInputSourceSnapshot next) {
  if (active_ == next) return false;
  active_ = std::move(next);
  return true;
}

const LauncherInputSourceTracker::ConnectedGamepad*
LauncherInputSourceTracker::FindConnected(LauncherInputDeviceId device) const {
  const auto at = std::lower_bound(
      connected_gamepads_.begin(), connected_gamepads_.end(), device,
      [](const ConnectedGamepad& gamepad, LauncherInputDeviceId sought) {
        return gamepad.device < sought;
      });
  return at != connected_gamepads_.end() && at->device == device ? &*at
                                                                 : nullptr;
}

void LauncherInputSourceTracker::ConnectGamepad(
    LauncherInputDeviceId device, LauncherGamepadPromptStyle prompt) {
  if (device == 0) return;
  const auto at = std::lower_bound(
      connected_gamepads_.begin(), connected_gamepads_.end(), device,
      [](const ConnectedGamepad& gamepad, LauncherInputDeviceId sought) {
        return gamepad.device < sought;
      });
  if (at != connected_gamepads_.end() && at->device == device) {
    at->prompt = prompt;
    return;
  }
  connected_gamepads_.insert(at, {.device = device, .prompt = prompt});
}

bool LauncherInputSourceTracker::DisconnectGamepad(
    LauncherInputDeviceId device) {
  const auto at = std::lower_bound(
      connected_gamepads_.begin(), connected_gamepads_.end(), device,
      [](const ConnectedGamepad& gamepad, LauncherInputDeviceId sought) {
        return gamepad.device < sought;
      });
  if (at == connected_gamepads_.end() || at->device != device) return false;
  connected_gamepads_.erase(at);
  if (active_.kind == LauncherInputSourceKind::Gamepad &&
      active_.gamepad == device) {
    return SetActive({});
  }
  return false;
}

bool LauncherInputSourceTracker::ActivateKeyboard() {
  return SetActive({.kind = LauncherInputSourceKind::Keyboard});
}

bool LauncherInputSourceTracker::ActivateMouseButton() {
  return SetActive({.kind = LauncherInputSourceKind::Mouse});
}

bool LauncherInputSourceTracker::ActivateMouseMotion(float delta_x,
                                                      float delta_y) {
  if (delta_x == 0.0f && delta_y == 0.0f) return false;
  return SetActive({.kind = LauncherInputSourceKind::Mouse});
}

bool LauncherInputSourceTracker::ActivateMouseWheel(float delta_x,
                                                     float delta_y) {
  if (delta_x == 0.0f && delta_y == 0.0f) return false;
  return SetActive({.kind = LauncherInputSourceKind::Mouse});
}

bool LauncherInputSourceTracker::ActivateGamepad(
    LauncherInputDeviceId device) {
  const ConnectedGamepad* gamepad = FindConnected(device);
  if (!gamepad) return false;
  return SetActive({.kind = LauncherInputSourceKind::Gamepad,
                    .gamepad = device,
                    .gamepad_prompt = gamepad->prompt});
}

const char* LauncherInputPromptCatalogKey(
    LauncherInputSourceSnapshot source,
    std::optional<LauncherGamepadPromptStyle> manual_gamepad_prompt) noexcept {
  switch (source.kind) {
    case LauncherInputSourceKind::Keyboard:
      return "launcher.input_prompt.keyboard";
    case LauncherInputSourceKind::Mouse:
      return "launcher.input_prompt.mouse";
    case LauncherInputSourceKind::Gamepad:
      switch (manual_gamepad_prompt.value_or(source.gamepad_prompt)) {
        case LauncherGamepadPromptStyle::AThenB:
          return "launcher.input_prompt.gamepad_a_b";
        case LauncherGamepadPromptStyle::BThenA:
          return "launcher.input_prompt.gamepad_b_a";
        case LauncherGamepadPromptStyle::CrossThenCircle:
          return "launcher.input_prompt.gamepad_cross_circle";
        case LauncherGamepadPromptStyle::Generic:
          return "launcher.input_prompt.gamepad";
      }
      return "launcher.input_prompt.gamepad";
    case LauncherInputSourceKind::Neutral:
      return "launcher.input_prompt.neutral";
  }
  return "launcher.input_prompt.neutral";
}

}  // namespace thps
