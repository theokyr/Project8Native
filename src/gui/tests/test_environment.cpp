// Pure tables for the M6 helpers: environment gating of "open folder", the
// toast's lifetime, the scroll meter, and the fingerprint the scripted driver
// uses to compare saved and previewed support report bytes.

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include "../src/environment.h"
#include "../src/screen_helpers.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

thps::EnvLookup Env(std::map<std::string, std::string> vars) {
  return [vars = std::move(vars)](const char* name) -> const char* {
    const auto it = vars.find(name);
    return it == vars.end() ? nullptr : it->second.c_str();
  };
}

void Gamescope() {
  Check(!thps::InGamescope(Env({})), "an empty environment is not gamescope");
  Check(thps::InGamescope(Env({{"GAMESCOPE_WAYLAND_DISPLAY", "gamescope-0"}})),
        "Steam Game Mode exports GAMESCOPE_WAYLAND_DISPLAY");
  Check(!thps::InGamescope(Env({{"GAMESCOPE_WAYLAND_DISPLAY", ""}})),
        "an empty gamescope variable does not count");
  Check(thps::InGamescope(Env({{"XDG_CURRENT_DESKTOP", "gamescope"}})),
        "XDG_CURRENT_DESKTOP is the fallback signal");
  Check(thps::InGamescope(Env({{"XDG_CURRENT_DESKTOP", "KDE:Gamescope"}})),
        "the fallback is case-insensitive and substring-based");
  Check(!thps::InGamescope(Env({{"XDG_CURRENT_DESKTOP", "KDE"}})),
        "Desktop Mode is not gamescope");
}

void OpenFolder() {
#if defined(__linux__)
  Check(!thps::HasDisplaySession(Env({})), "no DISPLAY and no WAYLAND_DISPLAY is headless");
  Check(thps::HasDisplaySession(Env({{"DISPLAY", ":0"}})), "X11 is a session");
  Check(thps::HasDisplaySession(Env({{"WAYLAND_DISPLAY", "wayland-0"}})), "Wayland is a session");
  Check(!thps::HasDisplaySession(Env({{"DISPLAY", ""}})), "an empty DISPLAY is not a session");
  Check(thps::CanOpenFolder(Env({{"DISPLAY", ":0"}})), "a desktop session can open a folder");
  Check(!thps::CanOpenFolder(Env({})), "a headless session cannot");
  Check(!thps::CanOpenFolder(Env({{"DISPLAY", ":0"}, {"GAMESCOPE_WAYLAND_DISPLAY", "gamescope-0"}})),
        "gamescope cannot, even with a display");
  Check(!thps::CanOpenFolder(Env({{"WAYLAND_DISPLAY", "gamescope-0"},
                                  {"XDG_CURRENT_DESKTOP", "gamescope"}})),
        "gamescope by desktop name cannot");
#endif
  (void)thps::CanOpenFolder(nullptr);  // an empty lookup must not crash
}

// The three places the launcher runs on Linux. The variables are the ones each
// session really sets: Steam's Game Mode session exports
// GAMESCOPE_WAYLAND_DISPLAY and XDG_CURRENT_DESKTOP=gamescope; a nested gamescope
// gives its child DISPLAY=<its Xwayland>, no WAYLAND_DISPLAY, the same two
// gamescope variables; thps-p8-run adds THPS_P8_DESKTOP_SESSION=1 only there.
void OpenFolderSessions() {
#if defined(__linux__)
  const auto game_mode = Env({{"DISPLAY", ":0"},
                              {"GAMESCOPE_WAYLAND_DISPLAY", "gamescope-0"},
                              {"XDG_CURRENT_DESKTOP", "gamescope"}});
  Check(!thps::CanOpenFolder(game_mode), "Game Mode's gamescope: no Open folder (it would open unseen)");
  Check(!thps::InDesktopWrapper(game_mode), "Game Mode is not the desktop wrapper");

  const auto desktop_wrapper = Env({{"DISPLAY", ":1"},
                                    {"GAMESCOPE_WAYLAND_DISPLAY", "gamescope-0"},
                                    {"XDG_CURRENT_DESKTOP", "gamescope"},
                                    {"THPS_P8_DESKTOP_SESSION", "1"},
                                    {"THPS_P8_OUTER_WAYLAND_DISPLAY", "wayland-0"}});
  Check(thps::InDesktopWrapper(desktop_wrapper), "thps-p8-run's Desktop Mode gamescope says so");
  Check(thps::CanOpenFolder(desktop_wrapper), "Desktop Mode under our own gamescope: Open folder shows");

  const auto plain_desktop = Env({{"WAYLAND_DISPLAY", "wayland-0"}, {"XDG_CURRENT_DESKTOP", "KDE"}});
  Check(thps::CanOpenFolder(plain_desktop), "a plain desktop: Open folder shows");

  Check(!thps::CanOpenFolder(Env({{"GAMESCOPE_WAYLAND_DISPLAY", "gamescope-0"},
                                  {"DISPLAY", ":1"},
                                  {"THPS_P8_DESKTOP_SESSION", "0"}})),
        "only the value 1 counts");
  Check(!thps::CanOpenFolder(Env({{"THPS_P8_DESKTOP_SESSION", "1"}})),
        "the wrapper flag does not invent a display");
#endif
}

void OuterEnvironment() {
  const std::vector<std::string> plain = {"DISPLAY=:0", "HOME=/home/deck", "WAYLAND_DISPLAY=wayland-0"};
  Check(thps::OuterSessionEnvironment(plain) == plain,
        "outside the wrapper the opener gets this process's environment unchanged");

  const std::vector<std::string> inside = {
      "DISPLAY=:1",
      "GAMESCOPE_WAYLAND_DISPLAY=gamescope-0",
      "XDG_CURRENT_DESKTOP=gamescope",
      "XDG_SESSION_TYPE=x11",
      "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus",
      "THPS_P8_DESKTOP_SESSION=1",
      "THPS_P8_OUTER_DISPLAY=:0",
      "THPS_P8_OUTER_WAYLAND_DISPLAY=wayland-0",
      "THPS_P8_OUTER_XDG_CURRENT_DESKTOP=KDE",
      "THPS_P8_OUTER_XDG_SESSION_TYPE=wayland",
      "DISPLAYX=kept"};
  const auto out = thps::OuterSessionEnvironment(inside);
  auto has = [&out](const char* entry) {
    for (const auto& e : out)
      if (e == entry) return true;
    return false;
  };
  auto named = [&out](const char* name) {
    const std::string prefix = std::string(name) + "=";
    int n = 0;
    for (const auto& e : out) n += e.rfind(prefix, 0) == 0 ? 1 : 0;
    return n;
  };
  Check(has("DISPLAY=:0") && named("DISPLAY") == 1, "DISPLAY is the desktop's, once");
  Check(has("WAYLAND_DISPLAY=wayland-0"), "WAYLAND_DISPLAY is restored");
  Check(has("XDG_CURRENT_DESKTOP=KDE") && named("XDG_CURRENT_DESKTOP") == 1,
        "xdg-open sees the desktop's name, not gamescope");
  Check(has("XDG_SESSION_TYPE=wayland"), "the session type is the desktop's");
  Check(named("GAMESCOPE_WAYLAND_DISPLAY") == 0, "the gamescope socket is dropped");
  Check(has("DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus"), "the session bus is kept");
  Check(has("DISPLAYX=kept"), "only exact names are replaced");

  const std::vector<std::string> no_outer_wayland = {"DISPLAY=:1", "THPS_P8_DESKTOP_SESSION=1",
                                                     "THPS_P8_OUTER_DISPLAY=:0",
                                                     "THPS_P8_OUTER_WAYLAND_DISPLAY="};
  const auto x11 = thps::OuterSessionEnvironment(no_outer_wayland);
  bool wayland = false;
  for (const auto& e : x11) wayland = wayland || e.rfind("WAYLAND_DISPLAY=", 0) == 0;
  Check(!wayland, "an empty saved value leaves the variable unset");
}

void Uri() {
  Check(thps::FileUri("/home/deck/.local/share/project8native/logs") ==
            "file:///home/deck/.local/share/project8native/logs",
        "a plain path is its own URI");
  Check(thps::FileUri("/a b/c,d%e") == "file:///a%20b/c%2Cd%25e",
        "space, comma and percent are encoded");
  Check(thps::FileUri("/\xc3\xa9") == "file:///%C3%A9", "UTF-8 bytes are encoded one by one");
}

void ToastLifetime() {
  thps::Toast toast;
  Check(!toast.VisibleAt(0) && toast.KeyAt(0).empty(), "nothing shows before a Show");
  toast.Show("launcher.toast.installed", 1000, 500);
  Check(toast.VisibleAt(1000) && toast.KeyAt(1499) == "launcher.toast.installed",
        "the message shows for its duration");
  Check(!toast.VisibleAt(1500), "and is gone at the deadline");
  toast.Show("a", 2000, 100);
  toast.Show("b", 2050, 100);
  Check(toast.KeyAt(2100) == "b" && !toast.VisibleAt(2150), "a newer message replaces the old");
  toast.Show("c", 0, -5);
  Check(!toast.VisibleAt(0), "a negative duration never shows");
  toast.Show("d", 10, 1000);
  toast.Clear();
  Check(!toast.VisibleAt(11), "Clear hides it at once");
}

void ScrollMeter() {
  Check(thps::ScrollPercent(0, 100, 100) == 0, "text that fits reads 0");
  Check(thps::ScrollPercent(0, 400, 100) == 0, "the top reads 0");
  Check(thps::ScrollPercent(150, 400, 100) == 50, "halfway reads 50");
  Check(thps::ScrollPercent(300, 400, 100) == 100, "the end reads 100");
  Check(thps::ScrollPercent(999, 400, 100) == 100 && thps::ScrollPercent(-5, 400, 100) == 0,
        "out-of-range offsets clamp");
}

void Fingerprint() {
  Check(thps::Fnv1a64("") == 14695981039346656037ull, "FNV-1a of nothing is the offset basis");
  Check(thps::Fnv1a64("a") == 0xaf63dc4c8601ec8cull, "FNV-1a of 'a' matches the reference value");
  Check(thps::Fnv1a64("{\n}\n") != thps::Fnv1a64("{\n}"), "a trailing newline changes the hash");
}

}  // namespace

int main() {
  Gamescope();
  OpenFolder();
  OpenFolderSessions();
  OuterEnvironment();
  Uri();
  ToastLifetime();
  ScrollMeter();
  Fingerprint();
  return failures == 0 ? 0 : 1;
}
