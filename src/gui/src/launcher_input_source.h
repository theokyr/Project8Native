#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace thps {

using LauncherInputDeviceId = std::uint64_t;

enum class LauncherInputSourceKind : std::uint8_t {
  Neutral = 0,
  Keyboard = 1,
  Mouse = 2,
  Gamepad = 3,
};

// These are effective SDL button legends, not physical controller-family or
// persistent device identities. Only the two buttons the launcher consumes are
// classified, and any unrecognized pair retains positional South/East copy.
enum class LauncherFaceButtonLabel : std::uint8_t {
  Unknown = 0,
  A = 1,
  B = 2,
  X = 3,
  Y = 4,
  Cross = 5,
  Circle = 6,
  Square = 7,
  Triangle = 8,
};

enum class LauncherGamepadPromptStyle : std::uint8_t {
  Generic = 0,
  AThenB = 1,
  BThenA = 2,
  CrossThenCircle = 3,
};

[[nodiscard]] constexpr LauncherGamepadPromptStyle
LauncherGamepadPromptStyleForLabels(LauncherFaceButtonLabel south,
                                    LauncherFaceButtonLabel east) noexcept {
  if (south == LauncherFaceButtonLabel::A &&
      east == LauncherFaceButtonLabel::B)
    return LauncherGamepadPromptStyle::AThenB;
  if (south == LauncherFaceButtonLabel::B &&
      east == LauncherFaceButtonLabel::A)
    return LauncherGamepadPromptStyle::BThenA;
  if (south == LauncherFaceButtonLabel::Cross &&
      east == LauncherFaceButtonLabel::Circle)
    return LauncherGamepadPromptStyle::CrossThenCircle;
  return LauncherGamepadPromptStyle::Generic;
}

[[nodiscard]] constexpr std::optional<LauncherGamepadPromptStyle>
LauncherGamepadPromptStyleForSetting(std::string_view value) noexcept {
  if (value == "a_b") return LauncherGamepadPromptStyle::AThenB;
  if (value == "b_a") return LauncherGamepadPromptStyle::BThenA;
  if (value == "cross_circle")
    return LauncherGamepadPromptStyle::CrossThenCircle;
  if (value == "south_east") return LauncherGamepadPromptStyle::Generic;
  return std::nullopt;
}

struct LauncherInputSourceSnapshot {
  LauncherInputSourceKind kind = LauncherInputSourceKind::Neutral;
  std::optional<LauncherInputDeviceId> gamepad;
  LauncherGamepadPromptStyle gamepad_prompt =
      LauncherGamepadPromptStyle::Generic;

  friend bool operator==(const LauncherInputSourceSnapshot&,
                         const LauncherInputSourceSnapshot&) = default;
};

// Tracks only the source of an actionable launcher event. Device arrival,
// release and zero-delta motion are not user intent and therefore never steal
// the prompt. IDs are current-process SDL joystick identities, not persistent
// controller identities or controller-family evidence.
class LauncherInputSourceTracker final {
 public:
  void ConnectGamepad(
      LauncherInputDeviceId device,
      LauncherGamepadPromptStyle prompt = LauncherGamepadPromptStyle::Generic);
  [[nodiscard]] bool DisconnectGamepad(LauncherInputDeviceId device);
  [[nodiscard]] bool ActivateKeyboard();
  [[nodiscard]] bool ActivateMouseButton();
  [[nodiscard]] bool ActivateMouseMotion(float delta_x, float delta_y);
  [[nodiscard]] bool ActivateMouseWheel(float delta_x, float delta_y);
  [[nodiscard]] bool ActivateGamepad(LauncherInputDeviceId device);
  [[nodiscard]] bool ObserveRelease() const noexcept { return false; }

  [[nodiscard]] LauncherInputSourceSnapshot snapshot() const noexcept {
    return active_;
  }

 private:
  struct ConnectedGamepad {
    LauncherInputDeviceId device = 0;
    LauncherGamepadPromptStyle prompt = LauncherGamepadPromptStyle::Generic;
  };

  [[nodiscard]] bool SetActive(LauncherInputSourceSnapshot next);
  [[nodiscard]] const ConnectedGamepad* FindConnected(
      LauncherInputDeviceId device) const;

  std::vector<ConnectedGamepad> connected_gamepads_;
  LauncherInputSourceSnapshot active_;
};

[[nodiscard]] const char* LauncherInputPromptCatalogKey(
    LauncherInputSourceSnapshot source,
    std::optional<LauncherGamepadPromptStyle> manual_gamepad_prompt =
        std::nullopt) noexcept;

}  // namespace thps
