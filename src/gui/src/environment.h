// What the launcher may offer on this desktop, decided from the process
// environment (plan M6). Pure over a lookup function so the tables are tested
// without touching the real environment.
//
// Under gamescope (Steam Deck Game Mode) there is no file manager to open a
// folder in; a button that does nothing is worse than no button. The same
// goes for a session with no display server at all.

#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace thps {

// Returns the variable's value, or nullptr when it is unset.
using EnvLookup = std::function<const char*(const char* name)>;

// Same test as recomp/dist/steamdeck/thps-p8-run in_gamescope(): Steam's Game
// Mode exports GAMESCOPE_WAYLAND_DISPLAY; XDG_CURRENT_DESKTOP is the fallback.
[[nodiscard]] bool InGamescope(const EnvLookup& env);

// A graphical session exists (X11 or Wayland socket named). Always true off
// Linux, where the desktop shell is the session.
[[nodiscard]] bool HasDisplaySession(const EnvLookup& env);

// "Open folder" buttons render only when this is true.
[[nodiscard]] bool CanOpenFolder(const EnvLookup& env);

// The process environment.
[[nodiscard]] EnvLookup ProcessEnvironment();

}  // namespace thps
