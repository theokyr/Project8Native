// What the launcher may offer on this desktop, decided from the process
// environment. Pure over a lookup function so the tables are tested
// without touching the real environment.
//
// Under gamescope (Steam Deck Game Mode) there is no file manager to open a
// folder in; a button that does nothing is worse than no button. The same
// goes for a session with no display server at all. The one gamescope that is
// not Game Mode is the one thps-p8-run itself wraps the launcher in on the
// Deck's Desktop Mode: it says so with THPS_P8_DESKTOP_SESSION=1, and the
// desktop's file manager is reachable from there (see OuterSessionEnvironment).

#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace thps {

// Returns the variable's value, or nullptr when it is unset.
using EnvLookup = std::function<const char*(const char* name)>;

// Same test as recomp/dist/steamdeck/thps-p8-run in_gamescope(): Steam's Game
// Mode exports GAMESCOPE_WAYLAND_DISPLAY; XDG_CURRENT_DESKTOP is the fallback.
[[nodiscard]] bool InGamescope(const EnvLookup& env);

// A graphical session exists (X11 or Wayland socket named). Always true off
// Linux, where the desktop shell is the session.
[[nodiscard]] bool HasDisplaySession(const EnvLookup& env);

// thps-p8-run started this process inside its own nested gamescope on a desktop
// session (SteamOS Desktop Mode): THPS_P8_DESKTOP_SESSION=1. The wrapper sets it
// only when it added the gamescope itself and was not already inside one, so
// Steam's Game Mode never carries it.
[[nodiscard]] bool InDesktopWrapper(const EnvLookup& env);

// "Open folder" buttons render only when this is true: a display session that
// is not gamescope, or the wrapper's own Desktop Mode gamescope.
[[nodiscard]] bool CanOpenFolder(const EnvLookup& env);

// The environment a folder opener runs with, from this process's `entries`
// ("NAME=value"). Inside the Desktop Mode wrapper the display variables name
// gamescope's own Xwayland, so a file manager started with them would open
// inside the launcher's gamescope window. thps-p8-run saves the desktop's values
// before wrapping (THPS_P8_OUTER_DISPLAY, _WAYLAND_DISPLAY, _XDG_CURRENT_DESKTOP,
// _XDG_SESSION_TYPE); they replace DISPLAY, WAYLAND_DISPLAY, XDG_CURRENT_DESKTOP
// and XDG_SESSION_TYPE (an empty saved value unsets the variable), and
// GAMESCOPE_WAYLAND_DISPLAY is dropped. Anywhere else `entries` comes back unchanged.
[[nodiscard]] std::vector<std::string> OuterSessionEnvironment(
    const std::vector<std::string>& entries);

// file:// URI for an absolute path, percent-encoding every byte outside the
// RFC 3986 unreserved set and '/' (so a comma or space never splits an argument).
[[nodiscard]] std::string FileUri(std::string_view absolute_path);

// The process environment.
[[nodiscard]] EnvLookup ProcessEnvironment();

}  // namespace thps
