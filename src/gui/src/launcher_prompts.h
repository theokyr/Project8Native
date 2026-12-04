// Turns the navigation core's abstract prompt actions into what the prompt bar
// draws: button glyphs for the current input source and label style, plus a
// catalog key for the words. Pure (plan M2); the adapter localises the keys
// and builds the RML.
//
//   gamepad  glyph style from controls.gamepad_prompt_labels (or the producing
//            pad when that is Automatic): A/B/X/Y, B/A/Y/X (south=B layout),
//            Cross/Circle/Square/Triangle, or compass words.
//   keyboard Enter / Esc / R / H / PgUp / PgDn.
//   mouse    nothing but a visible Back arrow, only where Back goes somewhere.
//   neutral  nothing has been pressed yet: A/B pad glyphs.

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "launcher_input_source.h"
#include "launcher_navigation.h"

namespace thps {

struct PromptItem {
  // One badge per entry ("LB", "RB" travel together).
  std::vector<std::string> glyphs;
  std::string label_key;

  friend bool operator==(const PromptItem&, const PromptItem&) = default;
};

[[nodiscard]] const char* PromptLabelCatalogKey(PromptLabel label) noexcept;

// The glyph text for one button under a gamepad label style.
[[nodiscard]] std::string PromptGamepadGlyph(PromptButton button,
                                             LauncherGamepadPromptStyle style);
[[nodiscard]] std::string PromptKeyboardGlyph(PromptButton button);

[[nodiscard]] std::vector<PromptItem> ResolvePromptBar(
    NavScreenId screen, PromptRole role, LauncherInputSourceSnapshot source,
    std::optional<LauncherGamepadPromptStyle> manual_gamepad_prompt,
    bool quit_armed);

// Button icons (Kenney Input Prompts 1.5, CC0, assets/ui/fonts/kenney/): which
// icon font the prompt chips draw with, resolved exactly as ResolvePromptBar
// picks the label style. Text: mouse, keyboard, or the compass-word style.
enum class PromptGlyphSet { Text, Xbox, PlayStation, Switch };
[[nodiscard]] PromptGlyphSet ResolvePromptGlyphSet(
    LauncherInputSourceSnapshot source,
    std::optional<LauncherGamepadPromptStyle> manual_gamepad_prompt);

// One chip's icon: the RCSS class that selects the icon font and the glyph's
// UTF-8 text (a private-use codepoint in that font). Empty when the glyph text
// has no icon in the set (the chip then shows the text as before).
struct PromptIcon {
  const char* font_class = nullptr;
  std::string text;
};
[[nodiscard]] std::optional<PromptIcon> PromptGlyphIcon(std::string_view glyph,
                                                        PromptGlyphSet set);

// Catalog key for the section tab label and an LB/RB-style prompt-bar text.
[[nodiscard]] const char* TabCatalogKey(NavSection section) noexcept;

}  // namespace thps
