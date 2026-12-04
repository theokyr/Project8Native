#include "launcher_prompts.h"

#include <span>

namespace thps {

const char* PromptLabelCatalogKey(PromptLabel label) noexcept {
  switch (label) {
    case PromptLabel::Select: return "launcher.prompt.select";
    case PromptLabel::Open: return "launcher.prompt.open";
    case PromptLabel::Toggle: return "launcher.prompt.toggle";
    case PromptLabel::Confirm: return "launcher.prompt.confirm";
    case PromptLabel::Cancel: return "launcher.prompt.cancel";
    case PromptLabel::Back: return "launcher.prompt.back";
    case PromptLabel::Quit: return "launcher.prompt.quit";
    case PromptLabel::QuitAgain: return "launcher.prompt.quit_again";
    case PromptLabel::StopCopying: return "launcher.prompt.stop_copying";
    case PromptLabel::Change: return "launcher.prompt.change";
    case PromptLabel::Reset: return "launcher.prompt.reset";
    case PromptLabel::Help: return "launcher.prompt.help";
    case PromptLabel::Details: return "launcher.prompt.details";
    case PromptLabel::Scroll: return "launcher.prompt.scroll";
    case PromptLabel::Sections: return "launcher.prompt.sections";
  }
  return "launcher.prompt.select";
}

const char* TabCatalogKey(NavSection section) noexcept {
  switch (section) {
    case NavSection::Play: return "launcher.tab.play";
    case NavSection::Settings: return "launcher.tab.settings";
    case NavSection::Profiles: return "launcher.tab.profiles";
    case NavSection::Help: return "launcher.tab.help";
  }
  return "launcher.tab.play";
}

std::string PromptGamepadGlyph(PromptButton button,
                               LauncherGamepadPromptStyle style) {
  switch (button) {
    case PromptButton::LB: return "LB";
    case PromptButton::RB: return "RB";
    case PromptButton::DpadHorizontal: return "D-pad";
    case PromptButton::RightStick: return "R Stick";
    default: break;
  }
  // South, East, West, North under each label style. Letters and words only:
  // the shipped fonts are not guaranteed to carry shape glyphs.
  const char* south = "South";
  const char* east = "East";
  const char* west = "West";
  const char* north = "North";
  switch (style) {
    case LauncherGamepadPromptStyle::AThenB:
      south = "A"; east = "B"; west = "X"; north = "Y";
      break;
    case LauncherGamepadPromptStyle::BThenA:
      south = "B"; east = "A"; west = "Y"; north = "X";
      break;
    case LauncherGamepadPromptStyle::CrossThenCircle:
      south = "Cross"; east = "Circle"; west = "Square"; north = "Triangle";
      break;
    case LauncherGamepadPromptStyle::Generic:
      break;
  }
  switch (button) {
    case PromptButton::A: return south;
    case PromptButton::B: return east;
    case PromptButton::X: return west;
    case PromptButton::Y: return north;
    default: return {};
  }
}

std::string PromptKeyboardGlyph(PromptButton button) {
  switch (button) {
    case PromptButton::A: return "Enter";
    case PromptButton::B: return "Esc";
    case PromptButton::X: return "R";
    case PromptButton::Y: return "H";
    case PromptButton::LB: return "PgUp";
    case PromptButton::RB: return "PgDn";
    case PromptButton::DpadHorizontal: return "Arrows";
    case PromptButton::RightStick: return "Up/Down";
  }
  return {};
}

std::vector<PromptItem> ResolvePromptBar(
    NavScreenId screen, PromptRole role, LauncherInputSourceSnapshot source,
    std::optional<LauncherGamepadPromptStyle> manual_gamepad_prompt,
    bool quit_armed) {
  const std::vector<PromptAction> actions =
      PromptActionsFor(screen, role, quit_armed);
  std::vector<PromptItem> items;

  if (source.kind == LauncherInputSourceKind::Mouse) {
    // Only a visible way back, and only where Back goes somewhere.
    if (!BackQuits(screen)) {
      for (const PromptAction& action : actions) {
        if (action.button == PromptButton::B)
          items.push_back({{"<"}, PromptLabelCatalogKey(action.label)});
      }
    }
    return items;
  }

  const bool keyboard = source.kind == LauncherInputSourceKind::Keyboard;
  LauncherGamepadPromptStyle style = LauncherGamepadPromptStyle::AThenB;
  if (source.kind == LauncherInputSourceKind::Gamepad)
    style = manual_gamepad_prompt.value_or(source.gamepad_prompt);
  else if (manual_gamepad_prompt)
    style = *manual_gamepad_prompt;

  for (const PromptAction& action : actions) {
    PromptItem item;
    item.label_key = PromptLabelCatalogKey(action.label);
    item.glyphs.push_back(keyboard ? PromptKeyboardGlyph(action.button)
                                   : PromptGamepadGlyph(action.button, style));
    if (action.pair)
      item.glyphs.push_back(keyboard ? PromptKeyboardGlyph(*action.pair)
                                     : PromptGamepadGlyph(*action.pair, style));
    items.push_back(std::move(item));
  }
  return items;
}

PromptGlyphSet ResolvePromptGlyphSet(
    LauncherInputSourceSnapshot source,
    std::optional<LauncherGamepadPromptStyle> manual_gamepad_prompt) {
  if (source.kind == LauncherInputSourceKind::Mouse ||
      source.kind == LauncherInputSourceKind::Keyboard)
    return PromptGlyphSet::Text;
  LauncherGamepadPromptStyle style = LauncherGamepadPromptStyle::AThenB;
  if (source.kind == LauncherInputSourceKind::Gamepad)
    style = manual_gamepad_prompt.value_or(source.gamepad_prompt);
  else if (manual_gamepad_prompt)
    style = *manual_gamepad_prompt;
  switch (style) {
    case LauncherGamepadPromptStyle::AThenB: return PromptGlyphSet::Xbox;
    case LauncherGamepadPromptStyle::BThenA: return PromptGlyphSet::Switch;
    case LauncherGamepadPromptStyle::CrossThenCircle: return PromptGlyphSet::PlayStation;
    case LauncherGamepadPromptStyle::Generic: break;
  }
  return PromptGlyphSet::Text;
}

namespace {
std::string Utf8(char32_t cp) {
  std::string out;
  if (cp < 0x80) {
    out += static_cast<char>(cp);
  } else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
  return out;
}

struct IconEntry {
  std::string_view glyph;
  char32_t codepoint;
};
// Codepoints from the pack's <set>.map.txt (assets/ui/fonts/kenney/).
constexpr IconEntry kXbox[] = {
    {"A", 0xE004}, {"B", 0xE006}, {"X", 0xE01E}, {"Y", 0xE020},          // xbox_button_a/b/x/y
    {"LB", 0xE043}, {"RB", 0xE049},                                      // xbox_lb / xbox_rb
    {"D-pad", 0xE026}, {"R Stick", 0xE057}};                             // xbox_dpad_horizontal, xbox_stick_r
constexpr IconEntry kSwitch[] = {
    {"A", 0xE004}, {"B", 0xE006}, {"X", 0xE018}, {"Y", 0xE01A},          // switch_button_a/b/x/y
    {"LB", 0xE00A}, {"RB", 0xE010},                                      // switch_button_l / _r
    {"D-pad", 0xE035}, {"R Stick", 0xE062}};                             // switch_dpad_horizontal, switch_stick_r
constexpr IconEntry kPlayStation[] = {
    {"Cross", 0xE04B}, {"Circle", 0xE041}, {"Square", 0xE051}, {"Triangle", 0xE053},
    {"LB", 0xE078}, {"RB", 0xE080},                                      // playstation_trigger_l1 / r1
    {"D-pad", 0xE059}, {"R Stick", 0xE06C}};                             // playstation_dpad_horizontal, _stick_r
}  // namespace

std::optional<PromptIcon> PromptGlyphIcon(std::string_view glyph, PromptGlyphSet set) {
  std::span<const IconEntry> table;
  const char* font_class = nullptr;
  switch (set) {
    case PromptGlyphSet::Xbox: table = kXbox; font_class = "glyph-xbox"; break;
    case PromptGlyphSet::Switch: table = kSwitch; font_class = "glyph-switch"; break;
    case PromptGlyphSet::PlayStation: table = kPlayStation; font_class = "glyph-ps"; break;
    case PromptGlyphSet::Text: return std::nullopt;
  }
  for (const IconEntry& entry : table)
    if (entry.glyph == glyph) return PromptIcon{font_class, Utf8(entry.codepoint)};
  return std::nullopt;
}

}  // namespace thps
