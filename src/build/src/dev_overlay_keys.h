// The SDK's developer overlay keys, off on the player path.
//
// The upstream SDK's UI system registers four standard overlays, each toggled by a key
// (src/ui/ui_system.cpp, kStandardOverlayEntries): debug (F3), console (Backtick), settings (F4)
// and achievements (F7). Each key is a setting, ui.bind.<overlay>, that the SDK's bind table
// registers when the window opens; an empty chord binds no key, so the overlay exists but
// nothing opens it and the key event goes on to the title like any other key.
//
// The game sets all four to empty at the title layer from OnConfigure, before any window opens.
// `--thps_dev_surfaces=true` (dev and bench stages) puts the SDK's own keys back in OnInit, once
// the command line is known. A config file, environment variable or `--ui.bind.<overlay>=<key>`
// still outranks the title layer, so a single key can also be opted in by hand.
//
// No SDK include: tests drive Apply with any setter.

#pragma once

#include <array>
#include <string_view>

namespace thps::dev_overlay_keys {

struct OverlayBind {
  std::string_view setting;  // the SDK's bind setting
  std::string_view sdk_key;  // the SDK's default chord, as its key parser spells it
};

// The SDK's standard overlays and their default keys (rexglue src/ui/ui_system.cpp). The key names
// are the ones rex::ParseVirtualKey accepts (src/base/virtual_key.cpp).
inline constexpr std::array<OverlayBind, 4> kSdkOverlayBinds{{
    {"ui.bind.debug", "F3"},
    {"ui.bind.console", "Backtick"},
    {"ui.bind.settings", "F4"},
    {"ui.bind.achievements", "F7"},
}};

// Sets every SDK overlay bind: no key unless dev surfaces are on, then the SDK's key.
// `set(setting, chord)` returns true on success. Returns how many binds were set.
template <typename SetText>
int Apply(bool dev_surfaces, SetText&& set) {
  int applied = 0;
  for (const OverlayBind& bind : kSdkOverlayBinds) {
    if (set(bind.setting, dev_surfaces ? bind.sdk_key : std::string_view{})) ++applied;
  }
  return applied;
}

}  // namespace thps::dev_overlay_keys
