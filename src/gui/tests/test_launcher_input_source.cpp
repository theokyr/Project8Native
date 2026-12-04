#include "../src/launcher_input_source.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

void Check(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "launcher_input_source_test: " << message << '\n';
    std::exit(1);
  }
}

using namespace thps;

void EventsActivateOnlyOnIntent() {
  LauncherInputSourceTracker tracker;
  Check(tracker.snapshot().kind == LauncherInputSourceKind::Neutral,
        "the launcher starts source-neutral");
  tracker.ConnectGamepad(42);
  Check(tracker.snapshot().kind == LauncherInputSourceKind::Neutral,
        "connection does not pretend the pad produced input");
  Check(!tracker.ActivateMouseMotion(0.0f, 0.0f) &&
            tracker.snapshot().kind == LauncherInputSourceKind::Neutral,
        "zero-delta motion is not actionable");
  Check(tracker.ActivateKeyboard() &&
            tracker.snapshot().kind == LauncherInputSourceKind::Keyboard &&
            !tracker.snapshot().gamepad,
        "keyboard down selects the keyboard prompt");
  Check(!tracker.ObserveRelease() &&
            tracker.snapshot().kind == LauncherInputSourceKind::Keyboard,
        "release retains the last actionable source");
  Check(tracker.ActivateMouseButton() &&
            tracker.snapshot().kind == LauncherInputSourceKind::Mouse,
        "mouse button down selects the mouse prompt");
  Check(!tracker.ActivateMouseButton(),
        "repeated input from the active source is not a state change");
  Check(tracker.ActivateKeyboard(), "the fixture leaves mouse modality");
  Check(tracker.ActivateMouseMotion(-1.0f, 0.0f) &&
            tracker.snapshot().kind == LauncherInputSourceKind::Mouse,
        "nonzero mouse motion selects the mouse prompt");
}

void PadLifetimeDoesNotInventFallback() {
  LauncherInputSourceTracker tracker;
  tracker.ConnectGamepad(10, LauncherGamepadPromptStyle::AThenB);
  tracker.ConnectGamepad(20, LauncherGamepadPromptStyle::CrossThenCircle);
  Check(!tracker.ActivateGamepad(30) &&
            tracker.snapshot().kind == LauncherInputSourceKind::Neutral,
        "an unopened SDL identity cannot activate");
  Check(tracker.ActivateGamepad(10) && tracker.snapshot().gamepad == 10 &&
            tracker.snapshot().gamepad_prompt ==
                LauncherGamepadPromptStyle::AThenB,
        "an actionable pad press retains its current-session SDL identity and labels");
  Check(!tracker.DisconnectGamepad(20) && tracker.snapshot().gamepad == 10,
        "an inactive disconnect does not steal the active source");
  Check(tracker.DisconnectGamepad(10) &&
            tracker.snapshot().kind == LauncherInputSourceKind::Neutral &&
            !tracker.snapshot().gamepad,
        "active disconnect becomes neutral instead of choosing another pad");
}

void ExactFaceButtonPairsAndFallback() {
  constexpr std::array labels{
      LauncherFaceButtonLabel::Unknown, LauncherFaceButtonLabel::A,
      LauncherFaceButtonLabel::B, LauncherFaceButtonLabel::X,
      LauncherFaceButtonLabel::Y, LauncherFaceButtonLabel::Cross,
      LauncherFaceButtonLabel::Circle, LauncherFaceButtonLabel::Square,
      LauncherFaceButtonLabel::Triangle};
  for (const auto south : labels) {
    for (const auto east : labels) {
      LauncherGamepadPromptStyle expected =
          LauncherGamepadPromptStyle::Generic;
      if (south == LauncherFaceButtonLabel::A &&
          east == LauncherFaceButtonLabel::B) {
        expected = LauncherGamepadPromptStyle::AThenB;
      } else if (south == LauncherFaceButtonLabel::B &&
                 east == LauncherFaceButtonLabel::A) {
        expected = LauncherGamepadPromptStyle::BThenA;
      } else if (south == LauncherFaceButtonLabel::Cross &&
                 east == LauncherFaceButtonLabel::Circle) {
        expected = LauncherGamepadPromptStyle::CrossThenCircle;
      }
      Check(LauncherGamepadPromptStyleForLabels(south, east) == expected,
            "only the three exact effective face-button pairs are admitted");
    }
  }

  LauncherInputSourceTracker tracker;
  tracker.ConnectGamepad(
      90, LauncherGamepadPromptStyleForLabels(LauncherFaceButtonLabel::A,
                                               LauncherFaceButtonLabel::Circle));
  Check(tracker.ActivateGamepad(90) &&
            tracker.snapshot().gamepad_prompt ==
                LauncherGamepadPromptStyle::Generic,
        "a mixed effective pair remains the positional generic prompt");
}

void ProducingPadSelectsItsOwnPromptStyle() {
  LauncherInputSourceTracker tracker;
  tracker.ConnectGamepad(10, LauncherGamepadPromptStyle::AThenB);
  tracker.ConnectGamepad(20, LauncherGamepadPromptStyle::CrossThenCircle);
  Check(tracker.snapshot().kind == LauncherInputSourceKind::Neutral,
        "multiple connections remain source-inert");
  Check(tracker.ActivateGamepad(10) &&
            tracker.snapshot().gamepad_prompt ==
                LauncherGamepadPromptStyle::AThenB,
        "the first producing pad selects its effective labels");
  Check(tracker.ActivateGamepad(20) && tracker.snapshot().gamepad == 20 &&
            tracker.snapshot().gamepad_prompt ==
                LauncherGamepadPromptStyle::CrossThenCircle,
        "a second producing pad switches labels even though modality stays gamepad");
  Check(tracker.ActivateGamepad(10) && tracker.snapshot().gamepad == 10 &&
            tracker.snapshot().gamepad_prompt ==
                LauncherGamepadPromptStyle::AThenB,
        "alternating back restores the actual producer's labels");
  Check(tracker.ActivateKeyboard() && !tracker.snapshot().gamepad &&
            tracker.snapshot().gamepad_prompt ==
                LauncherGamepadPromptStyle::Generic,
        "keyboard input replaces rather than retaining pad labels");
  Check(tracker.ActivateGamepad(20) && tracker.ActivateMouseButton() &&
            !tracker.snapshot().gamepad &&
            tracker.snapshot().gamepad_prompt ==
                LauncherGamepadPromptStyle::Generic,
        "mouse input replaces rather than retaining pad labels");
}

void DuplicateConnectionRefreshWaitsForProducerInput() {
  LauncherInputSourceTracker tracker;
  tracker.ConnectGamepad(10, LauncherGamepadPromptStyle::AThenB);
  Check(tracker.ActivateGamepad(10),
        "the original device labels become active on producer input");
  const LauncherInputSourceSnapshot active_before_refresh = tracker.snapshot();

  tracker.ConnectGamepad(10, LauncherGamepadPromptStyle::CrossThenCircle);
  Check(tracker.snapshot() == active_before_refresh,
        "refreshing metadata for an existing ID does not change active prompts");
  Check(tracker.ActivateGamepad(10) && tracker.snapshot().gamepad == 10 &&
            tracker.snapshot().gamepad_prompt ==
                LauncherGamepadPromptStyle::CrossThenCircle,
        "the same device's next actionable press adopts its refreshed labels");
  Check(tracker.DisconnectGamepad(10) &&
            tracker.snapshot().kind == LauncherInputSourceKind::Neutral &&
            !tracker.DisconnectGamepad(10),
        "a duplicate connection refresh neither adds a device nor invents fallback");
}

void WheelActivatesOnlyForNonzeroDelta() {
  LauncherInputSourceTracker tracker;
  Check(!tracker.ActivateMouseWheel(0.0f, 0.0f) &&
            tracker.snapshot().kind == LauncherInputSourceKind::Neutral,
        "zero-delta wheel input is inert");
  Check(tracker.ActivateKeyboard(), "the wheel fixture starts on keyboard");
  Check(tracker.ActivateMouseWheel(0.0f, -1.0f) &&
            tracker.snapshot().kind == LauncherInputSourceKind::Mouse,
        "nonzero wheel input selects the mouse prompt");
}

void PromptKeysDescribeOnlyEffectiveLabels() {
  Check(std::string_view(LauncherInputPromptCatalogKey(
            {.kind = LauncherInputSourceKind::Neutral})) ==
            "launcher.input_prompt.neutral" &&
        std::string_view(LauncherInputPromptCatalogKey(
            {.kind = LauncherInputSourceKind::Keyboard})) ==
            "launcher.input_prompt.keyboard" &&
        std::string_view(LauncherInputPromptCatalogKey(
            {.kind = LauncherInputSourceKind::Mouse})) ==
            "launcher.input_prompt.mouse" &&
        std::string_view(LauncherInputPromptCatalogKey(
            {.kind = LauncherInputSourceKind::Gamepad})) ==
            "launcher.input_prompt.gamepad",
        "every source has one explicit localization key");
  Check(std::string_view(LauncherInputPromptCatalogKey(
            {.kind = LauncherInputSourceKind::Gamepad,
             .gamepad = 1,
             .gamepad_prompt = LauncherGamepadPromptStyle::AThenB})) ==
            "launcher.input_prompt.gamepad_a_b" &&
        std::string_view(LauncherInputPromptCatalogKey(
            {.kind = LauncherInputSourceKind::Gamepad,
             .gamepad = 2,
             .gamepad_prompt = LauncherGamepadPromptStyle::BThenA})) ==
            "launcher.input_prompt.gamepad_b_a" &&
        std::string_view(LauncherInputPromptCatalogKey(
            {.kind = LauncherInputSourceKind::Gamepad,
             .gamepad = 3,
             .gamepad_prompt =
                 LauncherGamepadPromptStyle::CrossThenCircle})) ==
            "launcher.input_prompt.gamepad_cross_circle",
        "admitted effective pairs have distinct localized prompt keys");
}

void ManualPromptOverrideIsExhaustiveAndGamepadOnly() {
  constexpr std::array styles{
      LauncherGamepadPromptStyle::Generic,
      LauncherGamepadPromptStyle::AThenB,
      LauncherGamepadPromptStyle::BThenA,
      LauncherGamepadPromptStyle::CrossThenCircle};
  constexpr std::array<const char*, 4> style_keys{
      "launcher.input_prompt.gamepad",
      "launcher.input_prompt.gamepad_a_b",
      "launcher.input_prompt.gamepad_b_a",
      "launcher.input_prompt.gamepad_cross_circle"};
  constexpr std::array sources{
      LauncherInputSourceKind::Neutral,
      LauncherInputSourceKind::Keyboard,
      LauncherInputSourceKind::Mouse,
      LauncherInputSourceKind::Gamepad};
  constexpr std::array<const char*, 4> source_keys{
      "launcher.input_prompt.neutral",
      "launcher.input_prompt.keyboard",
      "launcher.input_prompt.mouse",
      "launcher.input_prompt.gamepad"};

  for (std::size_t source_index = 0; source_index < sources.size();
       ++source_index) {
    for (std::size_t detected_index = 0; detected_index < styles.size();
         ++detected_index) {
      for (int pin_index = -1;
           pin_index < static_cast<int>(styles.size()); ++pin_index) {
        const std::optional<LauncherGamepadPromptStyle> pin = pin_index < 0
            ? std::nullopt
            : std::optional(styles[static_cast<std::size_t>(pin_index)]);
        const LauncherInputSourceSnapshot snapshot{
            .kind = sources[source_index],
            .gamepad = sources[source_index] == LauncherInputSourceKind::Gamepad
                ? std::optional<LauncherInputDeviceId>(7)
                : std::nullopt,
            .gamepad_prompt = styles[detected_index]};
        const std::string_view actual =
            LauncherInputPromptCatalogKey(snapshot, pin);
        const std::string_view expected =
            sources[source_index] != LauncherInputSourceKind::Gamepad
                ? source_keys[source_index]
                : style_keys[pin_index < 0
                    ? detected_index
                    : static_cast<std::size_t>(pin_index)];
        Check(actual == expected,
              "manual pin overrides only an active Gamepad prompt over every source/style combination");
      }
    }
  }

  Check(LauncherGamepadPromptStyleForSetting("a_b") ==
            LauncherGamepadPromptStyle::AThenB &&
        LauncherGamepadPromptStyleForSetting("b_a") ==
            LauncherGamepadPromptStyle::BThenA &&
        LauncherGamepadPromptStyleForSetting("cross_circle") ==
            LauncherGamepadPromptStyle::CrossThenCircle &&
        LauncherGamepadPromptStyleForSetting("south_east") ==
            LauncherGamepadPromptStyle::Generic &&
        !LauncherGamepadPromptStyleForSetting("automatic") &&
        !LauncherGamepadPromptStyleForSetting("xbox"),
        "persisted values map exactly to label styles without controller-family inference");
}

}  // namespace

int main() {
  EventsActivateOnlyOnIntent();
  PadLifetimeDoesNotInventFallback();
  ExactFaceButtonPairsAndFallback();
  ProducingPadSelectsItsOwnPromptStyle();
  DuplicateConnectionRefreshWaitsForProducerInput();
  WheelActivatesOnlyForNonzeroDelta();
  PromptKeysDescribeOnlyEffectiveLabels();
  ManualPromptOverrideIsExhaustiveAndGamepadOnly();
  return 0;
}
