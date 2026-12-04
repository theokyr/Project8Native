#include "../src/launcher_prompts.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

namespace {

void Check(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "launcher_prompts_test: " << message << '\n';
    std::exit(1);
  }
}

using namespace thps;

LauncherInputSourceSnapshot Pad(LauncherGamepadPromptStyle style) {
  return {LauncherInputSourceKind::Gamepad, 1, style};
}

const PromptItem* Find(const std::vector<PromptItem>& items,
                       std::string_view label_key) {
  for (const PromptItem& item : items)
    if (item.label_key == label_key) return &item;
  return nullptr;
}

bool HasBack(const std::vector<PromptAction>& actions) {
  return std::any_of(actions.begin(), actions.end(), [](const PromptAction& a) {
    return a.button == PromptButton::B;
  });
}

void EveryScreenAndRoleYieldsAPromptSetForEverySource() {
  const LauncherGamepadPromptStyle styles[] = {
      LauncherGamepadPromptStyle::Generic, LauncherGamepadPromptStyle::AThenB,
      LauncherGamepadPromptStyle::BThenA,
      LauncherGamepadPromptStyle::CrossThenCircle};
  for (std::size_t s = 0; s < kNavScreenCount; ++s) {
    for (std::size_t r = 0; r < kPromptRoleCount; ++r) {
      const auto screen = static_cast<NavScreenId>(s);
      const auto role = static_cast<PromptRole>(r);
      for (const bool armed : {false, true}) {
        const auto actions = PromptActionsFor(screen, role, armed);
        // The settings incident (plan M6) has no Back: B is not a way out of it.
        Check(!actions.empty() &&
                  (HasBack(actions) || screen == NavScreenId::Recovery),
              "every screen/role offers at least Back/Cancel in the abstract set");

        for (const auto style : styles) {
          const auto items = ResolvePromptBar(screen, role, Pad(style),
                                              std::nullopt, armed);
          Check(items.size() == actions.size(),
                "a gamepad source renders every abstract action");
          for (const PromptItem& item : items) {
            Check(!item.glyphs.empty() && !item.label_key.empty(),
                  "each gamepad prompt has a glyph and a catalog key");
            for (const std::string& glyph : item.glyphs)
              Check(!glyph.empty(), "no empty glyph");
          }
        }
        const auto keyboard = ResolvePromptBar(
            screen, role, {LauncherInputSourceKind::Keyboard, std::nullopt,
                           LauncherGamepadPromptStyle::Generic},
            std::nullopt, armed);
        Check(keyboard.size() == actions.size(),
              "keyboard renders every abstract action");
        const auto neutral = ResolvePromptBar(
            screen, role, {}, std::nullopt, armed);
        Check(neutral.size() == actions.size(),
              "the neutral source still shows prompts (pad glyphs)");
        const auto mouse = ResolvePromptBar(
            screen, role, {LauncherInputSourceKind::Mouse, std::nullopt,
                           LauncherGamepadPromptStyle::Generic},
            std::nullopt, armed);
        Check(mouse.size() == ((BackQuits(screen) || screen == NavScreenId::Recovery) ? 0u : 1u),
              "mouse shows only a Back arrow, and only where Back goes somewhere");
        if (!mouse.empty())
          Check(mouse[0].glyphs.size() == 1 && mouse[0].glyphs[0] == "<",
                "the mouse Back arrow is a single arrow glyph");
      }
    }
  }
}

void LabelStylesDrawTheRightFaceButtons() {
  struct Case {
    LauncherGamepadPromptStyle style;
    const char* a;
    const char* b;
    const char* x;
    const char* y;
  };
  const Case cases[] = {
      {LauncherGamepadPromptStyle::AThenB, "A", "B", "X", "Y"},
      {LauncherGamepadPromptStyle::BThenA, "B", "A", "Y", "X"},
      {LauncherGamepadPromptStyle::CrossThenCircle, "Cross", "Circle",
       "Square", "Triangle"},
      {LauncherGamepadPromptStyle::Generic, "South", "East", "West", "North"},
  };
  for (const Case& c : cases) {
    Check(PromptGamepadGlyph(PromptButton::A, c.style) == c.a &&
              PromptGamepadGlyph(PromptButton::B, c.style) == c.b &&
              PromptGamepadGlyph(PromptButton::X, c.style) == c.x &&
              PromptGamepadGlyph(PromptButton::Y, c.style) == c.y,
          "each label style maps south/east/west/north exactly");
    Check(PromptGamepadGlyph(PromptButton::LB, c.style) == "LB" &&
              PromptGamepadGlyph(PromptButton::RB, c.style) == "RB",
          "bumpers read LB/RB under every style");
  }
}

void KeyboardGlyphs() {
  Check(PromptKeyboardGlyph(PromptButton::A) == "Enter" &&
            PromptKeyboardGlyph(PromptButton::B) == "Esc" &&
            PromptKeyboardGlyph(PromptButton::X) == "R" &&
            PromptKeyboardGlyph(PromptButton::Y) == "H" &&
            PromptKeyboardGlyph(PromptButton::LB) == "PgUp" &&
            PromptKeyboardGlyph(PromptButton::RB) == "PgDn",
        "keyboard shows Enter / Esc / R / H / PgUp PgDn");
}

void PlayRootPromptsAreThePlanOnes() {
  const auto items = ResolvePromptBar(NavScreenId::Play, PromptRole::Button,
                                      Pad(LauncherGamepadPromptStyle::AThenB),
                                      std::nullopt, false);
  Check(items.size() == 3, "Play: Select, Sections, Quit");
  Check(items[0].glyphs == std::vector<std::string>{"A"} &&
            items[0].label_key == "launcher.prompt.select",
        "A selects");
  Check((items[1].glyphs == std::vector<std::string>{"LB", "RB"}) &&
            items[1].label_key == "launcher.prompt.sections",
        "LB RB are one Sections prompt");
  Check(items[2].glyphs == std::vector<std::string>{"B"} &&
            items[2].label_key == "launcher.prompt.quit",
        "B quits at the root");

  const auto armed = ResolvePromptBar(NavScreenId::Play, PromptRole::Button,
                                      Pad(LauncherGamepadPromptStyle::AThenB),
                                      std::nullopt, true);
  Check(Find(armed, "launcher.prompt.quit_again") &&
            !Find(armed, "launcher.prompt.quit"),
        "an armed quit says to press again");
  const auto settings = ResolvePromptBar(
      NavScreenId::Settings, PromptRole::Button,
      Pad(LauncherGamepadPromptStyle::AThenB), std::nullopt, true);
  Check(Find(settings, "launcher.prompt.back") &&
            !Find(settings, "launcher.prompt.quit_again"),
        "the armed wording only applies where Back quits");
}

void RolesSelectTheSecondaryPrompts() {
  const auto style = Pad(LauncherGamepadPromptStyle::AThenB);
  const auto cycle = ResolvePromptBar(NavScreenId::Settings,
                                      PromptRole::RowCycle, style,
                                      std::nullopt, false);
  Check(Find(cycle, "launcher.prompt.change") &&
            Find(cycle, "launcher.prompt.reset") &&
            Find(cycle, "launcher.prompt.help"),
        "a Settings value row offers Change, Reset (X) and Help (Y)");
  Check(Find(cycle, "launcher.prompt.reset")->glyphs[0] == "X" &&
            Find(cycle, "launcher.prompt.help")->glyphs[0] == "Y",
        "Reset is X and Help is Y");
  const auto button = ResolvePromptBar(NavScreenId::Settings,
                                       PromptRole::Button, style,
                                       std::nullopt, false);
  Check(!Find(button, "launcher.prompt.reset"),
        "Reset is shown only where it applies");
  const auto profile = ResolvePromptBar(NavScreenId::Profiles,
                                        PromptRole::ListItem, style,
                                        std::nullopt, false);
  Check(Find(profile, "launcher.prompt.help") &&
            Find(profile, "launcher.prompt.open") &&
            !Find(profile, "launcher.prompt.details"),
        "a profile list item offers Open and Help (Y)");
  const auto help_section = ResolvePromptBar(NavScreenId::Help, PromptRole::ListItem,
                                             style, std::nullopt, false);
  Check(Find(help_section, "launcher.prompt.help") &&
            Find(help_section, "launcher.prompt.sections"),
        "the Help section offers Y and the section ring");
  const auto recovery = ResolvePromptBar(NavScreenId::Recovery, PromptRole::Button,
                                         style, std::nullopt, false);
  Check(Find(recovery, "launcher.prompt.select") && Find(recovery, "launcher.prompt.details") &&
            !Find(recovery, "launcher.prompt.sections") && !Find(recovery, "launcher.prompt.back"),
        "recovery offers Select and Details only: no tabs, and B is not a way out");
  const auto scroller = ResolvePromptBar(NavScreenId::SupportReport,
                                         PromptRole::Scroller, style,
                                         std::nullopt, false);
  Check(Find(scroller, "launcher.prompt.scroll") &&
            Find(scroller, "launcher.prompt.scroll")->glyphs[0] == "R Stick" &&
            !Find(scroller, "launcher.prompt.sections"),
        "a pushed scroller offers the right stick and no section ring");
  const auto toggle = ResolvePromptBar(NavScreenId::Settings,
                                       PromptRole::RowToggle, style,
                                       std::nullopt, false);
  Check(Find(toggle, "launcher.prompt.toggle"), "a toggle row says Toggle");
}

void ModalPromptsAreAConfirmAndACancel() {
  const auto style = Pad(LauncherGamepadPromptStyle::CrossThenCircle);
  const auto safe = ResolvePromptBar(NavScreenId::Modal, PromptRole::ModalSafe,
                                     style, std::nullopt, false);
  Check(safe.size() == 2 && safe[0].label_key == "launcher.prompt.select" &&
            safe[1].label_key == "launcher.prompt.cancel",
        "the safe choice selects and B cancels");
  const auto danger = ResolvePromptBar(
      NavScreenId::Modal, PromptRole::ModalDanger, style, std::nullopt, false);
  Check(danger.size() == 2 && danger[0].label_key == "launcher.prompt.confirm" &&
            danger[0].glyphs[0] == "Cross" && danger[1].glyphs[0] == "Circle",
        "the danger choice says Confirm; B (Circle) still cancels");
  const auto copy = ResolvePromptBar(NavScreenId::SetupCopy, PromptRole::Button,
                                     style, std::nullopt, false);
  Check(Find(copy, "launcher.prompt.stop_copying"),
        "on the copy screen B is labelled as the (confirmed) stop");
}

void ManualStyleOverridesTheProducingPad() {
  const auto items = ResolvePromptBar(
      NavScreenId::Play, PromptRole::Button,
      Pad(LauncherGamepadPromptStyle::AThenB),
      LauncherGamepadPromptStyle::CrossThenCircle, false);
  Check(items[0].glyphs[0] == "Cross" && items.back().glyphs[0] == "Circle",
        "controls.gamepad_prompt_labels beats the detected pad");
  const auto keyboard = ResolvePromptBar(
      NavScreenId::Play, PromptRole::Button,
      {LauncherInputSourceKind::Keyboard, std::nullopt,
       LauncherGamepadPromptStyle::Generic},
      LauncherGamepadPromptStyle::CrossThenCircle, false);
  Check(keyboard[0].glyphs[0] == "Enter",
        "a manual pad style never leaks onto the keyboard source");
  const auto neutral = ResolvePromptBar(
      NavScreenId::Play, PromptRole::Button, {},
      LauncherGamepadPromptStyle::BThenA, false);
  Check(neutral[0].glyphs[0] == "B",
        "the neutral source honours a manual style");
}

void CatalogKeysAreStable() {
  for (std::uint8_t i = 0; i <= static_cast<std::uint8_t>(PromptLabel::Sections);
       ++i) {
    const std::string key = PromptLabelCatalogKey(static_cast<PromptLabel>(i));
    Check(key.starts_with("launcher.prompt."), "prompt keys live under launcher.prompt.");
  }
  Check(std::string(TabCatalogKey(NavSection::Help)) == "launcher.tab.help",
        "tab keys live under launcher.tab.");
}

}  // namespace

int main() {
  EveryScreenAndRoleYieldsAPromptSetForEverySource();
  LabelStylesDrawTheRightFaceButtons();
  KeyboardGlyphs();
  PlayRootPromptsAreThePlanOnes();
  RolesSelectTheSecondaryPrompts();
  ModalPromptsAreAConfirmAndACancel();
  ManualStyleOverridesTheProducingPad();
  CatalogKeysAreStable();
  return 0;
}
