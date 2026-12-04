#pragma once

#include <cstdint>

namespace thps {

enum class LauncherKeyKind : std::uint8_t {
  Other = 0,
  Back = 1,
  // v1 shell semantic keys (plan §2.3): R / H are the keyboard twins of pad
  // X / Y, PageUp / PageDown of LB / RB.
  Reset = 2,
  Help = 3,
  PagePrev = 4,
  PageNext = 5,
};

enum class LauncherKeyPhase : std::uint8_t {
  Down = 0,
  Up = 1,
};

enum class LauncherKeyDisposition : std::uint8_t {
  ForwardToDocument = 0,
  DispatchBack = 1,
  Consume = 2,
  DispatchReset = 3,
  DispatchHelp = 4,
  DispatchPagePrev = 5,
  DispatchPageNext = 6,
};

enum class LauncherPointerButtonKind : std::uint8_t {
  Primary = 0,
  Secondary = 1,
  Other = 2,
};

enum class LauncherPointerButtonPhase : std::uint8_t {
  Down = 0,
  Up = 1,
};

enum class LauncherPointerDisposition : std::uint8_t {
  ForwardToDocument = 0,
  DispatchBack = 1,
  Consume = 2,
};

// Back is a one-shot semantic action owned by LauncherApp, not a RmlUi key.
// Consuming repeats and release prevents one held key from returning to the
// home screen and then immediately quitting the launcher.
[[nodiscard]] constexpr LauncherKeyDisposition ClassifyLauncherKeyEvent(
    LauncherKeyKind key, LauncherKeyPhase phase, bool repeat) noexcept {
  if (key == LauncherKeyKind::Other)
    return LauncherKeyDisposition::ForwardToDocument;
  // Reset must never auto-repeat: holding R would reset a row, then the next
  // row, then the next. Every semantic key is one-shot on first keydown.
  if (phase != LauncherKeyPhase::Down || repeat)
    return LauncherKeyDisposition::Consume;
  switch (key) {
    case LauncherKeyKind::Back: return LauncherKeyDisposition::DispatchBack;
    case LauncherKeyKind::Reset: return LauncherKeyDisposition::DispatchReset;
    case LauncherKeyKind::Help: return LauncherKeyDisposition::DispatchHelp;
    case LauncherKeyKind::PagePrev:
      return LauncherKeyDisposition::DispatchPagePrev;
    case LauncherKeyKind::PageNext:
      return LauncherKeyDisposition::DispatchPageNext;
    case LauncherKeyKind::Other: break;
  }
  return LauncherKeyDisposition::Consume;
}

// Secondary click is the pointer equivalent of Escape/gamepad East. Keeping
// the semantic Back action in LauncherApp preserves every state-specific guard
// and consuming the release prevents it from reaching the document as a
// disconnected pointer event. Primary and additional button interactions
// remain entirely owned by RmlUi.
[[nodiscard]] constexpr LauncherPointerDisposition
ClassifyLauncherPointerButtonEvent(LauncherPointerButtonKind button,
                                   LauncherPointerButtonPhase phase) noexcept {
  if (button != LauncherPointerButtonKind::Secondary)
    return LauncherPointerDisposition::ForwardToDocument;
  if (phase == LauncherPointerButtonPhase::Down)
    return LauncherPointerDisposition::DispatchBack;
  return LauncherPointerDisposition::Consume;
}

}  // namespace thps
